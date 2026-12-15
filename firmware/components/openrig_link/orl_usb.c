#include "orl_usb.h"

#include <stdatomic.h>
#include <string.h>

#include "esp_check.h"
#include "esp_intr_alloc.h"
#include "esp_log.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "freertos/task.h"
#include "usb/usb_helpers.h"
#include "usb/usb_host.h"

static const char *TAG = "orl_usb";

#define PEDAL_VID 0x1209
#define PEDAL_PID 0xA201
#define IN_XFERS  3              // replies come in bursts: always have one waiting

static orl_usb_cb_t s_cb;
static usb_host_client_handle_t s_client;
static usb_device_handle_t s_dev;
static uint8_t s_intf, s_ep_in, s_ep_out;
static usb_transfer_t *s_in[IN_XFERS], *s_out;
static atomic_int s_inflight;
static atomic_bool s_gone, s_fault;
static uint8_t s_new_addr;       // USB task only
static bool s_open;              // guarded by s_tx_mux
static SemaphoreHandle_t s_tx_mux, s_tx_free;

static void in_done(usb_transfer_t *x)
{
    atomic_fetch_sub(&s_inflight, 1);
    if (x->status == USB_TRANSFER_STATUS_COMPLETED) {
        if (x->actual_num_bytes > 0) s_cb.data(x->data_buffer, x->actual_num_bytes);
        if (!atomic_load(&s_gone) && usb_host_transfer_submit(x) == ESP_OK) atomic_fetch_add(&s_inflight, 1);
    } else if (x->status != USB_TRANSFER_STATUS_NO_DEVICE && x->status != USB_TRANSFER_STATUS_CANCELED) {
        atomic_store(&s_fault, true);
    }
}

static void out_done(usb_transfer_t *x)
{
    atomic_fetch_sub(&s_inflight, 1);
    if (x->status != USB_TRANSFER_STATUS_COMPLETED && x->status != USB_TRANSFER_STATUS_NO_DEVICE &&
        x->status != USB_TRANSFER_STATUS_CANCELED) {
        atomic_store(&s_fault, true);
    }
    xSemaphoreGive(s_tx_free);
}

static void on_client_event(const usb_host_client_event_msg_t *e, void *arg)
{
    (void)arg;
    if (e->event == USB_HOST_CLIENT_EVENT_NEW_DEV) {
        s_new_addr = e->new_dev.address;
    } else if (e->event == USB_HOST_CLIENT_EVENT_DEV_GONE) {
        atomic_store(&s_gone, true);
    }
}

// The pedal is audio + MIDI. Look for the MIDI interface instead of trusting its number.
static bool find_midi(const usb_config_desc_t *cfg)
{
    int off = 0;
    bool in_midi = false;
    s_ep_in = s_ep_out = 0;
    const usb_standard_desc_t *d = (const usb_standard_desc_t *)cfg;
    while ((d = usb_parse_next_descriptor(d, cfg->wTotalLength, &off)) != NULL) {
        if (d->bDescriptorType == USB_B_DESCRIPTOR_TYPE_INTERFACE) {
            const usb_intf_desc_t *i = (const usb_intf_desc_t *)d;
            if (s_ep_in && s_ep_out) break;
            in_midi = i->bInterfaceClass == USB_CLASS_AUDIO && i->bInterfaceSubClass == 3 && i->bAlternateSetting == 0;
            if (in_midi) s_intf = i->bInterfaceNumber;
        } else if (in_midi && d->bDescriptorType == USB_B_DESCRIPTOR_TYPE_ENDPOINT) {
            const usb_ep_desc_t *ep = (const usb_ep_desc_t *)d;
            if (USB_EP_DESC_GET_EP_DIR(ep)) s_ep_in = ep->bEndpointAddress;
            else s_ep_out = ep->bEndpointAddress;
        }
    }
    return s_ep_in && s_ep_out;
}

static esp_err_t submit_in(usb_transfer_t *x)
{
    esp_err_t err = usb_host_transfer_submit(x);
    if (err == ESP_OK) atomic_fetch_add(&s_inflight, 1);
    return err;
}

