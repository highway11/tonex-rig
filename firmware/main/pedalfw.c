#include "pedalfw.h"

#include <stdio.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#include "cJSON.h"
#include "esp_heap_caps.h"
#include "esp_log.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "freertos/task.h"
#include "nvs.h"
#include "orl_bundle.h"
#include "orl_session.h"
#include "orl_loader.h"

static const char *TAG = "pedalfw";

#define FILE_PATH  "/lib/pedal.orb"              // not a library file: backups leave it out
#define FILE_NEW   "/lib/pedal.new"
#define LOADER_US  (10 * 1000000LL)              // from the restart command to the loader on USB
#define BACK_US    (20 * 1000000LL)              // from "start" to the test firmware answering
#define SHOW_US    (15 * 1000000LL)              // how long the screen keeps the outcome

typedef enum { PF_IDLE, PF_RESTARTING, PF_LOADING, PF_STARTING, PF_DONE, PF_FAILED } pf_state_t;
static const char *const STATE[] = { "idle", "restarting", "loading", "starting", "done", "failed" };

static SemaphoreHandle_t s_mux;
static pf_state_t s_state;
static int64_t s_until, s_shown_until;
static uint32_t s_sent, s_total;
static char s_why[240];
static bool s_auto, s_tried_auto;
static bool s_have;
static uint32_t s_bytes;
static char s_label[ORL_BUNDLE_LABEL], s_running[ORL_BUNDLE_LABEL];

static uint8_t *s_buf;                           // the file while it is being loaded
static orl_bundle_t s_b;
static orl_loader_job_t s_job;

static void lock(void) { xSemaphoreTake(s_mux, portMAX_DELAY); }
static void unlock(void) { xSemaphoreGive(s_mux); }

static void fail_locked(const char *why)
{
    ESP_LOGW(TAG, "%s", why);
    s_state = PF_FAILED;
    snprintf(s_why, sizeof(s_why), "%s", why);
    s_shown_until = esp_timer_get_time() + SHOW_US;
}

// ---- the file

static uint8_t *read_file(size_t *n)
{
    FILE *f = fopen(FILE_PATH, "rb");
    if (!f) return NULL;
    struct stat st;
    uint8_t *d = NULL;
    if (fstat(fileno(f), &st) == 0 && st.st_size > 0 && st.st_size <= ORL_BUNDLE_MAX) {
        d = heap_caps_malloc(st.st_size, MALLOC_CAP_SPIRAM);
        if (d && fread(d, 1, st.st_size, f) != (size_t)st.st_size) {
            free(d);
            d = NULL;
        }
        *n = st.st_size;
    }
    fclose(f);
    return d;
}

static void look_at_file(void)                   // locked
{
    size_t n = 0;
    uint8_t *d = read_file(&n);
    orl_bundle_t b;
    s_have = d && orl_bundle_check(d, n, &b) == NULL;
    s_bytes = s_have ? n : 0;
    snprintf(s_label, sizeof(s_label), "%s", s_have ? b.label : "");
    free(d);
}

const char *pedalfw_put(const uint8_t *d, size_t n)
{
    orl_bundle_t b;
    const char *why = orl_bundle_check(d, n, &b);
    if (why) return why;
    lock();
    if (s_state >= PF_RESTARTING && s_state <= PF_STARTING) why = "The pedal is being restarted. Try again in a moment.";
    FILE *f = why ? NULL : fopen(FILE_NEW, "wb");
    if (!why) {
        bool ok = f && fwrite(d, 1, n, f) == n;
        if (f) ok = fclose(f) == 0 && ok;
        if (ok) ok = (unlink(FILE_PATH), rename(FILE_NEW, FILE_PATH) == 0);
        if (!ok) {
            unlink(FILE_NEW);
            why = "Could not write it. Is the storage full?";
        }
        look_at_file();
        if (!why) ESP_LOGI(TAG, "Kept \"%s\", %u bytes", s_label, (unsigned)n);
    }
    unlock();
    return why;
}

