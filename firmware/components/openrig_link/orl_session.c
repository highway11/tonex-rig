#include "orl_session.h"

#include <string.h>

#include "esp_check.h"
#include "esp_log.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/message_buffer.h"
#include "freertos/semphr.h"
#include "freertos/task.h"
#include "orl_usb.h"

static const char *TAG = "orl";

// The pedal drops an editor after 4 s without a PING, and then its auto-save may run. Auto-save
// writes all 16 slots to flash, so never be late with this.
#define PING_EVERY_US  1500000
#define LOST_AFTER_US  4000000
#define NAMES_EVERY_US 10000000
#define SWITCH_US      500000    // after a part change the old slot may still sound this long
#define REPLY_MS       1500

static MessageBufferHandle_t s_rx_msgs;
static SemaphoreHandle_t s_mux;          // guards everything below, and the order of sends
static orl_status_t s_st;
static orl_meters_t s_meters;
static orl_spectrum_t s_spec;
static int s_spec_asked = -1;             // the block we last asked for
static int64_t s_spec_at;                // when
static int16_t s_selected = -1;          // what we asked for, until the pedal confirms it
static int16_t s_old = -1;
static int64_t s_old_until;              // also how long we trust s_selected over the pedal
static orl_rx_t s_rx;                    // USB task only

// The answer orl_request is waiting for.
static struct {
    bool     active;
    uint8_t  cmd, ack, match;
    int      match_at;
    uint8_t *reply;
    size_t   len;                        // 0 = the link went down
    bool     refused;
} s_want;
static SemaphoreHandle_t s_answered;

static void changed(void) { s_st.version++; }

// Slots that may be audible. A PING reply can be older than our last change, so both count.
static uint32_t bit_of(int slot) { return slot < ORL_SLOTS ? 1u << slot : ORL_ELSEWHERE; }
static uint32_t sounding(void)
{
    if (s_st.link != ORL_READY) return 0;
    uint32_t m = bit_of(s_st.ping.active);
    if (s_selected >= 0) m |= bit_of(s_selected);
    if (s_old >= 0 && esp_timer_get_time() < s_old_until) m |= bit_of(s_old);
    return m;
}

// The only way out to the pedal. Call with s_mux held.
static esp_err_t send_locked(orl_level_t level, uint8_t cmd, const uint8_t *p, size_t n)
{
    uint8_t m[ORL_MAX_TO_PEDAL], u[ORL_USB_TX_MAX];
    size_t len = orl_msg(m, cmd, p, n);
    if (len == 0 || !orl_allowed(m, len, level, sounding())) {
        ESP_LOGE(TAG, "Refused to send 0x%02X", cmd);
        return ESP_ERR_NOT_ALLOWED;
    }
    size_t k = orl_usb_pack(m, len, u, sizeof(u));
    return k ? orl_usb_send(u, k, 100) : ESP_ERR_INVALID_SIZE;
}

static void answer(const uint8_t *m, size_t len)      // with s_mux held
{
    if (!s_want.active) return;
    if (m) {
        s_want.refused = m[4] == ORL_RX_ERROR && len >= 8 && m[5] == s_want.cmd;
        bool hit = m[4] == s_want.ack && (s_want.match_at < 0 ||
                                          ((size_t)s_want.match_at < len && m[s_want.match_at] == s_want.match));
        if (!hit && !s_want.refused) return;
        memcpy(s_want.reply, m, len);
    }
    s_want.len = m ? len : 0;
    s_want.active = false;
    xSemaphoreGive(s_answered);
}

static void send_read(uint8_t cmd, const uint8_t *p, size_t n)
{
    xSemaphoreTake(s_mux, portMAX_DELAY);
    send_locked(ORL_READ, cmd, p, n);
    xSemaphoreGive(s_mux);
}

