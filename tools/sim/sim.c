// The controller's own code on the PC: stage.c, store.c, ui.c, orl_slots.c and the plain-C core,
// with a fake pedal behind orl_session.h. Run through tools/sim/run.py.
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <windows.h>

#include "board.h"
#include "cJSON.h"
#include "esp_check.h"
#include "esp_littlefs.h"
#include "esp_timer.h"
#include "foot.h"
#include "freertos/semphr.h"
#include "freertos/task.h"
#include "lvgl.h"
#include "net.h"
#include "nvs.h"
#include "orl_preset.h"
#include "orl_session.h"
#include "stage.h"
#include "tempo.h"
#include "ui.h"
#include "ui_parts.h"

int sim_errors, sim_failures;
#define CHECK(x, ...) do { if (!(x)) { sim_failures++; printf("FAIL %s:%d: ", __func__, __LINE__); printf(__VA_ARGS__); printf("\n"); } } while (0)

const char seed[] asm("_binary_starter_json_start") = {
#embed "starter.json"
    , 0 };
// starter_bin_end is its own symbol: an assembler block is the only way to place it exactly.
asm(".section .rdata,\"dr\"\n.globl _binary_starter_bin_start\n_binary_starter_bin_start:\n"
    ".incbin \"" STARTER_BIN "\"\n.globl _binary_starter_bin_end\n_binary_starter_bin_end:\n.byte 0\n.text\n");

// ---- system

static int64_t s_ahead;          // time skipped, us
int64_t esp_timer_get_time(void)
{
    static LARGE_INTEGER f;
    LARGE_INTEGER t;
    if (!f.QuadPart) QueryPerformanceFrequency(&f);
    QueryPerformanceCounter(&t);
    return s_ahead + (int64_t)((double)t.QuadPart * 1e6 / (double)f.QuadPart);
}
const char *esp_err_to_name(esp_err_t e) { static char b[16]; sprintf(b, "error %x", e); return b; }
int sim_rename(const char *a, const char *b) { return MoveFileExA(a, b, MOVEFILE_REPLACE_EXISTING) ? 0 : -1; }
esp_err_t esp_vfs_littlefs_register(const esp_vfs_littlefs_conf_t *c) { (void)c; return ESP_OK; }

// A mutex that reports being taken twice by one thread: on the controller that would hang it.
typedef struct { HANDLE h; DWORD owner; } mux_t;
SemaphoreHandle_t xSemaphoreCreateMutex(void) { mux_t *m = calloc(1, sizeof(*m)); m->h = CreateSemaphoreA(0, 1, 1, 0); return m; }
int xSemaphoreTake(SemaphoreHandle_t s, uint32_t ms)
{
    mux_t *m = s;
    if (m->owner == GetCurrentThreadId()) { printf("FAIL: deadlock\n"); exit(3); }
    if (WaitForSingleObject(m->h, ms) != WAIT_OBJECT_0) return 0;
    m->owner = GetCurrentThreadId();
    return 1;
}
int xSemaphoreGive(SemaphoreHandle_t s) { mux_t *m = s; m->owner = 0; return ReleaseSemaphore(m->h, 1, 0); }

static __thread HANDLE t_event;
typedef struct { void (*fn)(void *); void *arg; HANDLE ev; } start_t;
static DWORD WINAPI trampoline(void *p) { start_t s = *(start_t *)p; t_event = s.ev; s.fn(s.arg); return 0; }
int xTaskCreatePinnedToCore(void (*fn)(void *), const char *n, int st, void *arg, int pr, TaskHandle_t *out, int c)
{
    (void)n; (void)st; (void)pr; (void)c;
    start_t *s = malloc(sizeof(*s));
    *s = (start_t){ fn, arg, CreateEventA(0, 0, 0, 0) };
    *out = s->ev;
    return CreateThread(0, 1 << 20, trampoline, s, 0, 0) != 0;
}
void xTaskNotifyGive(TaskHandle_t t) { SetEvent(t); }
uint32_t ulTaskNotifyTake(int c, uint32_t ms) { (void)c; return WaitForSingleObject(t_event, ms) == WAIT_OBJECT_0; }
void vTaskDelay(uint32_t ms) { Sleep(ms); }

static struct { char key[16]; uint8_t v[64]; size_t n; } s_nvs[16];
esp_err_t nvs_open(const char *ns, int m, nvs_handle_t *h) { (void)ns; (void)m; *h = 1; return ESP_OK; }
esp_err_t nvs_commit(nvs_handle_t h) { (void)h; return ESP_OK; }
void nvs_close(nvs_handle_t h) { (void)h; }
esp_err_t nvs_set_blob(nvs_handle_t h, const char *k, const void *in, size_t n)
{
    (void)h;
    for (int i = 0; i < 16; i++) if (!s_nvs[i].key[0] || !strcmp(s_nvs[i].key, k)) {
        strcpy(s_nvs[i].key, k); memcpy(s_nvs[i].v, in, n); s_nvs[i].n = n; return ESP_OK;
    }
    return ESP_FAIL;
}
esp_err_t nvs_get_blob(nvs_handle_t h, const char *k, void *out, size_t *n)
{
    (void)h;
    for (int i = 0; i < 16; i++) if (!strcmp(s_nvs[i].key, k)) { memcpy(out, s_nvs[i].v, s_nvs[i].n); *n = s_nvs[i].n; return ESP_OK; }
    return ESP_ERR_NOT_FOUND;
}
bool board_switches_ok(void) { return true; }
static bool s_light = true, s_light_fails;
esp_err_t board_backlight(bool on) { if (s_light_fails) return ESP_FAIL; s_light = on; return ESP_OK; }
static unsigned s_ped_watch;             // board_pedals_who_t, as bits
static bool s_ped_there = true;
static uint16_t s_ped_mv[BOARD_PEDALS];
void board_pedals_watch(board_pedals_who_t who, bool on) { s_ped_watch = on ? s_ped_watch | who : s_ped_watch & ~(unsigned)who; }
bool board_pedals(uint16_t *mv) { memcpy(mv, s_ped_mv, sizeof(s_ped_mv)); return (s_ped_watch & PEDALS_PAGE) && s_ped_there; }
void board_download_mode(void) { CHECK(0, "update mode by accident"); }

static net_info_t s_wifi = { .pass = "kd7mwp3xqa", .code = "482913" };
void net_get(net_info_t *o) { *o = s_wifi; }
bool crash_wifi_off(void) { return false; }
void net_use_hotspot(bool h) { (void)h; }
void net_on(bool on)
{
    s_wifi.state = on ? NET_HOTSPOT : NET_OFF;
    strcpy(s_wifi.name, on ? "ToneX-Rig-5460" : "");
    strcpy(s_wifi.ip, on ? "192.168.4.1" : "");
}

// ---- the pedal

// x: what firmware 1.3.68 keeps per slot beyond the 1.3.60 layout (its reply bytes 268..322), then
// 1.3.73's reverb extras and how many Dynamic EQ blocks its reply lists.
typedef struct { bool filled; orl_state_t st; orl_asset_t a[4]; uint8_t data[4][ORL_ASSET_MAX]; char name[24]; uint8_t x[57];
                 uint8_t eq[14][33];                 // 1.3.77's: 1 = the block has bands of its own, then those
                 uint8_t dq[14][33];                 // 1.3.73's for the Dynamic EQs, likewise (without: X_DYNEQ)
                 uint8_t v16[73 + ORL_TRIGGER]; } pslot_t;         // 1.4.0's as 0x6B <7> sends them: flags (2), looper, 14 levels, 14 x 4
static pslot_t s_flash[16], s_ram[16];
static orl_state_t s_live;
static int s_active, s_old = -1, s_writes, s_selects, s_fail_next, s_live_msgs, s_param_msgs, s_split_msgs;
static int s_lim_msgs, s_types, s_trim_msgs;
static int s_trails = 1, s_trails_sel = -1;   // the pedal's Trails (on by default), and what it was at the last change
static bool s_fw68;                      // the pedal runs 1.3.68 or later ("fw68", "fw73", "fw81" or "fw141" on the command line)
static bool s_fw73;                      // the pedal runs 1.3.73 or later
static bool s_fw81;                      // the pedal runs 1.3.81 or later
static bool s_fw141;                     // the pedal runs 1.4.1
static bool s_fw145;                     // 1.4.5 ("beat"): the Level Trigger after those settings, and the louder taps
static bool s_beat_fw;                   // with the beat clock ("beat", "fw1419", "fw1420")
static bool s_fw1419;                     // 1.4.19 (OpenRig v1.6.3-rc.4): another kind of effect in a block takes the block's output level too
static int64_t s_fw_one_at;
static bool s_fw1420, s_high;            // our 1.4.20: it can choose its audio mode (OpenRig's pull request 176), and which it has
static int s_mode_msgs, s_mode_busy;     // set how often; how many times more it refuses
static int s_fw_bpm = 1200, s_fw_one;    // its tempo; how often beat one was set, -1 = forgotten
static uint8_t s_live_v16[73 + ORL_TRIGGER];
static uint8_t s_live_eq[14][32];        // 1.3.81: the bands of each block, as they play

static uint8_t s_live_dq[14][32];        // the Dynamic EQs' as they play. A block keeps its own while it plays another effect

// 1.3.68's extra records: as an empty slot has them, and as a preset made in OpenRig 1.5.11 might.
enum { X_DYNEQ = 0, X_CAL = 32, X_CUTS = 41, X_DUCK = 53, X_MOTION = 54, X_REV = 55, X_DQN = 56 };
static void x_neutral(uint8_t *x)
{
    static const uint8_t dq[32] = { 31, 36, 64, 48, 97, 50, 61, 29, 65, 91, 64, 53, 70, 60, 49, 20,
                                    98, 52, 64, 51, 78, 33, 44, 12, 46, 43, 64, 53, 80, 55, 57, 28 };
    memcpy(x + X_DYNEQ, dq, 32);
    x[X_CAL] = 0;
    for (int k = 0; k < 4; k++) x[X_CAL + 1 + k * 2] = 1, x[X_CAL + 2 + k * 2] = 112;
    for (int i = 0; i < 3; i++) memcpy(x + X_CUTS + i * 4, (uint8_t[]){ 0x7F, 0, 127, 0 }, 4);
    x[X_DUCK] = x[X_MOTION] = x[X_REV] = x[X_DQN] = 0;
}
static void x_used(uint8_t *x)
{
    memset(x + X_DYNEQ, 20, 32);
    x[X_CAL] = 0x05;                     // Input Cal on and Output Norm for NAM 1
    x[X_CAL + 2] = 30;
    memcpy(x + X_CUTS, (uint8_t[]){ 2, 30, 100, 5, 0x7F, 0, 127, 0, 10, 0, 90, 0 }, 12);   // Drive and Filter cut
    x[X_DUCK] = 40, x[X_MOTION] = 90;
    x[X_REV] = 2, x[X_DQN] = 3;          // +1 oct & +5th; three Dynamic EQ blocks make a reply of 437 bytes
}
// Ducking, motion and the reverb extras are the preset's own, kept by the library since 3.7 and 3.9
// The EQ cuts and the Dynamic EQs' bands are checked as they play: the master EQ may have its own (check_sound)
static bool x_is_neutral(const uint8_t *x) { uint8_t n[57]; x_neutral(n); return !memcmp(x + X_CAL, n + X_CAL, X_CUTS - X_CAL); }
static uint8_t dyneq_blocks(const orl_state_t *st)       // dsp_block_is_dyneq
{
    uint8_t n = 0;
    for (int b = 0; b < ORL_BLOCKS; b++) n += tone_category(b, orl_fx_c(st, b)[1]) == FX_EXT && (orl_fx_c(st, b)[1] & 7) == 0;
    return n;
}
static bool band_eq(const orl_state_t *st, int b)        // dsp_block_is_multiband_eq
{
    const uint8_t m = orl_fx_c(st, b)[1];
    return b != 3 && b != 4 && b < 12 && tone_category(b, m) == FX_EQ && (m & 7) >= 4;
}
static int64_t s_old_until;
static orl_status_t s_status;
static HANDLE s_pm;
static uint8_t s_blob[ORL_ASSET_MAX + 8];
static struct { int slot, kind; bool wide; char name[24]; } s_up;

static uint32_t bit_of(int slot) { return slot < 16 ? 1u << slot : ORL_ELSEWHERE; }
static uint32_t sounding(void)
{
    uint32_t m = bit_of(s_active);
    if (s_old >= 0 && esp_timer_get_time() < s_old_until) m |= bit_of(s_old);
    return s_status.link == ORL_READY ? m : 0;
}
uint32_t orl_sounding(void) { WaitForSingleObject(s_pm, INFINITE); uint32_t m = sounding(); ReleaseSemaphore(s_pm, 1, 0); return m; }
void orl_get_status(orl_status_t *o)
{
    WaitForSingleObject(s_pm, INFINITE);
    s_status.playing = s_active;
    *o = s_status;
    ReleaseSemaphore(s_pm, 1, 0);
}

static bool s_cpu_model;                 // its CPU follows what it plays, by the table: s_cpu_more tenths of a percent more, and
static int s_cpu_more, s_cpu_heavy;      // 8% for an effect with this model
void orl_ping_soon(void)
{
    WaitForSingleObject(s_pm, INFINITE);
    if (s_cpu_model) {
        static tone_t t;
        for (int k = 0; k < 4; k++) t.asset[k].a = s_ram[s_active & 15].a[k];
        int x = jam_cost(&s_live, &t) + s_cpu_more;
        for (int b = 0; b < 12 && s_cpu_heavy; b++) if (orl_fx(&s_live, b)[0] && orl_fx(&s_live, b)[1] == s_cpu_heavy) x += 80;
        s_status.ping.cpu = (uint8_t)((x + 5) / 10);
    }
    s_status.pings++;
    ReleaseSemaphore(s_pm, 1, 0);
}
static uint8_t s_live_cuts[12];          // the preset playing's own, changed by 0x5B 0x7F

static void live_from(const pslot_t *s)  // the slot now playing, as orl_parse_state reads it
{
    s_live = s->st;
    s_live.b[ORL_ST_LIB_MARK] = ORL_LIB_MARK;
    s_live.b[ORL_ST_DUCK] = s_fw68 ? s->x[X_DUCK] : 0;
    s_live.b[ORL_ST_MOTION] = s_fw68 ? s->x[X_MOTION] : 0;
    s_live.b[ORL_ST_REV_EXT] = s_fw73 ? s->x[X_REV] : 0;
    memcpy(s_live_cuts, s->x + X_CUTS, 12);
    memcpy(s_live_v16, s->v16, sizeof(s_live_v16));
    for (int b = 0; b < 14; b++) memcpy(s_live_dq[b], s->dq[b][0] ? s->dq[b] + 1 : s->x + X_DYNEQ, 32);
    for (int b = 0; b < 14; b++) memcpy(s_live_eq[b], s->eq[b][0] ? s->eq[b] + 1 : s->st.b + ORL_ST_EQ_EXT, 32);   // eqs_slot_load
}

static void plug(void)                   // power on: RAM is what flash holds
{
    WaitForSingleObject(s_pm, INFINITE);
    memcpy(s_ram, s_flash, sizeof(s_ram));
    s_active = s_fw141 ? 20 : 0;         // 1.4.1 has 150 presets: it may start on one that isn't ours
    s_old = -1;
    live_from(&s_ram[0]);
    memset(&s_status, 0, sizeof(s_status));
    static uint32_t epoch;
    s_status.epoch = ++epoch;
    s_status.link = ORL_READY;
    s_status.ping.fw[0] = 1, s_status.ping.fw[1] = s_fw141 ? 4 : 3, s_status.ping.fw[2] = s_fw1420 ? 20 : s_fw1419 ? 19 : s_fw145 ? 5 : s_fw141 ? 1 : s_fw81 ? 81 : s_fw73 ? 73 : s_fw68 ? 68 : 60;
    s_status.beat = s_beat_fw;
    s_fw_bpm = 1200, s_fw_one = -1;
    s_high = false;                      // started again, it has forgotten
    s_status.ping.cpu = 81;
    s_status.ping.temp = s_fw81 ? 48 : 0;
    s_status.params = (orl_params_t){ .known = true, .volume = 80, .one_volume = true, .has_trim = true, .trim = 64, .has_limiter = true, .ceiling = 117 };
    ReleaseSemaphore(s_pm, 1, 0);
}
static void unplug(void) { WaitForSingleObject(s_pm, INFINITE); s_status.link = ORL_NO_PEDAL; ReleaseSemaphore(s_pm, 1, 0); }

static void pedal_limits(void)
{
    int dual = 0, wide = 0;
    for (int s = 0; s < 16; s++) {
        dual += s_ram[s].filled && s_ram[s].a[1].present;
        wide += s_ram[s].filled && (s_ram[s].a[3].present || (s_ram[s].a[2].present && s_ram[s].a[2].len == ORL_IR_LONG));
    }
    CHECK(dual <= 6 && wide <= 4, "%d dual, %d wide slots", dual, wide);
}

static size_t hl(const uint8_t *p) { return (size_t)p[0] << 7 | p[1]; }

// Handles a command like the pedal; returns the reply length.
static void synced(void)                 // dsp_tempo_apply: Rates of what follows the tempo
{
    for (int b = 0; b < ORL_BLOCKS && s_beat_fw; b++) {
        uint8_t *fx = orl_fx(&s_live, b), d = s_live.b[ORL_ST_TEMPO_DIV + b], cat = tone_category(b, fx[1]);
        if (d && (cat == FX_MOD1 || cat == FX_MOD2)) fx[2] = tempo_block_p0(cat == FX_MOD1 ? TEMPO_KIND_MOD : TEMPO_KIND_MOD2, fx[1] & 7, 1, d, (uint16_t)s_fw_bpm);
    }
}

static size_t pedal(uint8_t cmd, const uint8_t *p, size_t n, uint8_t *r)
{
    static const uint8_t H[4] = { 0xF0, 0x7D, 0x4E, 0x32 };
    memcpy(r, H, 4);
    size_t k = 5;
    pslot_t *s = n && p[0] < 16 ? &s_ram[p[0]] : NULL;
    switch (cmd) {
    case 0x6B: {                         // handle_v16_sysex
        if (!s_fw141) { CHECK(0, "1.4.0's settings sent to older firmware"); return 0; }
        if (p[0] == 10) {                // its audio mode
            const bool set = p[1] == 1;
            CHECK(s_fw1419, "asked for its audio mode");
            CHECK(!set || (s_fw1420 && n == 4 && !p[3]), "never kept in the pedal's flash");
            s_mode_msgs += set;
            if (!s_fw1420 || (set && s_mode_busy > 0)) { s_mode_busy -= set; r[4] = 0x5F; r[k++] = cmd; r[k++] = s_fw1420 ? 4 : 2; break; }
            if (set) s_high = p[2];
            memcpy(r + 4, (uint8_t[]){ 0x53, 10, s_high, s_high ? 48 : 12, s_high ? 1 : 4, s_high ? 16 : 48, s_high, 3, 0x7F }, 9);
            k = 13;
            break;
        }
        const uint8_t to = p[n == 2 ? 1 : 2];
        uint8_t *v = to == 0x7F ? s_live_v16 : s_ram[to].v16;
        r[4] = 0x53; r[k++] = p[0]; r[k++] = to;
        if (p[0] == 7) { const size_t l = s_fw145 ? 73 + ORL_TRIGGER : 73; memcpy(r + k, v, l); k += l; break; }
        if (p[0] == 8) { CHECK(s_fw145, "the Level Trigger sent to older firmware"); memcpy(v + 73, p + 3, ORL_TRIGGER); }
        if (p[0] == 1) memcpy(v, p + 3, 2);
        if (p[0] == 2) memcpy(v + 3, p + 4, 14);
        if (p[0] == 3) memcpy(v + 17 + p[3] * 4, p + 4, 4);
        if (p[0] == 4) v[2] = p[3];
        if (to == 0x7F) { s_live_msgs++; return 0; }
        break;
    }
    case 0x01:
        r[4] = 0x41;
        s_status.ping.filled = 0;
        for (int i = 0; i < 16; i++) s_status.ping.filled |= (uint16_t)(s_ram[i].filled << i);
        k = 23;
        break;
    case 0x22: r[4] = 0x62; r[k++] = 0; r[k++] = 0; break;
    case 0x2A:
        r[4] = 0x66;
        for (int i = 0; i < 16; i++) strcpy(s_status.presets.name[i], s_ram[i].filled ? s_ram[i].name : "");
        break;
    case 0x36: r[4] = 0x76; r[k++] = 5; r[k++] = p[1]; break;
    case 0x25:
        r[4] = 0x63;
        if (s->filled && s_fw73) {       // send_fx_state: the reverb extras, then each Dynamic EQ block's bands
            memcpy(r + 5, s->st.b, ORL_ST_SCALARS); memcpy(r + 5 + ORL_ST_SCALARS, s->x, 55);
            r[5] = p[0]; r[5 + ORL_ST73_REV_EXT] = s->x[X_REV]; r[5 + ORL_ST73_DYNEQ_N] = s->x[X_DQN];
            k += ORL_ST73_DYNEQ;
            const bool real = dyneq_blocks(&s->st) == s->x[X_DQN];
            for (int i = 0, b = 0; i < s->x[X_DQN]; i++, b++, k += 33) {
                while (real && !orl_is_dyneq(&s->st, b)) b++;
                r[k] = (uint8_t)b, memcpy(r + k + 1, s->dq[b][0] ? s->dq[b] + 1 : s->x + X_DYNEQ, 32);
            }
            size_t eqs = 0;
            if (s_fw81) {                // and each band EQ block's
                uint8_t *count = r + k++;
                for (int b = 0; b < 14; b++) {
                    if (!band_eq(&s->st, b)) continue;
                    r[k] = (uint8_t)b; memcpy(r + k + 1, s->eq[b][0] ? s->eq[b] + 1 : s->st.b + ORL_ST_EQ_EXT, 32);
                    k += 33, eqs++;
                }
                *count = (uint8_t)eqs;
            }
            memcpy(r + k, s->st.b + ORL_ST_SCALARS, 7); k += 7;
            CHECK(k - 5 == (s_fw81 ? ORL_STATE_LEN_81 : ORL_STATE_LEN_73) + 33u * (s->x[X_DQN] + eqs), "reply length");
        } else if (s->filled && s_fw68) {
            memcpy(r + 5, s->st.b, ORL_ST_SCALARS); memcpy(r + 5 + ORL_ST_SCALARS, s->x, 55);
            memcpy(r + 5 + ORL_ST68_SCALARS, s->st.b + ORL_ST_SCALARS, 7); r[5] = p[0]; k += ORL_STATE_LEN_68;
        } else if (s->filled) { memcpy(r + 5, s->st.b, ORL_STATE_LEN); r[5] = p[0]; k += ORL_STATE_LEN; } else r[k++] = p[0];
        break;
    case 0x55:
        r[4] = 0x1E; r[k++] = p[0];
        for (int i = 0; i < 4; i++) {
            orl_asset_t *a = &s->a[i];
            r[k++] = a->present; r[k++] = a->len >> 7; r[k++] = a->len & 0x7F;
            k += orl_pack7(a->scale, 4, r + k);
            size_t l = strlen(a->name);
            r[k++] = (uint8_t)l; memcpy(r + k, a->name, l); k += l;
        }
        break;
    case 0x56: {
        uint8_t raw[300];
        size_t off = hl(p + 2), len = hl(p + 4);
        memcpy(raw, s->data[p[1]] + off, len);
        uint32_t c = orl_crc32(raw, len);
        for (int i = 0; i < 4; i++) raw[len + i] = (uint8_t)(c >> 8 * i);
        r[4] = 0x1F; r[k++] = 0; memcpy(r + k, p, 6); k += 6;
        k += orl_pack7(raw, len + 4, r + k);
        break;
    }
    case 0x13: case 0x15:
        s_up.slot = p[0]; s_up.kind = cmd == 0x13 ? p[1] : p[1] == 2 ? 2 : p[1] + 2; s_up.wide = cmd == 0x15 && p[1] == 2;
        memset(s_up.name, 0, 24); memcpy(s_up.name, p + 2, n - 2);
        r[4] = cmd == 0x13 ? 0x50 : 0x55; r[k++] = p[0];
        break;
    case 0x11: {
        CHECK(p[0] == s_up.slot, "chunk for the wrong slot");
        orl_unpack7(p + 3, n - 3, s_blob + hl(p + 1));
        return 0;
    }
    case 0x12: case 0x16: {
        s = &s_ram[p[0] & 0x3F];
        orl_asset_t *a = &s->a[s_up.kind];
        int pre = cmd == 0x16 ? 4 : 0;
        a->present = true;
        a->len = cmd == 0x12 ? ORL_NAM_BYTES : s_up.wide ? ORL_IR_LONG : ORL_IR_BYTES;
        memcpy(a->scale, s_blob, pre);
        memcpy(a->name, s_up.name, 24);
        memcpy(s->data[s_up.kind], s_blob + pre, a->len);
        if (s_up.kind == 0) { s->filled = true; s->st.b[ORL_ST_NUM_BLOCKS] = 14; strcpy(s->name, s_up.name); }
        r[4] = cmd == 0x12 ? 0x52 : 0x56; r[k++] = p[0] & 0x3F; r[k++] = cmd == 0x12 ? 0 : p[1]; r[k++] = 0;
        pedal_limits();
        break;
    }
    case 0x14: s->a[1].present = false; r[4] = 0x54; r[k++] = p[0]; r[k++] = 0; break;
    case 0x17: s->a[2 + p[1]].present = false; r[4] = 0x57; r[k++] = p[0]; r[k++] = p[1]; break;
    case 0x35:
        r[4] = 0x75; r[k++] = p[0]; r[k++] = s_fail_next ? 1 : 0;
        if (s_fail_next) { s_fail_next--; break; }
        memcpy(s->st.b + ORL_ST_SCALARS, p + 1, 7); memcpy(s->st.b + ORL_ST_ORDER, p + 8, 14 + 84 + 14 + 9);
        memcpy(s->st.b + ORL_ST_MICS, p + 129, 24);
        s->x[X_DQN] = dyneq_blocks(&s->st);
        break;
    case 0x3B:
        if (n == 36) {                   // dsp_set_eq_ext_block; the cuts only with the first EQ, block 5
            if (!s_fw81) { CHECK(0, "bands of one EQ block sent to older firmware"); return 0; }
            const uint8_t b = p[35];
            if (p[0] == 0x7F) {
                memcpy(s_live_eq[b], p + 1, 32);
                if (b == 5) memcpy(s_live.b + ORL_ST_EQ_CUT, p + 33, 2);
                s_live_msgs++;
                return 0;
            }
            s->eq[b][0] = 1; memcpy(s->eq[b] + 1, p + 1, 32);
            if (b == 5) memcpy(s->st.b + ORL_ST_EQ_CUT, p + 33, 2);
            r[4] = 0x7B; r[k++] = p[0];
            break;
        }
        for (int b = 0; b < 14; b++) {   // every block's, and their own dropped
            if (p[0] == 0x7F) memcpy(s_live_eq[b], p + 1, 32);
            else s->eq[b][0] = 0;
        }
        if (p[0] == 0x7F) { memcpy(s_live.b + ORL_ST_EQ_EXT, p + 1, 32); memcpy(s_live.b + ORL_ST_EQ_CUT, p + 33, 2); s_live_msgs++; return 0; }
        r[4] = 0x7B; memcpy(s->st.b + ORL_ST_EQ_EXT, p + 1, 32); memcpy(s->st.b + ORL_ST_EQ_CUT, p + 33, 2); break;
    case 0x3C: r[4] = 0x7C; memcpy(s->st.b + ORL_ST_KNOB_MAP, p + 1, 12); memcpy(s->st.b + ORL_ST_KNOB_MAIN, p + 13, 4); break;
    case 0x3F:
        if (p[0] == 0x7F) {
            memcpy(s_live.b + ORL_ST_FX_TONE, p + 1, 5);
            s_live.b[ORL_ST_DUCK] = s_fw68 ? p[6] : 0, s_live.b[ORL_ST_MOTION] = s_fw68 ? p[7] : 0;
            if (s_fw73 && n > 8) s_live.b[ORL_ST_REV_EXT] = p[8] & 0x0F;
            s_live_msgs++;
            return 0;
        }
        r[4] = 0x7F; memcpy(s->st.b + ORL_ST_FX_TONE, p + 1, 5);
        if (s_fw68) s->x[X_DUCK] = n > 6 ? p[6] : 0, s->x[X_MOTION] = n > 7 ? p[7] : 0;
        if (s_fw73 && n > 8) s->x[X_REV] = p[8] & 0x0F;              // without it the slot keeps its own
        break;
    case 0x57: case 0x59: case 0x5B: case 0x5C:
        if (!s_fw68) { CHECK(0, "command %02x sent to firmware 1.3.60", cmd); return 0; }
        static pslot_t live;
        if (p[0] == 0x7F) s = &live, memcpy(live.x + X_CUTS, s_live_cuts, 12);
        r[k++] = p[0];
        if (cmd == 0x57) {               // dsp_set_dyneq: one block's, or every one's
            CHECK(n == 33 || s_fw73, "bands of one Dynamic EQ sent to older firmware");
            for (int b = 0; b < 14; b++) {
                if (n == 34 && b != p[33]) continue;
                if (p[0] == 0x7F) memcpy(s_live_dq[b], p + 1, 32);
                else s->dq[b][0] = n == 34, memcpy(s->dq[b] + 1, p + 1, 32);
            }
            if (p[0] == 0x7F) { s_live_msgs++; return 0; }
            if (n == 33) memcpy(s->x + X_DYNEQ, p + 1, 32);
            r[4] = 0x4C; memcpy(r + k, p + 1, 32); k += 32;
            break;
        }
        if (cmd == 0x59) { r[4] = 0x4D; memcpy(s->x + X_CAL, p + 1, 9); memcpy(r + k, s->x + X_CAL, 9); k += 9; break; }
        if (cmd == 0x5B) {               // dsp_set_eq_cut_block for a block other than the first EQ
            CHECK(p[1] != 5, "first EQ's cuts changed through 0x5B");
            int at = -1, free_at = -1;
            for (int i = 0; i < 3; i++) {
                if (s->x[X_CUTS + i * 4] == p[1]) at = i;
                else if (s->x[X_CUTS + i * 4] == 0x7F && free_at < 0) free_at = i;
            }
            bool off = p[2] == 0 && p[3] == 127 && p[4] == 0;
            if (off && at >= 0) memcpy(s->x + X_CUTS + at * 4, (uint8_t[]){ 0x7F, 0, 127, 0 }, 4);
            if (!off) memcpy(s->x + X_CUTS + (at >= 0 ? at : free_at >= 0 ? free_at : 2) * 4, p + 1, 4);
            if (p[0] == 0x7F) { memcpy(s_live_cuts, s->x + X_CUTS, 12); s_live_msgs++; return 0; }
        }
        r[4] = 0x4E; memcpy(r + k, s->x + X_CUTS, 12); k += 12;
        break;
    case 0x4B:
        CHECK(s_fw145 || !(p[3] & 2), "the louder taps sent to older firmware");
        if (p[0] == 0x7F) { memcpy(s_live.b + ORL_ST_MTAP + p[1] * 22, p + 2, 22); s_live_msgs++; return 0; }
        r[4] = 0x64; memcpy(s->st.b + ORL_ST_MTAP + p[1] * 22, p + 2, 22); break;
    case 0x4F:
        if (p[0] == 4 || p[0] == 2) {
            if (!s_beat_fw) { CHECK(0, "beat clock message to a pedal without it"); return 0; }
            if (p[0] == 4) {
                if (p[1] == 1) s_fw_one = s_fw_one < 0 ? 1 : s_fw_one + 1, s_fw_one_at = esp_timer_get_time();
                if (p[1] == 2) s_fw_one = -1;
                if (n == 4) s_fw_bpm = p[2] << 7 | p[3];
            } else {
                s_live.b[ORL_ST_TEMPO_DIV + p[2]] = p[3];
            }
            synced();
            return 0;
        }
        r[4] = 0x73; memcpy(s_ram[p[1]].st.b + ORL_ST_TEMPO_DIV, p + 2, 14); s_writes++; break;
    case 0x27:
        if (!s->filled) return 0;
        s_old = s_active; s_old_until = esp_timer_get_time() + 500000;
        s_active = p[0]; live_from(s); tone_knobs_in(&s_live); synced(); s_selects++;         // as the pedal does
        s_trails_sel = s_trails;
        return 0;
    case 0x26:
        if (p[0] == 18) s_status.params.volume = p[1];
        else if (p[0] == 30) s_status.tuner = (orl_tuner_t){ .on = p[1] >= 64 };
        else if (p[0] == 29) s_trails = p[1] >= 64;
        else if (p[0] == 25) s_status.params.trim = p[1], s_trim_msgs++;
        else if (p[0] == 42) s_status.params.limiter = p[1] >= 64, s_lim_msgs++;
        else if (p[0] == 43) s_status.params.ceiling = p[1], s_lim_msgs++;
        else CHECK(0, "pedal setting %d", p[0]);
        return 0;
    case 0x31: orl_fx(&s_live, p[0])[0] = p[1]; return 0;
    case 0x30: s_param_msgs++; if (p[1] == 0) s_live.b[ORL_ST_TEMPO_DIV + p[0]] = 0;          // by hand: off the tempo
        orl_fx(&s_live, p[0])[2 + p[1]] = p[2]; tone_knobs_out(&s_live); return 0;
    case 0x38: s_split_msgs++; memcpy(s_live.b + ORL_ST_SPLIT, p, 9); if (n > 9) memcpy(s_live.b + ORL_ST_LANES, p + 9, 14); return 0;
    case 0x32: memcpy(s_live.b + ORL_ST_ORDER, p, 14); return 0;
    case 0x37: {                         // dsp_set_fx_model: the four settings stay, the further ones only within a category
        uint8_t *fx = orl_fx(&s_live, p[0]);
        CHECK(!fx[0], "block %d gets another effect while it is on", p[0]);
        if (s_fw141 && orl_category(p[0], fx[1]) != orl_category(p[0], p[1])) {
            memset(s_live_v16 + 17 + p[0] * 4, 0, 4);
            if (s_fw1419) s_live_v16[3 + p[0]] = 0;
        }
        fx[1] = p[1];
        s_types++;
        return 0;
    }
    default: CHECK(0, "unexpected command %02x", cmd);
    }
    r[k++] = 0xF7;
    return k;
}