esp_err_t pedalfw_delete(void)
{
    lock();
    esp_err_t err = s_state >= PF_RESTARTING && s_state <= PF_STARTING ? ESP_ERR_INVALID_STATE : ESP_OK;
    if (err == ESP_OK) {
        unlink(FILE_PATH);
        look_at_file();
    }
    unlock();
    return err;
}

void pedalfw_auto(bool on)
{
    lock();
    s_auto = on;
    s_tried_auto = true;                         // not right now: only at the next power-up
    unlock();
    nvs_handle_t h;
    if (nvs_open("rig", NVS_READWRITE, &h) != ESP_OK) return;
    nvs_set_u8(h, "pfw_auto", on);
    nvs_commit(h);
    nvs_close(h);
}

// ---- starting it

static void on_progress(uint32_t sent, uint32_t total)
{
    lock();
    if (s_state == PF_RESTARTING || s_state == PF_LOADING) {
        s_state = PF_LOADING;
        s_sent = sent;
        s_total = total;
    }
    unlock();
}

static void on_done(esp_err_t err, const char *why)
{
    lock();
    if (err == ESP_OK) {
        s_state = PF_STARTING;
        s_until = esp_timer_get_time() + BACK_US;
        snprintf(s_running, sizeof(s_running), "%s", s_b.label);
    } else {
        char w[sizeof(s_why)];
        snprintf(w, sizeof(w), "%s. The pedal waits in its loader: press Start to try again, or unplug the pedal "
                               "and plug it in again for its installed firmware.", why);
        fail_locked(w);
    }
    unlock();
}

// Locked. Reads the file and has the loader write it: at once if the pedal already sits in its loader,
// else after restarting it there.
static esp_err_t begin_locked(void)
{
    if (s_state >= PF_RESTARTING && s_state <= PF_STARTING) return ESP_ERR_INVALID_STATE;
    free(s_buf);
    size_t n = 0;
    s_buf = read_file(&n);
    if (!s_buf || orl_bundle_check(s_buf, n, &s_b) != NULL) {
        fail_locked("There is no test firmware on the controller");
        return ESP_ERR_NOT_FOUND;
    }
    const bool in_loader = orl_usb_loader_present();
    orl_status_t st;
    orl_get_status(&st);
    if (!in_loader && st.link != ORL_READY) {
        fail_locked("No pedal connected");
        return ESP_ERR_INVALID_STATE;
    }
    s_sent = 0;
    s_total = 0;
    s_why[0] = 0;
    s_state = PF_RESTARTING;
    s_until = esp_timer_get_time() + LOADER_US;
    s_shown_until = 0;
    s_job = (orl_loader_job_t){ .b = &s_b, .progress = on_progress, .done = on_done };
    ESP_LOGI(TAG, "Starting \"%s\"%s", s_b.label, in_loader ? " (the pedal is in its loader already)" : "");
    orl_usb_loader_run(&s_job);
    if (!in_loader && orl_restart(true) != ESP_OK && orl_usb_loader_cancel()) {
        fail_locked("The pedal didn't take the restart command");
        return ESP_FAIL;
    }
    return ESP_OK;
}

esp_err_t pedalfw_run(void)
{
    lock();
    esp_err_t err = begin_locked();
    unlock();
    return err;
}

esp_err_t pedalfw_installed(void)
{
    lock();
    esp_err_t err = s_state >= PF_RESTARTING && s_state <= PF_STARTING ? ESP_ERR_INVALID_STATE : orl_restart(false);
    if (err == ESP_OK) {
        s_state = PF_IDLE;
        s_shown_until = 0;
    }
    unlock();
    return err;
}