static void handle(const uint8_t *m, size_t len)
{
    xSemaphoreTake(s_mux, portMAX_DELAY);
    if (s_st.link != ORL_NO_PEDAL) {
        orl_ping_t g;
        orl_presets_t names;
        if (m[4] == ORL_RX_HELLO) {
            s_st.beat = orl_parse_beat(m, len);
            s_st.twin = orl_parse_twin(m, len);
        } else if (m[4] == ORL_RX_PING && orl_parse_ping(m, len, &g)) {
            bool first = s_st.link != ORL_READY;
            s_st.ping = g;
            s_st.pings++;
            if (first) {
                s_st.link = ORL_READY;
                ESP_LOGI(TAG, "Pedal ready: firmware %d.%d.%d, %s, slot %d", g.fw[0], g.fw[1], g.fw[2],
                         g.installed ? "installed" : "RAM only", g.active + 1);
            }
            // Replies to quick presses arrive late: until SWITCH_US after the last one, a different
            // slot is an old answer. After that it was changed on the pedal itself.
            if (s_selected == g.active || esp_timer_get_time() >= s_old_until) s_selected = -1;
            if (s_selected < 0) s_st.playing = g.active;
            changed();
        } else if (m[4] == ORL_RX_PRESETS && orl_parse_presets(m, len, &names)) {
            if (memcmp(names.name, s_st.presets.name, sizeof(names.name)) != 0) changed();
            s_st.presets = names;
        } else if (orl_parse_params(m, len, &s_st.params) || orl_parse_tuner(m, len, &s_st.tuner)) {
            changed();
        } else if (orl_parse_meters(m, len, &s_meters)) {
            // not a change: the screen doesn't show them
        } else if (orl_parse_spectrum(m, len, &s_spec)) {
            // only the web page shows it
        } else if (m[4] == ORL_RX_ERROR && len >= 8) {
            ESP_LOGW(TAG, "Pedal refused 0x%02X, code %d", m[5], m[6]);
        }
        answer(m, len);
    }
    xSemaphoreGive(s_mux);
}

static volatile bool s_ping_soon;
void orl_ping_soon(void) { s_ping_soon = true; }

static void session_task(void *arg)
{
    (void)arg;
    static uint8_t m[ORL_MAX_FROM_PEDAL];
    static const uint8_t hello[] = { 1, 0, 1, 0, 5, 't', 'o', 'n', 'e', 'x' };   // editor session
    int64_t last_rx = 0, next_ping = 0, next_names = 0, next_hello = 0;
    bool linked = false, want_params = false;

    for (;;) {
        size_t n = xMessageBufferReceive(s_rx_msgs, m, sizeof(m), pdMS_TO_TICKS(10));
        int64_t now = esp_timer_get_time();
        if (n) {
            last_rx = now;
            handle(m, n);
        }
        xSemaphoreTake(s_mux, portMAX_DELAY);
        orl_link_t link = s_st.link;
        if (link == ORL_READY && now - last_rx > LOST_AFTER_US) {   // plugged in but silent
            ESP_LOGW(TAG, "Pedal stopped answering");
            link = s_st.link = ORL_CONNECTING;
            s_selected = s_old = -1;
            answer(NULL, 0);
            changed();
        }
        xSemaphoreGive(s_mux);

        if (link == ORL_NO_PEDAL) {
            linked = false;
            continue;
        }
        if (!linked || (link == ORL_CONNECTING && now >= next_hello)) {
            linked = true;
            next_hello = now + 1000000;
            send_read(0x28, hello, sizeof(hello));
            next_ping = now;
            next_names = now;
            want_params = true;
        }
        if (want_params && link == ORL_READY) {
            want_params = false;
            send_read(0x2D, NULL, 0);
        }
        if (now >= next_ping || s_ping_soon) {
            s_ping_soon = false;
            next_ping = now + PING_EVERY_US;
            send_read(0x01, NULL, 0);
        }
        if (now >= next_names) {
            next_names = now + NAMES_EVERY_US;
            send_read(0x2A, NULL, 0);
        }
    }
}

static void on_msg(const uint8_t *m, size_t len, void *arg)
{
    (void)arg;
    if (xMessageBufferSend(s_rx_msgs, m, len, 0) != len) ESP_LOGW(TAG, "Reply dropped: queue full");
}

static void set_link(orl_link_t link)
{
    xSemaphoreTake(s_mux, portMAX_DELAY);
    s_st.link = link;
    if (link == ORL_CONNECTING) s_st.epoch++;
    s_st.beat = s_st.twin = false;
    answer(NULL, 0);
    memset(&s_st.presets, 0, sizeof(s_st.presets));
    memset(&s_st.params, 0, sizeof(s_st.params));
    memset(&s_st.tuner, 0, sizeof(s_st.tuner));
    s_selected = s_old = -1;
    s_spec_asked = -1;                       // a pedal that comes back has forgotten
    s_spec.n = 0;
    changed();
    xSemaphoreGive(s_mux);
}

