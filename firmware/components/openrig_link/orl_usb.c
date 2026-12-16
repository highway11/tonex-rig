#include "orl_usb.h"
#include "orl_loader.h"

#include <inttypes.h>
#include <stdatomic.h>
#include <string.h>

#include "esp_check.h"
#include "esp_intr_alloc.h"
#include "esp_log.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "freertos/task.h"
#include "usb/usb_helpers.h"
#include "usb/usb_host.h"

static const char *TAG = "orl_usb";

#define PEDAL_VID 0x1209
#define PEDAL_PID 0xA201
#define SDP_VID   0x1FC9         // the pedal's boot ROM loader (NXP i.MX RT)
#define SDP_PID   0x0135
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

static usb_device_handle_t s_ldr;                    // the loader, open while it is plugged in
static atomic_bool s_ldr_gone, s_ldr_here;
static _Atomic(const orl_loader_job_t *) s_job;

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
        if (s_ldr && e->dev_gone.dev_hdl == s_ldr) atomic_store(&s_ldr_gone, true);
        else atomic_store(&s_gone, true);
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

static esp_err_t open_pedal(usb_device_handle_t dev)
{
    esp_err_t ret = ESP_OK;
    const usb_config_desc_t *cd;
    bool claimed = false;

    s_dev = dev;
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
    s_dev = NULL;
    return ret;                                      // the caller closes the device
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

// ---- the boot ROM loader (SDP). Same steps as the OpenRig app's tonex-sdp crate: report 1 is a
// 16-byte command, report 2 a 1024-byte data chunk (both out, by SET_REPORT on the control pipe unless
// the loader has an interrupt OUT endpoint), and the answers are input reports on the interrupt IN
// endpoint, report ID first: 3 = the HAB word, 4 = the status.

#define SDP_CHUNK    1024
#define SDP_WRITE    0x04
#define SDP_STATUS   0x05
#define SDP_JUMP     0x0B
#define SDP_OUT_MS   2000
#define SDP_IN_MS    3000

typedef struct {
    uint8_t intf, ep_in, ep_out;     // ep_out 0 = SET_REPORT
    int mps;                         // of ep_in
    usb_transfer_t *ctl, *out, *in;
} sdp_t;

static void sdp_xfer_done(usb_transfer_t *x) { *(volatile bool *)x->context = true; }

// Sends or waits for one transfer, pumping this task's own USB events meanwhile. One at a time; the flag
// is static so that a transfer coming back after its time is up writes nowhere harmful.
static esp_err_t sdp_xfer(usb_transfer_t *x, bool control, uint32_t ms)
{
    static volatile bool done;
    done = false;
    x->context = (void *)&done;
    x->callback = sdp_xfer_done;
    esp_err_t err = control ? usb_host_transfer_submit_control(s_client, x) : usb_host_transfer_submit(x);
    if (err != ESP_OK) return err;
    const int64_t end = esp_timer_get_time() + (int64_t)ms * 1000;
    while (!done && esp_timer_get_time() < end) usb_host_client_handle_events(s_client, pdMS_TO_TICKS(5));
    if (!done) {                                     // take it back before its buffer is reused
        usb_host_endpoint_halt(s_ldr, x->bEndpointAddress);
        usb_host_endpoint_flush(s_ldr, x->bEndpointAddress);
        for (int i = 0; i < 100 && !done; i++) usb_host_client_handle_events(s_client, pdMS_TO_TICKS(10));
        usb_host_endpoint_clear(s_ldr, x->bEndpointAddress);
        return ESP_ERR_TIMEOUT;
    }
    if (x->status == USB_TRANSFER_STATUS_COMPLETED) return ESP_OK;
    return x->status == USB_TRANSFER_STATUS_NO_DEVICE ? ESP_ERR_NOT_FOUND : ESP_FAIL;
}

static esp_err_t sdp_report(sdp_t *h, const uint8_t *rep, size_t n)
{
    if (h->ep_out) {
        memcpy(h->out->data_buffer, rep, n);
        h->out->num_bytes = n;
        return sdp_xfer(h->out, false, SDP_OUT_MS);
    }
    usb_setup_packet_t *sp = (usb_setup_packet_t *)h->ctl->data_buffer;
    sp->bmRequestType = 0x21;                        // class, interface, out
    sp->bRequest = 0x09;                             // SET_REPORT
    sp->wValue = 0x0200 | rep[0];                    // output report <id>
    sp->wIndex = h->intf;
    sp->wLength = n;
    memcpy(h->ctl->data_buffer + USB_SETUP_PACKET_SIZE, rep, n);
    h->ctl->num_bytes = USB_SETUP_PACKET_SIZE + n;
    return sdp_xfer(h->ctl, true, SDP_OUT_MS);
}

static esp_err_t sdp_cmd(sdp_t *h, uint8_t cmd, uint32_t addr, uint32_t len)
{
    uint8_t r[17] = { 1, cmd, cmd, addr >> 24, addr >> 16, addr >> 8, addr, 0, len >> 24, len >> 16, len >> 8, len };
    return sdp_report(h, r, sizeof(r));
}

// One input report (5 or 65 bytes), a packet at a time: the host driver asserts when a short packet
// ends an interrupt IN transfer of more than one packet (hcd_dwc.c _buffer_parse_intr, seen in 3.10),
// so every transfer is one packet and a short one ends the report.
#define SDP_REPORT_MAX 65
static esp_err_t sdp_read(sdp_t *h, uint32_t ms, uint32_t *word)
{
    for (int got = 0; got < SDP_REPORT_MAX;) {
        esp_err_t err = sdp_xfer(h->in, false, ms);
        if (err != ESP_OK) return err;
        const uint8_t *d = h->in->data_buffer;
        const int n = h->in->actual_num_bytes;
        if (got == 0 && word) *word = n >= 5 ? (uint32_t)(d[1] | d[2] << 8 | d[3] << 16 | (uint32_t)d[4] << 24) : 0;
        got += n;
        if (n < h->mps) break;
    }
    return ESP_OK;
}

static bool sdp_find(const usb_config_desc_t *cfg, sdp_t *h, int *mps_in)
{
    int off = 0;
    bool in_hid = false;
    const usb_standard_desc_t *d = (const usb_standard_desc_t *)cfg;
    while ((d = usb_parse_next_descriptor(d, cfg->wTotalLength, &off)) != NULL) {
        if (d->bDescriptorType == USB_B_DESCRIPTOR_TYPE_INTERFACE) {
            const usb_intf_desc_t *i = (const usb_intf_desc_t *)d;
            if (h->ep_in) break;
            in_hid = i->bInterfaceClass == USB_CLASS_HID && i->bAlternateSetting == 0;
            if (in_hid) h->intf = i->bInterfaceNumber;
        } else if (in_hid && d->bDescriptorType == USB_B_DESCRIPTOR_TYPE_ENDPOINT) {
            const usb_ep_desc_t *ep = (const usb_ep_desc_t *)d;
            if (USB_EP_DESC_GET_XFERTYPE(ep) != USB_TRANSFER_TYPE_INTR) continue;
            if (USB_EP_DESC_GET_EP_DIR(ep)) {
                h->ep_in = ep->bEndpointAddress;
                *mps_in = USB_EP_DESC_GET_MPS(ep);
            } else {
                h->ep_out = ep->bEndpointAddress;
            }
        }
    }
    return h->ep_in != 0;
}

static const char *sdp_run(const orl_loader_job_t *job, esp_err_t *err)
{
    sdp_t h = { 0 };
    const usb_config_desc_t *cd;
    const char *why = NULL;
    bool claimed = false;
    int mps = 64;
    uint32_t total = 0, sent = 0, hab = 0;
    for (int i = 0; i < job->b->count; i++) total += job->b->sec[i].len;

#define TRY(e, w) do { if ((*err = (e)) != ESP_OK) { why = (w); goto out; } } while (0)
    TRY(usb_host_get_active_config_descriptor(s_ldr, &cd), "The pedal's loader didn't describe itself");
    TRY(sdp_find(cd, &h, &mps) ? ESP_OK : ESP_ERR_NOT_FOUND, "The pedal's loader has no HID interface");
    TRY(usb_host_interface_claim(s_client, s_ldr, h.intf, 0), "The pedal's loader is busy");
    claimed = true;
    TRY(usb_host_transfer_alloc(USB_SETUP_PACKET_SIZE + 1 + SDP_CHUNK, 0, &h.ctl), "Out of memory");
    TRY(usb_host_transfer_alloc(1 + SDP_CHUNK, 0, &h.out), "Out of memory");
    TRY(usb_host_transfer_alloc(mps, 0, &h.in), "Out of memory");
    h.ctl->device_handle = h.out->device_handle = h.in->device_handle = s_ldr;
    h.ctl->bEndpointAddress = 0;
    h.out->bEndpointAddress = h.ep_out;
    h.in->bEndpointAddress = h.ep_in;
    h.in->num_bytes = h.mps = mps;
    ESP_LOGI(TAG, "Pedal loader: interface %d, in %02x (%d bytes), out %s", h.intf, h.ep_in, mps,
             h.ep_out ? "interrupt" : "SET_REPORT");

    TRY(sdp_cmd(&h, SDP_STATUS, 0, 0), "The pedal's loader doesn't answer");
    TRY(sdp_read(&h, SDP_IN_MS, &hab), "The pedal's loader doesn't answer");
    TRY(sdp_read(&h, SDP_IN_MS, NULL), "The pedal's loader doesn't answer");
    ESP_LOGI(TAG, "Pedal loader: HAB %08" PRIx32 ", %" PRIu32 " bytes to write", hab, total);

    static uint8_t rep[1 + SDP_CHUNK];
    rep[0] = 2;
    for (int i = 0; i < job->b->count; i++) {
        const orl_section_t *sec = &job->b->sec[i];
        TRY(sdp_cmd(&h, SDP_WRITE, sec->addr, sec->len), "Writing to the pedal's RAM failed");
        for (uint32_t at = 0; at < sec->len; at += SDP_CHUNK) {
            const uint32_t n = sec->len - at < SDP_CHUNK ? sec->len - at : SDP_CHUNK;
            memcpy(rep + 1, sec->data + at, n);
            memset(rep + 1 + n, 0, SDP_CHUNK - n);
            TRY(sdp_report(&h, rep, sizeof(rep)), "Writing to the pedal's RAM failed");
            sent += n;
            if (job->progress) job->progress(sent, total);
        }
        TRY(sdp_read(&h, SDP_IN_MS, NULL), "The pedal's loader didn't confirm the write");
        TRY(sdp_read(&h, SDP_IN_MS, NULL), "The pedal's loader didn't confirm the write");
    }
    TRY(sdp_cmd(&h, SDP_JUMP, job->b->jump, 0), "The firmware could not be started");
    sdp_read(&h, 250, NULL);                     // the loader hands over one last report, then jumps
    ESP_LOGI(TAG, "Pedal loader: started \"%s\"", job->b->label);
#undef TRY

out:
    if (why) ESP_LOGE(TAG, "Pedal loader: %s (%s)", why, esp_err_to_name(*err));
    if (claimed) usb_host_interface_release(s_client, s_ldr, h.intf);
    if (h.ctl) usb_host_transfer_free(h.ctl);
    if (h.out) usb_host_transfer_free(h.out);
    if (h.in) usb_host_transfer_free(h.in);
    return why;
}

static void close_loader(void)
{
    usb_host_device_close(s_client, s_ldr);
    s_ldr = NULL;
    atomic_store(&s_ldr_here, false);
    atomic_store(&s_ldr_gone, false);
    ESP_LOGI(TAG, "Pedal loader gone");
}

static void open_device(uint8_t addr)
{
    usb_device_handle_t dev;
    const usb_device_desc_t *dd;
    if (usb_host_device_open(s_client, addr, &dev) != ESP_OK) return;
    if (usb_host_get_device_descriptor(dev, &dd) == ESP_OK) {
        if (dd->idVendor == PEDAL_VID && dd->idProduct == PEDAL_PID) {
            if (open_pedal(dev) == ESP_OK) return;
        } else if (dd->idVendor == SDP_VID && dd->idProduct == SDP_PID) {
            s_ldr = dev;
            atomic_store(&s_ldr_gone, false);
            atomic_store(&s_ldr_here, true);
            ESP_LOGI(TAG, "Pedal loader plugged in");
            return;
        } else {
            ESP_LOGW(TAG, "Not an OpenRig pedal: %04x:%04x", dd->idVendor, dd->idProduct);
        }
    }
    usb_host_device_close(s_client, dev);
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
        if (s_ldr && atomic_load(&s_ldr_gone)) close_loader();
        if (s_ldr && atomic_load(&s_job)) {
            const orl_loader_job_t *job = atomic_exchange(&s_job, NULL);
            esp_err_t err = ESP_OK;
            const char *why = job ? sdp_run(job, &err) : NULL;
            if (job) job->done(err, why);
        }
        if (!s_dev && !s_ldr && s_new_addr) {
            uint8_t a = s_new_addr;
            s_new_addr = 0;
            open_device(a);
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

void orl_usb_loader_run(const orl_loader_job_t *job) { atomic_store(&s_job, job); }
bool orl_usb_loader_cancel(void) { return atomic_exchange(&s_job, NULL) != NULL; }
bool orl_usb_loader_present(void) { return atomic_load(&s_ldr_here); }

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