static esp_err_t talk(orl_level_t level, uint8_t cmd, const uint8_t *p, size_t n, uint8_t *r, size_t *len)
{
    uint8_t m[ORL_MAX_TO_PEDAL], junk[ORL_MAX_FROM_PEDAL];
    WaitForSingleObject(s_pm, INFINITE);
    esp_err_t err = ESP_ERR_INVALID_STATE;
    if (s_status.link == ORL_READY) {
        size_t l = orl_msg(m, cmd, p, n);
        bool ok = l && orl_allowed(m, l, level, sounding());
        CHECK(ok, "command %02x not allowed (slot %d, sounding %04x)", cmd, n ? p[0] + 1 : 0, sounding());
        size_t k = ok ? pedal(cmd, p, n, r ? r : junk) : 0;
        if (len) *len = k;
        err = ok ? ESP_OK : ESP_ERR_NOT_ALLOWED;
    }
    ReleaseSemaphore(s_pm, 1, 0);
    return err;
}
esp_err_t orl_request(orl_level_t lv, uint8_t cmd, const uint8_t *p, size_t n, uint8_t ack, int at, uint8_t match, uint8_t *r, size_t *len)
{
    size_t k = 0;
    esp_err_t e = talk(lv, cmd, p, n, r, &k);
    if (e == ESP_OK && k && r[4] == 0x5F && r[5] == cmd) e = ESP_ERR_INVALID_RESPONSE;
    if (e == ESP_OK) CHECK(r[4] == ack && (at < 0 || r[at] == match), "reply %02x to %02x", r[4], cmd);
    if (len) *len = k;
    return e;
}
esp_err_t orl_post(orl_level_t lv, uint8_t cmd, const uint8_t *p, size_t n) { return talk(lv, cmd, p, n, NULL, NULL); }
bool pedalfw_note(char *out, size_t max) { (void)out; (void)max; return false; }
esp_err_t orl_barrier(void) { uint8_t r[ORL_MAX_FROM_PEDAL]; return talk(ORL_READ, 0x36, (uint8_t[]){ 5, 101 }, 2, r, NULL); }
esp_err_t orl_select(uint8_t slot) { return s_ram[slot].filled ? talk(ORL_LIVE, 0x27, &slot, 1, NULL, NULL) : ESP_ERR_INVALID_STATE; }
esp_err_t orl_block_on(uint8_t b, bool on) { return talk(ORL_LIVE, 0x31, (uint8_t[]){ b, on }, 2, NULL, NULL); }
esp_err_t orl_block_param(uint8_t b, uint8_t i, uint8_t v) { return talk(ORL_LIVE, 0x30, (uint8_t[]){ b, i, v }, 3, NULL, NULL); }

esp_err_t orl_block_type(uint8_t b, uint8_t m) { return talk(ORL_LIVE, 0x37, (uint8_t[]){ b, m }, 2, NULL, NULL); }
esp_err_t orl_order(const uint8_t *o) { return talk(ORL_LIVE, 0x32, o, 14, NULL, NULL); }
esp_err_t orl_lanes(const uint8_t *split, const uint8_t *lanes)
{
    uint8_t p[23];
    memcpy(p, split, 9), memcpy(p + 9, lanes, 14);
    return talk(ORL_LIVE, 0x38, p, 23, NULL, NULL);
}
esp_err_t orl_split(const uint8_t *p) { return talk(ORL_LIVE, 0x38, p, 9, NULL, NULL); }
esp_err_t orl_live_settings(const orl_state_t *s, int i)     // as orl_session.c
{
    uint8_t cmd, ack, p[ORL_MAX_TO_PEDAL];
    if (i != 1 && i != 3 && i != 6 && i != 7) return ESP_ERR_INVALID_ARG;
    size_t n = orl_state_msg(s, ORL_PLAYING, i, &cmd, p, &ack);
    return talk(ORL_LIVE, cmd, p, n, NULL, NULL);
}
esp_err_t orl_live_eq_cut(uint8_t b, uint8_t lo, uint8_t hi, uint8_t sl) { return talk(ORL_LIVE, 0x5B, (uint8_t[]){ 0x7F, b, lo, hi, sl }, 5, NULL, NULL); }
esp_err_t orl_live_eq_bands(const orl_state_t *s, uint8_t b)
{
    uint8_t cmd, ack, p[ORL_MAX_TO_PEDAL];
    size_t n = orl_eq_bands_msg(s, ORL_PLAYING, b, &cmd, p, &ack);
    return talk(ORL_LIVE, cmd, p, n, NULL, NULL);
}
esp_err_t orl_live_dyneq(const orl_state_t *s, uint8_t b, bool own)
{
    uint8_t cmd, ack, p[ORL_MAX_TO_PEDAL];
    size_t n = orl_dyneq_msg(s, ORL_PLAYING, b, own, &cmd, p, &ack);
    return talk(ORL_LIVE, cmd, p, n, NULL, NULL);
}
void orl_live_fxx(const orl_state_t *s, const orl_state_t *was)
{
    uint8_t cmd, p[ORL_MAX_TO_PEDAL];
    for (int i = 0; i < ORL_FXX_MSGS; i++) {
        const size_t n = orl_fxx_msg(s, was, ORL_PLAYING, i, &cmd, p);
        if (n) talk(ORL_LIVE, cmd, p, n, NULL, NULL);
    }
}
esp_err_t orl_beat(uint8_t what, uint16_t bpm) { return talk(ORL_LIVE, 0x4F, (uint8_t[]){ 4, what, bpm >> 7, bpm & 127 }, 4, NULL, NULL); }
esp_err_t orl_live_div(uint8_t b, uint8_t d) { return talk(ORL_LIVE, 0x4F, (uint8_t[]){ 2, 0x7F, b, d }, 4, NULL, NULL); }
esp_err_t orl_volume(uint8_t v) { return talk(ORL_LIVE, 0x26, (uint8_t[]){ 18, v }, 2, NULL, NULL); }
esp_err_t orl_tuner(bool on) { return talk(ORL_LIVE, 0x26, (uint8_t[]){ 30, on ? 127 : 0 }, 2, NULL, NULL); }
esp_err_t orl_input_trim(uint8_t v)                      // as in orl_session.c
{
    orl_status_t st;
    orl_get_status(&st);
    if (st.link != ORL_READY || !st.params.has_trim) return ESP_ERR_INVALID_STATE;
    return st.params.trim == v ? ESP_OK : talk(ORL_LIVE, 0x26, (uint8_t[]){ 25, v }, 2, NULL, NULL);
}
static uint8_t s_guitar;                 // its level, as the pedal's meter has it
uint32_t orl_levels(uint32_t since, uint8_t out[ORL_METERS])
{
    (void)since;
    memset(out, 0, ORL_METERS);
    out[0] = s_guitar;
    return s_status.link == ORL_READY ? (uint32_t)(esp_timer_get_time() / 40000) : 0;
}
esp_err_t orl_limiter(bool on, uint8_t ceiling)          // as in orl_session.c
{
    orl_status_t st;
    orl_get_status(&st);
    if (st.link != ORL_READY || !st.params.has_limiter) return ESP_ERR_INVALID_STATE;
    if (st.params.ceiling != ceiling) talk(ORL_LIVE, 0x26, (uint8_t[]){ 43, ceiling }, 2, NULL, NULL);
    if (st.params.limiter != on) talk(ORL_LIVE, 0x26, (uint8_t[]){ 42, on ? 127 : 0 }, 2, NULL, NULL);
    return ESP_OK;
}
esp_err_t orl_trails(bool on) { return talk(ORL_LIVE, 0x26, (uint8_t[]){ 29, on ? 127 : 0 }, 2, NULL, NULL); }

// ---- screen

static lv_color_t s_fb[LCD_W * LCD_H];
static lv_point_t s_finger;
static bool s_touching;
static void flush(lv_disp_drv_t *d, const lv_area_t *a, lv_color_t *px)
{
    for (int y = a->y1; y <= a->y2; y++, px += lv_area_get_width(a)) memcpy(&s_fb[y * LCD_W + a->x1], px, lv_area_get_width(a) * 2);
    lv_disp_flush_ready(d);
}
static void finger(lv_indev_drv_t *d, lv_indev_data_t *o) { (void)d; o->point = s_finger; o->state = s_touching; }

struct esp_timer { esp_timer_create_args_t a; int64_t due; } s_timer[4];
static int s_timers;
esp_err_t esp_timer_create(const esp_timer_create_args_t *a, esp_timer_handle_t *out)
{
    *out = &s_timer[s_timers++];
    (*out)->a = *a;
    return ESP_OK;
}
esp_err_t esp_timer_start_once(esp_timer_handle_t t, uint64_t us) { t->due = esp_timer_get_time() + (int64_t)us; return ESP_OK; }
esp_err_t esp_timer_stop(esp_timer_handle_t t) { t->due = 0; return ESP_OK; }

static void run(int ms)
{
    int64_t end = esp_timer_get_time() + ms * 1000LL;
    static int64_t last;
    do {
        int64_t now = esp_timer_get_time();
        if (last) lv_tick_inc((uint32_t)(now / 1000 - last / 1000));
        last = now;
        lv_timer_handler();
        for (int i = 0; i < s_timers; i++) {
            if (s_timer[i].due && now >= s_timer[i].due) s_timer[i].due = 0, s_timer[i].a.callback(s_timer[i].a.arg);
        }
        Sleep(2);
    } while (esp_timer_get_time() < end);
}
static void tuner_hears(bool string)
{
    WaitForSingleObject(s_pm, INFINITE);
    s_status.tuner = (orl_tuner_t){ .on = true, .locked = string, .note = 45 };
    ReleaseSemaphore(s_pm, 1, 0);
}
static void shot(const char *name)
{
    run(120);
    char p[64];
    sprintf(p, "shots/%s%s.ppm", s_fw1420 ? "fw1420_" : s_fw1419 ? "fw1419_" : s_beat_fw ? "beat_" : s_fw141 ? "fw141_" : s_fw81 ? "fw81_" : s_fw73 ? "fw73_" : s_fw68 ? "fw68_" : "", name);
    FILE *f = fopen(p, "wb");
    fprintf(f, "P6 %d %d 255\n", LCD_W, LCD_H);
    for (int i = 0; i < LCD_W * LCD_H; i++) {
        lv_color32_t c = { .full = lv_color_to32(s_fb[i]) };
        fputc(c.ch.red, f); fputc(c.ch.green, f); fputc(c.ch.blue, f);
    }
    fclose(f);
}
static void touch(int x, int y) { s_finger = (lv_point_t){ x, y }; s_touching = true; run(80); s_touching = false; run(120); }
static lv_obj_t *find_text(lv_obj_t *o, const char *text)          // the topmost label that contains it
{
    if (lv_obj_has_flag(o, LV_OBJ_FLAG_HIDDEN)) return NULL;
    for (int i = (int)lv_obj_get_child_cnt(o) - 1; i >= 0; i--) {
        lv_obj_t *f = find_text(lv_obj_get_child(o, i), text);
        if (f) return f;
    }
    return lv_obj_check_type(o, &lv_label_class) && strstr(lv_label_get_text(o), text) ? o : NULL;
}
static bool heading(lv_obj_t *o, const char *text)       // in a list, and all of it fits on its line
{
    for (int i = (int)lv_obj_get_child_cnt(o) - 1; i >= 0; i--) if (heading(lv_obj_get_child(o, i), text)) return true;
    if (!lv_obj_check_type(o, &lv_list_text_class) || !strstr(lv_label_get_text(o), text)) return false;
    lv_point_t size;
    lv_txt_get_size(&size, lv_label_get_text(o), lv_obj_get_style_text_font(o, 0), 0, 0, LV_COORD_MAX, 0);
    return size.x <= lv_obj_get_content_width(o);
}
static void tap_on(const char *text)
{
    lv_obj_t *l = find_text(lv_scr_act(), text);
    CHECK(l != NULL, "\"%s\" isn't on the screen", text);
    if (!l) return;
    lv_obj_scroll_to_view_recursive(l, LV_ANIM_OFF);
    run(30);
    lv_area_t a;
    lv_obj_get_coords(l, &a);
    touch(LV_MIN((a.x1 + a.x2) / 2, a.x1 + 60), (a.y1 + a.y2) / 2);
}
static void drag(int y, int x0, int x1)
{
    s_touching = true;
    for (int i = 0; i <= 20; i++) { s_finger = (lv_point_t){ x0 + (x1 - x0) * i / 20, y }; run(i ? 15 : 60); }
    s_touching = false;
    run(150);
}
static lv_obj_t *exact_text(lv_obj_t *o, const char *text)
{
    for (int i = (int)lv_obj_get_child_cnt(o) - 1; i >= 0; i--) {
        lv_obj_t *f = exact_text(lv_obj_get_child(o, i), text);
        if (f) return f;
    }
    return lv_obj_check_type(o, &lv_label_class) && !strcmp(lv_label_get_text(o), text) ? o : NULL;
}
static void pull(const char *name, int by)       // a control's bar, so many pixels up
{
    lv_obj_t *l = ui_open() ? exact_text(ui_open(), name) : NULL;
    CHECK(l != NULL, "no control \"%s\"", name);
    if (!l) return;
    lv_area_t a;
    lv_obj_get_coords(lv_obj_get_parent(l), &a);
    const int y = by > 0 ? 380 : 180;
    s_touching = true;
    for (int i = 0; i <= 20; i++) { s_finger = (lv_point_t){ (a.x1 + a.x2) / 2, y - by * i / 20 }; run(i ? 15 : 60); }
    s_touching = false;
    run(150);
}
static void press(int b) { stage_button(b, true); run(30); stage_button(b, false); run(30); }
static void nav(bool next) { ui_nav(next, true); run(60); ui_nav(next, false); run(30); }

// ---- checks

static master_eq_t s_eq;                 // the master EQ the test asked for

static eq_own_t eq_own(void) { return s_fw81 ? EQ_OWN_BANDS : s_fw68 ? EQ_OWN_CUTS : EQ_SHARED; }

// What plays now, in the library's layout. On 1.3.81 what each block's EQ plays counts, not the preset's bands.
static orl_state_t heard(const orl_state_t *want)
{
    orl_state_t x = s_live;
    memset(x.b + ORL_ST_EQ_OWN, 0, ORL_STATE_FULL - ORL_ST_EQ_OWN);
    bool any = false;
    for (int b = 0; s_fw81 && b < ORL_EQ_BLOCKS; b++) orl_eq_set_bands(&x, b, s_live_eq[b]), any |= band_eq(&x, b);
    for (int i = 0; s_fw68 && i < 3; i++) if (s_live_cuts[i * 4] != 0x7F) orl_eq_set_cut(&x, s_live_cuts[i * 4], s_live_cuts + i * 4 + 1);
    x.b[ORL_ST_FXX] = s_live_v16[0] | (s_live_v16[1] ? 0x40 : 0);
    memcpy(x.b + ORL_ST_LOOP_PRE, s_live_v16 + 2, 71);
    if (!s_fw141) memset(x.b + ORL_ST_FXX, 0, ORL_ST_DYNEQ - ORL_ST_FXX);
    for (int b = 0; s_fw68 && b < ORL_EQ_BLOCKS; b++) orl_dyneq_set(&x, b, s_live_dq[b]);
    if (s_fw81 && !any) memcpy(x.b + ORL_ST_EQ_EXT, want->b + ORL_ST_EQ_EXT, 32);         // no EQ plays them
    orl_eq_tidy(&x);
    return x;
}

static bool same_sound(const tone_t *t, const orl_state_t *want)
{
    const orl_state_t now = heard(want);
    CHECK(!s_fw145 || !(s_live_v16[73] & 1), "a Level Trigger stayed in the slot");
    return tone_key(t, want) == tone_key(t, &now);
}

// What the pedal sounds like must be what the song asks for.
static void check_sound(const char *where)
{
    stage_lock();
    const song_t *s = stage_song();
    stage_unlock();
    stage_view_t v;
    stage_view(&v);
    for (int i = 0; s && i < 6; i++) {
        if (v.box[i].type != BTN_PART || !v.box[i].on) continue;
        CHECK(!v.box[i].wait, "%s: %s still loading", where, s->name);
        const tone_t *t = NULL;
        stage_lock();
        for (int k = 0; k < lib.tones; k++) if (!strcmp(lib.tone[k].name, v.box[i].sub)) t = &lib.tone[k];
        CHECK(t != NULL, "%s: no tone %s", where, v.box[i].sub);
        if (t) {
            const pslot_t *p = &s_ram[s_active];
            if (s_fw68) CHECK(x_is_neutral(p->x), "%s: %s plays with 1.3.68 settings left in slot %d", where, t->name, s_active + 1);
            if (s_fw68) CHECK(p->x[X_DUCK] == t->st.b[ORL_ST_DUCK] && p->x[X_MOTION] == t->st.b[ORL_ST_MOTION], "%s: %s ducking", where, t->name);
            if (s_fw73) CHECK(p->x[X_REV] == t->st.b[ORL_ST_REV_EXT], "%s: %s Shimmer Plate interval %d", where, t->name, p->x[X_REV]);
            for (int k = 0; k < 4; k++) {
                CHECK(p->a[k].present == t->asset[k].a.present, "%s: %s capture %d", where, t->name, k);
                if (p->a[k].present) CHECK(store_asset_hash(&p->a[k], p->data[k]) == t->asset[k].hash, "%s: %s data %d", where, t->name, k);
            }
            orl_state_t want;
            want = t->st;
            for (int k = 0; k < s->parts; k++) {
                if (!strcmp(s->part[k].name, v.box[i].label)) tone_tweak(&want, s->part[k].tweak, s->part[k].tweaks);
            }
            tone_tempo(&want, &(tone_tempo_t){ v.bpm_x10, v.tapped, s_beat_fw });
            uint16_t keep = 0;
            btn_t bt[6];
            song_buttons(s, bt);
            for (int k = 0; k < 6; k++) if (bt[k].type == BTN_TOGGLE || bt[k].type == BTN_HOLD) keep |= 1 << bt[k].arg;
            tone_fx_fit(&want, s_fw141);
            tone_wide_fit(&want, s_fw1419);
            tone_twin_fit(&want, s_fw1419);
    tone_taps_fit(&want, s_fw145);
            tone_eq_fit(&want, eq_own());
            tone_dyneq_fit(&want, s_fw73);
            // 1.3.60 shares the cuts between all EQs: with cuts the master EQ steps aside where another one plays
            const bool cuts = s_eq.cut[0] != 0 || s_eq.cut[1] != 127;
            CHECK(tone_master_eq(&want, &s_eq, keep, eq_own()) >= 0 || (!s_fw68 && cuts), "%s: no room for the EQ", where);
            tone_knobs_out(&want);
            CHECK(same_sound(t, &want), "%s: %s settings differ", where, t->name);
        }
        stage_unlock();
    }
}

static void load_presets(const char *path)
{
    FILE *f = fopen(path, "rb");
    for (int s; f && (s = fgetc(f)) != EOF;) {
        pslot_t *p = &s_flash[s];
        fread(p->name, 1, 24, f);
        fread(p->st.b, 1, ORL_STATE_LEN, f);
        for (int k = 0; k < 4; k++) {
            uint8_t h[3];
            fread(h, 1, 3, f);
            p->a[k].present = h[0];
            p->a[k].len = h[1] | h[2] << 8;
            fread(p->a[k].scale, 1, 4, f);
            fread(p->a[k].name, 1, 24, f);
            fread(p->data[k], 1, p->a[k].len, f);
        }
        p->filled = true;
        x_used(p->x);
        // What a preset made in OpenRig 1.6 holds, and also what the slots we overwrite held before
        p->v16[0] = 3, p->v16[2] = 1;
        for (int b = 0; b < 14; b++) p->v16[3 + b] = (uint8_t)(b % 3 == 0 ? 64 : 50 + b), memset(p->v16 + 17 + b * 4, 20 + b, 4);
    }
    if (f) fclose(f);
    for (int s = 0; s < 16; s++) if (!s_flash[s].filled) x_neutral(s_flash[s].x), memset(s_flash[s].v16 + 17, 99, 56), memset(s_flash[s].v16 + 73, 1, ORL_TRIGGER);
}

// ---- the web page's editor

static int s_solo;                       // what the page's audition sends with each change
static double s_bpm = -1;                // the sound's own tempo as the page sends it; -1 = a page that doesn't know of it
static int s_exp_a = -1;                 // what pedal A moves in it, likewise
static bool s_mv;                        // the sound's moves (tone_t.move) go along: a page from before 3.56 doesn't send any
static bool s_own;                       // opened by itself, not from a song part
static bool s_at_tapped;                 // and it was tapped in
static uint16_t s_at;                    // the tempo it should be heard at; 0 = the song's

static esp_err_t edit_send(int id, const tone_t *t, bool hear)
{
    static char js[2 * ORL_STATE_FULL + 1200];
    int n = sprintf(js, "{\"id\":%d,\"hear\":%s,\"solo\":%d,\"st\":\"", id, hear ? "true" : "false", s_solo);
    for (int i = 0; i < ORL_STATE_FULL; i++) n += sprintf(js + n, "%02x", t->st.b[i]);
    n += sprintf(js + n, "\",\"a\":[");
    for (int k = 0; k < 4; k++) {
        n += sprintf(js + n, k ? ",\"" : "\"");
        if (t->asset[k].a.present) n += sprintf(js + n, "%016llx", (unsigned long long)t->asset[k].hash);
        n += sprintf(js + n, "\"");
    }
    n += sprintf(js + n, "]%s", s_own ? ",\"own\":true" : "");
    if (s_bpm >= 0) n += sprintf(js + n, ",\"bpm\":%g", s_bpm);
    if (s_exp_a >= 0) n += sprintf(js + n, ",\"exp\":[%d,0]", s_exp_a);
    if (s_mv) {
        n += sprintf(js + n, ",\"mv\":[");
        for (int i = 0, k = 0; i < EXP_MOVES; i++) {
            const tone_move_t *m = &t->move[i];
            if (m->pedal) n += sprintf(js + n, "%s[%d,%d,%d,%d,%d,%d]", k++ ? "," : "", m->pedal, m->block, m->model, m->field, m->lo, m->hi);
        }
        n += sprintf(js + n, "]");
    }
    sprintf(js + n, "}");
    return stage_edit_set(js);
}

static orl_state_t played(const tone_t *t)      // the sound being edited, as the pedal should play it
{
    orl_state_t want = t->st;
    const song_t *s = stage_song();
    tone_tempo(&want, &(tone_tempo_t){ s_at ? s_at : s->bpm_x10, s_at_tapped, s_beat_fw });
    uint16_t keep = 0;
    btn_t bt[6];
    song_buttons(s, bt);
    for (int k = 0; k < 6; k++) if (bt[k].type == BTN_TOGGLE || bt[k].type == BTN_HOLD) keep |= 1 << bt[k].arg;
    tone_fx_fit(&want, s_fw141);
    tone_wide_fit(&want, s_fw1419);
    tone_twin_fit(&want, false);
    tone_taps_fit(&want, s_fw145);
    tone_eq_fit(&want, eq_own());
    tone_dyneq_fit(&want, s_fw73);
    if (!s_fw68) memset(want.b + ORL_ST_DYNEQ, 0, ORL_STATE_FULL - ORL_ST_DYNEQ);      // it has no such effect
    tone_master_eq(&want, &s_eq, keep, eq_own());
    tone_knobs_out(&want);
    return want;
}

static void check_edit(const char *where, const tone_t *t)
{
    orl_state_t want = played(t);
    CHECK(same_sound(t, &want), "%s: the edited sound isn't what plays", where);
    for (int k = 0; k < 4; k++) {
        const pslot_t *p = &s_ram[s_active];
        CHECK(p->a[k].present == t->asset[k].a.present, "%s: capture %d", where, k);
        if (p->a[k].present) CHECK(store_asset_hash(&p->a[k], p->data[k]) == t->asset[k].hash, "%s: data %d", where, k);
    }
}

static void set_eq(orl_state_t *st, int b, int sub, int seed, const uint8_t *cut)
{
    uint8_t bands[32], *fx = orl_fx(st, b);
    fx[0] = 1, fx[1] = (uint8_t)(FX_EQ << 3 | sub);
    memset(fx + 2, 64, 4);
    for (int i = 0; i < 10; i++) bands[i * 3] = (uint8_t)(10 + i * 12), bands[i * 3 + 1] = (uint8_t)(seed + i), bands[i * 3 + 2] = 50;
    bands[30] = 64, bands[31] = 64;
    orl_eq_set_bands(st, b, bands);
    orl_eq_set_cut(st, b, cut);
}

// An EQ for each amp and one after the mixer, each with its own bands and cuts: 1.3.81 plays them all, with
// the master EQ beside them. Before, there is one set of bands per preset and the master EQ steps aside.
static long file_size(const tone_t *t)   // of its file, in the oldest of the five forms that loses nothing (store.c)
{
    int used = ORL_STATE_FULL;
    while (!t->st.b[used - 1]) used--;
    return tone_moves_any(t->move) ? 1448 : used > ORL_ST_DYNEQ ? 1352 : used > ORL_ST_FXX ? 968 : used > ORL_STATE_LEN || t->exp[0] || t->exp[1] || t->amp ? 896 : 472;
}