static void usb_opened(void)
{
    s_rx.open = false;
    set_link(ORL_CONNECTING);
}
static void usb_closed(void) { set_link(ORL_NO_PEDAL); }
static void usb_data(const uint8_t *d, size_t n) { orl_usb_unpack(&s_rx, d, n, on_msg, NULL); }

esp_err_t orl_session_init(void)
{
    s_mux = xSemaphoreCreateMutex();
    s_rx_msgs = xMessageBufferCreate(4096);
    s_answered = xSemaphoreCreateBinary();
    return s_mux && s_rx_msgs && s_answered ? ESP_OK : ESP_ERR_NO_MEM;
}

esp_err_t orl_session_start(void)
{
    xTaskCreatePinnedToCore(session_task, "orl", 4096, NULL, 15, NULL, 0);
    static const orl_usb_cb_t cb = { .opened = usb_opened, .closed = usb_closed, .data = usb_data };
    return orl_usb_start(&cb);
}

void orl_get_status(orl_status_t *out)
{
    xSemaphoreTake(s_mux, portMAX_DELAY);
    *out = s_st;
    xSemaphoreGive(s_mux);
}

uint32_t orl_levels(uint32_t since, uint8_t out[ORL_METERS])
{
    xSemaphoreTake(s_mux, portMAX_DELAY);
    const uint32_t n = s_meters.n;
    orl_meters_since(&s_meters, since, out);
    xSemaphoreGive(s_mux);
    return n;
}

bool orl_dyneq_live(int block, uint8_t out[4])
{
    xSemaphoreTake(s_mux, portMAX_DELAY);
    const bool ok = s_st.link == ORL_READY && orl_dyneq_gain(&s_meters, block, out);
    xSemaphoreGive(s_mux);
    return ok;
}

// Keeps the pedal analysing `block`: asks when it is another block, and at least once a second.
// False while there is no pedal. Call with s_mux held.
static bool spectrum_of_locked(uint8_t block)
{
    if (s_st.link != ORL_READY || block >= ORL_BLOCKS) return false;
    const int64_t now = esp_timer_get_time();
    if (s_spec_asked != block || now - s_spec_at > 1000000) {
        if (send_locked(ORL_READ, 0x53, &block, 1) == ESP_OK) {
            if (s_spec_asked != block) s_spec.n = 0;        // what came in was another block's
            s_spec_asked = block;
            s_spec_at = now;
        }
    }
    return s_spec.n && s_spec.block == block;
}

uint32_t orl_spectrum(uint8_t block, uint32_t since, uint8_t out[2][ORL_SPEC_BANDS], int *frames)
{
    xSemaphoreTake(s_mux, portMAX_DELAY);
    *frames = spectrum_of_locked(block) ? orl_spectrum_since(&s_spec, since, out) : 0;
    const uint32_t n = s_spec.n;
    xSemaphoreGive(s_mux);
    if (!*frames) memset(out, 0, 2 * ORL_SPEC_BANDS);
    return n;
}

uint32_t orl_loudness(uint8_t block, uint32_t since, int16_t out[ORL_SPEC_KEPT][2], int *frames)
{
    xSemaphoreTake(s_mux, portMAX_DELAY);
    const bool ours = spectrum_of_locked(block);
    *frames = ours ? orl_spectrum_loud(&s_spec, since, out) : 0;
    const uint32_t n = ours ? s_spec.n : 0;
    xSemaphoreGive(s_mux);
    return n;
}

esp_err_t orl_select(uint8_t slot)
{
    if (slot >= ORL_SLOTS) return ESP_ERR_INVALID_ARG;
    xSemaphoreTake(s_mux, portMAX_DELAY);
    esp_err_t err = ESP_ERR_INVALID_STATE;
    if (s_st.link == ORL_READY && (s_st.ping.filled >> slot & 1)) {
        err = send_locked(ORL_LIVE, 0x27, &slot, 1);
        if (err == ESP_OK) {
            s_old = s_st.playing;
            s_old_until = esp_timer_get_time() + SWITCH_US;
            s_selected = slot;
            s_st.playing = slot;
            changed();
            send_locked(ORL_READ, 0x01, NULL, 0);    // confirm now instead of in 1.5 s
        }
    }
    xSemaphoreGive(s_mux);
    return err;
}

static esp_err_t live(uint8_t cmd, const uint8_t *p, size_t n)
{
    xSemaphoreTake(s_mux, portMAX_DELAY);
    esp_err_t err = s_st.link == ORL_READY ? send_locked(ORL_LIVE, cmd, p, n) : ESP_ERR_INVALID_STATE;
    xSemaphoreGive(s_mux);
    return err;
}

