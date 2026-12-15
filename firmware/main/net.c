#include "net.h"

#include <stdio.h>
#include <string.h>

#include "bootloader_random.h"
#include "cJSON.h"
#include "esp_event.h"
#include "esp_heap_caps.h"
#include "esp_log.h"
#include "esp_mac.h"
#include "esp_netif.h"
#include "esp_random.h"
#include "esp_system.h"
#include "esp_timer.h"
#include "esp_wifi.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "freertos/task.h"
#include "mdns.h"
#include "nvs.h"
#include "web.h"

static const char *TAG = "net";

#define HOST         "tonex"             // http://tonex.local
#define JOIN_US      20000000LL          // then our own hotspot instead
#define MAX_WRONG    5

typedef struct {                         // kept in NVS
    bool on, hotspot;
    char home[33], home_pass[65], pass[17], key[33];
} saved_t;

static SemaphoreHandle_t s_mux, s_scan;  // s_scan: the radio is being reconfigured or scans
static TaskHandle_t s_task;
static saved_t s_saved;
static net_info_t s_info;
static int s_wrong;
static bool s_redo;                      // settings changed
static volatile bool s_linked, s_got_ip;   // on the network; and with an address
static esp_netif_t *s_sta, *s_ap;

static void lock(void) { xSemaphoreTake(s_mux, portMAX_DELAY); }
static void unlock(void) { xSemaphoreGive(s_mux); }

static void random_text(char *out, int n, const char *from)
{
    const uint32_t k = strlen(from);
    for (int i = 0; i < n; i++) out[i] = from[esp_random() % k];
    out[n] = 0;
}
static void new_code(void) { random_text(s_info.code, 6, "0123456789"); s_wrong = 0; }

static void save(void)                   // locked
{
    nvs_handle_t h;
    if (nvs_open("net", NVS_READWRITE, &h) != ESP_OK) return;
    if (nvs_set_blob(h, "v1", &s_saved, sizeof(s_saved)) != ESP_OK || nvs_commit(h) != ESP_OK) ESP_LOGE(TAG, "can't save");
    nvs_close(h);
}

static void redo(void) { s_redo = true; xTaskNotifyGive(s_task); }       // locked

// ---- called from anywhere

void net_get(net_info_t *out)
{
    lock();
    *out = s_info;
    unlock();
}

void net_on(bool on)
{
    lock();
    if (s_saved.on != on) {
        s_saved.on = on;
        save();
        redo();
    }
    unlock();
}

bool net_wanted(void)
{
    lock();
    const bool on = s_saved.on;
    unlock();
    return on;
}

void net_use_hotspot(bool hotspot)
{
    lock();
    s_saved.hotspot = hotspot;
    save();
    redo();
    unlock();
}

void net_set_home(const char *name, const char *pass)
{
    lock();
    snprintf(s_saved.home, sizeof(s_saved.home), "%s", name);
    snprintf(s_saved.home_pass, sizeof(s_saved.home_pass), "%s", pass);
    s_saved.hotspot = false;
    save();
    redo();
    unlock();
}

static bool same(const char *a, const char *b, size_t n)     // takes as long whatever differs
{
    uint8_t d = 0;
    if (strlen(a) != n || strlen(b) != n) return false;
    for (size_t i = 0; i < n; i++) d |= (uint8_t)(a[i] ^ b[i]);
    return d == 0;
}

bool net_pair(const char *code, char key[33])
{
    lock();
    const bool ok = s_info.state != NET_OFF && same(code, s_info.code, 6);
    if (ok) {
        strcpy(key, s_saved.key);
        s_wrong = 0;
    } else if (++s_wrong >= MAX_WRONG) {
        new_code();
    }
    unlock();
    return ok;
}

bool net_key_ok(const char *key)
{
    lock();
    const bool ok = same(key, s_saved.key, 32);
    unlock();
    return ok;
}

void net_forget_browsers(void)
{
    lock();
    random_text(s_saved.key, 32, "0123456789abcdef");
    new_code();
    save();
    unlock();
}