static void own_eqs(void)
{
    printf("== a sound with three EQs\n");
    enum { A = 5, B = 6, AFTER = 8 };
    stage_goto(0, 4); run(3000);
    press(3); run(1500);
    const song_t *s = stage_song();
    const tone_t *lt = lib_tone(s->part[0].tone);
    if (!lt) lt = lib_tone(lib.role[s->part[0].role]);
    tone_t t = *lt;
    const tone_t old = t;
    const master_eq_t kept = s_eq;
    uint16_t id;
    set_eq(&t.st, A, 6, 30, NULL);
    set_eq(&t.st, B, 5, 60, (uint8_t[]){ 20, 127, 1 });
    set_eq(&t.st, AFTER, 7, 90, (uint8_t[]){ 0, 100, 12 });
    CHECK(edit_send(t.id, &t, true) == ESP_OK, "three EQs"); run(1500);
    check_edit("three EQs", &t);
    char *js = stage_now();
    CHECK(js && strstr(js, s_fw81 ? "\"eqFits\":true" : "\"eqFits\":false"), "does the master EQ fit? %s", js);
    CHECK(js && strstr(js, s_fw81 ? "\"temp\":48," : "\"temp\":0,"), "the pedal's temperature: %s", js);
    free(js);
    const orl_state_t now = played(&t);
    if (s_fw81) {
        int m = -1;
        for (int b = 0; b < ORL_EQ_BLOCKS; b++) if (band_eq(&now, b) && b != A && b != B && b != AFTER && orl_fx_c(&now, b)[0]) m = b;
        CHECK(m >= 0 && !memcmp(s_live_eq[m], s_eq.ext, 32), "the master EQ plays too, in block %d", m);
        for (int k = 0; k < 3; k++) {
            const int b = (int[]){ A, B, AFTER }[k];
            CHECK(!memcmp(s_live_eq[b], orl_eq_bands(&t.st, b), 32), "block %d has its own bands", b);
        }
        int sel = s_selects, msgs = s_live_msgs;
        s_eq.ext[4] = 77;
        stage_master_set(&s_eq); run(200);
        check_edit("the master EQ beside them", &t);
        CHECK(s_live_msgs == msgs + 1 && s_selects == sel, "one message (%d), no restart", s_live_msgs - msgs);
        for (int k = 0; k < 3; k++) {                                       // one at a time: the others aren't touched
            const int b = (int[]){ A, B, AFTER }[k];
            t.st.b[ORL_ST_EQ_OWN + b * ORL_EQ_OWN + 7] = 99;
            msgs = s_live_msgs;
            CHECK(edit_send(t.id, &t, true) == ESP_OK, "its bands");
            check_edit("one EQ's bands", &t);
            CHECK(s_live_msgs == msgs + 1 && s_selects == sel, "one message for block %d (%d), no restart", b, s_live_msgs - msgs);
        }
        msgs = s_live_msgs;
        orl_eq_set_cut(&t.st, B, (uint8_t[]){ 50, 110, 2 });
        CHECK(edit_send(t.id, &t, true) == ESP_OK, "its cuts");
        check_edit("one EQ's cuts", &t);
        CHECK(s_live_msgs == msgs + 1 && s_selects == sel, "one message for the cuts (%d), no restart", s_live_msgs - msgs);
        const master_eq_t on = s_eq;                                        // off to compare: the sound's EQs stay
        stage_master_on(false); run(300);
        master_eq_level(&s_eq);
        check_edit("the master EQ off", &t);
        stage_master_on(true); run(300);
        s_eq = on;
        check_edit("the master EQ on again", &t);
        CHECK(s_selects == sel, "no restart for that");
    } else {
        const orl_state_t x = heard(&now);
        CHECK(!memcmp(orl_eq_bands(&x, A), orl_eq_bands(&x, B), 32) && !memcmp(orl_eq_bands(&x, A), orl_eq_bands(&x, AFTER), 32), "one set of bands");
    }
    // Kept: on disk each with its own whatever the pedal can play, and from its slot without anything to correct
    CHECK(stage_edit_keep(NULL, &id) == ESP_OK, "saved"); run(5000);
    char path[40];
    tone_t back;
    sprintf(path, "lib/t%03u", t.id);
    CHECK(store_read_tone(path, &back), "read back");
    for (int k = 0; k < 3; k++) {
        const int b = (int[]){ A, B, AFTER }[k];
        uint8_t c1[3], c2[3];
        orl_eq_cut(&back.st, b, c1), orl_eq_cut(&t.st, b, c2);
        CHECK(!memcmp(orl_eq_bands(&back.st, b), orl_eq_bands(&t.st, b), 32) && !memcmp(c1, c2, 3), "block %d kept on disk", b);
    }
    int sel = s_selects, msgs = s_live_msgs;
    press(4); run(800); press(3); run(800);
    check_edit("back from the other part", &t);
    CHECK(s_selects == sel + 2 && s_live_msgs == msgs, "from its slot, nothing to correct (%d messages)", s_live_msgs - msgs);
    js = stage_edit_get(t.id);
    const char *hex = js ? strstr(js, "\"st\":\"") : NULL;
    CHECK(hex && strcspn(hex + 6, "\"") == 2 * ORL_STATE_FULL, "the page gets all of it");
    free(js);
    CHECK(edit_send(t.id, &old, true) == ESP_OK && stage_edit_keep(NULL, &id) == ESP_OK, "as it was"); run(4000);
    check_edit("as it was", &old);
    struct stat f;
    CHECK(stat(path, &f) == 0 && f.st_size == file_size(&old) && store_read_tone(path, &back) && tone_key(&back, &back.st) == tone_key(&old, &old.st),
          "a sound without them is saved as older versions did");
    stage_edit_end(); run(1500);
    s_eq = kept;
    stage_master_set(&s_eq); run(3000);
    check_sound("without its own EQs");
}

// Two Dynamic EQs, each with its own bands. Pedal firmware 1.3.68 has one set for all, an older one no such effect.
static void own_dyneqs(void)
{
    printf("== a sound with two Dynamic EQs\n");
    enum { A = 5, B = 8 };
    stage_goto(0, 4); run(3000);
    press(3); run(1500);
    const song_t *s = stage_song();
    const tone_t *lt = lib_tone(s->part[0].tone);
    if (!lt) lt = lib_tone(lib.role[s->part[0].role]);
    static tone_t t, back, old;
    t = old = *lt;
    uint16_t id;
    uint8_t bands[2][32];
    for (int i = 0; i < 32; i++) bands[0][i] = (uint8_t)(20 + i), bands[1][i] = (uint8_t)(90 - i);
    for (int k = 0; k < 2; k++) {
        const int b = k ? B : A;
        memcpy(orl_fx(&t.st, b), (uint8_t[]){ 1, FX_EXT << 3, 127, 64, (uint8_t)(64 + k), 0 }, 6);
        orl_dyneq_set(&t.st, b, bands[k]);
    }
    orl_eq_tidy(&t.st);
    CHECK(edit_send(t.id, &t, true) == ESP_OK, "two Dynamic EQs"); run(1500);
    check_edit("two Dynamic EQs", &t);
    if (s_fw68) CHECK(!memcmp(s_live_dq[A], bands[0], 32) && !memcmp(s_live_dq[B], bands[s_fw73], 32), "each its own from 1.3.73 on");
    int sel = s_selects;
    for (int k = 0; k < 2; k++) {                                           // one message for each change, heard at once
        const int b = k ? B : A, msgs = s_live_msgs;
        t.st.b[ORL_ST_DYNEQ + b * ORL_DYNEQ_LEN + 3] = 12;
        CHECK(edit_send(t.id, &t, true) == ESP_OK, "a band");
        check_edit("a band of a Dynamic EQ", &t);
        const int due = k ? s_fw73 : s_fw68;
        CHECK(s_live_msgs == msgs + due && s_selects == sel, "%d messages for block %d, not %d, no restart", s_live_msgs - msgs, b, due);
    }
    const tone_t with = t;                                                  // another effect in the block, and the same again
    memcpy(orl_fx(&t.st, A), (uint8_t[]){ 1, FX_BOOST << 3, 64, 64, 64, 64 }, 6);
    orl_eq_tidy(&t.st);
    CHECK(!t.st.b[ORL_ST_DYNEQ + A * ORL_DYNEQ_LEN], "its bands went with it");
    CHECK(edit_send(t.id, &t, true) == ESP_OK, "another effect"); run(1500);
    check_edit("another effect instead", &t);
    memcpy(orl_fx(&t.st, A), orl_fx_c(&with.st, A), 6);                     // with the usual bands, not those it had
    CHECK(edit_send(t.id, &t, true) == ESP_OK, "a new Dynamic EQ"); run(1500);
    check_edit("a new Dynamic EQ", &t);
    t = with;
    CHECK(edit_send(t.id, &t, true) == ESP_OK, "undone"); run(1500);
    check_edit("undone", &t);

    CHECK(stage_edit_keep(NULL, &id) == ESP_OK, "saved"); run(5000);
    char path[40], *js;
    struct stat f;
    sprintf(path, "lib/t%03u", t.id);
    CHECK(store_read_tone(path, &back) && !memcmp(back.st.b + ORL_ST_DYNEQ, t.st.b + ORL_ST_DYNEQ, ORL_STATE_FULL - ORL_ST_DYNEQ), "kept on disk whatever the pedal can play");
    CHECK(stat(path, &f) == 0 && f.st_size == 1352 && file_size(&t) == 1352, "in the newest form (%ld)", (long)f.st_size);
    sel = s_selects;
    const int msgs = s_live_msgs;
    press(4); run(800);
    check_sound("a part without them");
    press(3); run(800);
    check_edit("back from the other part", &t);
    CHECK(s_selects == sel + 2 && s_live_msgs == msgs, "from its slot, nothing to correct (%d messages)", s_live_msgs - msgs);
    js = stage_edit_get(t.id);
    CHECK(js && strstr(js, "\"st\":\"") && strcspn(strstr(js, "\"st\":\"") + 6, "\"") == 2 * ORL_STATE_FULL, "the page gets all of it");
    free(js);
    CHECK(edit_send(t.id, &old, true) == ESP_OK && stage_edit_keep(NULL, &id) == ESP_OK, "as it was"); run(5000);
    check_edit("as it was", &old);
    CHECK(stat(path, &f) == 0 && f.st_size == file_size(&old), "in the oldest form (%ld)", (long)f.st_size);
    stage_edit_end(); run(1500);
    check_sound("without Dynamic EQs");
}

// The wideners, the Stereo Expander and the Attack Doubler: 1.4.18's. Off on an older pedal
static void wideners(void)
{
    printf("== the wideners\n");
    const song_t *s = stage_song();
    const tone_t *lt = lib_tone(s->part[0].tone);
    if (!lt) lt = lib_tone(lib.role[s->part[0].role]);
    tone_t t = *lt;
    static const struct { uint8_t b, fx[6]; } PUT[] = { { 2, { 1, FX_MOD1 << 3, 30, 52, 48, 24 } }, { 8, { 1, FX_MOD1 << 3 | 5, 127, 64, 64, 64 } },
        { 9, { 1, FX_EXT << 3 | 7, 22, 94, 0, 0 } }, { 11, { 1, FX_MOD1 << 3 | 7, 85, 0, 0, 0 } } };
    for (int k = 0; k < 4; k++) memcpy(orl_fx(&t.st, PUT[k].b), PUT[k].fx, 6);
    t.st.b[ORL_ST_TEMPO_DIV + 2] = t.st.b[ORL_ST_TEMPO_DIV + 11] = 3;              // the Expander has no speed to follow it
    CHECK(edit_send(t.id, &t, true) == ESP_OK, "wideners"); run(1500);
    check_edit("wideners", &t);
    for (int k = 1; k < 4; k++) {
        const uint8_t *now = orl_fx(&s_live, PUT[k].b);
        if (s_fw1419) CHECK(!memcmp(now, PUT[k].fx, 6) && !s_live.b[ORL_ST_TEMPO_DIV + PUT[k].b], "block %d plays it as set", PUT[k].b);
        else CHECK(!now[0] && !tone_widens(PUT[k].b, now[1]), "block %d is off", PUT[k].b);
    }
    CHECK(orl_fx(&s_live, 2)[1] == FX_MOD1 << 3 && orl_fx(&s_live, 2)[2] != 30, "the chorus beside them follows the tempo");
    stage_edit_end(); run(1500);
    check_sound("after the wideners");
}

// Pedal firmware 1.4.1's effects and settings. An older one plays the sound without them, and never hears of them.
static void new_effects(void)
{
    stage_view_t v;
    printf("== 1.4.1's effects and settings\n");
    stage_goto(0, 4); run(3000);
    press(3); run(1500);
    const song_t *s = stage_song();
    const tone_t *lt = lib_tone(s->part[0].tone);
    if (!lt) lt = lib_tone(lib.role[s->part[0].role]);
    tone_t t = *lt, back;
    const tone_t old = t;
    uint16_t id;
    char path[40], *js;
    struct stat f;
    sprintf(path, "lib/t%03u", t.id);
    memset(t.st.b + ORL_ST_FXX, 0, ORL_STATE_FULL - ORL_ST_FXX);
    memcpy(orl_fx(&t.st, 2), (uint8_t[]){ 1, FX_BOOST << 3 | 4, 56, 32, 72, 127 }, 6);          // Tape Cassette
    memcpy(orl_fx(&t.st, 8), (uint8_t[]){ 1, FX_EXT << 3 | 3, 110, 58, 48, 52 }, 6);             // Lo-Fi Delay
    memcpy(orl_fx(&t.st, 11), (uint8_t[]){ 1, FX_MOD2 << 3 | 6, 44, 100, 127, 0 }, 6);          // Pattern Slicer
    t.st.b[ORL_ST_TEMPO_DIV + 8] = 3, t.st.b[ORL_ST_TEMPO_DIV + 11] = 1;                       // at the song's tempo
    memcpy(t.st.b + ORL_ST_EXT_P + 2 * 4, (uint8_t[]){ 30, 2 }, 2);
    t.st.b[ORL_ST_EXT_P + 8 * 4] = 90, t.st.b[ORL_ST_OUT_VOL + 2] = 40;
    t.st.b[ORL_ST_FXX] = ORL_FXX_LOG_MIX;
    memcpy(t.st.b + ORL_ST_MTAP, (uint8_t[]){ 7, 2, 64, 0, 127, 64, 20, 64, 0, 0, 64, 90 }, 12);      // taps on the louder scale
    CHECK(edit_send(t.id, &t, true) == ESP_OK, "new effects"); run(1500);
    check_edit("new effects", &t);
    CHECK(s_live.b[ORL_ST_MTAP + 1] == (s_fw145 ? 2 : 0) && s_live.b[ORL_ST_MTAP + 6] == (s_fw145 ? 20 : 67), "taps at %d", s_live.b[ORL_ST_MTAP + 6]);
    for (int k = 0; k < 3; k++) {
        const int b = (int[]){ 2, 8, 11 }[k];
        const uint8_t *now = orl_fx(&s_live, b);
        if (s_fw141) CHECK(now[0] && now[1] == orl_fx(&t.st, b)[1], "block %d plays it", b);
        else CHECK(!now[0] && !tone_new_fx(b, now[1]), "block %d is off and unknown to the pedal", b);
    }
    stage_view(&v);
    const double at = orl_fx(&s_live, 8)[2] / 127., ms = 20 + 1480 * at * at, want = 300000. / v.bpm_x10;      // an eighth
    if (s_fw141) CHECK(fabs(ms - want) < 12, "the Lo-Fi Delay follows the tempo: %.0f ms, not %.0f", ms, want);
    int sel = s_selects, msgs = s_live_msgs;
    for (int k = 0; k < 4; k++) {                                           // one message for each change, heard at once
        t.st.b[(int[]){ ORL_ST_FXX, ORL_ST_LOOP_PRE, ORL_ST_OUT_VOL + 8, ORL_ST_EXT_P + 8 * 4 + 1 }[k]] ^= 1;
        CHECK(edit_send(t.id, &t, true) == ESP_OK, "a setting");
        check_edit("a setting of 1.4.1", &t);
        CHECK(s_selects == sel && s_live_msgs == msgs + (s_fw141 ? k + 1 : 0), "one message (%d), no restart", s_live_msgs - msgs);
    }
    CHECK(stage_edit_keep(NULL, &id) == ESP_OK, "saved"); run(5000);
    CHECK(store_read_tone(path, &back) && !memcmp(back.st.b + ORL_ST_FXX, t.st.b + ORL_ST_FXX, ORL_STATE_FULL - ORL_ST_FXX)
          && orl_fx(&back.st, 8)[1] == (FX_EXT << 3 | 3), "kept on disk whatever the pedal can play");
    sel = s_selects, msgs = s_live_msgs;
    press(4); run(800);
    check_sound("a part without them: nothing left over");
    press(3); run(800);
    check_edit("back from the other part", &t);
    CHECK(s_selects == sel + 2 && s_live_msgs == msgs, "from its slot, nothing to correct (%d messages)", s_live_msgs - msgs);
    js = stage_edit_get(t.id);
    CHECK(js && strstr(js, "\"st\":\"") && strcspn(strstr(js, "\"st\":\"") + 6, "\"") == 2 * ORL_STATE_FULL, "the page gets all of it");
    free(js);
    tone_t bad = t;
    for (int b = 0; b < 3; b++) orl_fx(&bad.st, b)[1] = FX_EXT << 3 | 1;
    CHECK(edit_send(t.id, &bad, true) == ESP_ERR_INVALID_ARG, "three Galactics");
    CHECK(edit_send(t.id, &old, true) == ESP_OK && stage_edit_keep(NULL, &id) == ESP_OK, "as it was"); run(5000);
    check_edit("as it was", &old);
    CHECK(stat(path, &f) == 0 && store_read_tone(path, &back) && tone_key(&back, &back.st) == tone_key(&old, &old.st), "as it was on disk");
    CHECK(f.st_size == file_size(&old), "in the oldest form (%ld)", (long)f.st_size);
    stage_edit_end(); run(1500);
    check_sound("without 1.4.1's effects");
}

// The beat clock: the pedal keeps a tremolo on its division itself, and a button says where beat one is
static void beat_clock(void)
{
    printf("== beat one\n");
    CHECK(stage_one_late(0) == 50 && stage_one_late(-60) == 0, "late by itself");
    stage_goto(0, 4); run(3000);
    press(3); run(1500);
    stage_lock();
    song_t *s = stage_song();
    const song_t was = *s;
    song_buttons(s, s->button);
    s->own_buttons = true;
    s->button[1] = (btn_t){ BTN_ONE, 0 };
    stage_edited();
    stage_unlock();
    run(300);
    const tone_t *lt = lib_tone(s->part[0].tone);
    if (!lt) lt = lib_tone(lib.role[s->part[0].role]);
    tone_t t = *lt;
    const tone_t old = t;
    uint16_t id;
    stage_view_t v;
    stage_view(&v);
    CHECK(!strcmp(v.box[1].label, "BEAT 1") && v.box[1].dim == !s_beat_fw && !v.box[1].on, "its button: %s", v.box[1].sub);
    memcpy(orl_fx(&t.st, 11), (uint8_t[]){ 1, FX_MOD2 << 3 | 3, 44, 120, 127, 0 }, 6);          // Optical Tremolo, on eighths
    t.st.b[ORL_ST_TEMPO_DIV + 11] = 3;
    CHECK(edit_send(t.id, &t, true) == ESP_OK && stage_edit_keep(NULL, &id) == ESP_OK, "a tremolo"); run(5000);
    stage_edit_end(); run(1500);
    check_sound("a tremolo on the tempo");
    const uint8_t *live = s_live.b + ORL_ST_TEMPO_DIV;
    CHECK(live[11] == (s_beat_fw ? 3 : 0), "the pedal follows the tempo: %d", live[11]);
    if (s_beat_fw) CHECK(s_fw_bpm == s->bpm_x10 && s_fw_one == -1, "at %d, one %d", s_fw_bpm, s_fw_one);
    shot("30_beat_one");
    press(1); run(100);
    stage_view(&v);
    CHECK(v.box[1].on == s_beat_fw && s_fw_one == (s_beat_fw ? 1 : -1), "set: %d", s_fw_one);
    if (!s_beat_fw) CHECK(strstr(v.note, "Beat 1 needs"), "says why not: %s", v.note);
    press(4); run(800); press(3); run(800);                                 // it stays through part changes
    check_sound("back on the tremolo's part");
    CHECK(live[11] == (s_beat_fw ? 3 : 0) && s_fw_one == (s_beat_fw ? 1 : -1), "still on the one");
    const int sel = s_selects;
    CHECK(stage_tempo(1000) == ESP_OK, "another tempo"); run(300);
    CHECK(live[11] == (s_beat_fw ? 3 : 0) && s_selects == sel, "followed without a restart");
    if (s_beat_fw) CHECK(s_fw_bpm == 1000 && s_fw_one == 1, "the pedal was told: %d", s_fw_bpm);
    stage_tempo(0); run(300);
    t.st.b[ORL_ST_TEMPO_DIV + 11] = 1;                                      // quarters, then by hand, while it plays
    CHECK(edit_send(t.id, &t, true) == ESP_OK, "quarters"); run(300);
    check_edit("quarters", &t);
    CHECK(live[11] == (s_beat_fw ? 1 : 0) && s_selects == sel, "changed live");
    t.st.b[ORL_ST_TEMPO_DIV + 11] = 0, orl_fx(&t.st, 11)[2] = 70;
    CHECK(edit_send(t.id, &t, true) == ESP_OK, "by hand"); run(300);
    check_edit("by hand", &t);
    CHECK(live[11] == 0 && orl_fx(&s_live, 11)[2] == 70 && s_selects == sel, "its own speed again");
    stage_edit_end(); run(2500);
    {                                                                       // taps on the quarters: averaged
        const int q = 600000 / s->bpm_x10, was_one = LV_MAX(s_fw_one, 0);
        const int64_t t0 = esp_timer_get_time() + 100000;
        static const int OFF[4] = { 0, 60, -20, 40 };                       // ms late: 20 on average
        for (int i = 0; i < 4; i++) {
            run((int)((t0 - esp_timer_get_time()) / 1000) + i * q + OFF[i]);
            stage_button(1, true); stage_button(1, false);
        }
        CHECK(s_fw_one == (s_beat_fw ? was_one + 1 : -1), "the first tap at once, the others wait: %d", s_fw_one);
        stage_view(&v);
        if (s_beat_fw) CHECK(!strcmp(v.box[1].sub, "4 taps"), "says so: %s", v.box[1].sub);
        shot("31_beat_taps");
        run(2 * q);
        const double late = (s_fw_one_at - t0) / 1000. - 4 * 600000. / s->bpm_x10;
        if (s_beat_fw) CHECK(s_fw_one == was_one + 2 && late > 8 && late < 40, "the next one: %d, %.0f ms after the beat", s_fw_one, late);
        run(3 * q);
        stage_button(1, true); stage_button(1, false); run(q + q / 2);      // after a pause: at once again, as a lone press
        if (s_beat_fw) CHECK(s_fw_one == was_one + 3, "a lone press: %d", s_fw_one);
        stage_button(1, true); stage_button(1, false); run(30);             // between the beats: a correction, at once
        if (s_beat_fw) CHECK(s_fw_one == was_one + 4, "off the beat: %d", s_fw_one);
        run(q - 30);
        if (s_beat_fw) {                                                    // later than the press, as the player likes it
            run(3 * q);
            stage_lock(); const int x = s_fw_one; stage_unlock();
            CHECK(stage_one_late(60) == 60, "60 ms"); run(5 * q);
            CHECK(s_fw_one == x + 1, "moved at the next bar");
            const int64_t t = esp_timer_get_time();
            stage_button(1, true); stage_button(1, false);
            CHECK(s_fw_one == x + 1, "not yet"); run(300);
            const double ms = (s_fw_one_at - t) / 1000.;
            CHECK(s_fw_one == x + 2 && ms >= 59 && ms < 85, "a press: %.0f ms later", ms);
            stage_view(&v);
            CHECK(!strcmp(v.box[1].sub, "set, +60 ms"), "says so: %s", v.box[1].sub);
            shot("32_beat_late"); tap_on("Edit"); tap_on("BEAT 1"); run(100);
            tap_on("Later"); tap_on("Later"); tap_on("Earlier"); shot("33_beat_later");
            lv_obj_t *b = lv_obj_get_parent(find_text(lv_scr_act(), "Later"));       // the heading is above it
            const char *now = lv_label_get_text(lv_obj_get_child(lv_obj_get_parent(b), (int)lv_obj_get_index(b) - 1));
            CHECK(strstr(now, "70 ms after beat 1") && stage_one_late(0) == 70, "on the screen: %s", now);
            char *js = stage_now();
            CHECK(js && strstr(js, "\"oneLate\":70,"), "the web page is told: %s", js);
            free(js);
            CHECK(s_fw_one <= x + 3, "one correction at most: %d", s_fw_one - x);
            tap_on("Close"); tap_on("Done");
            CHECK(stage_one_late(1000) == ONE_LATE_MAX && stage_one_late(-1000) == 0, "its limits");
            run(5 * q);
            stage_button(1, true); stage_button(1, false); run(q);
        }
        stage_button(1, true); stage_button(1, false);                      // its average would come during the next song
    }
    stage_step(1); run(1500);
    CHECK(s_fw_one == -1, "a new song starts without it: %d", s_fw_one);
    const song_t *next = stage_song();
    if (next && s_beat_fw) CHECK(s_fw_bpm == next->bpm_x10, "at its tempo: %d", s_fw_bpm);
    stage_step(-1); run(1500);
    CHECK(edit_send(t.id, &old, true) == ESP_OK && stage_edit_keep(NULL, &id) == ESP_OK, "as it was"); run(3000);
    stage_edit_end();
    stage_lock();
    *stage_song() = was;
    stage_edited();
    stage_unlock();
    run(1500);
    check_sound("after beat one");
}

static int s_part_box(int part);

// A part that cuts the tails: the pedal's Trails off for the change to it, on again for the next
static void cut_tails(void)
{
    printf("== cut tails\n");
    stage_goto(0, 4); run(3000);
    press(s_part_box(0)); run(1500);
    CHECK(s_trails == 1 && s_trails_sel == 1, "tails ring on as before: %d %d", s_trails, s_trails_sel);
    stage_lock();
    song_t *s = stage_song();
    const song_t was = *s;
    CHECK(s->parts > 1, "two parts");
    s->part[1].cut = true;
    stage_edited();
    stage_unlock();
    run(300);
    char *js = store_songs_json();
    CHECK(js && strstr(js, "\"cut\":true"), "kept in the file");
    free(js);
    int sel = s_selects;
    press(s_part_box(1)); run(1500);
    CHECK(s_selects > sel && s_trails_sel == 0, "cut at the change: %d", s_trails_sel);
    sel = s_selects;
    press(s_part_box(0)); run(1500);
    CHECK(s_selects > sel && s_trails_sel == 1, "ringing again: %d", s_trails_sel);
    stage_lock();
    *stage_song() = was;
    stage_edited();
    stage_unlock();
    run(1500);
    check_sound("after cut tails");
}

static bool now_says(const char *what);
// The web page puts the parts of the song that plays in another order: nothing is loaded again
static void swap_parts(int part, const char *moved, int at)
{
    char *all = stage_library(), say[16];
    cJSON *root = cJSON_Parse(all), *l = cJSON_GetObjectItem(root, "lib"), *o;
    uint32_t rev = (uint32_t)cJSON_GetObjectItem(root, "rev")->valueint;
    free(all);
    cJSON_ArrayForEach(o, cJSON_GetObjectItem(l, "songs")) {
        cJSON *parts = cJSON_GetObjectItem(o, "parts");
        if (cJSON_GetObjectItem(o, "id")->valueint == stage_song()->id) cJSON_AddItemToArray(parts, cJSON_DetachItemFromArray(parts, part));
    }
    char *out = cJSON_PrintUnformatted(l);
    const int sel = s_selects;
    CHECK(stage_library_set(out, &rev, moved) == ESP_OK, "taken");
    free(out);
    cJSON_Delete(root);
    run(1500);
    snprintf(say, sizeof(say), "\"part\":%d,", at);
    CHECK(now_says(say) && s_selects == sel, "%s: the part goes on at place %d, %d changes of preset", moved, at, s_selects - sel);
    check_sound("after moving parts");
}
static void moved_parts(void)
{
    printf("== moved parts\n");
    stage_goto(0, 4); run(3000);
    const song_t was = *stage_song();
    CHECK(was.parts > 1, "two parts");
    char there[24], back[40];
    press(s_part_box(1)); run(1500);
    int n = snprintf(there, sizeof(there), "%d.", was.id);
    for (int i = 1; i <= was.parts; i++) there[n++] = (char)('0' + i % was.parts);
    there[n] = 0;
    swap_parts(0, there, 0);                             // the first goes last
    CHECK(!strcmp(stage_song()->part[0].name, was.part[1].name), "moved: %s", stage_song()->part[0].name);
    for (int k = 1; k < was.parts; k++) {                // round until it is as it was
        snprintf(back, sizeof(back), "999.10,x,%s", there);              // what makes no sense is passed over
        swap_parts(0, back, was.parts - k);
    }
    CHECK(!strcmp(stage_song()->part[1].name, was.part[1].name), "as it was: %s", stage_song()->part[1].name);
}

static bool now_says(const char *what)
{
    char *js = stage_now();
    const bool yes = js && strstr(js, what);
    free(js);
    return yes;
}

// The pedal's output limiter: its own until set here, then ours on every pedal that connects
static void limiter(bool second)
{
    printf("== limiter\n");
    const orl_params_t *p = &s_status.params;
    if (second) {
        CHECK(p->limiter && p->ceiling == 97 && now_says("\"limiter\":[1,97]"), "kept over a restart: %d %d", p->limiter, p->ceiling);
        return;
    }
    CHECK(!s_lim_msgs && now_says("\"limiter\":[0,117]"), "the pedal's own, not touched: %d", s_lim_msgs);
    stage_limiter_set(true, 97); run(300);
    CHECK(p->limiter && p->ceiling == 97 && s_lim_msgs == 2 && now_says("\"limiter\":[1,97]"), "set: %d %d, %d", p->limiter, p->ceiling, s_lim_msgs);
    stage_limiter_set(true, 97); run(4000);
    uint8_t kept[2] = { 0 };
    CHECK(nvs_get_blob(1, "limiter", kept, &(size_t){ 2 }) == ESP_OK && kept[0] == 1 && kept[1] == 97, "saved: %d %d", kept[0], kept[1]);
    CHECK(s_lim_msgs == 2, "sent once: %d", s_lim_msgs);
    unplug(); run(500);
    CHECK(now_says("\"limiter\":[1,97]"), "known without a pedal");
    plug(); run(4000);
    CHECK(p->limiter && p->ceiling == 97 && s_lim_msgs == 4, "again after a reconnect: %d %d, %d", p->limiter, p->ceiling, s_lim_msgs);
    check_sound("after the limiter");
}

// The pedal's audio mode: its own until chosen here, then ours on every pedal that connects and can
static void latency(bool second)
{
    printf("== latency\n");
    if (second) {
        CHECK(!s_mode_msgs && now_says("\"mode\":[1,-1]"), "kept over a restart, and nothing sent to a pedal without it: %d", s_mode_msgs);
        return;
    }
    CHECK(!s_mode_msgs && now_says(s_fw1420 ? "\"mode\":[-1,0]" : "\"mode\":[-1,-1]"), "the pedal's own, not touched: %d", s_mode_msgs);
    tap_on("Menu"); tap_on("Latency"); run(100);
    shot("18g_latency");
    if (!s_fw1420) {
        CHECK(heading(ui_open(), "works one way only") && heading(ui_open(), "The web page can") && !find_text(ui_open(), "High Headroom"), "nothing to choose");
        tap_on("Close"); run(100);
        return;
    }
    CHECK(heading(ui_open(), "The quickest") && heading(ui_open(), "Less CPU") && heading(ui_open(), "For every sound"), "what they are");
    s_mode_busy = 1;                                     // it is changing to another preset
    tap_on("High Headroom"); run(300);
    CHECK(!s_high && s_mode_msgs == 1 && now_says("\"mode\":[1,0]"), "not at once: %d", s_mode_msgs);
    run(600);
    CHECK(s_high && s_mode_msgs == 2 && now_says("\"mode\":[1,1]"), "but then: %d", s_mode_msgs);
    shot("18h_latency_high");
    stage_mode_set(true); run(4000);
    uint8_t kept = 0;
    CHECK(nvs_get_blob(1, "mode", &kept, &(size_t){ 1 }) == ESP_OK && kept == 1, "saved: %d", kept);
    CHECK(s_mode_msgs == 2, "sent once: %d", s_mode_msgs);
    tap_on("Close"); run(100);
    unplug(); run(500);
    CHECK(now_says("\"mode\":[1,-1]"), "known without a pedal");
    plug(); run(4000);
    CHECK(s_high && s_mode_msgs == 3, "again after a reconnect: %d", s_mode_msgs);
    check_sound("after the reconnect");
    s_mode_busy = 100;                                   // never
    stage_mode_set(false); run(6500);
    CHECK(s_high && s_mode_msgs == 13 && now_says("\"mode\":[0,1]") && now_says("didn't change its latency"), "it gives up and says so: %d", s_mode_msgs);
    s_mode_busy = 0;
    stage_mode_set(false); run(300);
    CHECK(!s_high && s_mode_msgs == 14 && now_says("\"mode\":[0,0]"), "back: %d", s_mode_msgs);
    check_sound("after the latency");
}

