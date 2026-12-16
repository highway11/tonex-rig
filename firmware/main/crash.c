// Why the controller last restarted when nobody asked it to.
//
// Memory that survives a restart (not a power-off) carries what the run before knew: how long it ran,
// whether the restart was ours, and for a crash the panic's reason, task and code addresses (caught
// by wrapping esp_panic_handler, see CMakeLists.txt). At start-up that becomes one record in NVS,
// shown on the web page; the addresses name the place with addr2line on that build's ELF.
#include "crash.h"

#include <stdio.h>
#include <string.h>

#include "cJSON.h"
#include "esp_app_desc.h"
#include "esp_attr.h"
#include "esp_cpu.h"
#include "esp_cpu_utils.h"
#include "esp_debug_helpers.h"
#include "esp_log.h"
#include "esp_memory_utils.h"
#include "esp_private/cache_utils.h"
#include "esp_private/panic_internal.h"
#include "esp_system.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "nvs.h"
#include "xtensa_context.h"

static const char *TAG = "crash";

#define MAGIC    0x52544331u          // "RTC1"
#define PCS      8
#define LOOP_S   300                  // two crashes in a row, the second within this: WiFi stays off

typedef struct {                      // in memory that a restart leaves alone
    uint32_t magic;
    uint32_t up_s;                    // how long this run has lasted, every 2 s and at a panic
    uint8_t  restarting;              // we asked for this restart
    uint8_t  crash_boot;              // this run began after a crash
    char     what[40];                // the panic's reason
    char     task[16];
    uint32_t pc[PCS];
    char     version[32];             // of the build that wrote this
    char     build[9];
} rtc_t;

typedef struct {                      // in NVS: the last unexpected restart
    uint8_t  reason;                  // esp_reset_reason_t
    uint8_t  restarting;
    uint8_t  known;                   // up_s and the rest came over the restart
    uint32_t up_s;
    uint32_t count;                   // unexpected restarts so far
    char     what[40];
    char     task[16];
    uint32_t pc[PCS];
    char     version[32];
    char     build[9];
} rec_t;

static RTC_NOINIT_ATTR rtc_t s_rtc;
static rec_t s_rec;
static bool s_have, s_wifi_off;

// ---- at a panic: no locks, no flash unless the cache is on, nothing that can fail twice

static IRAM_ATTR void copy(char *to, const char *from, size_t n)
{
    size_t i = 0;
    if (from && (esp_ptr_internal(from) || (esp_ptr_in_drom(from) && spi_flash_cache_enabled())))
        for (; i + 1 < n && from[i]; i++) to[i] = from[i];
    to[i] = 0;
}

void __real_esp_panic_handler(panic_info_t *info);
IRAM_ATTR void __wrap_esp_panic_handler(panic_info_t *info)
{
    if (s_rtc.magic == MAGIC && !s_rtc.what[0]) {         // the first panic of this run only
        s_rtc.up_s = (uint32_t)(esp_timer_get_time() / 1000000);
        copy(s_rtc.what, g_panic_abort ? g_panic_abort_details : info->reason, sizeof(s_rtc.what));
        if (!s_rtc.what[0]) copy(s_rtc.what, "?", sizeof(s_rtc.what));
        TaskHandle_t t = xTaskGetCurrentTaskHandleForCore(info->core);
        copy(s_rtc.task, t ? pcTaskGetName(t) : NULL, sizeof(s_rtc.task));
        s_rtc.pc[0] = (uint32_t)info->addr;
        const XtExcFrame *f = info->frame;
        if (f) {
            esp_backtrace_frame_t b = { .pc = f->pc, .sp = f->a1, .next_pc = f->a0, .exc_frame = (void *)f };
            for (int i = 1; i < PCS && b.next_pc && esp_stack_ptr_is_sane(b.sp); i++) {
                if (!esp_backtrace_get_next_frame(&b)) break;
                s_rtc.pc[i] = esp_cpu_process_stack_pc(b.pc);
            }
        }
    }
    __real_esp_panic_handler(info);
}

// ---- at start-up

static bool is_crash(esp_reset_reason_t r)
{
    return r == ESP_RST_PANIC || r == ESP_RST_INT_WDT || r == ESP_RST_TASK_WDT || r == ESP_RST_WDT || r == ESP_RST_BROWNOUT;
}

static void tick(void *arg)
{
    (void)arg;
    s_rtc.up_s = (uint32_t)(esp_timer_get_time() / 1000000);
}