esp_err_t orl_block_on(uint8_t block, bool on) { return live(0x31, (const uint8_t[]){ block, on }, 2); }

esp_err_t orl_block_param(uint8_t block, uint8_t index, uint8_t value)
{
    return live(0x30, (const uint8_t[]){ block, index, value }, 3);
}

esp_err_t orl_block_type(uint8_t block, uint8_t model) { return live(0x37, (const uint8_t[]){ block, model }, 2); }
esp_err_t orl_order(const uint8_t order[ORL_BLOCKS]) { return live(0x32, order, ORL_BLOCKS); }
esp_err_t orl_lanes(const uint8_t split[9], const uint8_t lanes[ORL_BLOCKS])
{
    uint8_t p[9 + ORL_BLOCKS];
    memcpy(p, split, 9);
    memcpy(p + 9, lanes, ORL_BLOCKS);
    return live(0x38, p, sizeof(p));
}

esp_err_t orl_split(const uint8_t split[9]) { return live(0x38, split, 9); }

esp_err_t orl_live_settings(const orl_state_t *s, int i)
{
    uint8_t cmd, ack, p[ORL_MAX_TO_PEDAL];
    if (i != 1 && i != 3 && i != 6 && i != 7) return ESP_ERR_INVALID_ARG;
    size_t n = orl_state_msg(s, ORL_PLAYING, i, &cmd, p, &ack);
    return live(cmd, p, n);
}

esp_err_t orl_live_eq_cut(uint8_t block, uint8_t lo, uint8_t hi, uint8_t slopes)
{
    return live(0x5B, (const uint8_t[]){ ORL_PLAYING, block, lo, hi, slopes }, 5);
}

esp_err_t orl_live_eq_bands(const orl_state_t *s, uint8_t block)
{
    uint8_t cmd, ack, p[ORL_MAX_TO_PEDAL];
    size_t n = orl_eq_bands_msg(s, ORL_PLAYING, block, &cmd, p, &ack);
    return live(cmd, p, n);
}

esp_err_t orl_live_dyneq(const orl_state_t *s, uint8_t block, bool own)
{
    uint8_t cmd, ack, p[ORL_MAX_TO_PEDAL];
    const size_t n = orl_dyneq_msg(s, ORL_PLAYING, block, own, &cmd, p, &ack);
    return live(cmd, p, n);
}

void orl_live_fxx(const orl_state_t *s, const orl_state_t *was)
{
    uint8_t cmd, p[ORL_MAX_TO_PEDAL];
    for (int i = 0; i < ORL_FXX_MSGS; i++) {
        const size_t n = orl_fxx_msg(s, was, ORL_PLAYING, i, &cmd, p);
        if (n) live(cmd, p, n);
    }
}

esp_err_t orl_beat(uint8_t what, uint16_t bpm_x10)
{
    return live(0x4F, (const uint8_t[]){ 4, what, bpm_x10 >> 7 & 0x7F, bpm_x10 & 0x7F }, 4);
}

esp_err_t orl_live_div(uint8_t block, uint8_t div) { return live(0x4F, (const uint8_t[]){ 2, ORL_PLAYING, block, div }, 4); }

esp_err_t orl_volume(uint8_t value)
{
    esp_err_t err = live(0x26, (const uint8_t[]){ ORL_P_VOLUME, value }, 2);
    if (err != ESP_OK) return err;
    xSemaphoreTake(s_mux, portMAX_DELAY);        // the pedal doesn't report our own changes back
    s_st.params.volume = value;
    changed();
    xSemaphoreGive(s_mux);
    return ESP_OK;
}

esp_err_t orl_tuner(bool on) { return live(0x26, (const uint8_t[]){ ORL_P_TUNER, on ? 127 : 0 }, 2); }
esp_err_t orl_trails(bool on) { return live(0x26, (const uint8_t[]){ ORL_P_TRAILS, on ? 127 : 0 }, 2); }

esp_err_t orl_input_trim(uint8_t value)
{
    xSemaphoreTake(s_mux, portMAX_DELAY);
    orl_params_t *p = &s_st.params;
    esp_err_t err = s_st.link == ORL_READY && p->has_trim ? ESP_OK : ESP_ERR_INVALID_STATE;
    if (err == ESP_OK && p->trim != value) {
        err = send_locked(ORL_LIVE, 0x26, (const uint8_t[]){ ORL_P_TRIM, value }, 2);
        if (err == ESP_OK) p->trim = value, changed();
    }
    xSemaphoreGive(s_mux);
    return err;
}