static void free_transfers(void)
{
    for (int i = 0; i < IN_XFERS; i++) {
        if (s_in[i]) usb_host_transfer_free(s_in[i]);
        s_in[i] = NULL;
    }
    if (s_out) usb_host_transfer_free(s_out);
    s_out = NULL;
}

static esp_err_t open_pedal(uint8_t addr)
{
    esp_err_t ret = ESP_OK;
    const usb_device_desc_t *dd;
    const usb_config_desc_t *cd;
    bool claimed = false;

    ESP_RETURN_ON_ERROR(usb_host_device_open(s_client, addr, &s_dev), TAG, "open");
    ESP_GOTO_ON_ERROR(usb_host_get_device_descriptor(s_dev, &dd), fail, TAG, "device descriptor");
    if (dd->idVendor != PEDAL_VID || dd->idProduct != PEDAL_PID) {
        ESP_LOGW(TAG, "Not an OpenRig pedal: %04x:%04x", dd->idVendor, dd->idProduct);
        ret = ESP_ERR_NOT_SUPPORTED;
        goto fail;
    }
    ESP_GOTO_ON_ERROR(usb_host_get_active_config_descriptor(s_dev, &cd), fail, TAG, "config descriptor");
    ESP_GOTO_ON_FALSE(find_midi(cd), ESP_ERR_NOT_FOUND, fail, TAG, "no MIDI interface");
    ESP_GOTO_ON_ERROR(usb_host_interface_claim(s_client, s_dev, s_intf, 0), fail, TAG, "claim");
    claimed = true;

    atomic_store(&s_gone, false);
    atomic_store(&s_fault, false);
    for (int i = 0; i < IN_XFERS; i++) {
        ESP_GOTO_ON_ERROR(usb_host_transfer_alloc(64, 0, &s_in[i]), fail, TAG, "alloc");
        s_in[i]->device_handle = s_dev;
        s_in[i]->bEndpointAddress = s_ep_in;
        s_in[i]->callback = in_done;
        s_in[i]->num_bytes = 64;
    }
    ESP_GOTO_ON_ERROR(usb_host_transfer_alloc(ORL_USB_TX_MAX, 0, &s_out), fail, TAG, "alloc");
    s_out->device_handle = s_dev;
    s_out->bEndpointAddress = s_ep_out;
    s_out->callback = out_done;

    for (int i = 0; i < IN_XFERS; i++) ESP_ERROR_CHECK_WITHOUT_ABORT(submit_in(s_in[i]));
    xSemaphoreTake(s_tx_mux, portMAX_DELAY);
    xSemaphoreTake(s_tx_free, 0);
    xSemaphoreGive(s_tx_free);
    s_open = true;
    xSemaphoreGive(s_tx_mux);
    ESP_LOGI(TAG, "Pedal MIDI open: interface %d, in %02x, out %02x", s_intf, s_ep_in, s_ep_out);
    s_cb.opened();
    return ESP_OK;

fail:
    free_transfers();
    if (claimed) usb_host_interface_release(s_client, s_dev, s_intf);
    usb_host_device_close(s_client, s_dev);
    s_dev = NULL;
    return ret;
}

static void close_pedal(void)
{
    xSemaphoreTake(s_tx_mux, portMAX_DELAY);
    s_open = false;
    xSemaphoreGive(s_tx_mux);
    s_cb.closed();

    // Every transfer comes back through its callback once the device is gone.
    for (int i = 0; i < 200 && atomic_load(&s_inflight) > 0; i++) {
        usb_host_client_handle_events(s_client, pdMS_TO_TICKS(10));
    }
    if (atomic_load(&s_inflight) > 0) ESP_LOGE(TAG, "%d transfers never came back", atomic_load(&s_inflight));
    free_transfers();
    usb_host_interface_release(s_client, s_dev, s_intf);
    usb_host_device_close(s_client, s_dev);
    s_dev = NULL;
    atomic_store(&s_gone, false);
    ESP_LOGI(TAG, "Pedal closed");
}