void crash_start(void)
{
    const esp_reset_reason_t why = esp_reset_reason();
    const bool known = s_rtc.magic == MAGIC;
    nvs_handle_t h;
    size_t n = sizeof(s_rec);
    if (nvs_open("crash", NVS_READWRITE, &h) == ESP_OK) {
        s_have = nvs_get_blob(h, "last", &s_rec, &n) == ESP_OK && n == sizeof(s_rec);
        if (!s_have) memset(&s_rec, 0, sizeof(s_rec));
        if (why != ESP_RST_POWERON && why != ESP_RST_SW && why != ESP_RST_DEEPSLEEP && why != ESP_RST_UNKNOWN) {
            const uint32_t count = s_rec.count + 1;
            memset(&s_rec, 0, sizeof(s_rec));
            s_rec.reason = (uint8_t)why;
            s_rec.count = count;
            s_rec.known = known;
            if (known) {
                s_rec.restarting = s_rtc.restarting;
                s_rec.up_s = s_rtc.up_s;
                memcpy(s_rec.what, s_rtc.what, sizeof(s_rec.what));
                memcpy(s_rec.task, s_rtc.task, sizeof(s_rec.task));
                memcpy(s_rec.pc, s_rtc.pc, sizeof(s_rec.pc));
                memcpy(s_rec.version, s_rtc.version, sizeof(s_rec.version));
                memcpy(s_rec.build, s_rtc.build, sizeof(s_rec.build));
                s_rec.what[sizeof(s_rec.what) - 1] = s_rec.task[sizeof(s_rec.task) - 1] = 0;
                s_rec.version[sizeof(s_rec.version) - 1] = s_rec.build[sizeof(s_rec.build) - 1] = 0;
            }
            s_have = true;
            nvs_set_blob(h, "last", &s_rec, sizeof(s_rec));
            nvs_commit(h);
        }
        nvs_close(h);
    }
    // A crash on the way down of a restart we asked for (an update, say) is not a crash of a run.
    const bool crashed = is_crash(why) && !(known && s_rtc.restarting);
    s_wifi_off = crashed && known && s_rtc.crash_boot && s_rtc.up_s < LOOP_S;
    if (crashed) {
        char t[160];
        crash_text(t, sizeof(t));
        ESP_LOGW(TAG, "%s%s", t, s_wifi_off ? ". Twice in a row, so WiFi stays off" : "");
    }

    memset(&s_rtc, 0, sizeof(s_rtc));
    s_rtc.magic = MAGIC;
    s_rtc.crash_boot = crashed;
    snprintf(s_rtc.version, sizeof(s_rtc.version), "%s", esp_app_get_description()->version);
    esp_app_get_elf_sha256(s_rtc.build, sizeof(s_rtc.build));
    const esp_timer_create_args_t a = { .callback = tick, .name = "uptime" };
    esp_timer_handle_t tm;
    if (esp_timer_create(&a, &tm) == ESP_OK) esp_timer_start_periodic(tm, 2000000);
}

void crash_restarting(void) { s_rtc.restarting = 1; }
bool crash_wifi_off(void) { return s_wifi_off; }
void crash_wifi_back(void) { s_wifi_off = false; }

static void span(char *out, size_t n, uint32_t s)
{
    if (s < 60) snprintf(out, n, "%u s", (unsigned)s);
    else if (s < 3600) snprintf(out, n, "%u min", (unsigned)(s / 60));
    else snprintf(out, n, "%u h %u min", (unsigned)(s / 3600), (unsigned)(s / 60 % 60));
}

void crash_text(char *out, size_t n)
{
    if (!n) return;
    out[0] = 0;
    if (!s_have || !s_rec.reason) return;
    const rec_t *r = &s_rec;
    char what[64], up[24];
    switch (r->reason) {
    case ESP_RST_PANIC:    snprintf(what, sizeof(what), r->what[0] ? "A crash (%s)" : "A crash", r->what); break;
    case ESP_RST_INT_WDT:
    case ESP_RST_TASK_WDT:
    case ESP_RST_WDT:      snprintf(what, sizeof(what), "A hang, ended by the watchdog"); break;
    case ESP_RST_BROWNOUT: snprintf(what, sizeof(what), "A dip in the power"); break;
    case ESP_RST_EXT:      snprintf(what, sizeof(what), "The reset button"); break;
    case ESP_RST_USB:      snprintf(what, sizeof(what), "A reset over USB"); break;
    default:               snprintf(what, sizeof(what), "An unexpected restart (%u)", r->reason); break;
    }
    span(up, sizeof(up), r->up_s);
    snprintf(out, n, "%s%s%s%s%s%s%s%s", what, r->task[0] ? " in " : "", r->task,
             r->restarting ? " while restarting" : "", r->known ? " after " : "", r->known ? up : "",
             r->version[0] ? ", version " : "", r->version);
}

void crash_clear(void)
{
    memset(&s_rec, 0, sizeof(s_rec));
    s_have = false;
    nvs_handle_t h;
    if (nvs_open("crash", NVS_READWRITE, &h) != ESP_OK) return;
    nvs_erase_key(h, "last");
    nvs_commit(h);
    nvs_close(h);
}

char *crash_json(void)
{
    if (!s_have || !s_rec.reason) return NULL;
    char t[160], code[PCS * 11 + 1] = "";
    crash_text(t, sizeof(t));
    for (int i = 0; i < PCS && s_rec.pc[i]; i++) {
        size_t l = strlen(code);
        snprintf(code + l, sizeof(code) - l, "%s0x%08x", i ? " " : "", (unsigned)s_rec.pc[i]);
    }
    cJSON *o = cJSON_CreateObject();
    cJSON_AddStringToObject(o, "text", t);
    cJSON_AddNumberToObject(o, "count", s_rec.count);
    cJSON_AddStringToObject(o, "code", code);
    cJSON_AddStringToObject(o, "build", s_rec.build);
    char *out = cJSON_PrintUnformatted(o);
    cJSON_Delete(o);
    return out;
}