// The guitar's level into every sound: the pedal's own until set here, then ours on every pedal that connects
static void input_level(bool second)
{
    printf("== input level\n");
    const orl_params_t *p = &s_status.params;
    if (second) {
        CHECK(p->trim == 77 && now_says("\"trim\":77"), "kept over a restart: %d", p->trim);
        return;
    }
    CHECK(!s_trim_msgs && now_says("\"trim\":64"), "the pedal's own, not touched: %d", s_trim_msgs);
    WaitForSingleObject(s_pm, INFINITE); s_status.params.trim = 60; ReleaseSemaphore(s_pm, 1, 0);
    run(300);
    CHECK(!s_trim_msgs && now_says("\"trim\":60"), "whatever that is: %d", s_trim_msgs);
    unplug(); run(300);
    CHECK(now_says("\"trim\":null"), "not known without a pedal");
    tap_on("Menu"); tap_on("Input level"); run(100);
    CHECK(find_text(ui_open(), "Connect the pedal"), "nor on the screen");
    drag(169, 400, 600);
    CHECK(now_says("\"trim\":null"), "it can't be set then");
    plug(); run(4000);
    CHECK(find_text(ui_open(), "Play as hard") && find_text(ui_open(), "0.0 dB"), "there it is");
    shot("18c_input");
    drag(169, 30 + 740 * 64 / 127, 30 + 740 * 90 / 127); run(300);
    CHECK(abs(p->trim - 90) < 5 && s_trim_msgs, "set by hand: %d", p->trim);
    char want[40];
    sprintf(want, "\"trim\":%d", p->trim);
    CHECK(now_says(want), "the page knows");
    tap_on("0 dB"); run(300);                            // the topmost with that text: the button
    CHECK(p->trim == 64 && find_text(ui_open(), "Play as hard"), "0 dB: %d", p->trim);
    stage_trim_set(77); run(300);                        // 3.1 dB, from the web page
    CHECK(p->trim == 77 && find_text(ui_open(), "+3.1 dB"), "it follows the page: %d", p->trim);
    s_guitar = 107; run(300);
    CHECK(find_text(ui_open(), "Peak  -10.0 dB") && find_text(ui_open(), "Below 0 dB: good") && find_text(ui_open(), "reaches -13.1 dB"), "a level");
    shot("18d_input_good");
    s_guitar = 127; run(200); s_guitar = 80; run(600);
    CHECK(find_text(ui_open(), "Peak  0.0 dB or more") && find_text(ui_open(), "Too loud with this setting"), "the highest stays");
    shot("18e_input_loud");
    tap_on("Clear the peak"); run(600);
    CHECK(find_text(ui_open(), "Peak  -23.5 dB"), "from here on");
    WaitForSingleObject(s_pm, INFINITE); s_status.params.trim = 32; ReleaseSemaphore(s_pm, 1, 0);          // a knob on the pedal
    s_guitar = 119; run(800);
    CHECK(now_says("\"trim\":32") && p->trim == 32 && find_text(ui_open(), "-7.5 dB") && find_text(ui_open(), "overloads the pedal's input"), "the pedal's knob: %d", p->trim);
    shot("18f_input_over");
    s_guitar = 0;
    tap_on("Close"); run(100);
    stage_trim_set(77); run(4000);
    uint8_t kept = 0;
    CHECK(nvs_get_blob(1, "trim", &kept, &(size_t){ 1 }) == ESP_OK && kept == 77, "saved: %d", kept);
    const int sent = s_trim_msgs;
    run(500);
    CHECK(s_trim_msgs == sent, "sent once");
    unplug(); run(500);
    CHECK(now_says("\"trim\":77"), "known without a pedal now");
    plug(); run(4000);
    CHECK(p->trim == 77 && s_trim_msgs == sent + 1, "again after a reconnect: %d, %d", p->trim, s_trim_msgs - sent);
    check_sound("after the input level");
}

// The tempo a sound is usually played at: kept with it, heard only while it is edited by itself
static void pedal_at(int mv) { stage_pedals((const uint16_t[]){ (uint16_t)mv, 700 }); run(20); }

static void pedals_in_a_sound(void)
{
    printf("== expression pedals in a sound\n");
    stage_goto(0, 4); run(3000);
    press(3); run(1500);
    const song_t *s = stage_song();
    const tone_t *lt = lib_tone(s->part[0].tone);
    if (!lt) lt = lib_tone(lib.role[s->part[0].role]);
    tone_t t = *lt, back;
    const tone_t old = t;
    uint16_t id;
    char path[40], *js;
    sprintf(path, "lib/t%03u", t.id);
    pedal_at(300);
    CHECK(!(s_ped_watch & PEDALS_STAGE), "not read while no sound uses one");
    check_sound("a sound without pedals ignores them");
    orl_fx(&t.st, 3)[2 + 1] = 90;
    orl_fx(&t.st, 5)[0] = 1, orl_fx(&t.st, 5)[1] = FX_FILTER << 3 | 2, orl_fx(&t.st, 5)[2] = 40;

    s_exp_a = EXP_WAH;
    pedal_at(300);
    CHECK(edit_send(t.id, &t, true) == ESP_OK, "wah"); run(1500);
    CHECK(s_ped_watch & PEDALS_STAGE, "now they are read");
    CHECK(orl_fx(&s_live, 5)[2] == 0, "starts where the pedal is, not at %d", orl_fx(&s_live, 5)[2]);
    int msgs = s_param_msgs, sel = s_selects, steps = 0, last = 0;
    for (int mv = 270; mv <= 2990; mv += 10) {
        pedal_at(mv);
        const int p = orl_fx(&s_live, 5)[2];
        CHECK(p >= last && p - last <= 2, "smooth: %d after %d", p, last);
        steps += p != last, last = p;
    }
    CHECK(last == 127 && steps > 100, "the whole way: %d, %d steps", last, steps);
    CHECK(s_param_msgs - msgs == steps && s_selects == sel, "one message a step: %d for %d", s_param_msgs - msgs, steps);
    CHECK(orl_fx(&s_live, 3)[3] == 90, "the volume stays");
    pedal_at(1600);
    msgs = s_param_msgs;
    for (int i = 0; i < 50; i++) pedal_at(1600 + (i * 7 % 13) - 6);
    CHECK(s_param_msgs == msgs, "still foot, no messages: %d", s_param_msgs - msgs);
    orl_fx(&t.st, 5)[0] = 0;                                     // off, as a button does: the position goes on
    CHECK(edit_send(t.id, &t, true) == ESP_OK, "off"); run(200);
    pedal_at(2990);
    CHECK(orl_fx(&s_live, 5)[0] == 0 && orl_fx(&s_live, 5)[2] == 127, "off, and at %d", orl_fx(&s_live, 5)[2]);
    for (int i = 0; i < 3; i++) pedal_at(0);
    CHECK(orl_fx(&s_live, 5)[2] == 127, "a crackle isn't unplugged");
    for (int i = 0; i < 4; i++) pedal_at(0);
    CHECK(orl_fx(&s_live, 5)[2] == 40, "unplugged: the sound's own, not %d", orl_fx(&s_live, 5)[2]);
    check_edit("unplugged", &t);

    t.st.b[ORL_ST_SPLIT] = 0;                                    // one path: the amps' Output
    s_exp_a = EXP_VOLUME;
    pedal_at(2990);
    CHECK(edit_send(t.id, &t, true) == ESP_OK, "volume"); run(300);
    CHECK(orl_fx(&s_live, 3)[3] == 90 && orl_fx(&s_live, 5)[2] == 40, "toe down: the sound's own");
    check_edit("toe down", &t);
    pedal_at(270);
    CHECK(orl_fx(&s_live, 3)[3] == 0 && orl_fx(&s_live, 4)[3] == 0, "heel down: silent, both amps");
    orl_fx(&t.st, 3)[2 + 1] = 80;                                // turned in the editor meanwhile
    CHECK(edit_send(t.id, &t, true) == ESP_OK, "Output"); run(200);
    CHECK(orl_fx(&s_live, 3)[3] == 0, "still silent");
    CHECK(stage_edit_keep(NULL, &id) == ESP_OK, "saved"); run(5000);
    CHECK(store_read_tone(path, &back) && back.exp[0] == EXP_VOLUME && orl_fx(&back.st, 3)[3] == 80, "on disk with its level, not the pedal's: %d", orl_fx(&back.st, 3)[3]);
    js = stage_edit_get(t.id);
    CHECK(js && strstr(js, "\"exp\":[1,0]"), "the page gets it");
    free(js);

    orl_state_t one = t.st;                                      // two paths: the mixer's levels, both at once
    const uint8_t *level = s_live.b + ORL_ST_SPLIT + 3;
    t.st.b[ORL_ST_SPLIT] = 1, t.st.b[ORL_ST_SPLIT + 3] = 96, t.st.b[ORL_ST_SPLIT + 4] = 48;
    for (int b = 0; b < ORL_BLOCKS; b++) t.st.b[ORL_ST_LANES + b] = b == 3 ? 1 : b == 4 ? 2 : b < 3 ? 0 : 3;
    pedal_at(270);
    CHECK(edit_send(t.id, &t, true) == ESP_OK, "two paths"); run(1500);
    CHECK(!level[0] && !level[1] && orl_fx(&s_live, 3)[3] == 80, "heel down: both levels, not the amp: %d %d %d", level[0], level[1], orl_fx(&s_live, 3)[3]);
    int split = s_split_msgs, was = 0;
    steps = 0, msgs = s_param_msgs;
    for (int mv = 270; mv <= 2990; mv += 10) {
        pedal_at(mv);
        CHECK(level[0] >= was && level[0] - was <= 4 && abs(level[0] - 2 * level[1]) <= 1, "smooth, in balance: %d %d after %d", level[0], level[1], was);
        steps += level[0] != was, was = level[0];
    }
    CHECK(level[0] == 96 && level[1] == 48 && steps > 50, "toe down: the sound's own: %d %d, %d steps", level[0], level[1], steps);
    CHECK(s_param_msgs == msgs && s_split_msgs - split <= 2 * steps, "one message a step: %d for %d", s_split_msgs - split, steps);
    check_edit("two paths, toe down", &t);
    pedal_at(270);
    split = s_split_msgs;                                        // a quick foot, read every 10 ms: a message every 20
    int64_t began = esp_timer_get_time();
    for (int i = 0; i <= 60; i++) stage_pedals((const uint16_t[]){ (uint16_t)(270 + i * 45), 700 }), run(10);
    int most = (int)((esp_timer_get_time() - began) / 18000) + 1;
    CHECK(s_split_msgs - split > 10 && s_split_msgs - split <= most, "%d messages, %d at most", s_split_msgs - split, most);
    for (int i = 0; i < 3; i++) stage_pedals((const uint16_t[]){ 2970, 700 }), run(10);
    CHECK(level[0] == 96 && level[1] == 48, "and it gets where the foot stops: %d %d", level[0], level[1]);
    pedal_at(270);
    split = s_split_msgs;
    t.st.b[ORL_ST_SPLIT + 3] = 90;                               // turned in the editor with the heel down: never heard
    CHECK(edit_send(t.id, &t, true) == ESP_OK, "level A"); run(200);
    CHECK(!level[0] && !level[1] && s_split_msgs == split, "still silent, nothing sent");
    pedal_at(2990);
    CHECK(level[0] == 90, "its new level: %d", level[0]);
    pedal_at(270);
    stage_pedals(NULL); run(20);
    CHECK(level[0] == 90 && level[1] == 48, "without the ADS1115: its own");
    pedal_at(270);
    t.st = one;
    CHECK(edit_send(t.id, &t, true) == ESP_OK, "one path again"); run(1500);
    CHECK(orl_fx(&s_live, 3)[3] == 0, "the amp again: %d", orl_fx(&s_live, 3)[3]);
    stage_edit_end(); run(300);
    press(4); run(800);
    check_sound("a part whose sound has no pedal");
    press(3); run(800);
    CHECK(orl_fx(&s_live, 3)[3] == 0, "back in the swell with the heel down: silent, not %d", orl_fx(&s_live, 3)[3]);
    pedal_at(2990);
    check_sound("the swell with the toe down");
    stage_pedals(NULL); run(20);
    check_sound("without the ADS1115");

    s_exp_a = -1;                                                // a page from before 3.35 doesn't take it away
    CHECK(edit_send(t.id, &t, true) == ESP_OK && stage_edit_keep(NULL, &id) == ESP_OK, "saved by an older page"); run(5000);
    CHECK(store_read_tone(path, &back) && back.exp[0] == EXP_VOLUME, "still there");
    s_exp_a = 9;                                                 // nonsense: nothing
    CHECK(edit_send(t.id, &old, true) == ESP_OK && stage_edit_keep(NULL, &id) == ESP_OK, "as it was"); run(5000);
    CHECK(store_read_tone(path, &back) && !back.exp[0] && tone_key(&back, &back.st) == tone_key(&old, &old.st), "as it was on disk");
    s_exp_a = -1;
    stage_edit_end(); run(1500);
    CHECK(!(s_ped_watch & PEDALS_STAGE), "nobody needs them any more");
    check_sound("after the pedals");
}

static void both_at(int mv, int ms) { stage_pedals((const uint16_t[]){ (uint16_t)mv, (uint16_t)mv }); run(ms); }
static void moves_in_a_sound(void)       // any slider of any block, several on one pedal
{
    printf("== several controls on an expression pedal\n");
    enum { TAPS4 = 9 << 3 | 6, HALL = 10 << 3 | 5, PARAM = FX_EQ << 3 | 6, DYN = FX_EXT << 3 };
    stage_goto(0, 4); run(3000);
    press(3); run(1500);
    const song_t *s = stage_song();
    const tone_t *lt = lib_tone(s->part[0].tone);
    if (!lt) lt = lib_tone(lib.role[s->part[0].role]);
    tone_t t = *lt, back;
    const tone_t old = t;
    uint16_t id;
    char path[40], *js;
    sprintf(path, "lib/t%03u", t.id);
    static const struct { uint8_t b, model; } FX[] = { { 5, TAPS4 }, { 6, HALL }, { 7, FX_BOOST << 3 | 0 } };
    for (int i = 0; i < 3; i++) orl_fx(&t.st, FX[i].b)[0] = 1, orl_fx(&t.st, FX[i].b)[1] = FX[i].model, memset(orl_fx(&t.st, FX[i].b) + 2, 50, 4);
    if (s_fw73) orl_fx(&t.st, 7)[1] = DYN;
    set_eq(&t.st, 8, 6, 60, s_fw68 ? (uint8_t[]){ 10, 120, 1 } : NULL);
    t.st.b[ORL_ST_SPLIT] = 1;
    for (int b = 0; b < ORL_BLOCKS; b++) t.st.b[ORL_ST_LANES + b] = b == 3 ? 1 : b == 4 ? 2 : b < 3 ? 0 : 3;
    orl_eq_tidy(&t.st);

    // Two on one pedal, one of them the other way round
    s_mv = true;
    t.move[0] = (tone_move_t){ 1, 5, TAPS4, TWEAK_P0 + 2, 0, 100 };
    t.move[5] = (tone_move_t){ 1, 6, HALL, TWEAK_P0 + 2, 110, 20 };
    both_at(270, 20);
    CHECK(edit_send(t.id, &t, true) == ESP_OK, "two moves"); run(1500);
    CHECK(s_ped_watch & PEDALS_STAGE, "the pedals are read");
    CHECK(orl_fx(&s_live, 5)[4] == 0 && orl_fx(&s_live, 6)[4] == 110, "start where the pedal is: %d %d", orl_fx(&s_live, 5)[4], orl_fx(&s_live, 6)[4]);
    int last = 0, late = 110, sel = s_selects;
    for (int mv = 270; mv <= 2990; mv += 10) {
        const int msgs = s_param_msgs;
        both_at(mv, 10);
        const int a = orl_fx(&s_live, 5)[4], b = orl_fx(&s_live, 6)[4];
        CHECK(a >= last && a - last <= 2 && b <= late && late - b <= 2, "smooth: %d after %d, %d after %d", a, last, b, late);
        CHECK(s_param_msgs - msgs <= 2, "%d messages for a reading", s_param_msgs - msgs);
        last = a, late = b;
    }
    CHECK(last == 100 && late == 20 && s_selects == sel, "the whole way: %d %d", last, late);

    // Everything there is, as far as this pedal can
    int n = 0;
    memset(t.move, 0, sizeof(t.move));
#define MOVE(...) t.move[n++] = (tone_move_t){ __VA_ARGS__ }
    MOVE(1, 5, TAPS4, TWEAK_P0 + 2, 0, 100);
    MOVE(1, 5, TAPS4, TWEAK_OWN + 11, 20, 120);                  // the second tap's level
    MOVE(1, 5, TAPS4, TWEAK_LOW, 0, 60);
    MOVE(1, 6, HALL, TWEAK_P0 + 2, 110, 20);
    MOVE(2, TWEAK_MIX, 0, TWEAK_BLEND, 20, 110);
    MOVE(2, 3, t.st.b[ORL_ST_FX + 3 * 6 + 1], TWEAK_P0, 30, 90);  // an amp's input
    if (s_fw141) MOVE(1, 6, HALL, TWEAK_EXT, 0, 90);
    if (s_fw141) MOVE(1, 6, HALL, TWEAK_VOL, 0, 64);
    if (s_fw68) MOVE(2, 8, PARAM, TWEAK_CUT_LOW, 0, 50);
    if (s_fw81) MOVE(1, 8, PARAM, TWEAK_OWN + 4, 30, 100);
    if (s_fw73) MOVE(2, 7, DYN, TWEAK_OWN + 2, 40, 90);
#undef MOVE
    CHECK(edit_send(t.id, &t, true) == ESP_OK, "%d moves", n); run(1500);
    for (int k = 0; k < 4; k++) {
        const int at[] = { 127, 0, 64, 127 }, from = k ? at[k - 1] : 127, mv = 300 + at[k] * 2600 / 127;
        for (int i = 1; i <= 40; i++) both_at(300 + (from + (at[k] - from) * i / 40) * 2600 / 127, 10);
        for (int i = 0; i < 30; i++) both_at(mv, 10);            // the foot is still: the rest gets there
        const int where = exp_position(mv, -1);
        tone_t x = t;
        for (int i = 0; i < n; i++) {
            const tone_move_t *m = &t.move[i];
            const uint8_t v = exp_between(m->lo, m->hi, where), low = ctl_low(&t.st, m->block, m->field);
            CHECK(ctl_sweeps(&t.st, m->block, m->field) && ctl_set(&x.st, m->block, m->field, v < low ? low : v), "move %d", i);
        }
        char at_text[40];
        sprintf(at_text, "%d controls, the pedals at %d", n, where);
        check_edit(at_text, &x);
    }
    CHECK(s_selects == sel, "never loaded again");
    for (int i = 0; i < 6; i++) stage_pedals((const uint16_t[]){ 2900, 0 }), run(10);
    CHECK(s_live.b[ORL_ST_SPLIT + 8] == t.st.b[ORL_ST_SPLIT + 8] && orl_fx(&s_live, 5)[4] == 100, "B unplugged: its own; A's stays");
    stage_pedals(NULL); run(100);
    check_edit("both unplugged", &t);
    both_at(2900, 400);
    t.move[3] = (tone_move_t){ 0 };
    CHECK(edit_send(t.id, &t, true) == ESP_OK, "one less"); run(200);
    CHECK(orl_fx(&s_live, 6)[4] == 50 && orl_fx(&s_live, 5)[4] == 100, "taken off: its own again: %d", orl_fx(&s_live, 6)[4]);

    // The volume and a move on what it turns: one on top of the other
    const tone_t before = t;
    memset(t.move, 0, sizeof(t.move));
    t.st.b[ORL_ST_FX + 5 * 6 + 1] = FX_DRIVE << 3, t.st.b[ORL_ST_SPLIT] = 0;
    t.move[0] = (tone_move_t){ 2, 3, t.st.b[ORL_ST_FX + 3 * 6 + 1], TWEAK_P0 + 1, 40, 100 };
    t.move[1] = (tone_move_t){ 1, 5, TAPS4, TWEAK_P0 + 2, 0, 100 };       // that effect has gone: nothing
    s_exp_a = EXP_VOLUME_LINEAR;
    CHECK(edit_send(t.id, &t, true) == ESP_OK, "volume and output"); run(1500);
    both_at(2900, 100);
    CHECK(orl_fx(&s_live, 3)[3] == 100 && orl_fx(&s_live, 5)[4] == 50, "toe: %d %d", orl_fx(&s_live, 3)[3], orl_fx(&s_live, 5)[4]);
    stage_pedals((const uint16_t[]){ 1600, 2900 }); run(100);
    CHECK(orl_fx(&s_live, 3)[3] == 50, "half the volume of it: %d", orl_fx(&s_live, 3)[3]);
    s_exp_a = 0;
    t = before;

    // On disk, in the page, and in the song
    CHECK(edit_send(t.id, &t, true) == ESP_OK && stage_edit_keep(NULL, &id) == ESP_OK, "saved"); run(5000);
    struct stat f;
    CHECK(store_read_tone(path, &back) && back.move[0].pedal == 1 && back.move[4].field == TWEAK_P0 && !memcmp(back.move, lib_tone(t.id)->move, sizeof(back.move)), "on disk: %d %d", back.move[0].pedal, back.move[4].field);
    CHECK(stat(path, &f) == 0 && f.st_size == file_size(&back) && f.st_size == 1448, "%ld bytes", (long)f.st_size);
    js = stage_edit_get(t.id);
    CHECK(js && strstr(js, "\"mv\":[[1,5,78,3,0,100],[1,5,78,43,20,120],"), "the page gets them");
    free(js);
    stage_edit_end(); run(300);
    press(4); run(800);
    check_sound("a part whose sound has none");
    both_at(2900, 50);
    press(3); run(1000);
    CHECK(orl_fx(&s_live, 5)[4] == 100, "and back: where the pedal is: %d", orl_fx(&s_live, 5)[4]);
    stage_pedals(NULL); run(100);
    if (s_fw81) check_sound("without pedals");                   // else its own EQ leaves the master EQ no room
    s_mv = false;                                                // a page from before 3.56 leaves them alone
    CHECK(edit_send(t.id, &t, true) == ESP_OK && stage_edit_keep(NULL, &id) == ESP_OK, "saved by an older page"); run(5000);
    CHECK(store_read_tone(path, &back) && back.move[0].pedal == 1, "still there");
    s_mv = true;
    t = old;
    CHECK(edit_send(t.id, &t, true) == ESP_OK && stage_edit_keep(NULL, &id) == ESP_OK, "as it was"); run(5000);
    CHECK(store_read_tone(path, &back) && !tone_moves_any(back.move) && stat(path, &f) == 0 && f.st_size == file_size(&old), "an older version can read it again: %ld", (long)f.st_size);
    s_mv = false, s_exp_a = -1;
    stage_edit_end(); run(1500);
    CHECK(!(s_ped_watch & PEDALS_STAGE), "nobody needs them any more");
    check_sound("after the moves");
}

static bool on_screen(const char *text) { return find_text(lv_scr_act(), text) != NULL; }
static void pedal_square(void)           // the stage view: what the pedals move, in a square that does nothing
{
    printf("== the pedals' square\n");
    enum { TWIN = ORL_MODEL_TWIN, CLOUD = 10 << 3 | 6 };
    stage_exp_t v;
    stage_goto(0, 4); run(3000);
    press(3); run(1500);
    song_t *s = stage_song();
    const song_t was = *s;
    const tone_t *lt = lib_tone(s->part[0].tone);
    if (!lt) lt = lib_tone(lib.role[s->part[0].role]);
    tone_t t = *lt;
    stage_exp_view(&v);
    CHECK(v.box == -1 && !v.rows[0] && !v.rows[1], "no pedals, no square: %d", v.box);
    for (int b = 5; b < 12; b++) memcpy(orl_fx(&t.st, b), (uint8_t[]){ 0, FX_EQ << 3, 64, 64, 64, 64 }, 6);
    memcpy(orl_fx(&t.st, 5), (uint8_t[]){ 1, TWIN, 52, 58, 38, 40 }, 6);
    memcpy(orl_fx(&t.st, 6), (uint8_t[]){ 1, CLOUD, 75, 127, 13, 127 }, 6);
    t.st.b[ORL_ST_TEMPO_DIV + 5] = 0;
    s_mv = true;
    stage_lock();
    s->own_buttons = true;
    memcpy(s->button, (btn_t[]){ { BTN_TAP }, { BTN_TOGGLE, FX_DELAY }, { BTN_TOGGLE, FX_MOD2 }, { BTN_PART, 0 }, { BTN_PART, 1 }, { BTN_NONE } }, sizeof(s->button));
    stage_unlock();
    t.move[0] = (tone_move_t){ 2, 6, CLOUD, TWEAK_P0 + 2, 0, 37 };
    both_at(1600, 60);
    CHECK(edit_send(t.id, &t, true) == ESP_OK, "one"); run(1500);
    stage_exp_view(&v);
    CHECK(v.box == 5 && !v.rows[0] && v.rows[1] == 1 && !strcmp(v.row[1][0].block, "Cloud") && !strcmp(v.row[1][0].name, "Mix") && !strcmp(v.row[1][0].range, "0-29%"),
          "%d: %s %s %s", v.box, v.row[1][0].block, v.row[1][0].name, v.row[1][0].range);
    CHECK(on_screen("Cloud Mix") && on_screen("0-29%"), "on the screen"); shot("36_square_one");
    t.move[1] = (tone_move_t){ 1, 5, TWIN, TWEAK_P0 + 2, 38, 48 };
    CHECK(edit_send(t.id, &t, true) == ESP_OK, "one each"); run(300); shot("36b_square_two");
    CHECK(on_screen("30-38%") && on_screen("0-29%"), "one each");
    t.move[2] = (tone_move_t){ 2, 5, TWIN, TWEAK_P0 + 1, 25, 108 };
    stage_pedals((const uint16_t[]){ 2700, 700 }); run(60);
    CHECK(edit_send(t.id, &t, true) == ESP_OK, "three"); run(300); shot("36c_square_three");
    stage_exp_view(&v);
    CHECK(v.at[0] > 105 && v.at[1] < 30 && v.at[1] >= 0 && on_screen("20-85%"), "where they are: %d %d", v.at[0], v.at[1]);
    for (int i = 0; i < 4; i++) t.move[3 + i] = (tone_move_t){ 1, i < 2 ? 6 : 5, i < 2 ? CLOUD : TWIN, (uint8_t)(TWEAK_P0 + (i == 2 ? 3 : i)), 20, 100 };
    t.move[7] = (tone_move_t){ 2, 3, orl_fx(&t.st, 3)[1], TWEAK_P0, 30, 90 };
    CHECK(edit_send(t.id, &t, true) == ESP_OK, "many"); run(300); shot("36d_square_many");
    CHECK(on_screen("more"), "too many for it");
    for (int i = 0; i < 7; i++) stage_pedals((const uint16_t[]){ 2700, 0 }), run(10);
    run(100); shot("36e_square_unplugged");
    stage_exp_view(&v);
    CHECK(v.at[1] == -1 && v.at[0] >= 0, "B unplugged");
    memset(&t.move[1], 0, sizeof(t.move) - sizeof(t.move[0]));
    CHECK(edit_send(t.id, &t, true) == ESP_OK, "one again"); run(300);

    touch(730, 440);                                             // Edit: the squares as they are
    CHECK(!on_screen("Cloud Mix"), "not while editing"); touch(730, 440);
    CHECK(on_screen("Cloud Mix"), "and back");
    stage_lock(); s->button[5] = (btn_t){ BTN_PART, 0 }; stage_unlock(); run(60);
    stage_exp_view(&v);
    CHECK(v.box == 2, "Mod 2, which this sound doesn't have: %d", v.box); shot("36f_square_mod2");
    memcpy(orl_fx(&t.st, 7), (uint8_t[]){ 0, FX_MOD2 << 3, 64, 64, 64, 64 }, 6);
    CHECK(edit_send(t.id, &t, true) == ESP_OK, "with Mod 2, off"); run(1500);
    stage_exp_view(&v);
    CHECK(v.box == -1 && v.rows[1] == 1 && !on_screen("Cloud Mix"), "every square does something: %d", v.box);
    stage_lock(); s->button[0] = (btn_t){ BTN_NONE }; stage_unlock(); run(60);
    stage_exp_view(&v);
    CHECK(v.box == 0, "one set to do nothing: %d", v.box);
    stage_jam(0); run(2500);
    stage_exp_view(&v);
    CHECK(v.box == -1, "not in Jam mode");
    stage_jam(-1); run(1500);

    stage_lock(); *s = was; stage_edited(); stage_unlock();
    stage_pedals(NULL);
    s_mv = false;
    stage_edit_end(); run(4000);
    stage_exp_view(&v);
    CHECK(v.box == -1 && !v.rows[1], "gone");
    check_sound("after the pedals' square");
}

static int at_order(int b) { for (int i = 0; i < 14; i++) if (s_live.b[ORL_ST_ORDER + i] == b) return i; return -1; }
static const fav_t *jam_fav(const char *name) { for (int i = 0; i < lib.favs; i++) if (!strcmp(lib.fav[i].name, name)) return &lib.fav[i]; return NULL; }
static int jam_block(const char *name)   // where the pedal has this favourite, -1 = nowhere
{
    const fav_t *f = jam_fav(name);
    uint8_t model = f->model;
    if (model == ORL_MODEL_TWIN && !s_status.twin) model = 9 << 3 | 4;       // its stand-in
    for (int b = 0; b < 12; b++) if (b != 3 && b != 4 && orl_fx(&s_live, b)[1] == model && orl_fx(&s_live, b)[3] == f->p[1] && orl_fx(&s_live, b)[4] == f->p[2]) return b;
    return -1;
}

static bool jam_front(int b)             // before the amps: with two paths before the split, not after the merge
{
    if (!s_live.b[ORL_ST_SPLIT]) return at_order(b) < at_order(3);
    CHECK(s_live.b[ORL_ST_LANES + b] == 0 || s_live.b[ORL_ST_LANES + b] == 3, "block %d is in a path", b);
    return s_live.b[ORL_ST_LANES + b] == 0;
}