// A transfer error halts the endpoint: clear it and start listening again.
static void recover(void)
{
    ESP_LOGW(TAG, "USB transfer error, restarting the endpoints");
    const uint8_t eps[] = { s_ep_in, s_ep_out };
    for (int i = 0; i < 2; i++) {
        usb_host_endpoint_halt(s_dev, eps[i]);
        usb_host_endpoint_flush(s_dev, eps[i]);
    }
    for (int i = 0; i < 50 && atomic_load(&s_inflight) > 0; i++) {
        usb_host_client_handle_events(s_client, pdMS_TO_TICKS(10));
    }
    if (atomic_load(&s_gone) || atomic_load(&s_inflight) > 0) return;
    atomic_store(&s_fault, false);
    for (int i = 0; i < 2; i++) usb_host_endpoint_clear(s_dev, eps[i]);
    for (int i = 0; i < IN_XFERS; i++) submit_in(s_in[i]);
}

static void client_task(void *arg)
{
    (void)arg;
    // Devices that were found before this client registered
    uint8_t addrs[4];
    int n = 0;
    if (usb_host_device_addr_list_fill(sizeof(addrs), addrs, &n) == ESP_OK && n > 0) s_new_addr = addrs[0];

    for (;;) {
        usb_host_client_handle_events(s_client, pdMS_TO_TICKS(50));
        if (s_dev && atomic_load(&s_gone)) close_pedal();
        else if (s_dev && atomic_load(&s_fault)) recover();
        if (!s_dev && s_new_addr) {
            uint8_t a = s_new_addr;
            s_new_addr = 0;
            open_pedal(a);
        }
    }
}

static void lib_task(void *arg)
{
    (void)arg;
    for (;;) {
        uint32_t flags;
        usb_host_lib_handle_events(portMAX_DELAY, &flags);
    }
}

esp_err_t orl_usb_start(const orl_usb_cb_t *cb)
{
    s_cb = *cb;
    s_tx_mux = xSemaphoreCreateMutex();
    s_tx_free = xSemaphoreCreateBinary();
    ESP_RETURN_ON_FALSE(s_tx_mux && s_tx_free, ESP_ERR_NO_MEM, TAG, "semaphores");

    const usb_host_config_t host = { .intr_flags = ESP_INTR_FLAG_LEVEL1 };
    ESP_RETURN_ON_ERROR(usb_host_install(&host), TAG, "host install");
    const usb_host_client_config_t client = {
        .max_num_event_msg = 8,
        .async = { .client_event_callback = on_client_event },
    };
    ESP_RETURN_ON_ERROR(usb_host_client_register(&client, &s_client), TAG, "client register");
    // Core 0: the display has core 1 to itself.
    xTaskCreatePinnedToCore(lib_task, "usb_lib", 4096, NULL, 18, NULL, 0);
    xTaskCreatePinnedToCore(client_task, "usb_midi", 4096, NULL, 17, NULL, 0);
    return ESP_OK;
}

esp_err_t orl_usb_send(const uint8_t *packets, size_t n, uint32_t timeout_ms)
{
    if (n == 0 || n > ORL_USB_TX_MAX) return ESP_ERR_INVALID_SIZE;
    xSemaphoreTake(s_tx_mux, portMAX_DELAY);
    esp_err_t err = ESP_ERR_INVALID_STATE;
    if (s_open) {
        err = ESP_ERR_TIMEOUT;
        if (xSemaphoreTake(s_tx_free, pdMS_TO_TICKS(timeout_ms)) == pdTRUE) {
            memcpy(s_out->data_buffer, packets, n);
            s_out->num_bytes = n;
            atomic_fetch_add(&s_inflight, 1);
            err = usb_host_transfer_submit(s_out);
            if (err != ESP_OK) {
                atomic_fetch_sub(&s_inflight, 1);
                xSemaphoreGive(s_tx_free);
            }
        }
    }
    xSemaphoreGive(s_tx_mux);
    return err;
}