esp_err_t orl_limiter(bool on, uint8_t ceiling)
{
    xSemaphoreTake(s_mux, portMAX_DELAY);
    orl_params_t *p = &s_st.params;
    esp_err_t err = s_st.link == ORL_READY && p->has_limiter ? ESP_OK : ESP_ERR_INVALID_STATE;
    if (err == ESP_OK && p->ceiling != ceiling) {        // first, so it never works at the old one
        err = send_locked(ORL_LIVE, 0x26, (const uint8_t[]){ ORL_P_CEILING, ceiling }, 2);
        if (err == ESP_OK) p->ceiling = ceiling, changed();
    }
    if (err == ESP_OK && p->limiter != on) {
        err = send_locked(ORL_LIVE, 0x26, (const uint8_t[]){ ORL_P_LIMITER, on ? 127 : 0 }, 2);
        if (err == ESP_OK) p->limiter = on, changed();
    }
    xSemaphoreGive(s_mux);
    return err;
}

uint32_t orl_sounding(void)
{
    xSemaphoreTake(s_mux, portMAX_DELAY);
    uint32_t m = sounding();
    xSemaphoreGive(s_mux);
    return m;
}

esp_err_t orl_request(orl_level_t level, uint8_t cmd, const uint8_t *payload, size_t n, uint8_t ack, int match_at,
                      uint8_t match, uint8_t reply[ORL_MAX_FROM_PEDAL], size_t *len)
{
    xSemaphoreTake(s_mux, portMAX_DELAY);
    esp_err_t err = ESP_ERR_INVALID_STATE;
    if (s_st.link == ORL_READY) {
        xSemaphoreTake(s_answered, 0);               // left over from a request that timed out
        s_want.cmd = cmd;
        s_want.ack = ack;
        s_want.match_at = match_at;
        s_want.match = match;
        s_want.reply = reply;
        s_want.refused = false;
        s_want.active = true;
        err = send_locked(level, cmd, payload, n);
        if (err != ESP_OK) s_want.active = false;
    }
    xSemaphoreGive(s_mux);
    if (err != ESP_OK) return err;

    bool got = xSemaphoreTake(s_answered, pdMS_TO_TICKS(REPLY_MS)) == pdTRUE;
    xSemaphoreTake(s_mux, portMAX_DELAY);
    if (!got && s_want.active) err = ESP_ERR_TIMEOUT;
    else if (s_want.len == 0) err = ESP_ERR_INVALID_STATE;
    else if (s_want.refused) err = ESP_ERR_INVALID_RESPONSE;
    s_want.active = false;
    if (len) *len = s_want.len;
    xSemaphoreGive(s_mux);
    if (err != ESP_OK) ESP_LOGW(TAG, "Command 0x%02X: %s", cmd, esp_err_to_name(err));
    return err;
}

esp_err_t orl_post(orl_level_t level, uint8_t cmd, const uint8_t *payload, size_t n)
{
    xSemaphoreTake(s_mux, portMAX_DELAY);
    esp_err_t err = s_st.link == ORL_READY ? send_locked(level, cmd, payload, n) : ESP_ERR_INVALID_STATE;
    xSemaphoreGive(s_mux);
    return err;
}

esp_err_t orl_barrier(void)
{
    static uint8_t token = 100, reply[ORL_MAX_FROM_PEDAL];      // 100-127 are for editors
    token = token == 127 ? 100 : token + 1;
    return orl_request(ORL_READ, 0x36, (const uint8_t[]){ 5, token }, 2, 0x76, 6, token, reply, NULL);
}

esp_err_t orl_restart(bool to_loader)
{
    xSemaphoreTake(s_mux, portMAX_DELAY);
    esp_err_t err = ESP_ERR_INVALID_STATE;
    if (s_st.link == ORL_READY) {
        send_locked(ORL_READ, 0x01, NULL, 0);         // the pedal restarts only for an editor (PING makes us one)
        err = send_locked(ORL_RESTART, 0x7F, (const uint8_t *)(to_loader ? "SDP" : "RUN"), 3);
    }
    xSemaphoreGive(s_mux);
    ESP_LOGI(TAG, "Restart the pedal into %s: %s", to_loader ? "its loader" : "its installed firmware", esp_err_to_name(err));
    return err;
}