static void check_jam(const char *where, const char *amp)        // the pedal plays these amps, and what the tiles say
{
    stage_jam_t v;
    stage_jam_view(&v);
    CHECK(v.on && !v.wait && !strcmp(v.amp, amp), "%s: %s, not %s%s", where, v.amp, amp, v.wait ? ", loading" : "");
    stage_lock();
    const tone_t *t = NULL;
    for (int i = 0; i < lib.tones; i++) if (!strcmp(lib.tone[i].name, amp)) t = &lib.tone[i];
    const pslot_t *p = &s_ram[s_active];
    for (int k = 0; t && k < 4; k++) {
        CHECK(p->a[k].present == t->asset[k].a.present, "%s: capture %d", where, k);
        if (p->a[k].present) CHECK(store_asset_hash(&p->a[k], p->data[k]) == t->asset[k].hash, "%s: the data of capture %d", where, k);
    }
    int on = 0, sound = 0;
    for (int i = 0; i < 10; i++) {
        if (v.tile[i].job != SW_FAV) continue;
        const int b = jam_block(v.tile[i].name);
        on += v.tile[i].on;
        if (v.tile[i].on) CHECK(b >= 0 && orl_fx(&s_live, b)[0], "%s: %s is %s", where, v.tile[i].name, b < 0 ? "not loaded" : "off");
        else CHECK(b < 0 || !orl_fx(&s_live, b)[0], "%s: %s sounds", where, v.tile[i].name);
        if (stage_more() && v.tile[i].on && b >= 0) {
            const uint8_t vol = s_live_v16[3 + b], should = jam_fav(v.tile[i].name)->vol;
            CHECK((vol ? vol : 64) == (should ? should : 64), "%s: %s plays at output level %d, not %d", where, v.tile[i].name, vol, should);
        }
        if (b >= 0 && t) CHECK(jam_front(b) == jam_fav(v.tile[i].name)->before, "%s: %s is on the wrong side of the amp", where, v.tile[i].name);
    }
    for (int b = 0; b < 14; b++) {
        const uint8_t cat = orl_category(b, orl_fx(&s_live, b)[1]);
        sound += cat > 1 && cat != FX_EQ && orl_fx(&s_live, b)[0];
        if (!cat && t) CHECK(!memcmp(orl_fx(&s_live, b), orl_fx_c(&t->st, b), 6), "%s: amp or cab %d", where, b);
    }
    CHECK(on == sound, "%s: %d on, %d sound", where, on, sound);
    stage_unlock();
}

static void jam_tap(int n) { stage_jam_press(n, true); stage_jam_press(n, false); run(30); }
static bool jam_on(int n) { stage_jam_t v; stage_jam_view(&v); return v.tile[n].on; }

static const int TILE_X[10] = { 103, 301, 499, 103, 301, 499, 697, 697, 499, 697 }, TILE_Y[10] = { 267, 267, 267, 406, 406, 406, 267, 406, 128, 128 };
static void hold(int n) { s_finger = (lv_point_t){ TILE_X[n], TILE_Y[n] }; s_touching = true; run(700); s_touching = false; run(120); }
static void tile(int n) { touch(TILE_X[n], TILE_Y[n]); }
static void name_it(const char *name)    // with the last letter and OK typed on the keyboard
{
    lv_obj_t *t = NULL, *p = ui_open();
    for (int i = 0; p && i < (int)lv_obj_get_child_cnt(p); i++) if (lv_obj_check_type(lv_obj_get_child(p, i), &lv_textarea_class)) t = lv_obj_get_child(p, i);
    CHECK(t != NULL, "a name is asked for");
    if (!t) return;
    lv_textarea_set_text(t, "  ");
    touch(748, 440);
    CHECK(ui_open() == p && find_text(p, "It needs a name"), "no name");
    lv_textarea_set_text(t, name);
    touch(108, 200);
    CHECK(!strncmp(lv_textarea_get_text(t), name, strlen(name)) && !strcmp(lv_textarea_get_text(t) + strlen(name), "q"), "typed: %s", lv_textarea_get_text(t));
    touch(748, 440); run(60);
}
static uint8_t tile_p(int n, int i)      // what the pedal has for that switch's effect
{
    stage_jam_t v;
    fav_t f;
    stage_jam_view(&v);
    CHECK(stage_fav(v.tile[n].fav, &f), "switch %d has an effect", n);
    for (int b = 0; b < 12; b++) if (b != 3 && b != 4 && orl_fx(&s_live, b)[0] && orl_fx(&s_live, b)[1] == f.model) return orl_fx(&s_live, b)[2 + i];
    return 255;
}

static void chain_touch(int sw, int block, int ms)
{
    lv_point_t p;
    const bool there = jam_chain_find(sw, block, &p);
    CHECK(there, "in the chain: switch %d, block %d", sw, block);
    if (!there) return;
    s_finger = p;
    s_touching = true;
    run(ms);
    s_touching = false;
    run(150);
}
static int chain_x(int sw) { lv_point_t p = { -1, -1 }; jam_chain_find(sw, -1, &p); return p.y * 1000 + p.x; }        // further on is more

// The second argument plays one part of it all, after the start they share. Without it: everything but these.
static const char *s_part_only = "";
static bool only(const char *part) { return !strcmp(s_part_only, part); }
static int finish(void)
{
    printf("%d failures, %d errors logged\n", sim_failures, sim_errors);
    return sim_failures != 0 || sim_errors != 0;
}

static void jam_look(void)               // the signal chain in place of the tiles
{
    printf("== the chain in jam mode\n");
    stage_jam_t v;
    static stage_jam_chain_t c;
    stage_jam(4); run(2500);
    for (int i = 0; i < 8; i++) if (jam_on(i)) jam_tap(i);
    run(1500);
    CHECK(!stage_jam_look() && find_text(lv_scr_act(), "Chain"), "tiles at first");
    tap_on("Chain"); run(300);
    CHECK(stage_jam_look() && find_text(lv_scr_act(), "Tiles"), "the chain");
    shot("16g_chain");
    stage_jam_view(&v);
    stage_jam_chain(&c);
    int favs = 0, amps = 0;
    for (int i = 0; i < c.count; i++) {
        favs += c.item[i].sw >= 0;
        amps += c.item[i].block == 3 || c.item[i].block == 4;
        if (c.item[i].sw >= 0) CHECK(!strcmp(c.item[i].name, v.tile[c.item[i].sw].name) && c.item[i].on == v.tile[c.item[i].sw].on, "%s", c.item[i].name);
    }
    CHECK(favs == 8 && amps >= 1 && c.amps[0] && c.gain[0].name[0], "all in it: %d, %d", favs, amps);
    CHECK(chain_x(0) < chain_x(1) && chain_x(1) < chain_x(3) && chain_x(3) < chain_x(5), "RAT, chorus, delay, reverb");
    chain_touch(1, -1, 60); run(1200);
    CHECK(jam_on(1), "a tap switches it");
    chain_touch(0, -1, 60); run(1200);
    shot("16h_chain_on");
    stage_jam_view(&v);
    check_jam("by the chain", v.amp);
    chain_touch(1, -1, 700);
    CHECK(ui_open() && jam_on(1) && find_text(ui_open(), "Switch"), "held: its page, and not switched");
    tap_on("Close"); run(60);
    chain_touch(-1, 3, 60); run(60);
    CHECK(ui_open() && find_text(ui_open(), "Amps"), "an amp's page");
    tap_on("Close"); run(60);
    touch(100, 80); run(60); shot("16l_presets");
    CHECK(ui_open() && find_text(ui_open(), "Save as a new amp preset"), "the presets");
    tap_on("Close"); run(60);
    touch(100, 160); run(60);
    CHECK(ui_open() && find_text(ui_open(), "Undo") == NULL && find_text(ui_open(), "Amps"), "a bar opens the amp");
    tap_on("Close"); run(60);
    touch(560, 160); run(60);
    CHECK(ui_open() && find_text(ui_open(), "Expression pedal A"), "and the pedal's bar the pedal");
    tap_on("Close"); run(60);
    stage_jam_view(&v);
    const int first = v.amp_at;
    for (int i = 0; i < 3; i++) {
        chain_touch(9, -1, 60); run(2500);               // amp up
        char name[24];
        sprintf(name, "16i_chain_amp%d", i);
        shot(name);
        stage_jam_view(&v);
        CHECK(v.amp_at == (first + i) % v.amps + 1 && jam_on(0) && jam_on(1), "preset %d", v.amp_at);
    }
    jam_tap(3); jam_tap(5); jam_tap(6); run(300); shot("16j_chain_more");
    for (int i = 0; i < 8; i++) if (jam_on(i)) jam_tap(i);
    tap_on("Edit"); run(100);
    CHECK(find_text(lv_scr_act(), "Done") && find_text(lv_scr_act(), "Pedal A"), "the tiles, to edit them");
    tile(1); run(60);
    CHECK(ui_open() && find_text(ui_open(), "Chorus"), "a tile's page");
    tap_on("Close"); run(60);
    tap_on("Done"); run(100);
    CHECK(stage_jam_look(), "and back to the chain");
    tap_on("Tiles"); run(100);
    CHECK(!stage_jam_look() && find_text(lv_scr_act(), "Chain"), "the tiles again");
    shot("16k_tiles");
    run(1500);
}

static void same_playing(const char *where, const orl_state_t *was, const uint8_t *was_v16)       // what sounds, wherever it is loaded
{
    for (int b = 0; b < 14; b++) {
        const uint8_t *a = orl_fx_c(was, b), *now = orl_fx(&s_live, b);
        CHECK(a[0] == now[0], "%s: block %d is %s", where, b, now[0] ? "on" : "off");
        if (!a[0]) continue;
        CHECK(!memcmp(a, now, 6), "%s: block %d: %d: %d %d %d %d, not %d: %d %d %d %d", where, b, now[1], now[2], now[3], now[4], now[5], a[1], a[2], a[3], a[4], a[5]);
        CHECK(was->b[ORL_ST_LANES + b] == s_live.b[ORL_ST_LANES + b], "%s: the path of block %d", where, b);
        if (stage_more()) CHECK(!memcmp(was_v16 + 17 + b * 4, s_live_v16 + 17 + b * 4, 4) && was_v16[3 + b] == s_live_v16[3 + b], "%s: further settings of block %d", where, b);
        for (int k = 0; k < 14; k++) {
            if (orl_fx_c(was, k)[0]) CHECK((at_order(k) < at_order(b)) == (memchr(was->b + ORL_ST_ORDER, k, 14) < memchr(was->b + ORL_ST_ORDER, b, 14)), "%s: the order of %d and %d", where, k, b);
        }
    }
    CHECK(!memcmp(was->b + ORL_ST_SPLIT, s_live.b + ORL_ST_SPLIT, 9), "%s: the mixer", where);
}

static uint16_t save_jam(const char *name)               // the Save button; the id of the new sound
{
    const int tones = lib.tones, favs = lib.favs, sel = s_selects;
    static board_t board;
    stage_jam_t v, w;
    char full[24];
    stage_jam_view(&v);
    board = lib.board[0];
    tap_on(LV_SYMBOL_SAVE " Save"); run(60);
    CHECK(ui_open() && find_text(ui_open(), "Save as a sound"), "it asks for a name");
    if (!strcmp(name, "Jam one")) shot("16m_save_sound");
    name_it(name);
    sprintf(full, "%sq", name);
    CHECK(!ui_open(), "back to the jam");
    stage_view_t sv;
    stage_view(&sv);
    CHECK(strstr(sv.note, "Saved as a sound: ") && strstr(sv.note, full), "%s", sv.note);
    stage_jam_view(&w);
    CHECK(lib.tones == tones + 1 && lib.favs == favs && s_selects == sel && !memcmp(&board, &lib.board[0], sizeof(board)), "one more sound, and nothing else");
    CHECK(w.on && v.amp_id == w.amp_id && v.amp_changed == w.amp_changed && !memcmp(v.tile, w.tile, sizeof(v.tile)), "the jam goes on as it was");
    const tone_t *t = &lib.tone[lib.tones - 1];
    CHECK(!strcmp(t->name, full) && !t->amp && tone_ok(&t->st), "a sound: %s", t->name);
    return t->id;
}

static void in_a_song(uint16_t id, const orl_state_t *was, const uint8_t *v16, int mv, const char *where)    // plays it in a song's part
{
    static song_t old;
    stage_jam(-1); run(1500);
    stage_lock();
    song_t *s = (song_t *)stage_song();
    old = *s;
    const tone_t *t = lib_tone(id);
    for (int i = 0; i < s->parts; i++) s->part[i].tone = id, s->part[i].tweaks = 0;
    s->bpm_x10 = t->bpm_x10;
    stage_unlock();
    stage_tempo(0);
    stage_edited(); run(3000);
    check_sound(where);
    stage_pedals((const uint16_t[]){ (uint16_t)mv, (uint16_t)mv }); run(400);
    same_playing(where, was, v16);                               // with the pedals where they were in the jam
    for (int i = 0; i < 8; i++) stage_pedals(NULL);
    stage_lock();
    *(song_t *)stage_song() = old;
    stage_unlock();
    stage_tempo(0);
    stage_edited(); run(1500);
    stage_jam(4); run(2500);
}

static void jam_saved(void)              // all that plays, saved as a sound for songs
{
    printf("== a jam saved as a sound\n");
    static orl_state_t was;
    static uint8_t v16[sizeof(s_live_v16)];
    stage_jam_t v;
    fav_t f;
    const int tones = lib.tones;
    char name[TONE_NAME_MAX];
    stage_jam(4); run(2500);
    for (int i = 0; i < 8; i++) if (jam_on(i)) jam_tap(i);
    jam_tap(0); jam_tap(3); jam_tap(5); run(1500);
    CHECK(jam_on(0) && jam_on(3) && jam_on(5) && !jam_on(1), "RAT, Ping-Pong, Cloud");
    CHECK(stage_fav(jam_fav("Cloud")->id, &f), "Cloud");
    const uint8_t size = f.p[1];
    f.p[1] ^= 9;
    stage_fav_try(&f);
    const uint8_t gain = orl_fx(&s_live, 3)[2];
    stage_jam_tweak(3, TWEAK_P0, gain ^ 6);
    stage_pedals((const uint16_t[]){ 1600, 1600 }); run(300);        // the Cloud's mix, and the blend
    was = s_live;
    memcpy(v16, s_live_v16, sizeof(v16));
    uint8_t mix = 0;
    for (int b = 0; b < 12; b++) if (orl_fx(&was, b)[0] && orl_fx(&was, b)[1] == (10 << 3 | 6)) mix = orl_fx(&was, b)[4];
    CHECK(mix > 40 && mix < 80 && orl_fx(&was, 3)[2] == (gain ^ 6), "half way: %d", mix);
    stage_jam_view(&v);
    stage_jam_sound_name(name);
    CHECK(!strcmp(name, v.amp), "proposed: %s", name);
    const uint16_t one = save_jam("Jam one");
    const tone_t *t = lib_tone(one);
    int cloud = -1, off = 0, chorus = 0;
    for (int b = 0; b < 12; b++) {
        if (b == 3 || b == 4) continue;
        const uint8_t *fx = orl_fx_c(&t->st, b);
        if (fx[1] == (10 << 3 | 6)) cloud = b;
        if (fx[1] == 48) chorus = 1 + fx[0];
        if (fx[1] == 73) CHECK(t->st.b[ORL_ST_TEMPO_DIV + b] == 1, "the delay keeps its note value");
        off += !fx[0] && orl_category(b, fx[1]) > 1 && orl_category(b, fx[1]) != FX_EQ;
    }
    CHECK(cloud >= 0 && orl_fx_c(&t->st, cloud)[3] == (size ^ 9) && orl_fx_c(&t->st, cloud)[4] == f.p[2], "with the change, and its own mix: %d", orl_fx_c(&t->st, cloud)[4]);
    const tone_move_t *mv = t->move;                             // what the board's pedals had, the sound's have now
    CHECK(mv[0].pedal == 1 && mv[0].block == cloud && mv[0].model == (10 << 3 | 6) && mv[0].field == TWEAK_P0 + 2, "pedal A has the mix: %d %d %d", mv[0].pedal, mv[0].block, mv[0].field);
    CHECK(mv[1].pedal == 2 && mv[1].block == TWEAK_MIX && mv[1].field == TWEAK_BLEND && !mv[2].pedal, "and B the blend: %d %d %d", mv[1].pedal, mv[1].block, mv[1].field);
    CHECK(chorus == 1 && off >= 2, "those that are off are in it, off: %d", off);
    CHECK(!t->exp[0] && !t->exp[1] && t->bpm_x10 == v.bpm_x10, "no volume or wah, and the tempo: %d", t->bpm_x10);
    CHECK(stage_fav_changed(f.id) && jam_fav("Cloud")->p[1] == size, "the favorite's change still waits");
    tap_on(LV_SYMBOL_SAVE " Save"); run(60);
    lv_obj_t *p = ui_open();
    lv_obj_t *box = NULL;
    for (int i = 0; p && i < (int)lv_obj_get_child_cnt(p); i++) if (lv_obj_check_type(lv_obj_get_child(p, i), &lv_textarea_class)) box = lv_obj_get_child(p, i);
    if (box) lv_textarea_set_text(box, "Jam oneq");
    touch(748, 440); run(60);
    shot("16o_name_twice");
    CHECK(p && ui_open() == p && find_text(p, "Another one has that name") && lib.tones == tones + 1, "a name twice");
    ui_close();
    for (int i = 0; i < 8; i++) stage_pedals(NULL);
    stage_fav_undo(f.id);
    stage_jam_amps_undo(); run(300);
    in_a_song(one, &was, v16, 1600, "the jam in a song");
    CHECK(stage_tone_rename(one, v.amp) == ESP_OK, "named as the amps");
    stage_jam_view(&v);
    stage_jam_sound_name(name);
    CHECK(strcmp(name, v.amp) && !strncmp(name, v.amp, 8) && strlen(name) > 2 && !strcmp(name + strlen(name) - 2, " 2"), "the next one proposed: %s", name);

    // The other board: a volume pedal, one that has the amp's input, a tapped tempo. From the chain
    stage_jam(7); run(2500);
    for (int i = 0; i < 2; i++) if (!jam_on(i)) jam_tap(i);
    for (int i = 0; i < 5; i++) { jam_tap(4); run(400); }
    stage_pedals((const uint16_t[]){ 2990, 2990 }); run(300);
    tap_on("Chain"); run(300); shot("16n_chain_save");
    was = s_live;
    memcpy(v16, s_live_v16, sizeof(v16));
    CHECK(orl_fx(&was, 3)[2] == 100, "the amp's input at the toe");
    stage_jam_view(&v);
    const uint16_t two = save_jam("Jam two");
    t = lib_tone(two);
    CHECK(t->exp[0] == EXP_VOLUME && !t->exp[1] && t->move[0].pedal == 2 && t->move[0].block == 3 && t->move[0].field == TWEAK_P0 && t->move[0].hi == 100 && t->bpm_x10 == v.bpm_x10, "a volume pedal, one on the input, the tempo: %d %d %d", t->exp[0], orl_fx_c(&t->st, 3)[2], t->bpm_x10);
    stage_pedals((const uint16_t[]){ 270, 270 }); run(300);
    // saved with the volume down: the sound has it all
    const uint16_t three = save_jam("Jam three");
    CHECK(!memcmp(lib_tone(three)->st.b + ORL_ST_SPLIT, lib_tone(two)->st.b + ORL_ST_SPLIT, 5) && orl_fx_c(&lib_tone(three)->st, 3)[3] == orl_fx_c(&lib_tone(two)->st, 3)[3], "not silent for ever");
    for (int i = 0; i < 8; i++) stage_pedals(NULL);
    run(300);
    in_a_song(two, &was, v16, 2990, "the other jam in a song");
    tap_on("Tiles"); run(100);
    CHECK(stage_tone_delete(one) == ESP_OK && stage_tone_delete(two) == ESP_OK && stage_tone_delete(three) == ESP_OK && lib.tones == tones, "deleted");
    for (int i = 0; i < 8; i++) if (jam_on(i)) jam_tap(i);
    run(1500);
}

static void jam_touch(void)              // boards, favourites and amps changed on the touchscreen
{
    printf("== editing in jam mode\n");
    stage_jam_t v;
    static stage_chain_t c;
    fav_t f;
    const int boards = lib.boards, favs = lib.favs, tones = lib.tones;
    stage_jam(4); run(2500);
    for (int i = 0; i < 8; i++) if (jam_on(i)) jam_tap(i);
    run(1500);
    tap_on("Ambient"); run(60); tap_on("New board"); run(60); shot("17_keyboard"); name_it("Touch"); run(1500);
    stage_jam_view(&v);
    CHECK(lib.boards == boards + 1 && !strcmp(v.board, "Touchq") && lib.board[boards].sw[3].fav == lib.fav[0].id && lib.board[boards].sw[7].fav == lib.fav[3].id
          && lib.board[boards].sw[0].fav == lib.fav[4].id && lib.board[boards].sw[9].job == SW_AMP_UP, "a new board, filled from switch 1 on: %s", v.board);
    stage_lock();
    for (int i = 0; i < 8; i++) lib.board[boards].sw[i] = (jam_switch_t){ SW_FAV, lib.fav[i].id };       // as the rest expects
    stage_edited();
    stage_unlock();
    run(1500);
    CHECK(find_text(lv_scr_act(), "Done") && find_text(lv_scr_act(), "Pedal A"), "to be filled");
    shot("17b_jam_edit");

    tile(0); shot("17c_effect"); tap_on("Switch"); run(60); shot("17d_job"); tap_on("Cloud"); run(1500);
    CHECK(lib.board[boards].sw[0].fav == jam_fav("Cloud")->id && lib.board[boards].sw[5].fav == jam_fav("RAT")->id, "they trade places");
    CHECK(find_text(ui_open(), "Reverb: "), "its page");
    tap_on("Close"); run(60);

    tile(3); tap_on("Switch"); run(60); tap_on(LV_SYMBOL_PLUS "  Reverb"); run(60); shot("17e_types"); tap_on("Plate Reverb"); run(2000);
    stage_jam_view(&v);
    CHECK(lib.favs == favs + 1 && v.tile[3].on && v.tile[3].fav == lib.fav[favs].id && v.tile[3].cat == FX_REVERB, "a new effect, heard at once");
    const uint8_t first = lib.fav[favs].p[0], fresh[4] = { fx_param_start(FX_REVERB, 1, 0), fx_param_start(FX_REVERB, 1, 1), fx_param_start(FX_REVERB, 1, 2), fx_param_start(FX_REVERB, 1, 3) };
    CHECK(!memcmp(lib.fav[favs].p, fresh, 4), "as OpenRig starts it");
    pull("Decay", 60); run(200);
    const uint8_t moved = tile_p(3, 0);
    CHECK(moved != first && moved != 255 && lib.fav[favs].p[0] == first && find_text(ui_open(), "Save as new"), "heard, not saved: %d", moved);
    shot("17f_changed");
    tap_on("Undo"); run(300);
    CHECK(tile_p(3, 0) == first && !find_text(ui_open(), "Undo"), "undone");
    pull("Decay", 60); run(200); tap_on("Save"); run(300);          // the topmost one that says it: Save as new
    if (find_text(lv_scr_act(), "Name of the new favorite")) name_it("Big plate");
    run(500);
    CHECK(lib.favs == favs + 2 && jam_fav("Big plateq") && jam_fav("Big plateq")->p[0] != first && lib.fav[favs].p[0] == first
          && lib.board[boards].sw[3].fav == jam_fav("Big plateq")->id && tile_p(3, 0) == jam_fav("Big plateq")->p[0], "saved as a new one, in its place");
    pull("Damp", 80); run(200);
    lv_obj_t *l = find_text(ui_open(), "Undo");
    CHECK(l != NULL, "changed again");
    const uint8_t second = tile_p(3, 1);
    touch(310, 440); run(300);                                       // Save
    CHECK(jam_fav("Big plateq")->p[1] == second && !find_text(ui_open(), "Undo"), "saved: %d", second);
    tap_on("ON"); run(400);
    CHECK(!jam_on(3) && find_text(ui_open(), "OFF"), "off by the button on the page");
    jam_tap(3); run(400);
    CHECK(jam_on(3) && !find_text(ui_open(), "OFF"), "on by foot: the page follows");
    tap_on("More"); run(60); shot("17g_more"); tap_on("Rename"); run(60); name_it("Hall"); run(60);
    CHECK(jam_fav("Hallq"), "renamed");
    tap_on("More"); run(60); tap_on("Before the amps"); run(1500);
    CHECK(find_text(ui_open(), "changed"), "in front");
    tap_on("Undo"); run(1500); tap_on("Close"); run(60);
    check_jam("after editing effects", v.amp);

    tile(1); shot("17o_controls"); tap_on("1/8 dot"); run(400);
    CHECK(stage_fav(jam_fav("Chorus")->id, &f) && f.div == 2, "its speed follows: %d", f.div);
    pull("Rate", 60);
    CHECK(stage_fav(jam_fav("Chorus")->id, &f) && f.p[0] == jam_fav("Chorus")->p[0], "so it isn't set by hand");
    tap_on("Undo"); run(300); tap_on("Close"); run(60);

    // The further settings: in the pedal at once, saved, moved by a pedal
    if (!jam_on(2)) jam_tap(2);
    run(300);
    tile(2); shot("17p_shape");
    const int trem = jam_block("Tremolo");
    const bool more = stage_more();                                  // 1.3.x has no such settings
    if (more) pull("Shape", 100);
    else pull("Spread", 100);
    run(200);
    CHECK(trem >= 0 && stage_fav(jam_fav("Tremolo")->id, &f) && (f.ext[0] > 90 || !more), "a square tremolo: %d", f.ext[0]);
    if (stage_more()) CHECK(s_live_v16[17 + trem * 4] == f.ext[0], "the pedal has it: %d", s_live_v16[17 + trem * 4]);
    if (more) pull("Output", -60);
    run(200);
    if (stage_more()) CHECK(s_live_v16[3 + trem] > 0 && s_live_v16[3 + trem] < 64, "softer: %d", s_live_v16[3 + trem]);
    shot("17q_changed");
    touch(300, 440); run(400);                                       // Save
    CHECK(jam_fav("Tremolo")->ext[0] == f.ext[0] && jam_fav("Tremolo")->p[3] == f.p[3] && (jam_fav("Tremolo")->vol || !more), "saved: %d", jam_fav("Tremolo")->ext[0]);
    tap_on("Close"); run(60);
    if (stage_more()) {
        stage_lock();
        stage_board()->exp[0] = (jam_exp_t){ JEXP_FAV, jam_fav("Tremolo")->id, 4, 0, 127 };
        stage_edited();
        stage_unlock();
        for (int i = 0; i < 3; i++) stage_pedals((const uint16_t[]){ 270, 270 }), run(30);     // as they are read, again and again
        CHECK(s_live_v16[17 + trem * 4] == 1, "the shape by pedal, heel: %d", s_live_v16[17 + trem * 4]);
        for (int i = 0; i < 3; i++) stage_pedals((const uint16_t[]){ 2990, 270 }), run(30);
        CHECK(s_live_v16[17 + trem * 4] == 127, "toe: %d", s_live_v16[17 + trem * 4]);
        tap_on("Pedal A"); run(60); shot("17r_pedal_shape"); tap_on("Close"); run(60);
        for (int i = 0; i < 8; i++) stage_pedals(NULL);
        run(60);
        CHECK(s_live_v16[17 + trem * 4] == f.ext[0], "let go: %d", s_live_v16[17 + trem * 4]);
        stage_lock();
        stage_board()->exp[0] = (jam_exp_t){ .hi = 127 };
        stage_edited();
        stage_unlock();
        run(100);
    }
    jam_tap(2); run(300);
    static const struct { uint8_t cat, type; const char *shot; } LOOK[] = { { FX_DELAY, 8, "17s_twin" }, { FX_DELAY, 6, "17t_taps" }, { FX_EQ, 5, "17u_graphic" },
        { FX_EQ, 6, "17v_param" }, { FX_PITCH, 6, "17w_harmony" }, { FX_REVERB, 7, "17x_shimmer" }, { FX_ACOUSTIC, 6, "17zd_pickup" }, { FX_FREEZE, 3, "17y_grab" },
        { FX_MOD1, 5, "17z_modern" }, { FX_MOD1, 6, "17za_haas" }, { FX_MOD1, 7, "17zb_expander" }, { FX_EXT, 7, "17zc_doubler" } };
    for (size_t i = 0; i < sizeof(LOOK) / sizeof(LOOK[0]); i++) {     // the ones with the most
        CHECK(fav_start(&f, LOOK[i].cat, LOOK[i].type) && stage_fav_add(&f) == ESP_OK, "%s", LOOK[i].shot);
        stage_lock();
        const jam_switch_t had = stage_board()->sw[4];
        stage_board()->sw[4] = (jam_switch_t){ SW_FAV, f.id };
        stage_edited();
        stage_unlock();
        run(100);
        page_switch(4); run(60); shot(LOOK[i].shot);
        const char *tab = f.model == ORL_MODEL_TWIN && more ? "Cuts, ducking" : LOOK[i].type == 6 && LOOK[i].cat == FX_DELAY ? "Taps" : LOOK[i].cat == FX_EQ ? "Cuts, level" : NULL;
        if (tab) {
            char name[40];
            sprintf(name, "%s2", LOOK[i].shot);
            tap_on(tab); run(60); shot(name);
        }
        if (LOOK[i].cat == FX_EQ && LOOK[i].type == 6) {
            tap_on("5"); run(100);
            CHECK(stage_fav(f.id, &f) && f.own[31] & EQ_PARAM5, "five bands");
            tap_on("Gain"); run(60); pull("808", 50); run(100);
            CHECK(stage_fav(f.id, &f) && f.own[7] > 64, "a band up: %d", f.own[7]);
        }
        if (LOOK[i].type == 6 && LOOK[i].cat == FX_DELAY) {
            pull("Time 1", 60);
            CHECK(stage_fav(f.id, &f) && f.own[1] > 16 && f.own[16] == 64, "a tap later: %d", f.own[1]);
        }
        tap_on("Close"); run(60);
        stage_lock();
        stage_board()->sw[4] = had;
        stage_edited();
        stage_unlock();
        stage_fav_delete(f.id);
    }
    run(1500);
    check_jam("after the further settings", v.amp);

    tap_on("Amps"); run(100); shot("17h_amps");
    stage_jam_amps(&c);
    CHECK(c.preset && !c.unsaved && c.count >= 2, "the amps: %d", c.count);
    int amp = 0;
    while (amp < c.count && c.fx[amp].block != 3) amp++;
    const uint8_t gain = c.fx[amp].p[0];
    const uint16_t was = c.id;
    const char *input = fx_param_name(FX_AMP, c.fx[amp].model, 0);
    tap_on("Amp 1"); run(60); pull(input, gain > 60 ? -60 : 60); run(300);
    const uint8_t turned = orl_fx(&s_live, 3)[2];
    CHECK(turned != gain && orl_fx(&lib_tone(was)->st, 3)[2] == gain, "heard, not saved: %d, %d", turned, gain);
    shot("17i_amp");
    jam_tap(9); run(2500); jam_tap(8); run(2500);
    CHECK(orl_fx(&s_live, 3)[2] == turned, "still there after another amp preset: %d", orl_fx(&s_live, 3)[2]);
    if (!find_text(ui_open(), "Undo")) CHECK(false, "the page follows the amps");
    tap_on("Undo"); run(500);
    CHECK(orl_fx(&s_live, 3)[2] == gain, "undone: %d", orl_fx(&s_live, 3)[2]);
    pull(input, gain > 60 ? -60 : 60); run(300);
    const uint8_t kept = orl_fx(&s_live, 3)[2];
    const int sel = s_selects;
    tap_on("Save as new"); run(60); name_it("Touch amps"); run(400);
    stage_jam_view(&v);
    CHECK(lib.tones == tones + 1 && !strcmp(v.amp, "Touch ampsq") && lib_tone(v.amp_id)->amp && orl_fx(&lib_tone(v.amp_id)->st, 3)[2] == kept, "a new amp preset: %s", v.amp);
    CHECK(s_selects == sel && orl_fx(&lib_tone(was)->st, 3)[2] == gain, "nothing loaded for it, and the other as it was");
    run(2500);
    check_jam("the new amps", "Touch ampsq");
    CHECK(tone_amps_only(&lib_tone(v.amp_id)->st), "amps only");
    stage_jam_amps(&c);
    if (c.mixer) {
        tap_on("Mixer"); run(60); pull("Blend", c.st.b[ORL_ST_SPLIT + 8] > 60 ? -60 : 60); run(300);
        CHECK(s_live.b[ORL_ST_SPLIT + 8] != c.st.b[ORL_ST_SPLIT + 8], "the blend: %d", s_live.b[ORL_ST_SPLIT + 8]);
        const uint8_t mix = s_live.b[ORL_ST_SPLIT + 8];
        shot("17j_blend"); touch(200, 440); run(400);                // Save
        CHECK(lib_tone(v.amp_id)->st.b[ORL_ST_SPLIT + 8] == mix && s_selects == sel, "saved: %d", mix);
        tap_on("Amps"); run(60);
    }
    tap_on("Delete"); run(60); tap_on(LV_SYMBOL_TRASH "  Delete"); run(2500);
    CHECK(lib.tones == tones && !lib_tone(v.amp_id), "deleted");
    tap_on("Close"); run(60);

    tap_on("Pedal A"); run(60); tap_on("Moves"); run(60); shot("17k_moves"); tap_on("Cloud"); run(60);
    CHECK(lib.board[boards].exp[0].job == JEXP_FAV && lib.board[boards].exp[0].fav == jam_fav("Cloud")->id && lib.board[boards].exp[0].hi == jam_fav("Cloud")->p[0], "a pedal: %d", lib.board[boards].exp[0].hi);
    touch(590, 122); run(60); tap_on("Mix"); run(60);
    drag(297, 420, 600); run(100);
    CHECK(lib.board[boards].exp[0].i == 2 && lib.board[boards].exp[0].lo == 0 && lib.board[boards].exp[0].hi > 100, "its mix: %d, %d", lib.board[boards].exp[0].i, lib.board[boards].exp[0].hi);
    shot("17l_pedal"); tap_on("Close"); run(60);
    tap_on("Done"); run(100);
    CHECK(!find_text(lv_scr_act(), "Pedal A"), "done");

    const bool lit = jam_on(1);
    hold(1); run(100);
    CHECK(ui_open() && jam_on(1) == lit && find_text(ui_open(), "Switch"), "held: its page, and not switched");
    tap_on("Close"); run(60);
    stage_jam_view(&v);
    hold(9); run(1500);
    char amps[48];
    strcpy(amps, v.amp);
    stage_jam_view(&v);
    CHECK(ui_open() && !strcmp(v.amp, amps), "held: the amps stay: %s, %s", v.amp, amps);
    tap_on("Close"); run(60);

    tap_on("Touchq"); run(60); shot("17m_boards"); tap_on("Starts with"); run(60); tap_on("Pair three"); run(60);
    CHECK(lib_tone(lib.board[boards].amp) && !strcmp(lib_tone(lib.board[boards].amp)->name, "Pair three"), "it starts with those");
    tap_on("Make a copy"); run(60); name_it("Copy"); run(1500);
    stage_jam_view(&v);
    CHECK(lib.boards == boards + 2 && !strcmp(v.board, "Copyq") && !memcmp(lib.board[boards].sw, lib.board[boards + 1].sw, sizeof(lib.board[0].sw)), "a copy: %s", v.board);
    check_jam("the copy", "Pair three");
    CHECK(stage_fav(jam_fav("Cloud")->id, &f), "Cloud");
    f.p[1] ^= 5;
    stage_fav_try(&f); run(300);
    CHECK(stage_fav_changed(f.id), "a change");
    tap_on("Copyq"); run(60); tap_on("Touchq"); run(1500);
    CHECK(!stage_fav_changed(f.id), "gone with the board");
    for (int i = 0; i < 2; i++) {
        stage_jam_view(&v);
        tap_on(v.board); run(60); tap_on("Delete"); run(60); tap_on(LV_SYMBOL_TRASH "  Delete"); run(1500);
        if (!i) stage_jam(9), run(300);
    }
    CHECK(lib.boards == boards && lib.board[0].id == 4 && lib.board[1].id == 7, "deleted: %d", lib.boards);
    while (lib.favs > favs) stage_fav_delete(lib.fav[favs].id);
    stage_jam(4); run(2500);

    stage_jam(-1); run(2500);                                        // into jam mode from a song's sound
    stage_chain(&c);
    int fx = -1;
    for (int i = 0; i < c.count; i++) if (c.fx[i].on && c.fx[i].cat >= 2 && c.fx[i].cat < FX_AMP) fx = i;
    CHECK(fx >= 0, "an effect to take");
    page_block(c.fx[fx].block); run(60); shot("17n_song_effect"); tap_on("Favorite"); run(60); name_it("From a song"); run(60);
    CHECK(lib.favs == favs + 1 && !memcmp(lib.fav[favs].p, c.fx[fx].p, 4) && find_text(ui_open(), "Saved"), "a favorite of the song's %s", c.fx[fx].name);
    page_part(); run(60); tap_on("Save the amps"); run(60); name_it("Song amps"); run(60);
    CHECK(lib.tones == tones + 1 && lib.tone[tones].amp && tone_amps_only(&lib.tone[tones].st) && lib.tone[tones].asset[0].hash == lib_tone(lib.tone[tones].id)->asset[0].hash, "its amps");
    CHECK(find_text(ui_open(), "Saved as an amp preset"), "said so");
    tap_on("Close"); run(60);
    check_sound("the song plays on");
    stage_jam(4); run(2500); stage_jam_amp(lib.tone[tones].id); run(2500);
    check_jam("the song's amps", "Song ampsq");
    CHECK(stage_tone_delete(lib.tone[tones].id) == ESP_OK, "deleted");
    stage_fav_delete(lib.fav[favs].id);
    CHECK(lib.favs == favs && lib.tones == tones && lib.boards == boards, "all as it was: %d, %d, %d", lib.favs, lib.tones, lib.boards);
}