static void task(void *arg)
{
    (void)arg;
    for (;;) {
        vTaskDelay(pdMS_TO_TICKS(100));
        orl_status_t st;
        orl_get_status(&st);
        const int64_t now = esp_timer_get_time();
        lock();
        switch (s_state) {
        case PF_RESTARTING:                      // the USB task runs the job once the loader is there
            if (now > s_until && orl_usb_loader_cancel()) {
                fail_locked("The pedal didn't restart into its loader. Its firmware may be older than OpenRig 1.3.46.");
            }
            break;
        case PF_STARTING:
            if (st.link == ORL_READY && !st.ping.installed) {
                s_state = PF_DONE;
                s_shown_until = now + SHOW_US;
                ESP_LOGI(TAG, "The pedal runs \"%s\"", s_running);
            } else if (st.link == ORL_READY) {
                fail_locked("The pedal came back with its installed firmware: the test firmware didn't start");
            } else if (now > s_until) {
                fail_locked("The pedal hasn't come back. Unplug it and plug it in again for its installed firmware.");
            }
            break;
        case PF_LOADING:
            break;
        default:                                 // idle, done or failed: start by itself once per power-up
            if (s_auto && s_have && !s_tried_auto &&
                ((st.link == ORL_READY && st.ping.installed) || orl_usb_loader_present())) {
                s_tried_auto = true;
                begin_locked();
            }
            break;
        }
        if (s_buf && (s_state == PF_IDLE || s_state == PF_DONE || s_state == PF_FAILED)) {
            free(s_buf);                         // the job is over: the USB task no longer reads it
            s_buf = NULL;
        }
        unlock();
    }
}

void pedalfw_start(void)
{
    s_mux = xSemaphoreCreateMutex();
    nvs_handle_t h;
    uint8_t on = 0;
    if (nvs_open("rig", NVS_READONLY, &h) == ESP_OK) {
        nvs_get_u8(h, "pfw_auto", &on);
        nvs_close(h);
    }
    s_auto = on;
    look_at_file();
    xTaskCreatePinnedToCore(task, "pedalfw", 4096, NULL, 3, NULL, 0);
}

// ---- for the web page and the screen

char *pedalfw_json(void)
{
    orl_status_t st;
    orl_get_status(&st);
    cJSON *o = cJSON_CreateObject();
    lock();
    if (s_have) {
        cJSON *f = cJSON_AddObjectToObject(o, "file");
        cJSON_AddStringToObject(f, "label", s_label);
        cJSON_AddNumberToObject(f, "bytes", s_bytes);
    }
    cJSON_AddBoolToObject(o, "auto", s_auto);
    cJSON_AddStringToObject(o, "state", STATE[s_state]);
    cJSON_AddNumberToObject(o, "progress", s_total ? (double)s_sent / s_total : 0);
    cJSON_AddStringToObject(o, "why", s_state == PF_FAILED ? s_why : "");
    cJSON_AddStringToObject(o, "running", s_running);           // what was started last, since the controller started
    unlock();
    char fw[16] = "";
    if (st.link == ORL_READY) snprintf(fw, sizeof(fw), "%d.%d.%d", st.ping.fw[0], st.ping.fw[1], st.ping.fw[2]);
    cJSON_AddStringToObject(o, "pedal", fw);
    cJSON_AddBoolToObject(o, "installed", st.link == ORL_READY && st.ping.installed);
    cJSON_AddBoolToObject(o, "loader", orl_usb_loader_present());
    char *out = cJSON_PrintUnformatted(o);
    cJSON_Delete(o);
    return out;
}

bool pedalfw_note(char *out, size_t max)
{
    if (!s_mux) return false;
    const int64_t now = esp_timer_get_time();
    lock();
    switch (s_state) {
    case PF_RESTARTING: snprintf(out, max, "Restarting the pedal for test firmware..."); break;
    case PF_LOADING: snprintf(out, max, "Loading test firmware: %d%%", s_total ? (int)(100.0 * s_sent / s_total) : 0); break;
    case PF_STARTING: snprintf(out, max, "Starting the pedal's test firmware..."); break;
    case PF_DONE: snprintf(out, max, "Pedal on test firmware %s", s_running); break;
    case PF_FAILED: snprintf(out, max, "Test firmware didn't start: see More on the web page"); break;
    default: out[0] = 0; break;
    }
    const bool show = out[0] && (s_state < PF_DONE || now < s_shown_until);
    unlock();
    return show;
}