char *net_scan(void)
{
    cJSON *a = cJSON_CreateArray();
    uint16_t n = 30;
    wifi_ap_record_t *r = heap_caps_calloc(n, sizeof(*r), MALLOC_CAP_SPIRAM);
    // Never wait here: stopping the web server waits for this
    const bool mine = xSemaphoreTake(s_scan, 0) == pdTRUE;
    if (mine && r && esp_wifi_scan_start(NULL, true) == ESP_OK && esp_wifi_scan_get_ap_records(&n, r) == ESP_OK) {
        for (int i = 0; i < n; i++) {                        // strongest first
            bool twin = r[i].ssid[0] == 0;
            for (int k = 0; k < i; k++) twin |= strcmp((char *)r[k].ssid, (char *)r[i].ssid) == 0;
            if (!twin) cJSON_AddItemToArray(a, cJSON_CreateString((char *)r[i].ssid));
        }
    }
    if (mine) xSemaphoreGive(s_scan);
    free(r);
    char *out = cJSON_PrintUnformatted(a);
    cJSON_Delete(a);
    return out;
}

// ---- the radio: only this task changes its state

static void on_event(void *arg, esp_event_base_t base, int32_t id, void *data)
{
    (void)arg;
    if (base == IP_EVENT && id == IP_EVENT_STA_GOT_IP) {
        lock();
        snprintf(s_info.ip, sizeof(s_info.ip), IPSTR, IP2STR(&((ip_event_got_ip_t *)data)->ip_info.ip));
        unlock();
        s_got_ip = true;
        xTaskNotifyGive(s_task);
    } else if (base == WIFI_EVENT && id == WIFI_EVENT_STA_CONNECTED) {
        s_linked = true;
    } else if (base == WIFI_EVENT && id == WIFI_EVENT_STA_DISCONNECTED) {
        s_linked = s_got_ip = false;
        xTaskNotifyGive(s_task);
    }
}

static bool radio_init(void)
{
    static bool done;
    if (done) return true;
    const wifi_init_config_t cfg = WIFI_INIT_CONFIG_DEFAULT();
    if (esp_netif_init() != ESP_OK || esp_event_loop_create_default() != ESP_OK) return false;
    s_sta = esp_netif_create_default_wifi_sta();
    s_ap = esp_netif_create_default_wifi_ap();
    esp_netif_set_hostname(s_sta, HOST);
    esp_err_t err = esp_wifi_init(&cfg);
    if (err == ESP_OK) err = esp_wifi_set_storage(WIFI_STORAGE_RAM);
    if (err == ESP_OK) err = esp_event_handler_register(WIFI_EVENT, ESP_EVENT_ANY_ID, on_event, NULL);
    if (err == ESP_OK) err = esp_event_handler_register(IP_EVENT, IP_EVENT_STA_GOT_IP, on_event, NULL);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "WiFi: %s", esp_err_to_name(err));
        return false;
    }
    if (mdns_init() == ESP_OK) {
        mdns_hostname_set(HOST);
        mdns_instance_name_set("ToneX rig");
        mdns_service_add(NULL, "_http", "_tcp", 80, NULL, 0);
    }
    return done = true;
}

static void show(net_state_t st, const char *name, const char *ip)
{
    lock();
    s_info.state = st;
    snprintf(s_info.name, sizeof(s_info.name), "%s", name);
    if (ip) snprintf(s_info.ip, sizeof(s_info.ip), "%s", ip);
    unlock();
}

static void stop(void)
{
    s_linked = s_got_ip = false;
    esp_wifi_disconnect();
    esp_wifi_stop();
}

static bool changed(void)
{
    lock();
    const bool c = s_redo;
    unlock();
    return c;
}

static bool join_home(const saved_t *c)
{
    wifi_config_t w = { 0 };
    memcpy(w.sta.ssid, c->home, strnlen(c->home, sizeof(w.sta.ssid)));
    memcpy(w.sta.password, c->home_pass, strnlen(c->home_pass, sizeof(w.sta.password)));
    w.sta.threshold.authmode = c->home_pass[0] ? WIFI_AUTH_WPA2_PSK : WIFI_AUTH_OPEN;
    w.sta.pmf_cfg.capable = true;
    w.sta.sae_pwe_h2e = WPA3_SAE_PWE_BOTH;
    show(NET_STARTING, c->home, "");
    if (esp_wifi_set_mode(WIFI_MODE_STA) != ESP_OK || esp_wifi_set_config(WIFI_IF_STA, &w) != ESP_OK || esp_wifi_start() != ESP_OK)
        return false;
    esp_wifi_set_ps(WIFI_PS_NONE);
    const int64_t end = esp_timer_get_time() + JOIN_US;
    while (!s_got_ip && !changed() && esp_timer_get_time() < end) {
        if (!s_linked) esp_wifi_connect();                   // harmless while it is connecting
        for (int i = 0; i < 25 && !s_got_ip && !changed(); i++) vTaskDelay(pdMS_TO_TICKS(100));
    }
    return s_got_ip;
}