static void jam(void)
{
    printf("== jam mode\n");
    stage_goto(0, 4); run(3000);
    press(3); run(1500);
    check_sound("before it");
    const int had = lib.tones;
    stage_jam_t v;

    tap_on("Menu"); tap_on("  Jam mode"); run(3000);             // nothing made yet: the song's amps, an empty board
    stage_jam_view(&v);
    CHECK(stage_jamming() && v.on && !v.amps && !v.wait && !strcmp(v.board, "Jam") && !v.tile[0].job, "empty: %d %s", v.amps, v.board);
    jam_tap(0); jam_tap(9);
    shot("16_jam_empty");
    tap_on("Song mode"); run(1500);
    CHECK(!stage_jamming(), "back");
    check_sound("back from an empty board");

    // Three amp presets, the page's way; eight favourites; two boards
    uint16_t id[3];
    static const char *const NAME[3] = { "Pair one", "Pair two, a longer name", "Pair three" };
    int n = 0;
    for (int i = 0; i < had && n < 3; i++) {
        static tone_t t;
        static char js[2 * ORL_STATE_FULL + 600];
        t = lib.tone[i];
        jam_amps(&t.st);
        int k = sprintf(js, "{\"amp\":1,\"name\":\"%s\",\"st\":\"", NAME[n]);
        for (int b = 0; b < ORL_STATE_FULL; b++) k += sprintf(js + k, "%02x", t.st.b[b]);
        k += sprintf(js + k, "\",\"a\":[");
        for (int a = 0; a < 4; a++) {
            k += sprintf(js + k, a ? ",\"" : "\"");
            if (t.asset[a].a.present) k += sprintf(js + k, "%016llx", (unsigned long long)t.asset[a].hash);
            k += sprintf(js + k, "\"");
        }
        sprintf(js + k, "]}");
        if (stage_tone_put(js, &id[n]) == ESP_OK) n++;
    }
    CHECK(n == 3, "%d presets", n);
    char *all = stage_library();
    cJSON *root = cJSON_Parse(all), *l = cJSON_GetObjectItem(root, "lib");
    uint32_t rev = (uint32_t)cJSON_GetObjectItem(root, "rev")->valueint;
    free(all);
    cJSON_ReplaceItemInObject(l, "favs", cJSON_Parse("["
        "{\"id\":1,\"name\":\"RAT\",\"m\":26,\"before\":true,\"p\":[72,58,76,0]},{\"id\":2,\"name\":\"Chorus\",\"m\":48,\"p\":[28,52,48,24],\"vol\":90},"
        "{\"id\":3,\"name\":\"Tremolo\",\"m\":59,\"p\":[44,74,86,12]},{\"id\":4,\"name\":\"Ping-Pong\",\"m\":73,\"p\":[46,46,36,72],\"div\":1,\"vol\":90},"
        "{\"id\":5,\"name\":\"Twin Echo\",\"m\":11,\"p\":[52,58,52,40]},{\"id\":6,\"name\":\"Cloud\",\"m\":86,\"p\":[90,50,60,127],\"vol\":90},"
        "{\"id\":7,\"name\":\"Drop Tune\",\"m\":69,\"before\":true,\"p\":[11,32,108,127],\"vol\":90},{\"id\":8,\"name\":\"Big Shimmer for ever\",\"m\":84,\"p\":[98,36,58,86],\"vol\":90},"
        "{\"id\":9,\"name\":\"Hall\",\"m\":80,\"p\":[62,54,34,96]}]"));
    cJSON_ReplaceItemInObject(l, "boards", cJSON_Parse("["
        "{\"id\":4,\"name\":\"Ambient\",\"sw\":[[1,1],[1,2],[1,3],[1,4],[1,5],[1,6],[1,9],[1,8],[2,0],[3,0]],\"exp\":[[8,6,2,10,110],[12,0,0,0,127]]},"
        "{\"id\":4,\"name\":\"Twice\"},{\"id\":5,\"name\":\"\"},{\"id\":6,\"name\":\"Bad\",\"sw\":[[9,0]]},"
        "{\"id\":7,\"name\":\"Tools\",\"sw\":[[1,1],[1,6],[1,99],[0,0],[4,0],[5,0]],\"exp\":[[1,0,0,0,0],[9,0,0,20,100]]}]"));
    cJSON_GetObjectItem(cJSON_GetArrayItem(cJSON_GetObjectItem(l, "boards"), 4), "name");
    cJSON_AddNumberToObject(cJSON_GetArrayItem(cJSON_GetObjectItem(l, "boards"), 4), "amp", id[1]);
    char *out = cJSON_PrintUnformatted(l);
    CHECK(stage_library_set(out, &rev, "") == ESP_OK && lib.favs == 9 && lib.boards == 2 && lib.board[0].sw[7].fav == 8 && lib.board[0].exp[0].hi == 110 && lib.board[1].amp == id[1],
          "boards: %d", lib.boards);
    free(out);
    cJSON_DeleteItemFromObject(l, "boards");             // a page from before 3.40
    out = cJSON_PrintUnformatted(l);
    CHECK(stage_library_set(out, &rev, "") == ESP_OK && lib.boards == 2, "kept: %d", lib.boards);
    free(out);
    cJSON_Delete(root);

    s_cpu_model = true;
    s_cpu_more = -100;                                   // this pedal's amps need 10% less than the table says
    s_ped_there = true;
    tap_on("Menu"); tap_on("  Jam mode"); run(3500);
    check_jam("started", "Pair one");
    CHECK(s_ped_watch & PEDALS_STAGE, "the pedals are read");
    shot("16_jam");
    const int sel = s_selects;
    int writes = s_writes, types = s_types;
    jam_tap(0); jam_tap(1); jam_tap(3); jam_tap(5);
    check_jam("four on", "Pair one");
    for (int i = 0; i < 4; i++) CHECK(jam_on((const int[]){ 0, 1, 3, 5 }[i]), "tile %d", i);
    CHECK(at_order(jam_block("Ping-Pong")) < at_order(jam_block("Cloud")), "the delay before the reverb");
    shot("16b_jam_on");
    jam_tap(3); jam_tap(3);
    check_jam("off and on", "Pair one");
    CHECK(s_types == types, "what is loaded only goes on and off");
    jam_tap(6);                                          // a third reverb: in the place of one that is off
    check_jam("a second reverb on", "Pair one");
    CHECK(jam_on(5) && jam_on(6), "both reverbs");
    jam_tap(6); jam_tap(6);
    jam_tap(7);                                          // both on: the older one goes
    check_jam("a third reverb", "Pair one");
    CHECK(!jam_on(5) && jam_on(6) && jam_on(7), "instead of the older");
    CHECK(s_selects == sel, "no preset change for any of it");

    // Another kind of effect in a block, at the output level the one before had: 1.4.18 and later take the level away
    jam_tap(7); jam_tap(6); jam_tap(1);                  // Chorus off
    CHECK(!jam_on(1), "Chorus is off");
    const int chorus = jam_block("Chorus");
    if (stage_more()) CHECK(chorus >= 0 && s_live_v16[3 + chorus] == 90, "Chorus in block %d at 90", chorus);
    types = s_types;
    stage_lock(); lib.board[0].sw[1].fav = 7; stage_edited(); stage_unlock(); run(1500);
    jam_tap(1);
    check_jam("Drop Tune for Chorus", "Pair one");
    CHECK(jam_on(1) && s_types > types && jam_block("Chorus") < 0, "in its place");
    jam_tap(1);
    stage_lock(); lib.board[0].sw[1].fav = 2; stage_edited(); stage_unlock(); run(1500);
    jam_tap(1); jam_tap(6); jam_tap(7);
    check_jam("Chorus again", "Pair one");

    // The amps: the neighbours are loaded, the effects stay
    jam_tap(7); jam_tap(6); run(2500);
    writes = s_writes;
    jam_tap(9);
    check_jam("amp up", NAME[1]);
    CHECK(s_selects == sel + 1 && jam_on(0) && jam_on(1) && jam_on(3), "at once, with its effects: %d", s_selects - sel);
    shot("16c_jam_amp");
    jam_tap(9); check_jam("up again", "Pair three");
    jam_tap(9); check_jam("round", "Pair one");
    jam_tap(8); check_jam("down", "Pair three");
    run(2500);
    CHECK(s_writes == writes, "all three were loaded already: %d more", s_writes - writes);
    jam_tap(8); jam_tap(8); check_jam("two down", "Pair one");
    for (int i = 0; i < 60; i++) { stage_jam_press(rand() % 10, true); run(rand() % 30); }
    run(3000);
    stage_jam_view(&v);
    check_jam("after random presses", v.amp);
    for (int i = 0; i < 8; i++) if (jam_on(i)) jam_tap(i);
    for (int i = 0; i < 3 && (stage_jam_view(&v), strcmp(v.amp, "Pair one")); i++) {
        jam_tap(9);
        stage_view_t why;
        stage_view(&why);
        if (why.note[0]) printf("   %s\n", why.note);
    }
    check_jam("all off", "Pair one");

    // CPU: refused beforehand by what is known, or undone by what the pedal says
    run(1500);
    const tone_t *t = lib_tone(id[0]);
    orl_state_t st = s_live;
    jam_tap(5); run(1500);
    check_jam("measured", "Pair one");
    st = s_live;
    s_cpu_more = 930 - jam_cost(&st, t);                 // 93%: what plays clean
    stage_lock(); stage_edited(); stage_unlock(); run(1500);
    CHECK(s_status.ping.cpu == 93, "%d%%", s_status.ping.cpu);
    const int msgs = s_live_msgs;
    jam_tap(7);
    stage_jam_view(&v);
    stage_view_t sv;
    stage_view(&sv);
    CHECK(!v.tile[7].on && v.tile[7].no && strstr(sv.note, "Big Shimmer for ever would take the pedal to 103% CPU") && s_live_msgs == msgs, "refused: %s", sv.note);
    run(100);
    shot("16d_jam_refused");
    jam_tap(0); run(1500);
    check_jam("a light one fits", "Pair one");
    CHECK(jam_on(0) && jam_on(5), "94%%: %d", s_status.ping.cpu);
    jam_tap(0); run(1500);
    s_cpu_heavy = 3 << 3 | 2;                            // the RAT needs 8% more than the table says
    jam_tap(0);
    CHECK(jam_on(0), "on at first");
    run(1200);
    stage_view(&sv);
    CHECK(!jam_on(0) && jam_on(5) && strstr(sv.note, "RAT is off again: it took the pedal to 102% CPU"), "undone: %s", sv.note);
    check_jam("undone", "Pair one");
    run(1500);
    jam_tap(0);
    stage_view(&sv);
    CHECK(!jam_on(0) && strstr(sv.note, "RAT would take the pedal to 102%"), "learned: %s", sv.note);
    s_cpu_heavy = 0;
    s_cpu_more = -100;
    stage_lock(); stage_edited(); stage_unlock(); run(1500);

    // The tempo, the expression pedals
    jam_tap(3);
    const int was = orl_fx(&s_live, jam_block("Ping-Pong"))[2];
    stage_jam(7); run(2500);                             // the other board, with its own amps
    check_jam("the other board", NAME[1]);
    CHECK(jam_on(1) && !jam_on(0), "an effect on both boards stays on");
    stage_jam_view(&v);
    CHECK(!v.tile[2].job && !v.tile[3].job && !strcmp(v.exp[0].name, "Volume") && !strncmp(v.exp[1].name, "Amp 1: ", 7), "%d %d %s %s", v.tile[2].job, v.tile[3].job, v.exp[0].name, v.exp[1].name);
    for (int i = 0; i < 5; i++) { jam_tap(4); run(369); }
    stage_jam_view(&v);
    CHECK(abs(v.bpm_x10 - 1500) < 40, "tapped %d", v.bpm_x10);
    stage_pedals((const uint16_t[]){ 270, 2990 }); run(60);
    CHECK(orl_fx(&s_live, 3)[2] == 100, "amp 1 at the toe: %d", orl_fx(&s_live, 3)[2]);
    CHECK(s_live.b[ORL_ST_SPLIT] && tone_exp_mixer(&s_live) ? !s_live.b[ORL_ST_SPLIT + 3] : !orl_fx(&s_live, 3)[3], "silent at the heel");
    shot("16e_jam_tools");
    jam_tap(5);
    CHECK(s_status.tuner.on, "the tuner");
    orl_tuner(false); run(100);
    stage_jam(4); run(2500);
    jam_tap(3); run(100);
    CHECK(orl_fx(&s_live, jam_block("Ping-Pong"))[2] != was, "the delay follows the tapped tempo");
    if (!jam_on(5)) jam_tap(5);
    stage_pedals((const uint16_t[]){ 2990, 270 }); run(60);
    CHECK(orl_fx(&s_live, 3)[2] == orl_fx_c(&lib_tone(id[1])->st, 3)[2], "amp 1 is as the preset has it again: %d", orl_fx(&s_live, 3)[2]);
    int cl = -1;
    for (int b = 0; b < 12; b++) if (orl_fx(&s_live, b)[1] == (10 << 3 | 6)) cl = b;
    CHECK(cl >= 0 && orl_fx(&s_live, cl)[4] == 110, "the Cloud's mix at the toe: %d", cl < 0 ? -1 : orl_fx(&s_live, cl)[4]);
    if (s_live.b[ORL_ST_SPLIT]) CHECK(s_live.b[ORL_ST_SPLIT + 8] == 0, "all amp A: %d", s_live.b[ORL_ST_SPLIT + 8]);
    stage_pedals((const uint16_t[]){ 270, 2990 }); run(60);
    CHECK(orl_fx(&s_live, cl)[4] == 10, "and at the heel: %d", orl_fx(&s_live, cl)[4]);
    if (s_live.b[ORL_ST_SPLIT]) CHECK(s_live.b[ORL_ST_SPLIT + 8] == 127, "all amp B: %d", s_live.b[ORL_ST_SPLIT + 8]);
    for (int i = 0; i < 8; i++) stage_pedals(NULL);
    run(60);
    CHECK(orl_fx(&s_live, cl)[4] == 60, "without a pedal its own: %d", orl_fx(&s_live, cl)[4]);

    // What else can happen
    master_eq_t eq = MASTER_FLAT;
    eq.ext[1] = 80;
    stage_master_set(&eq); run(300);
    check_jam("with the master EQ", NAME[1]);
    int bands = 0;
    for (int b = 0; b < 12; b++) bands += b != 3 && b != 4 && orl_fx(&s_live, b)[0] && orl_fx(&s_live, b)[1] == (FX_EQ << 3 | 6);
    CHECK(bands, "it plays");
    stage_master_set(&s_eq); run(300);
    tone_t e = *lib_tone(lib.role[ROLE_LEAD]);
    CHECK(edit_send(e.id, &e, true) == ESP_OK, "a sound on the page"); run(2500);
    stage_jam_view(&v);
    s_at = v.bpm_x10, s_at_tapped = true;                                  // the tempo tapped in above
    check_edit("heard over the jam", &e);
    s_at = 0, s_at_tapped = false;
    jam_tap(8); run(2500);
    check_jam("a switch comes back to it", "Pair one");
    unplug(); run(300);
    jam_tap(0); jam_tap(9); jam_tap(8);
    plug(); run(4000);
    stage_jam_view(&v);
    check_jam("after replugging", v.amp);
    all = stage_now();
    CHECK(strstr(all, "\"jam\":{\"board\":4,\"name\":\"Ambient\""), "%s", all);
    free(all);
    tap_on("Ambient"); run(60); shot("16f_boards"); tap_on("Tools"); run(2500);
    check_jam("chosen on the screen", NAME[1]);
    tap_on("Menu"); run(60);
    CHECK(!find_text(lv_scr_act(), "Adjust the part"), "no part to adjust");
    tap_on("Close"); run(2500);
    uint16_t kept[3];
    size_t k = sizeof(kept);
    CHECK(nvs_get_blob(1, "jam", kept, &k) == ESP_OK && kept[0] == 1 && kept[1] == 7 && kept[2] == id[1], "kept for a restart: %d %d %d", kept[0], kept[1], kept[2]);

    if (only("chain")) jam_look(), jam_saved();
    if (only("touch")) jam_touch();
    stage_jam(7); run(2500);

    stage_lock();                                        // the board in use is deleted on the page
    lib.board[1].id = 99;
    stage_unlock();
    stage_edited(); run(2500);
    CHECK(stage_jam_board() == 4 && stage_jamming(), "the first one instead: %d", stage_jam_board());
    check_jam("its board is gone", NAME[1]);
    stage_lock();
    lib.board[1].id = 7;
    stage_unlock();
    stage_edited(); run(2500);
    check_jam("and back", NAME[1]);

    tap_on("Song mode"); run(2500);
    CHECK(!stage_jamming(), "back to the songs");
    check_sound("the song again");
    stage_jam(0); run(1500);
    stage_step(1); run(2500);
    CHECK(!stage_jamming(), "a song leaves it");
    check_sound("the next song");
    for (int i = 0; i < 3; i++) CHECK(stage_tone_delete(id[i]) == ESP_OK, "deleted");
    CHECK(lib.tones == had && lib.board[1].amp == 0, "gone from the board too");
    s_cpu_model = false;
    run(1500);
}

static void extra_switches(void)
{
    printf("== learning the footswitches\n");
    size_t n = 8;
    uint8_t p[10];
    CHECK(foot_number(8) == 8 && foot_number(9) == 9 && nvs_get_blob(1, "pins", p, &n) == ESP_OK && n == 8, "ten, eight of them where older versions look");
    foot_learn_extra();
    CHECK(!strcmp(foot_learning(), "EXTRA 1") && !foot_learn_done(), "%s", foot_learning());
    CHECK(foot_learn_press(3) && !strcmp(foot_learning(), "EXTRA 1"), "one that is in use doesn't count");
    foot_learn(false);
    CHECK(foot_number(8) == 8 && foot_number(9) == 9, "stopped: as before");
    foot_learn_extra(); foot_learn_press(12); foot_learn_press(11);
    CHECK(!foot_learning() && foot_number(12) == 8 && foot_number(11) == 9 && foot_number(8) == -1 && foot_number(5) == 5, "the two new ones");
    foot_learn(true);
    for (int i = 0; i < 8; i++) { CHECK(!foot_learn_done(), "not yet"); foot_learn_press((uint8_t)i); }
    CHECK(foot_learning() && foot_learn_done(), "a board with eight can stop here");
    run(60); shot("17_learn_extra");
    tap_on("Done"); run(60);
    CHECK(!foot_learning() && foot_number(7) == 7 && foot_number(12) == -1, "eight");
    foot_load();
    CHECK(!foot_learning() && foot_number(7) == 7 && foot_number(12) == -1, "and after a restart");
    foot_learn_extra(); foot_learn_press(8); foot_learn_press(9);
    foot_load();
    CHECK(foot_number(8) == 8 && foot_number(9) == 9, "ten after a restart");
}

static void own_tempos(void)
{
    printf("== a sound's own tempo\n");
    stage_goto(0, 4); run(3000);
    press(3); run(1500);
    const song_t *s = stage_song();
    const tone_t *lt = lib_tone(s->part[0].tone);
    if (!lt) lt = lib_tone(lib.role[s->part[0].role]);
    tone_t t = *lt, back;
    const tone_t old = t;
    stage_view_t v;
    uint16_t id;
    char path[40], *js;
    struct stat f;
    sprintf(path, "lib/t%03u", t.id);
    CHECK(old.bpm_x10 == 0, "none to begin with");
    t.st.b[ORL_ST_TEMPO_DIV + 7] = 3;                                       // its delay follows the tempo
    orl_fx(&t.st, 7)[0] = 1, orl_fx(&t.st, 7)[1] = FX_DELAY << 3 | 2;
    CHECK(edit_send(t.id, &t, true) == ESP_OK, "at the song's tempo"); run(1500);
    check_edit("at the song's tempo", &t);
    const uint8_t time = orl_fx(&s_live, 7)[2];

    s_own = true, s_bpm = 90.5, s_at = 905;
    int sel = s_selects;
    CHECK(edit_send(t.id, &t, true) == ESP_OK, "at its own"); run(300);
    check_edit("at its own tempo", &t);
    CHECK(orl_fx(&s_live, 7)[2] != time, "the delay follows it");
    CHECK(s_selects == sel, "no restart");
    stage_view(&v);
    CHECK(v.bpm_x10 == 905 && !v.tapped, "shown: %d", v.bpm_x10);
    js = stage_now();
    CHECK(js && strstr(js, "\"bpm\":90.5,") && strstr(js, "\"tempo\":\"sound\""), "the page is told: %s", js);
    free(js);
    CHECK(stage_edit_keep(NULL, &id) == ESP_OK, "saved"); run(5000);
    CHECK(store_read_tone(path, &back) && back.bpm_x10 == 905, "on disk: %d", back.bpm_x10);
    CHECK(stat(path, &f) == 0 && f.st_size == file_size(&t), "in the form older versions read");
    js = stage_edit_get(t.id);
    CHECK(js && strstr(js, "\"bpm\":90.5"), "the page gets it");
    free(js);

    press(4); run(800);                                                     // on stage the song's tempo counts
    stage_view(&v);
    CHECK(v.bpm_x10 == s->bpm_x10, "a part plays at the song's tempo, got %d", v.bpm_x10);
    check_sound("another part");
    press(3); run(800);
    check_sound("the part with this sound");
    s_own = false, s_at = 0;                                                // edited from a song part: the song's too
    CHECK(edit_send(t.id, &t, true) == ESP_OK, "from a part"); run(300);
    check_edit("from a part", &t);
    s_own = true;                                                           // a footswitch tap is heard over it
    CHECK(edit_send(t.id, &t, true) == ESP_OK, "by itself again"); run(300);
    for (int i = 0; i < 5; i++) { stage_button(0, true); stage_button(0, false); run(499); }
    stage_view(&v);
    CHECK(v.tapped && abs(v.bpm_x10 - 1200) <= 30, "tapped over it: %d", v.bpm_x10);
    stage_edit_end(); run(300);
    CHECK(stage_tempo(0) == ESP_OK, "the song's tempo"); run(300);

    t.st.b[ORL_ST_EQ_OWN + 5 * ORL_EQ_OWN] = 0;
    s_bpm = -1, s_own = false;                                              // a page from before 3.19 doesn't take it away
    t.st.b[ORL_ST_TEMPO_DIV + 7] = 2;
    CHECK(edit_send(t.id, &t, true) == ESP_OK && stage_edit_keep(NULL, &id) == ESP_OK, "saved by an older page"); run(5000);
    CHECK(lib_tone(t.id)->bpm_x10 == 905 && store_read_tone(path, &back) && back.bpm_x10 == 905, "still there");
    s_bpm = 5000;                                                           // nonsense: none
    CHECK(edit_send(t.id, &old, true) == ESP_OK && stage_edit_keep(NULL, &id) == ESP_OK, "as it was"); run(5000);
    CHECK(store_read_tone(path, &back) && back.bpm_x10 == 0 && tone_key(&back, &back.st) == tone_key(&old, &old.st), "as it was on disk");
    s_bpm = -1;
    stage_edit_end(); run(1500);
    check_sound("after its own tempo");
}

static void edit_sounds(void)
{
    printf("== editing a sound on the web page\n");
    int set, pos;
    stage_where(&set, &pos);
    stage_goto(0, 4); run(3000);
    press(3); run(1500);
    check_sound("before editing");
    const song_t *s = stage_song();
    const tone_t *lt = lib_tone(s->part[0].tone), *dual = NULL;
    if (!lt) lt = lib_tone(lib.role[s->part[0].role]);
    for (int i = 0; i < lib.tones; i++) if (lib.tone[i].asset[1].a.present && lib.tone[i].id != lt->id) dual = &lib.tone[i];
    const int id = lt->id, before = lib.tones;
    tone_t t = *lt, other = *dual;
    const tone_t old = t;
    char *js = stage_edit_get(id);
    CHECK(js && !strstr(js, "draft") && !stage_edit_get(999), "opened");
    free(js);

    int sel = s_selects;
    CHECK(edit_send(id, &t, true) == ESP_OK && s_selects == sel, "opening isn't heard");
    orl_fx(&t.st, 7)[3] ^= 5; orl_fx(&t.st, 3)[2] = 31; orl_fx(&t.st, 5)[4] = 90;
    t.st.b[ORL_ST_SPLIT + 3] = 80; t.st.b[ORL_ST_SPLIT + 5] = 20;
    CHECK(edit_send(id, &t, true) == ESP_OK && s_selects == sel, "settings change while it plays");
    check_edit("settings", &t);
    const int msgs = s_live_msgs;
    const orl_state_t was = played(&t);
    t.st.b[ORL_ST_FX_TONE] = 40; t.st.b[ORL_ST_FX_TONE + 3] = 90; t.st.b[ORL_ST_FX_TONE + 4] ^= 1;   // cuts, kill dry
    if (s_fw68) t.st.b[ORL_ST_DUCK] = 50, t.st.b[ORL_ST_MOTION] = 30;
    if (s_fw73) t.st.b[ORL_ST_REV_EXT] = 3;                                                       // -1 oct
    t.st.b[ORL_ST_MTAP] = 7; t.st.b[ORL_ST_MTAP + 2] = 20; t.st.b[ORL_ST_MTAP + 6] = 0;             // taps of block 7
    t.st.b[ORL_ST_EQ_EXT + 1] = 80; t.st.b[ORL_ST_EQ_EXT + 31] |= 4;                              // EQ bands
    if (s_fw68) t.st.b[ORL_ST_EQ_CUT] = 20;   // low cut (1.3.60's cuts are global: the master EQ would step aside)
    // The master EQ's bands, and its cuts where they are the preset's, stand in for the sound's own
    const orl_state_t now = played(&t);
    const bool cuts = memcmp(was.b + ORL_ST_EQ_CUT, now.b + ORL_ST_EQ_CUT, 2);
    int eq = cuts || memcmp(was.b + ORL_ST_EQ_EXT, now.b + ORL_ST_EQ_EXT, 32);
    if (s_fw81) {                        // one for each of the sound's band EQs, one for block 5's cuts
        eq = 0;
        for (int b = 0; b < ORL_EQ_BLOCKS; b++) eq += (band_eq(&now, b) && memcmp(orl_eq_bands(&was, b), orl_eq_bands(&now, b), 32)) || (cuts && b == 5);
    }
    CHECK(edit_send(id, &t, true) == ESP_OK && s_selects == sel, "the whole preset's settings change while it plays");
    CHECK(s_live_msgs == msgs + 2 + eq, "one message each (%d)", s_live_msgs - msgs);
    check_edit("the whole preset's settings", &t);
    CHECK(edit_send(id, &t, true) == ESP_OK && s_live_msgs == msgs + 2 + eq, "nothing again when nothing changed");
    run(2500);
    CHECK(s_selects == sel, "still the same");
    tone_knobs_out(&t.st);
    js = stage_edit_get(id);
    CHECK(strstr(js, "draft"), "a page that comes back finds the changes");
    free(js);

    orl_fx(&t.st, 11)[0] = 1; orl_fx(&t.st, 11)[1] = FX_FILTER << 3;       // another effect, elsewhere in the chain
    uint8_t *o = t.st.b + ORL_ST_ORDER, x = o[1]; o[1] = o[2]; o[2] = x;
    CHECK(edit_send(id, &t, true) == ESP_OK, "type and order"); run(1000);
    CHECK(s_selects == sel + 1, "one fade for a new effect (%d)", s_selects - sel);
    check_edit("type and order", &t);
    t.asset[0] = other.asset[0]; t.asset[1] = other.asset[1];
    CHECK(edit_send(id, &t, true) == ESP_OK, "amps"); run(1000);
    check_edit("amps", &t);
    for (int i = 0; i < 40; i++) {                                         // an impatient hand
        orl_fx(&t.st, i % 2 ? 9 : 6)[1] = (uint8_t)((i % 3 ? FX_DRIVE : FX_COMP) << 3 | i % 4);
        orl_fx(&t.st, 8)[2] = (uint8_t)i;
        CHECK(edit_send(id, &t, true) == ESP_OK, "change %d", i);
        run(20 + rand() % 60);
    }
    run(1500);
    check_edit("many changes", &t);
    shot("26_editing");

    // The page's audition: only path A or B is heard, in the centre, at once. What is kept stays as it is.
    tone_t two = t;
    uint8_t *sp = two.st.b + ORL_ST_SPLIT;
    sp[0] = 1; sp[1] = 0; sp[3] = 90; sp[4] = 100; sp[5] = 12; sp[6] = 115; sp[8] = 64;
    CHECK(edit_send(id, &two, true) == ESP_OK, "two paths"); run(1000);
    check_edit("two paths", &two);
    sel = s_selects;
    const uint8_t *live = s_live.b + ORL_ST_SPLIT;
    s_solo = 1;
    CHECK(edit_send(id, &two, true) == ESP_OK, "only A"); run(300);
    CHECK(s_selects == sel && live[8] == 0 && live[5] == 64 && live[6] == 115 && live[3] == 90 && live[4] == 100,
          "only A, in the centre (blend %d, pans %d %d)", live[8], live[5], live[6]);
    js = stage_edit_get(id);
    char want[20], *st = js ? strstr(strstr(js, "\"draft\""), "\"st\":\"") : NULL;
    for (int i = 0; i < 9; i++) sprintf(want + 2 * i, "%02x", sp[i]);
    CHECK(st && !strncmp(st + 6 + 2 * ORL_ST_SPLIT, want, 18), "the page finds the mixer as it is");
    free(js);
    s_solo = 2;
    CHECK(edit_send(id, &two, true) == ESP_OK, "only B"); run(300);
    CHECK(s_selects == sel && live[8] == 127 && live[6] == 64 && live[5] == 12, "only B (blend %d, pans %d %d)", live[8], live[5], live[6]);
    sp[4] = 110;                                                            // changed meanwhile
    CHECK(edit_send(id, &two, true) == ESP_OK, "B's level"); run(300);
    CHECK(live[4] == 110 && live[8] == 127, "a change while auditioning is heard");
    s_solo = 0;
    CHECK(edit_send(id, &two, true) == ESP_OK, "both"); run(300);
    CHECK(s_selects == sel && !memcmp(live, sp, 9), "both again, as they were");
    check_edit("after the audition", &two);
    s_solo = 1;
    CHECK(edit_send(id, &two, false) == ESP_OK, "not heard"); run(300);
    s_solo = 0;
    CHECK(edit_send(id, &t, true) == ESP_OK, "one path again"); run(1000);
    check_edit("one path again", &t);

    tone_t bad = t;
    orl_fx(&bad.st, 0)[1] = orl_fx(&bad.st, 1)[1] = orl_fx(&bad.st, 2)[1] = FX_DELAY << 3;
    CHECK(edit_send(id, &bad, true) == ESP_ERR_INVALID_ARG, "three delays");
    bad = t; bad.asset[0].a.present = false;
    CHECK(edit_send(id, &bad, true) == ESP_ERR_INVALID_ARG, "no amp");
    bad = t; bad.asset[2] = t.asset[0];
    CHECK(edit_send(id, &bad, true) == ESP_ERR_INVALID_ARG, "an amp as a cab");
    bad = t; bad.asset[1].hash++;
    CHECK(edit_send(id, &bad, true) == ESP_ERR_INVALID_ARG, "an unknown capture");
    CHECK(stage_edit_set("{oops") != ESP_OK && stage_edit_set("{\"id\":0}") != ESP_OK, "nonsense");
    check_edit("after refusals", &t);

    press(3); run(1500);
    check_sound("a part switch brings the part back");
    js = stage_now();
    CHECK(strstr(js, "\"edit\":0"), "the page knows");
    free(js);
    CHECK(edit_send(id, &t, true) == ESP_OK, "hear it again"); run(1000);
    check_edit("again", &t);
    stage_step(1); run(2500);
    check_sound("a song change too");
    stage_step(-1); run(2500);
    CHECK(edit_send(id, &t, true) == ESP_OK, "and again"); run(1000);

    uint16_t kept = 0;
    CHECK(stage_edit_keep(old.name, &kept) == ESP_ERR_INVALID_ARG && stage_edit_keep("", &kept) == ESP_ERR_INVALID_ARG, "names");
    CHECK(stage_edit_keep("Edited", &kept) == ESP_OK && lib.tones == before + 1 && kept != id, "a new sound");
    CHECK(memcmp(&lib_tone(id)->st, &old.st, sizeof(old.st)) == 0, "the old one stays");
    check_edit("kept", &t);
    stage_edit_end(); run(1500);
    check_sound("closed: the part as it was");
    CHECK(edit_send(id, &t, true) == ESP_OK, "once more"); run(1000);
    sel = s_selects;
    CHECK(stage_edit_keep(NULL, &kept) == ESP_OK && kept == id && lib.tones == before + 1, "overwritten");
    stage_edit_end(); run(2500);
    CHECK(s_selects == sel, "keeping and closing isn't heard");
    check_sound("kept for every part");
    CHECK(stage_saved() && stage_edit_keep(NULL, &kept) == ESP_ERR_NOT_FOUND, "written, and closed");

    // The knobs the pedal keeps twice, adjusted on the touchscreen: still there after leaving the song
    stage_tweak(3, TWEAK_P0, 25); stage_tweak(5, TWEAK_P0 + 1, 99); stage_tweak_end(KEEP_PART); run(2500);
    for (int i = 0; i < 6; i++) { stage_step(1); run(1500); }
    stage_goto(0, 4); run(2500);
    CHECK(orl_fx(&s_live, 3)[2] == 25 && orl_fx(&s_live, 5)[3] == 99, "Amp Input %d, EQ Mid %d", orl_fx(&s_live, 3)[2], orl_fx(&s_live, 5)[3]);
    check_sound("kept knobs");
    stage_part_reset();
    stage_goto(set, pos);
    for (int i = 0; i < lib.tones; i++) if (!strcmp(lib.tone[i].name, "Edited")) stage_tone_delete(lib.tone[i].id);
    run(2500);
    CHECK(stage_saved() && lib.tones == before, "tidied up");
}

// ---- captures added on the web page

static uint8_t s_put[32 + ORL_ASSET_MAX + 4];

static esp_err_t put(const char *name, float scale, float lufs, size_t bytes, uint32_t seed, uint64_t *hash)
{
    memset(s_put, 0, sizeof(s_put));
    strcpy((char *)s_put, name);
    memcpy(s_put + 24, &scale, 4);
    memcpy(s_put + 28, &lufs, 4);
    for (size_t i = 0; i < bytes; i += 4) {
        const float w = (float)(int)(seed * 7919 + i) / 10000;
        memcpy(s_put + 32 + i, &w, 4);
    }
    return stage_capture_put(s_put, 32 + bytes, hash);
}

static const capture_t *library_has(const char *name)
{
    for (int i = 0; i < lib.captures; i++) if (!strcmp(lib.capture[i].x.a.name, name)) return &lib.capture[i];
    return NULL;
}

static bool on_disk(char kind, uint64_t hash)
{
    char path[40];
    struct stat st;
    sprintf(path, "lib/%c%016llx", kind, (unsigned long long)hash);
    return stat(path, &st) == 0;
}

static esp_err_t tone_put(const char *name, const tone_t *t, uint16_t *id)
{
    char js[900];
    int n = sprintf(js, "{\"name\":\"%s\",\"st\":\"", name);
    for (int i = 0; i < ORL_STATE_LEN; i++) n += sprintf(js + n, "%02x", t->st.b[i]);
    n += sprintf(js + n, "\",\"a\":[");
    for (int k = 0; k < 4; k++) {
        n += sprintf(js + n, k ? ",\"" : "\"");
        if (t->asset[k].a.present) n += sprintf(js + n, "%016llx", (unsigned long long)t->asset[k].hash);
        n += sprintf(js + n, "\"");
    }
    sprintf(js + n, "]}");
    return stage_tone_put(js, id);
}

static void add_captures(void)
{
    printf("== captures and sounds added on the web page\n");
    uint64_t amp, cab, lng, spare, h;
    CHECK(put("Plexi", 0, -21.5f, ORL_NAM_BYTES, 1, &amp) == ESP_OK && put("V30", 1e-5f, NAN, ORL_IR_BYTES, 2, &cab) == ESP_OK
          && put("V30 long", 1e-5f, NAN, ORL_IR_LONG, 3, &lng) == ESP_OK && put("Spare", 0, NAN, ORL_NAM_BYTES, 4, &spare) == ESP_OK, "added");
    CHECK(put("Plexi 2", 0, -20, ORL_NAM_BYTES, 1, &h) == ESP_OK && h == amp && lib.captures == 4 && library_has("Plexi 2"), "the same once more");
    CHECK(put("", 0, 0, ORL_NAM_BYTES, 5, &h) && put("x", 0, 0, 100, 5, &h) && put("x", 1, 0, ORL_NAM_BYTES, 5, &h) && put("x", 0, 0, ORL_IR_BYTES, 5, &h)
          && put("x", NAN, 0, ORL_IR_BYTES, 5, &h) && put("caf\xe9", 0, 0, ORL_NAM_BYTES, 5, &h), "nonsense");
    memset(s_put + 32, 0xff, 4); strcpy((char *)s_put, "x");
    CHECK(stage_capture_put(s_put, 32 + ORL_NAM_BYTES, &h) == ESP_ERR_INVALID_ARG && lib.captures == 4, "a bad number in a capture");
    memset(s_put, 'x', 24);
    CHECK(stage_capture_put(s_put, 32 + ORL_NAM_BYTES, &h) == ESP_ERR_INVALID_ARG, "a name without an end");

    int set, pos;
    stage_where(&set, &pos);
    stage_goto(0, 4); run(3000);
    const song_t *s = stage_song();
    const tone_t *lt = lib_tone(s->part[0].tone);
    if (!lt) lt = lib_tone(lib.role[s->part[0].role]);
    tone_t t = *lt;
    const int before = lib.tones;
    const orl_asset_t is_amp = { .present = true, .len = ORL_NAM_BYTES }, is_cab = { .present = true, .len = ORL_IR_BYTES };
    t.asset[0] = (tone_asset_t){ is_amp, amp };
    t.asset[1].a.present = false;
    t.asset[2] = (tone_asset_t){ is_cab, cab };
    t.asset[3].a.present = false;
    CHECK(edit_send(lt->id, &t, true) == ESP_OK, "a new capture in the editor"); run(1000);
    check_edit("new capture", &t);
    CHECK(stage_capture_delete(amp) == ESP_ERR_INVALID_STATE, "in use by the editor");
    t.asset[2].hash = lng; t.asset[2].a.len = ORL_IR_LONG;
    CHECK(edit_send(lt->id, &t, true) == ESP_OK, "long IR"); run(1000);
    check_edit("long IR", &t);
    stage_edit_end(); run(1500);
    check_sound("back");

    uint16_t id = 0, same = 0;
    CHECK(tone_put("From OpenRig", &t, &id) == ESP_OK && lib.tones == before + 1, "a sound from a file");
    t.asset[2].hash = cab; t.asset[2].a.len = ORL_IR_BYTES;
    CHECK(tone_put("From OpenRig", &t, &same) == ESP_OK && same == id && lib.tones == before + 1 && lib_tone(id)->asset[2].hash == cab, "replaced");
    CHECK(tone_put("", &t, &same) && tone_put("A name that is longer than 23", &t, &same) && stage_tone_put("{oops", &same), "bad ones");
    tone_t bad = t;
    bad.asset[0].hash = 12345;
    CHECK(tone_put("Bad", &bad, &same) == ESP_ERR_INVALID_ARG && lib.tones == before + 1, "an unknown capture");

    stage_lock(); stage_set_tone(0, id); stage_edited(); stage_unlock(); run(2500);
    check_sound("a part plays the new sound");
    const int sel = s_selects;
    CHECK(stage_capture_rename(amp, "Marshall") == ESP_OK && !strcmp(lib_tone(id)->asset[0].a.name, "Marshall") && library_has("Marshall"), "renamed");
    CHECK(library_has("Marshall")->lufs == -20, "still as loud");
    CHECK(stage_capture_rename(amp, "") == ESP_ERR_INVALID_ARG && stage_capture_rename(99, "x") == ESP_ERR_NOT_FOUND, "bad names");
    run(2500);
    CHECK(s_selects == sel && stage_saved(), "renaming isn't heard");
    CHECK(stage_capture_delete(amp) == ESP_ERR_INVALID_STATE && stage_capture_delete(77) == ESP_ERR_NOT_FOUND, "in use by a sound");
    CHECK(stage_capture_delete(lng) == ESP_OK && !on_disk('c', lng) && lib.captures == 3, "deleted");
    char *js = stage_library();
    CHECK(strstr(js, "\"Marshall\",7484,-20,1]") && strstr(js, "\"V30\",2048,null,1]") && !strstr(js, "V30 long"), "the page's list");
    free(js);
    stage_lock(); stage_set_tone(0, 0); stage_edited(); stage_unlock();
    CHECK(stage_tone_delete(id) == ESP_OK, "the sound goes, its captures stay");
    stage_goto(set, pos); run(2500);
    CHECK(library_has("Marshall") && on_disk('a', amp) && on_disk('c', amp), "stays");
}

static void amps_and_favorites(void)
{
    printf("== amp presets and favourites\n");
    const int before = lib.tones;
    uint16_t id, id2, same;
    char path[32];
    static tone_t back;
    tone_t t = *lib_tone(lib.role[ROLE_LEAD]);
    static char js[2 * ORL_STATE_FULL + 600];
    const char *name = t.name;
    for (int pass = 0; pass < 2; pass++) {               // with its effects it isn't one
        if (pass) for (int b = 0; b < 12; b++) if (b != 3 && b != 4) jam_empty(&t.st, b);
        int n = sprintf(js, "{\"amp\":1,\"name\":\"%s\",\"st\":\"", name);
        for (int i = 0; i < ORL_STATE_FULL; i++) n += sprintf(js + n, "%02x", t.st.b[i]);
        n += sprintf(js + n, "\",\"a\":[");
        for (int k = 0; k < 4; k++) {
            n += sprintf(js + n, k ? ",\"" : "\"");
            if (t.asset[k].a.present) n += sprintf(js + n, "%016llx", (unsigned long long)t.asset[k].hash);
            n += sprintf(js + n, "\"");
        }
        sprintf(js + n, "]}");
        CHECK(stage_tone_put(js, &id) == (pass ? ESP_OK : ESP_ERR_INVALID_ARG) && lib.tones == before + pass, "amps only: %d", pass);
    }
    CHECK(lib_tone(id)->amp == 1 && id != lib.role[ROLE_LEAD] && !lib_tone(lib.role[ROLE_LEAD])->amp, "beside the sound with its name");
    CHECK(stage_tone_put(js, &same) == ESP_OK && same == id && lib.tones == before + 1, "replaced");
    char *all = stage_library();
    CHECK(strstr(all, "\"amp\":1"), "the page's list");
    free(all);
    const int sel = s_selects;
    CHECK(edit_send(id, &t, true) == ESP_OK, "edited"); run(1500);
    CHECK(s_selects > sel, "and heard");
    CHECK(stage_edit_keep("Other pair", &id2) == ESP_OK && lib_tone(id2)->amp == 1, "saved as another");
    orl_fx(&t.st, 7)[1] = 9 << 3;
    CHECK(edit_send(id2, &t, true) == ESP_ERR_INVALID_ARG, "no delay in it");
    stage_edit_end(); run(1000);
    CHECK(stage_tone_rename(id2, name) == ESP_ERR_INVALID_ARG && stage_tone_rename(id2, "Test Trem Wah") == ESP_OK && stage_tone_rename(id2, "Pair two") == ESP_OK, "names");
    run(4000);
    CHECK(stage_saved(), "saved");
    sprintf(path, "lib/t%03u", id2);
    CHECK(store_read_tone(path, &back) && back.amp == 1 && !strcmp(back.name, "Pair two"), "on disk");
    sprintf(path, "lib/t%03u", lib.role[ROLE_LEAD]);
    CHECK(store_read_tone(path, &back) && !back.amp, "a sound isn't one");
    tap_on("Menu"); tap_on("  Sounds"); tap_on("Lead:"); run(60);
    CHECK(find_text(lv_scr_act(), "Test Trem Wah") && !find_text(lv_scr_act(), "Pair two"), "not a sound to choose");
    tap_on("Close"); run(200);
    CHECK(stage_tone_delete(id) == ESP_OK && stage_tone_delete(id2) == ESP_OK && lib.tones == before, "deleted");

    all = stage_library();
    cJSON *root = cJSON_Parse(all), *l = cJSON_GetObjectItem(root, "lib");
    uint32_t rev = (uint32_t)cJSON_GetObjectItem(root, "rev")->valueint;
    free(all);
    cJSON_ReplaceItemInObject(l, "favs", cJSON_Parse("[{\"id\":3,\"name\":\"Slap\",\"m\":73,\"p\":[46,46,36,72],\"div\":2,\"vol\":70},"
        "{\"id\":3,\"name\":\"Twice\",\"m\":73},{\"id\":4,\"name\":\"Gate\",\"m\":8},{\"id\":5,\"name\":\"Loud\",\"m\":26,\"p\":[1,2,200,4]},"
        "{\"id\":9,\"name\":\"RAT\",\"m\":26,\"before\":true,\"p\":[72,58,76,0]}]"));
    char *out = cJSON_PrintUnformatted(l);
    CHECK(stage_library_set(out, &rev, "") == ESP_OK && lib.favs == 2 && lib.fav[0].div == 2 && lib.fav[0].vol == 70 && lib.fav[1].id == 9 && lib.fav[1].before
          && lib.fav[1].p[2] == 76, "the two good ones: %d", lib.favs);
    free(out);
    cJSON_DeleteItemFromObject(l, "favs");               // a page from before 3.39
    out = cJSON_PrintUnformatted(l);
    CHECK(stage_library_set(out, &rev, "") == ESP_OK && lib.favs == 2, "kept: %d", lib.favs);
    free(out);
    cJSON_Delete(root);
    run(2500);
}

static int playing_part(void)
{
    char *js = stage_now();
    cJSON *o = cJSON_Parse(js);
    const int part = cJSON_GetObjectItem(o, "part")->valueint;
    cJSON_Delete(o);
    free(js);
    return part;
}

static void tap_delay_mod2(void)         // on the top row of the song that is on: the standard layout has only parts
{
    stage_lock();
    song_t *s = stage_song();
    song_buttons(s, s->button);
    CHECK(!s->own_buttons && !s->button[0].type && !s->button[1].type && !s->button[2].type, "only parts by itself");
    memcpy(s->button, (btn_t[]){ { BTN_TAP }, { BTN_TOGGLE, FX_DELAY }, { BTN_TOGGLE, FX_MOD2 } }, 3 * sizeof(btn_t));
    s->own_buttons = true;
    stage_edited();
    stage_unlock();
    run(300);
}

static int s_part_box(int part)          // the button of a part of the song that is on
{
    btn_t b[SONG_BUTTONS];
    song_buttons(stage_song(), b);
    for (int i = 0; i < SONG_BUTTONS; i++) if (b[i].type == BTN_PART && b[i].arg == part) return i;
    return 0;
}