static bool make_hotspot(const saved_t *c)
{
    uint8_t mac[6] = { 0 };
    char name[33];
    wifi_config_t w = { .ap = { .channel = 6, .max_connection = 4, .authmode = WIFI_AUTH_WPA2_PSK } };
    esp_read_mac(mac, ESP_MAC_WIFI_SOFTAP);
    snprintf(name, sizeof(name), "ToneX-Rig-%02X%02X", mac[4], mac[5]);
    w.ap.ssid_len = strlen(name);
    memcpy(w.ap.ssid, name, w.ap.ssid_len);
    strcpy((char *)w.ap.password, c->pass);
    // Station mode as well, to look for networks while the page is open
    if (esp_wifi_set_mode(WIFI_MODE_APSTA) != ESP_OK || esp_wifi_set_config(WIFI_IF_AP, &w) != ESP_OK || esp_wifi_start() != ESP_OK)
        return false;
    esp_wifi_set_ps(WIFI_PS_NONE);
    show(NET_HOTSPOT, name, "192.168.4.1");
    return true;
}

static void net_task(void *arg)
{
    (void)arg;
    bool running = false;
    for (;;) {
        lock();
        const bool go = s_redo;
        const saved_t c = s_saved;
        s_redo = false;
        snprintf(s_info.home, sizeof(s_info.home), "%s", c.home);
        unlock();
        if (go) {
            vTaskDelay(pdMS_TO_TICKS(running ? 1500 : 0));   // let the answer to the browser get out
            xSemaphoreTake(s_scan, portMAX_DELAY);
            if (running) {
                web_stop();
                stop();
                running = false;
            }
            bool failed = false, ok = false;
            if (!c.on) {
                show(NET_OFF, "", "");
            } else if (!radio_init()) {
                show(NET_OFF, "", "");
            } else {
                const bool home = c.home[0] && !c.hotspot;
                running = true;
                if (home && join_home(&c)) {
                    show(NET_HOME, c.home, NULL);
                    ok = true;
                } else if (!changed()) {
                    failed = home;
                    stop();
                    ok = make_hotspot(&c);
                }
                if (ok) web_start();
            }
            lock();
            s_info.home_failed = failed;
            unlock();
            xSemaphoreGive(s_scan);
            net_info_t i;
            net_get(&i);
            if (ok) ESP_LOGI(TAG, "%s \"%s\", %s", i.state == NET_HOME ? "On" : "Hotspot", i.name, i.ip);
            continue;
        }
        net_info_t i;
        net_get(&i);
        if (i.state == NET_HOME && !s_linked) esp_wifi_connect();            // lost it: keep trying
        ulTaskNotifyTake(pdTRUE, pdMS_TO_TICKS(i.state == NET_HOME && !s_got_ip ? 3000 : 60000));
    }
}

void net_start(void)
{
    s_mux = xSemaphoreCreateMutex();
    s_scan = xSemaphoreCreateMutex();
    nvs_handle_t h;
    size_t n = sizeof(s_saved);
    if (nvs_open("net", NVS_READONLY, &h) == ESP_OK) {
        if (nvs_get_blob(h, "v1", &s_saved, &n) != ESP_OK || n != sizeof(s_saved)) memset(&s_saved, 0, sizeof(s_saved));
        nvs_close(h);
    }
    const esp_reset_reason_t why = esp_reset_reason();
    if (why == ESP_RST_PANIC || why == ESP_RST_INT_WDT || why == ESP_RST_TASK_WDT || why == ESP_RST_WDT || why == ESP_RST_BROWNOUT) {
        s_saved.on = false;              // in case WiFi was the reason: don't crash for ever. Not saved.
        ESP_LOGW(TAG, "Restarted after a crash, WiFi stays off");
    }
    s_redo = s_saved.on;
    bootloader_random_enable();          // without it or the radio, esp_random isn't truly random
    if (strlen(s_saved.key) != 32 || strlen(s_saved.pass) != 10) {
        random_text(s_saved.pass, 10, "abcdefghjkmnpqrstuvwxyz23456789");    // none that look alike
        random_text(s_saved.key, 32, "0123456789abcdef");
        save();
    }
    strcpy(s_info.pass, s_saved.pass);
    new_code();
    bootloader_random_disable();
    xTaskCreatePinnedToCore(net_task, "net", 6144, NULL, 3, &s_task, 1);
}