int main(int argc, char **argv)
{
    s_part_only = argc > 2 ? argv[2] : "";
    const bool second = argc > 1 && !strcmp(argv[1], "again");
    s_fw1420 = argc > 1 && !strcmp(argv[1], "fw1420");
    s_fw1419 = s_fw1420 || (argc > 1 && !strcmp(argv[1], "fw1419"));
    s_beat_fw = s_fw1419 || (argc > 1 && !strcmp(argv[1], "beat"));
    s_fw145 = s_beat_fw;
    s_fw141 = s_fw145 || (argc > 1 && !strcmp(argv[1], "fw141"));
    s_fw81 = s_fw141 || (argc > 1 && !strcmp(argv[1], "fw81"));
    s_fw73 = s_fw81 || (argc > 1 && !strcmp(argv[1], "fw73"));
    s_fw68 = s_fw73 || (argc > 1 && !strcmp(argv[1], "fw68"));
    if (s_fw68) printf("== pedal firmware %s%d\n", s_fw141 ? "1.4." : "1.3.", s_fw1420 ? 20 : s_fw1419 ? 19 : s_fw145 ? 5 : s_fw141 ? 1 : s_fw81 ? 81 : s_fw73 ? 73 : 68);
    setvbuf(stdout, NULL, _IONBF, 0);
    timeBeginPeriod(1);                  // else a Sleep(1) can take 15 ms, and the pedal seven times as long as it does
    s_pm = CreateSemaphoreA(0, 1, 1, 0);
    s_eq = MASTER_FLAT;
    load_presets("presets.bin");
    foot_load();
    if (foot_learning()) for (int i = 0; i < SWITCHES; i++) foot_learn_press((uint8_t)i);
    CHECK(!foot_learning() && foot_number(7) == 7, "learning");
    if (second) nvs_set_blob(1, "limiter", (uint8_t[]){ 1, 97 }, 2);       // what an earlier run saved
    if (second) nvs_set_blob(1, "trim", (uint8_t[]){ 77 }, 1);
    if (second) nvs_set_blob(1, "mode", (uint8_t[]){ 1 }, 1);
    if (second) nvs_set_blob(1, "jam", (uint16_t[]){ 1, 7, 0 }, 6);
    CHECK(store_start() == ESP_OK && stage_start() == ESP_OK, "start");

    lv_init();
    static lv_color_t buf[LCD_W * 24];
    static lv_disp_draw_buf_t db;
    static lv_disp_drv_t dd;
    static lv_indev_drv_t id;
    lv_disp_draw_buf_init(&db, buf, NULL, LCD_W * 24);
    lv_disp_drv_init(&dd);
    dd.hor_res = LCD_W; dd.ver_res = LCD_H; dd.flush_cb = flush; dd.draw_buf = &db;
    lv_disp_drv_register(&dd);
    lv_indev_drv_init(&id);
    id.type = LV_INDEV_TYPE_POINTER; id.read_cb = finger;
    lv_indev_drv_register(&id);
    ui_build();
    stage_view_t v;

    if (second) {                        // restart of the controller: everything must still be there
        printf("== restart\n");
        stage_lock();
        song_t *s = stage_song();
        CHECK(lib.tones == 8 && lib.songs == 52 && lib.sets == 1, "library: %d %d %d", lib.tones, lib.songs, lib.sets);
        s = NULL;
        for (int i = 0; i < lib.songs; i++) if (!strcmp(lib.song[i].name, "Can't Stop This Feeling")) s = &lib.song[i];
        CHECK(s && s->own_buttons && s->button[2].type == BTN_HOLD, "edits kept");
        s = NULL;
        for (int i = 0; i < lib.songs; i++) if (!strcmp(lib.song[i].name, "Are You Gonna Be My Girl")) s = &lib.song[i];
        CHECK(s && s->part[1].tweaks == 0 && s->bpm_x10 == 1400, "edits from the page kept");
        int own = 0;
        for (int i = 0; i < lib.songs; i++) {
            CHECK(strcmp(lib.song[i].name, "EDITED AFTER THE BACKUP"), "the backup was not restored");
            for (int p = 0; p < lib.song[i].parts; p++) own += lib.song[i].part[p].tweaks;
        }
        for (int i = 0; i < lib.tones; i++) own += 1000 * !strcmp(lib.tone[i].name, "My Clean");
        CHECK(own == 1000, "restored tones and settings: %d", own);
        const capture_t *c = library_has("Marshall"), *cab = library_has("V30");
        CHECK(lib.captures == 2 && c && cab && c->lufs == -20 && isnan(cab->lufs) && on_disk('a', c->x.hash) && on_disk('a', cab->x.hash), "captures kept");
        CHECK(!library_has("Spare"), "one whose data is gone is dropped");
        CHECK(lib.favs == 2 && !strcmp(lib.fav[0].name, "Slap") && lib.fav[1].before, "favourites kept: %d", lib.favs);
        for (int i = 0; i < lib.tones; i++) if (!strcmp(lib.tone[i].name, "Test Lead Glide")) CHECK(orl_fx(&lib.tone[i].st, 8)[2] == 77, "tone kept");
        stage_unlock();
        CHECK(lib.boards == 2 && !strcmp(lib.board[1].name, "Tools") && lib.board[0].exp[0].hi == 110 && stage_jamming(), "boards kept, and jam mode on: %d", lib.boards);
        plug();
        run(3000);
        stage_jam(-1);
        run(1500);
        check_sound("after restart");
        shot("12_after_restart");
        printf("%d failures, %d errors logged\n", sim_failures, sim_errors);
        return sim_failures != 0 || sim_errors != 0;
    }

    printf("== no pedal, then first connection\n");
    shot("01_no_pedal");
    for (int i = 0; i < 6; i++) press(i);
    plug();
    run(1500);
    shot("02_connected");
    check_sound("first connection");

    printf("== copy the presets through the touchscreen\n");
    touch(70, 440); shot("03_menu");
    tap_on("Update from a PC"); shot("03b_update"); tap_on("Close"); tap_on("Menu");
    tap_on("  Sounds"); shot("04_sounds");
    tap_on("Copy the pedal"); run(2500);
    CHECK(lib.tones == 9, "%d tones", lib.tones);
    stage_view(&v);
    if (!s_fw68) CHECK(strstr(v.note, "0 new, 0 updated, 5 unchanged"), "%s", v.note);
    if (s_fw68) {                        // every preset there uses 1.3.68 settings (x_used), ducking (and on 1.3.73 an interval) too
        CHECK(strstr(v.note, "0 new, 5 updated, 0 unchanged, 5 partly copied"), "%s", v.note);
        shot("04c_copied");
    }
    stage_goto(0, 7);
    shot("05b_long_title");
    stage_goto(0, 4);
    press(4);
    run(700);
    CHECK(orl_fx(&s_live, 9)[0] == 0, "glide off");
    stage_button(2, true); CHECK(orl_fx(&s_live, 9)[0] == 1, "glide held");
    shot("05c_glide");
    stage_button(2, false); CHECK(orl_fx(&s_live, 9)[0] == 0, "glide released");
    stage_goto(0, 0);
    run(1500);
    check_sound("first song");
    shot("05_stage");

    if (only("touch") || only("chain")) {
        jam();
        return finish();
    }
    if (only("input")) {
        input_level(false);
        latency(false);
        return finish();
    }
    if (only("sounds")) {
        s_eq.ext[1] = 90;                                // the master EQ as the main part sets it by hand
        if (s_fw68) s_eq.cut[0] = 40, s_eq.cut[1] = 100, s_eq.slopes = 1 | 3 << 2;
        stage_master_set(&s_eq); run(2500);
        own_eqs();
        own_dyneqs();
        own_tempos();
        pedals_in_a_sound();
        moves_in_a_sound();
        pedal_square();
        new_effects();
        wideners();
        return finish();
    }
    if (only("songs")) {
    printf("== every song and part of the setlist\n");
    int worst = 0, waits = 0, parts = 0;
    for (int pos = 0; pos < lib.set[0].count; pos++) {
        stage_lock();
        const song_t *s = stage_song();
        int n = s ? s->parts : 0;
        stage_unlock();
        stage_view(&v);
        if (!s) { CHECK(v.is_break, "break"); shot("06_break"); }
        for (int i = 0; i < 6; i++) {
            stage_view(&v);
            if (v.box[i].type != BTN_PART) continue;
            int64_t t = esp_timer_get_time();
            stage_button(i, true);
            stage_view(&v);
            waits += v.box[i].wait;
            while (v.box[i].wait && esp_timer_get_time() - t < 3000000) { Sleep(1); stage_view(&v); }
            int ms = (int)((esp_timer_get_time() - t) / 1000);
            if (ms > worst) worst = ms;
            check_sound("setlist");
            parts++;
            run(40);
        }
        (void)n;
        run(1200);                       // long enough to load the next song
        if (pos + 1 < lib.set[0].count) nav(true);
    }
    printf("   %d parts played, %d had to wait, longest %d ms, %d presets loaded\n", parts, waits, worst, s_writes);
    CHECK(waits == 0, "parts had to wait");

    printf("== the same setlist with every sound's delays on the song's tempo\n");
    static uint8_t divs[MAX_TONES][ORL_BLOCKS];
    stage_lock();
    for (int i = 0; i < lib.tones; i++) {
        memcpy(divs[i], lib.tone[i].st.b + ORL_ST_TEMPO_DIV, ORL_BLOCKS);
        for (int b = 0; b < ORL_BLOCKS; b++) if (tone_category(b, orl_fx(&lib.tone[i].st, b)[1]) == FX_DELAY) lib.tone[i].st.b[ORL_ST_TEMPO_DIV + b] = 1 + i % 5;
    }
    stage_unlock();
    stage_goto(0, 0);
    run(2500);
    int loads = s_writes;
    worst = waits = parts = 0;
    for (int pos = 0; pos < lib.set[0].count; pos++) {
        for (int i = 0; i < 6; i++) {
            stage_view(&v);
            if (v.box[i].type != BTN_PART) continue;
            int64_t t = esp_timer_get_time();
            stage_button(i, true);
            stage_view(&v);
            waits += v.box[i].wait;
            while (v.box[i].wait && esp_timer_get_time() - t < 3000000) { Sleep(1); stage_view(&v); }
            int ms = (int)((esp_timer_get_time() - t) / 1000);
            if (ms > worst) worst = ms;
            check_sound("own tempo");
            parts++;
            run(40);
        }
        run(2500);
        if (pos + 1 < lib.set[0].count) nav(true);
    }
    printf("   %d parts played, %d had to wait, longest %d ms, %d presets loaded\n", parts, waits, worst, s_writes - loads);
    CHECK(waits == 0, "parts had to wait");
    int64_t jump = esp_timer_get_time();
    stage_goto(-1, 45);                  // far from this one: how long until it sounds?
    do { Sleep(1); stage_view(&v); } while (v.box[3].wait && esp_timer_get_time() - jump < 3000000);
    printf("   jump to a song far from this one: %d ms\n", (int)((esp_timer_get_time() - jump) / 1000));
    check_sound("after a jump");
    stage_lock();
    for (int i = 0; i < lib.tones; i++) memcpy(lib.tone[i].st.b + ORL_ST_TEMPO_DIV, divs[i], ORL_BLOCKS);
    stage_unlock();

    printf("== fast scrolling and random presses\n");
    srand(1);
    for (int i = 0; i < 60; i++) nav(i % 7 > 2 && i < 40);
    for (int i = 0; i < 400; i++) {
        int r = rand() % 10;
        if (r < 7) { stage_button(rand() % 6, rand() % 3 != 0); run(rand() % 40); }
        else if (r < 9) nav(rand() % 2);
        else stage_goto(rand() % 2 - 1, rand() % 60);
    }
    stage_goto(0, 0);
    run(2500);
    press(3);
    check_sound("after random presses");
    return finish();
    }

    printf("== effects, hold, tap tempo\n");
    tap_delay_mod2();
    int off = orl_fx(&s_live, 7)[0];
    press(1);
    CHECK(orl_fx(&s_live, 7)[0] == !off, "delay toggles");
    press(3);
    CHECK(orl_fx(&s_live, 7)[0] == off, "the part comes back as programmed");
    for (int i = 0; i < 5; i++) { stage_button(0, true); stage_button(0, false); run(499); }
    stage_view(&v);
    CHECK(v.tapped && abs(v.bpm_x10 - 1200) <= 30, "tapped %d", v.bpm_x10);
    check_sound("after tapping");
    shot("07_tapped");
    run(2500);
    press(4); check_sound("other part at the tapped tempo");
    nav(true); nav(false);
    stage_view(&v);
    CHECK(!v.tapped && v.bpm_x10 == 1130, "tempo back to the song's");

    printf("== tempo from the web page's sound editor\n");
    CHECK(stage_tempo(905) == ESP_OK, "tempo set");
    run(1500);
    stage_view(&v);
    CHECK(!v.tapped && v.bpm_x10 == 905, "set tempo %d", v.bpm_x10);
    check_sound("at the page's tempo");
    stage_lock(); stage_edited(); stage_unlock();
    run(1500);
    stage_view(&v);
    CHECK(v.bpm_x10 == 905, "a change to the library keeps the page's tempo, got %d", v.bpm_x10);
    press(4); check_sound("other part at the page's tempo");
    CHECK(stage_tempo(0) == ESP_OK, "tempo back");
    run(1500);
    stage_view(&v);
    CHECK(!v.tapped && v.bpm_x10 == 1130, "the song's tempo again, got %d", v.bpm_x10);
    check_sound("back at the song's tempo");
    CHECK(stage_tempo(905) == ESP_OK, "tempo set again");
    nav(true); nav(false);
    stage_view(&v);
    CHECK(v.bpm_x10 == 1130, "another song drops the page's tempo, got %d", v.bpm_x10);

    printf("== editing on the touchscreen\n");
    run(1500);
    touch(730, 440); shot("08_edit_mode");
    touch(400, 170); shot("09_delay_button");          // DELAY button
    CHECK(!find_text(ui_open(), "Delay time"), "no delay time for a whole song");
    tap_on("Change what this button does"); tap_on("Standard layout"); run(300);
    stage_lock();
    CHECK(!stage_song()->own_buttons, "the standard layout again");
    stage_unlock();
    stage_view(&v);
    for (int i = 0; i < 3; i++) CHECK(v.box[i].type == BTN_NONE, "button %d does something", i);
    shot("09b_only_parts");
    touch(130, 320); shot("10_part_button");
    tap_on("Sound:"); shot("11_choose_sound");
    tap_on("Lead Boost"); run(1500);
    stage_lock();
    CHECK(stage_song()->part[0].tone != 0, "part has its own sound");
    stage_song()->own_buttons = true;
    song_default_buttons(3, stage_song()->button);
    stage_song()->button[2] = (btn_t){ BTN_HOLD, FX_MOD2 };
    stage_edited();
    stage_unlock();
    touch(730, 440);
    run(1500);
    check_sound("edited part");
    stage_button(2, true); CHECK(orl_fx(&s_live, 11)[0] == 1, "held on");
    shot("11b_held");
    stage_button(2, false); CHECK(orl_fx(&s_live, 11)[0] == 0, "released");
    stage_button(2, true); stage_button(4, true); stage_button(2, false);
    run(300);
    CHECK(orl_fx(&s_live, 11)[0] == 0, "hold doesn't stick over a part change");

    printf("== adjusting sounds\n");
    stage_goto(0, 4);                                  // Are You Gonna Be My Girl
    run(2500);
    press(4);                                          // Solo: Test Lead Glide
    run(800);
    const int before = s_selects;
    s_finger = (lv_point_t){ 400, 320 }; s_touching = true; run(900); s_touching = false; run(150);    // hold the box
    shot("13_adjust_part");
    tap_on("Analog BBD"); shot("14_adjust_delay");
    int mix = orl_fx(&s_live, 7)[4];
    pull("Mix", mix > 64 ? -90 : 90);
    CHECK(abs(orl_fx(&s_live, 7)[4] - mix) > 25, "mix heard at once: %d", orl_fx(&s_live, 7)[4]);
    CHECK(s_selects <= before + 1, "adjusting restarted the sound");
    shot("15_adjusted");
    stage_chain_t c;
    stage_chain(&c);
    CHECK(c.unsaved && !c.elsewhere && !c.own, "not kept yet");
    const int wanted = orl_fx(&s_live, 7)[4];
    press(3); run(700);                                // other part and back: the change must survive
    stage_chain(&c);
    CHECK(c.elsewhere, "belongs to the other part");
    shot("16_elsewhere");
    press(4); run(700);
    CHECK(orl_fx(&s_live, 7)[4] == wanted, "unsaved change lost");
    tap_on("Analog BBD");
    tap_on("Undo"); run(300);
    CHECK(orl_fx(&s_live, 7)[4] == mix, "undone");
    stage_tweak(7, TWEAK_P0 + 2, 90);
    stage_tweak(7, TWEAK_ON, 0);
    CHECK(orl_fx(&s_live, 7)[0] == 0, "off at once");
    run(200);
    tap_on("This part"); run(2500);
    stage_lock();
    CHECK(stage_song()->part[1].tweaks == 2 && stage_song()->part[0].tweaks == 0, "kept for the part");
    stage_unlock();
    tap_on("Close");
    press(3); run(600); press(4); run(600);
    CHECK(orl_fx(&s_live, 7)[0] == 0 && orl_fx(&s_live, 7)[4] == 90, "kept");
    check_sound("kept for the part");
    stage_part_reset(); run(2500);
    CHECK(orl_fx(&s_live, 7)[0] == 1 && orl_fx(&s_live, 7)[4] == mix, "own settings dropped");
    check_sound("own settings dropped");
    stage_tweak(8, TWEAK_P0, 77);
    stage_tweak_end(KEEP_TONE); run(2500);
    check_sound("kept in the tone");
    stage_lock();
    for (int i = 0; i < lib.tones; i++) if (!strcmp(lib.tone[i].name, "Test Lead Glide")) CHECK(orl_fx(&lib.tone[i].st, 8)[2] == 77, "in the tone");
    CHECK(stage_song()->part[1].tweaks == 0, "not in the part");
    stage_unlock();
    stage_tweak(8, TWEAK_P0 + 2, 21);
    stage_tweak_end(KEEP_SONG); run(2500);
    stage_lock();
    CHECK(stage_song()->part[1].tweaks == 1, "kept for the song");
    stage_unlock();
    check_sound("kept for the song");
    // A block that lends its place to the master EQ, switched on after all
    stage_tweak(10, TWEAK_ON, 1); run(2500);
    CHECK(orl_fx(&s_live, 10)[0] == 1 && orl_fx(&s_live, 10)[1] >> 3 != 4, "borrowed block given back");
    stage_tweak_end(KEEP_NOT); run(2500);
    check_sound("undone again");

    printf("== master volume and EQ\n");
    tap_on("Menu"); shot("17_menu"); tap_on("Volume and EQ"); shot("18_master");
    drag(90 + 17, 196 + 430 * 80 / 127, 196 + 430 * 50 / 127);
    CHECK(abs(s_status.params.volume - 50) < 6, "volume %d", s_status.params.volume);
    int sel = s_selects;
    drag(140 + 17, 196 + 430 * 64 / 127, 196 + 430 * 90 / 127);
    stage_master(&s_eq, &(bool){ 0 }, &(bool){ 0 });
    CHECK(abs(s_eq.ext[1] - 90) < 6, "band 1 %d", s_eq.ext[1]);
    {
        char want[100] = "\"eq\":\"", *js = stage_now();      // what the web page shows
        for (int i = 0; i < MASTER_LEN; i++) sprintf(want + 6 + i * 2, "%02x", ((uint8_t *)&s_eq)[i]);
        strcat(want, "\",\"eqFits\":true");
        CHECK(js && strstr(js, want), "the page knows the EQ: %s", js);
        free(js);
    }
    shot("19_master_moved");
    check_sound("EQ while playing");
    CHECK(s_selects == sel, "the EQ restarted the sound");
    // Its own low and high cut, from the web page: in its own block (1.3.68) or the preset's (1.3.60)
    s_eq.cut[0] = 40, s_eq.cut[1] = 100, s_eq.slopes = 1 | 3 << 2;
    stage_master_set(&s_eq); run(300);
    check_sound("EQ cuts while playing");
    CHECK(s_selects == sel || !s_fw68, "the cuts restarted the sound");
    if (s_fw68) CHECK(s_live_cuts[0] != 0x7F || s_live_cuts[4] != 0x7F || s_live_cuts[8] != 0x7F || orl_fx(&s_live, 5)[1] >> 3 == 4, "cuts sent");
    // Off to compare: plays as if flat, the settings stay
    {
        const master_eq_t kept = s_eq;
        master_eq_t got;
        bool on = true;
        tap_on("EQ on"); run(300); shot("19b_master_off");
        s_eq = kept; master_eq_level(&s_eq);
        check_sound("EQ off");
        CHECK(s_selects == sel || !s_fw68, "switching it off restarted the sound");
        stage_master(&got, &(bool){ 0 }, &on);
        CHECK(!on && !memcmp(&got, &kept, sizeof(got)), "off, settings kept");
        char *js = stage_now();
        CHECK(js && strstr(js, "\"eqOn\":false"), "the page knows it's off");
        free(js);
        tap_on("EQ off"); run(300);
        s_eq = kept;
        check_sound("EQ on again");
        CHECK(s_selects == sel || !s_fw68, "switching it on restarted the sound");
        stage_master(&got, &(bool){ 0 }, &on);
        CHECK(on, "on again");
    }
    run(3500);
    run(3500);
    press(3); check_sound("EQ on the other part");
    nav(true); check_sound("EQ on the next song");
    run(2500);
    nav(false);
    if (!s_fw68) {                       // so the rest still plays it everywhere
        s_eq.cut[0] = 0, s_eq.cut[1] = 127;
        stage_master_set(&s_eq); run(2500);
        check_sound("EQ without cuts again");
    }
    WaitForSingleObject(s_pm, INFINITE); s_status.params.volume = 100; ReleaseSemaphore(s_pm, 1, 0);   // the pedal's knob
    shot("20_master_knob");
    tap_on("Close");
    run(300);
    {
        int set, pos;
        stage_where(&set, &pos);
        jam();
        extra_switches();
        amps_and_favorites();
        stage_goto(set, pos); run(3000);
    }
    {
        int set, pos;
        stage_where(&set, &pos);
        beat_clock();
        cut_tails();
        moved_parts();
        limiter(second);
        if (second) input_level(true), latency(true);
        stage_goto(set, pos); run(3000);
    }

    printf("== tuner\n");
    ui_nav(true, true); run(800); ui_nav(true, false); run(100);
    CHECK(s_status.tuner.on, "holding NEXT starts the tuner");
    shot("21_tuner");
    static const struct { uint8_t note; int8_t cents; } PLAY[] = { { 45, 1 }, { 54, -23 }, { 70, 38 } };
    for (int i = 0; i < 3; i++) {
        WaitForSingleObject(s_pm, INFINITE);
        s_status.tuner = (orl_tuner_t){ true, true, PLAY[i].note, PLAY[i].cents };
        ReleaseSemaphore(s_pm, 1, 0);
        char n[16];
        sprintf(n, "22_tuner_%d", i);
        shot(n);
    }
    touch(400, 100);
    CHECK(!s_status.tuner.on, "a touch leaves it");
    run(100);
    CHECK(find_text(lv_scr_act(), "In tune") == NULL, "page gone");

    printf("== the screen goes dark while nobody tunes\n");
    s_ahead += 400 * 1000000LL; run(100);
    CHECK(s_light, "only in the tuner");
    ui_nav(true, true); run(800); ui_nav(true, false); run(100);
    s_ahead += 290 * 1000000LL; run(100);
    CHECK(s_light, "not before 5 minutes");
    tuner_hears(true); run(100); tuner_hears(false); run(100);
    s_ahead += 290 * 1000000LL; run(100);
    CHECK(s_light, "a string starts the 5 minutes again");
    s_ahead += 20 * 1000000LL; run(100);
    CHECK(!s_light, "dark after 5 minutes");
    CHECK(s_status.tuner.on, "the pedal stays in its tuner");
    tuner_hears(true); run(100); tuner_hears(false); run(100);
    CHECK(!s_light, "a noise doesn't light it");
    s_light_fails = true;
    touch(400, 100); run(100);
    CHECK(!s_status.tuner.on, "a touch leaves the dark tuner");
    s_light_fails = false; run(100);
    CHECK(s_light, "and lights the screen, also when the first try fails");
    ui_nav(true, true); run(800); ui_nav(true, false); run(100);
    s_ahead += 310 * 1000000LL; run(100);
    CHECK(!s_light, "dark again");
    orl_tuner(false); run(100);                         // what any footswitch does (main.c), or the pedal's own
    CHECK(s_light, "a switch lights it");

    printf("== expression pedals: the test page\n");
    CHECK(!(s_ped_watch & PEDALS_PAGE), "not read outside the page");
    s_ped_there = false;
    tap_on("Menu"); tap_on("Expression pedals"); run(100);
    CHECK(s_ped_watch & PEDALS_PAGE, "read while the page is open");
    CHECK(find_text(lv_scr_act(), "doesn't answer"), "says that the ADS1115 is missing"); shot("34_pedals_missing");
    s_ped_there = true; s_ped_mv[0] = 275; s_ped_mv[1] = 540; run(100);
    CHECK(!find_text(lv_scr_act(), "doesn't answer"), "found later");
    for (int i = 0; i <= 200; i++) { s_ped_mv[0] = 1650 - (int)(1375 * cos(i * 0.0471)); s_ped_mv[1] = 540 + i % 7 * 5; run(20); }
    s_ped_mv[0] = 1650; run(60);
    CHECK(find_text(lv_scr_act(), "50%"), "half way"); CHECK(find_text(lv_scr_act(), "1.65 V now"), "volts");
    CHECK(find_text(lv_scr_act(), "lowest 0.27 V") && find_text(lv_scr_act(), "highest 3.02 V"), "the throw"); shot("35_pedals");
    tap_on("Start again"); run(60);
    CHECK(find_text(lv_scr_act(), "lowest 1.65 V"), "forgotten");
    tap_on("Close"); run(60);
    CHECK(!(s_ped_watch & PEDALS_PAGE), "no more reading once closed");
    tap_on("Menu"); tap_on("Expression pedals"); run(60); tap_on("Close"); tap_on("Menu"); tap_on("Volume and EQ"); run(60);
    CHECK(!(s_ped_watch & PEDALS_PAGE), "nor on another page"); tap_on("Close"); run(60);

    printf("== WiFi page, and changes from the web page\n");
    tap_on("Menu"); tap_on("WiFi and web"); shot("23_wifi_off");
    tap_on("Turn on"); run(200); shot("24_wifi_hotspot");
    s_wifi.state = NET_HOME; strcpy(s_wifi.name, "Home"); strcpy(s_wifi.home, "Home"); strcpy(s_wifi.ip, "192.168.1.57");
    shot("25_wifi_home");
    CHECK(find_text(lv_scr_act(), "tonex.local") && find_text(lv_scr_act(), "192.168.1.57") && find_text(lv_scr_act(), "482913"), "address and code");
    s_wifi.state = NET_HOTSPOT; s_wifi.home_failed = true; strcpy(s_wifi.name, "ToneX-Rig-5460"); strcpy(s_wifi.ip, "192.168.4.1");
    shot("25b_wifi_failed");
    CHECK(find_text(lv_scr_act(), "Could not join Home") && find_text(lv_scr_act(), "kd7mwp3xqa"), "the hotspot when home failed");
    s_wifi.home_failed = false;
    tap_on("Turn off"); run(200); tap_on("Close");
    stage_goto(0, 4); run(2500);
    press(4); run(1500);
    // The page's play buttons: one switch each, and the setlist stays chosen
    int set_now, pos_now, all_pos = 0;
    const uint16_t girl = stage_song()->id;
    while (lib.song[all_pos].id != girl) all_pos++;
    int sel3 = s_selects;
    stage_play(-1, all_pos, 0); stage_where(&set_now, &pos_now);
    CHECK(s_selects == sel3 + 1 && playing_part() == 0 && set_now == 0 && pos_now == 4, "another part of the same song: one switch");
    stage_step(1); run(2500); sel3 = s_selects;
    stage_play(-1, all_pos, 1); run(2500); stage_where(&set_now, &pos_now);
    CHECK(s_selects == sel3 + 1 && playing_part() == 1 && set_now == 0 && pos_now == 4, "a part of another song: one switch");
    stage_play(-1, 9999, 0); stage_play(7, 0, 0); stage_where(&set_now, &pos_now);
    CHECK(set_now == 0 && pos_now == 4, "places that don't exist are ignored");
    char *js = stage_library();
    cJSON *all = cJSON_Parse(js), *l = cJSON_GetObjectItem(all, "lib"), *it;
    uint32_t rev = (uint32_t)cJSON_GetObjectItem(all, "rev")->valueint, stale = rev - 1;
    free(js);
    CHECK(cJSON_GetArraySize(cJSON_GetObjectItem(all, "tones")) == 9, "tones listed");
    js = cJSON_PrintUnformatted(l);
    CHECK(stage_library_set(js, &stale, "") == ESP_ERR_INVALID_VERSION, "an old copy must be refused");
    CHECK(stage_library_set("{\"songs\":[]}", &rev, "") == ESP_ERR_INVALID_ARG, "no songs");
    CHECK(stage_library_set("{oops", &rev, "") == ESP_ERR_INVALID_ARG && lib.songs == 52, "no JSON");
    const int sel2 = s_selects;
    CHECK(stage_library_set(js, &rev, "") == ESP_OK && s_selects == sel2, "the same library again must not be heard");
    free(js);
    js = store_songs_json();
    char *js2 = cJSON_PrintUnformatted(l);
    CHECK(strcmp(js, js2) == 0, "nothing lost on the way through");
    free(js); free(js2);
    cJSON *set0 = cJSON_GetObjectItem(cJSON_GetArrayItem(cJSON_GetObjectItem(l, "sets"), 0), "songs");
    cJSON_InsertItemInArray(set0, 0, cJSON_DetachItemFromArray(set0, 4));      // the song playing moves to the front
    cJSON_ArrayForEach(it, cJSON_GetObjectItem(l, "songs")) {
        if (strcmp(cJSON_GetObjectItem(it, "name")->valuestring, "Are You Gonna Be My Girl")) continue;
        cJSON_SetNumberValue(cJSON_GetObjectItem(it, "bpm"), 140);
    }
    js = cJSON_PrintUnformatted(l);
    CHECK(stage_library_set(js, &rev, "") == ESP_OK && s_selects == sel2, "moving the song must not restart it");
    stage_view(&v);
    CHECK(!strcmp(v.title, "Are You Gonna Be My Girl") && !strcmp(v.pos, "1/28") && v.bpm_x10 == 1400 && v.box[4].on, "%s %s", v.title, v.pos);
    check_sound("new tempo from the page");
    run(2500);
    // Another tone for the part playing, and one tone renamed
    uint16_t other = 0, gone = 0;
    for (int i = 0; i < lib.tones; i++) {
        if (!strcmp(lib.tone[i].name, "LP Vox/Match")) other = lib.tone[i].id;
        if (!strcmp(lib.tone[i].name, "Test Ambient Delay")) gone = lib.tone[i].id;
    }
    cJSON_ArrayForEach(it, cJSON_GetObjectItem(l, "songs")) {
        if (strcmp(cJSON_GetObjectItem(it, "name")->valuestring, "Are You Gonna Be My Girl")) continue;
        cJSON *part = cJSON_GetArrayItem(cJSON_GetObjectItem(it, "parts"), 1);
        cJSON_SetNumberValue(cJSON_GetObjectItem(part, "tone"), other);
        cJSON_DeleteItemFromObject(part, "tweaks");
    }
    free(js);
    js = cJSON_PrintUnformatted(l);
    CHECK(stage_library_set(js, &rev, "") == ESP_OK, "new tone");
    run(1500);
    check_sound("new tone from the page");
    free(js);
    CHECK(stage_tone_rename(other, "Lead Boost") == ESP_ERR_INVALID_ARG && stage_tone_rename(other, "My Clean") == ESP_OK, "rename");
    // The order the player gave them, then a part without a sound
    uint8_t at[MAX_TONES];
    const uint16_t last = lib.tone[lib.tones - 1].id, first = lib.tone[0].id;
    memset(lib.order, 0, sizeof(lib.order));
    lib.order[0] = last, lib.order[1] = 888, lib.order[2] = first, lib.order[3] = last;    // one that is gone, one twice
    lib_tone_order(at);
    CHECK(lib.tone[at[0]].id == last && lib.tone[at[1]].id == first && at[2] == 1 && at[lib.tones - 1] == lib.tones - 2, "sorted");
    js = store_songs_json();
    memset(lib.order, 0, sizeof(lib.order));
    CHECK(store_replace_songs(js) && lib.order[0] == last && lib.order[1] == first && lib.order[lib.tones] == 0, "the order is kept");
    free(js);
    js = stage_library();
    cJSON *sorted = cJSON_Parse(js);
    free(js);
    CHECK(cJSON_GetObjectItem(cJSON_GetArrayItem(cJSON_GetObjectItem(sorted, "tones"), 0), "id")->valueint == last, "the page gets them sorted");
    cJSON_Delete(sorted);
    const int box = s_part_box(1), sel4 = s_selects;
    press(s_part_box(0)); run(1500);
    CHECK(s_selects == sel4 + 1, "the first part");
    stage_lock(); stage_set_tone(1, TONE_NONE); stage_edited(); stage_unlock();
    run(1500);
    const int sel5 = s_selects;
    press(box); run(2500);
    stage_view(&v);
    CHECK(s_selects == sel5 && v.box[box].on && !v.box[box].wait && !strcmp(v.box[box].sub, "no sound yet"), "a part without a sound: what played plays on (%s)", v.box[box].sub);
    js = store_songs_json();
    CHECK(store_replace_songs(js) && stage_song()->part[1].tone == TONE_NONE, "kept in the songs file");
    free(js);
    stage_lock(); stage_set_tone(1, other); stage_edited(); stage_unlock();
    run(1500);
    check_sound("it has a sound again");
    int played = 0, none = 0, follow = -1;
    for (int r = 0; r < ROLES; r++) if (lib.role[r] == gone) follow = r;
    for (int i = 0; i < lib.songs; i++) {
        for (int p = 0; p < lib.song[i].parts; p++) {
            const part_t *o = &lib.song[i].part[p];
            played += o->tone == gone || (o->tone == 0 && o->role == follow);
        }
    }
    CHECK(stage_tone_delete(gone) == ESP_OK && stage_tone_delete(gone) == ESP_ERR_NOT_FOUND && lib.tones == 8, "delete");
    for (int i = 0; i < lib.songs; i++) for (int p = 0; p < lib.song[i].parts; p++) none += lib.song[i].part[p].tone == TONE_NONE;
    CHECK(played > 0 && none == played, "%d parts played it, %d have no sound", played, none);
    for (int i = 0; i < MAX_TONES; i++) CHECK(lib.order[i] != gone, "its place in the order is free");
    run(1500);
    check_sound("renamed");
    run(2500);
    CHECK(stage_saved(), "all written");
    cJSON_Delete(all);

    edit_sounds();
    add_captures();

    printf("== backup, and restoring it at the next start\n");
    js = store_files_json();
    all = cJSON_Parse(js);
    free(js);
    int tones = 0, songs = 0, caps = 0;
    static char data[1 << 20];
    cJSON_ArrayForEach(it, all) {
        const char *n = cJSON_GetArrayItem(it, 0)->valuestring;
        char from[64], to[64];
        CHECK(store_backup_path(n, from, 64) && store_restore_path(n, to, 64), "%s", n);
        FILE *f = fopen(from, "rb");
        size_t k = fread(data, 1, sizeof(data), f);
        fclose(f);
        CHECK((int)k == cJSON_GetArrayItem(it, 1)->valueint, "size of %s", n);
        tones += n[0] == 't';
        songs += n[0] == 's';
        caps += n[0] == 'c';
        f = fopen(to, "wb");
        fwrite(data, 1, k, f);
        fclose(f);
        CHECK(store_restore_check(n) == ESP_OK, "check %s", n);
        if (n[0] == 'c') {
            data[20] ^= 1;
            f = fopen(to, "wb"); fwrite(data, 1, k, f); fclose(f);
            CHECK(store_restore_check(n) != ESP_OK && on_disk('c', strtoull(n + 1, NULL, 16)), "damage found, the old one stays");
            sim_errors--;
            data[20] ^= 1;
            f = fopen(to, "wb"); fwrite(data, 1, k, f); fclose(f);
        }
        if (n[0] == 't' && n[3] == '1') {                  // a damaged one is refused
            data[100] ^= 1;
            f = fopen(to, "wb"); fwrite(data, 1, k, f); fclose(f);
            CHECK(store_restore_check(n) != ESP_OK, "damage found");
            data[100] ^= 1;
            f = fopen(to, "wb"); fwrite(data, 1, k, f); fclose(f);
        }
    }
    sim_errors--;                                          // that refusal
    CHECK(tones == 8 && songs == 1 && caps == 3, "%d tones, %d songs, %d captures in the backup", tones, songs, caps);
    char path[40];
    sprintf(path, "lib/a%016llx", (unsigned long long)library_has("Spare")->x.hash);       // as firmware 3.1 would leave it
    CHECK(unlink(path) == 0, "spare");
    static const char *const BAD[] = { "../x", "t1", "t01/", "a123", "songs.jsonx", "tmp", "", "aABCDEF0123456789", "c12" };
    for (int i = 0; i < 9; i++) CHECK(!store_backup_path(BAD[i], data, 64), "accepted %s", BAD[i]);
    cJSON_Delete(all);
    CHECK(store_restore_ready() == ESP_OK, "ready");
    // Edits made after the backup: the restart must undo them
    stage_lock(); strcpy(lib.song[3].name, "EDITED AFTER THE BACKUP"); stage_edited(); stage_unlock();
    for (int i = 0; i < lib.tones; i++) if (!strcmp(lib.tone[i].name, "My Clean")) stage_tone_delete(lib.tone[i].id);
    run(3000);
    CHECK(stage_saved() && lib.tones == 7, "saved");
    stage_lock();                                          // what is played next needs sounds again
    for (int i = 0; i < lib.songs; i++) {
        for (int p = 0; p < lib.song[i].parts; p++) if (lib.song[i].part[p].tone == TONE_NONE) lib.song[i].part[p].tone = lib.tone[0].id;
    }
    stage_edited();
    stage_unlock();
    run(3000);

    printf("== pedal unplugged mid-song, and a refused preset\n");
    unplug(); run(300);
    for (int i = 0; i < 6; i++) press(i);
    plug(); run(3000);
    check_sound("after replugging");
    int errors = sim_errors;
    stage_lock();
    for (int i = 0; i < lib.song[20].parts; i++) lib.song[20].part[i].tweak[0] = (tweak_t){ 12, 1, TWEAK_P0, 9 }, lib.song[20].part[i].tweaks = 1;
    lib.song[20].bpm_x10 = 1410;                                  // a sound that isn't loaded yet
    stage_unlock();
    s_fail_next = 1;
    stage_goto(-1, 20); run(2500);
    CHECK(s_fail_next == 0, "nothing was refused");
    stage_goto(-1, 40); run(14000);
    check_sound("after a refused preset");
    CHECK(sim_errors > errors, "the refusal should be logged");
    sim_errors = errors;
    stage_goto(0, 0);
    run(3500);                           // saved by now
    printf("%d failures, %d errors logged\n", sim_failures, sim_errors);
    return sim_failures != 0 || sim_errors != 0;
}
