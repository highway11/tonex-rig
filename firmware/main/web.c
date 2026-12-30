#include "web.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "cJSON.h"
#include "crash.h"
#include "esp_app_desc.h"
#include "esp_app_format.h"
#include "esp_heap_caps.h"
#include "esp_http_server.h"
#include "esp_littlefs.h"
#include "esp_log.h"
#include "esp_ota_ops.h"
#include "esp_system.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "lwip/sockets.h"
#include "net.h"
#include "orl_bundle.h"
#include "orl_loader.h"
#include "pedalfw.h"
#include "orl_session.h"
#include "stage.h"

static const char *TAG = "web";

#define JSON_MAX   (512 * 1024)
#define FILE_LIMIT (512 * 1024)
#define CHUNK      4096

extern const char page_start[] asm("_binary_index_html_start"), page_end[] asm("_binary_index_html_end");
extern const char editor_start[] asm("_binary_editor_js_start"), editor_end[] asm("_binary_editor_js_end");
extern const char desk_start[] asm("_binary_desk_js_start"), desk_end[] asm("_binary_desk_js_end");
extern const char dyneq_start[] asm("_binary_dyneq_js_start"), dyneq_end[] asm("_binary_dyneq_js_end");
extern const char extras_start[] asm("_binary_extras_js_start"), extras_end[] asm("_binary_extras_js_end");
extern const char presets_start[] asm("_binary_presets_js_start"), presets_end[] asm("_binary_presets_js_end");
extern const char moves_start[] asm("_binary_moves_js_start"), moves_end[] asm("_binary_moves_js_end");
extern const char songs_start[] asm("_binary_songs_js_start"), songs_end[] asm("_binary_songs_js_end");
extern const char jam_start[] asm("_binary_jam_js_start"), jam_end[] asm("_binary_jam_js_end");
extern const char import_start[] asm("_binary_import_js_start"), import_end[] asm("_binary_import_js_end");
extern const char effects_start[] asm("_binary_effects_js_start"), effects_end[] asm("_binary_effects_js_end");
static httpd_handle_t s_server;

// ---- small helpers

static esp_err_t fail(httpd_req_t *r, const char *status, const char *why)
{
    httpd_resp_set_status(r, status);
    httpd_resp_set_type(r, "text/plain");
    httpd_resp_sendstr(r, why);
    return ESP_FAIL;                             // closes the connection: there may be an unread body
}
#define BAD   "400 Bad Request"
#define GONE  "404 Not Found"
#define BUSY  "409 Conflict"
#define WRONG "500 Internal Server Error"

static esp_err_t send_json(httpd_req_t *r, char *json)       // frees it
{
    if (!json) return fail(r, WRONG, "Out of memory");
    httpd_resp_set_type(r, "application/json");
    httpd_resp_set_hdr(r, "Cache-Control", "no-store");
    esp_err_t err = httpd_resp_sendstr(r, json);
    free(json);
    return err;
}

static esp_err_t done(httpd_req_t *r) { return send_json(r, strdup("{}")); }

static int receive(httpd_req_t *r, char *buf, size_t n)      // exactly n bytes, or -1
{
    size_t got = 0;
    int quiet = 0;
    while (got < n) {
        int k = httpd_req_recv(r, buf + got, n - got);
        if (k == HTTPD_SOCK_ERR_TIMEOUT && ++quiet < 3) continue;
        if (k <= 0) return -1;
        quiet = 0;
        got += k;
    }
    return (int)got;
}

static char *body(httpd_req_t *r, size_t max)                // with a 0 byte added; free() it
{
    if (r->content_len > max) return NULL;
    char *b = heap_caps_malloc(r->content_len + 1, MALLOC_CAP_SPIRAM);
    if (b && receive(r, b, r->content_len) < 0) {
        free(b);
        b = NULL;
    }
    if (b) b[r->content_len] = 0;
    return b;
}

static bool query(httpd_req_t *r, const char *key, char *out, size_t max)
{
    char q[160];
    return httpd_req_get_url_query_str(r, q, sizeof(q)) == ESP_OK && httpd_query_key_value(q, key, out, max) == ESP_OK;
}
static int query_int(httpd_req_t *r, const char *key, int missing)
{
    char v[16];
    return query(r, key, v, sizeof(v)) ? atoi(v) : missing;
}

// A header of our own: another web site can't make a browser send it, so it can't use our key.
static bool allowed(httpd_req_t *r)
{
    char key[40];
    if (httpd_req_get_hdr_value_str(r, "X-Key", key, sizeof(key)) == ESP_OK && net_key_ok(key)) return true;
    fail(r, "401 Unauthorized", "Enter the code from the controller's screen");
    return false;
}

static void restart_task(void *arg)
{
    (void)arg;
    vTaskDelay(pdMS_TO_TICKS(1000));                         // the answer gets out
    for (int i = 0; i < 60 && !stage_saved(); i++) vTaskDelay(pdMS_TO_TICKS(100));
    crash_restarting();
    esp_restart();
}
static void restart_soon(void) { xTaskCreate(restart_task, "restart", 3072, NULL, 3, NULL); }

// ---- the page, and pairing

static esp_err_t get_page(httpd_req_t *r)
{
    httpd_resp_set_type(r, "text/html; charset=utf-8");
    httpd_resp_set_hdr(r, "Cache-Control", "no-store");
    httpd_resp_set_hdr(r, "X-Frame-Options", "DENY");
    httpd_resp_set_hdr(r, "Content-Security-Policy",
                       "default-src 'self' 'unsafe-inline'; img-src 'self' data: blob:; frame-ancestors 'none'");
    return httpd_resp_send(r, page_start, page_end - page_start);
}

static esp_err_t get_script(httpd_req_t *r)
{
    httpd_resp_set_type(r, "text/javascript; charset=utf-8");
    httpd_resp_set_hdr(r, "Cache-Control", "no-store");
    if (strcmp(r->uri, "/editor.js") == 0) return httpd_resp_send(r, editor_start, editor_end - editor_start);
    if (strcmp(r->uri, "/desk.js") == 0) return httpd_resp_send(r, desk_start, desk_end - desk_start);
    if (strcmp(r->uri, "/dyneq.js") == 0) return httpd_resp_send(r, dyneq_start, dyneq_end - dyneq_start);
    if (strcmp(r->uri, "/extras.js") == 0) return httpd_resp_send(r, extras_start, extras_end - extras_start);
    if (strcmp(r->uri, "/presets.js") == 0) return httpd_resp_send(r, presets_start, presets_end - presets_start);
    if (strcmp(r->uri, "/moves.js") == 0) return httpd_resp_send(r, moves_start, moves_end - moves_start);
    if (strcmp(r->uri, "/songs.js") == 0) return httpd_resp_send(r, songs_start, songs_end - songs_start);
    if (strcmp(r->uri, "/jam.js") == 0) return httpd_resp_send(r, jam_start, jam_end - jam_start);
    if (strcmp(r->uri, "/import.js") == 0) return httpd_resp_send(r, import_start, import_end - import_start);
    return httpd_resp_send(r, effects_start, effects_end - effects_start);
}

static esp_err_t post_pair(httpd_req_t *r)
{
    char key[33];
    char *code = body(r, 16);
    const bool ok = code && net_pair(code, key);
    free(code);
    if (!ok) {
        vTaskDelay(pdMS_TO_TICKS(1000));                     // slows down guessing
        return fail(r, "403 Forbidden", "That isn't the code on the screen");
    }
    httpd_resp_set_type(r, "text/plain");
    httpd_resp_set_hdr(r, "Cache-Control", "no-store");
    return httpd_resp_sendstr(r, key);
}

// ---- songs and sounds

static esp_err_t get_library(httpd_req_t *r) { return allowed(r) ? send_json(r, stage_library()) : ESP_FAIL; }
static esp_err_t get_now(httpd_req_t *r) { return allowed(r) ? send_json(r, stage_now()) : ESP_FAIL; }

static esp_err_t post_library(httpd_req_t *r)
{
    if (!allowed(r)) return ESP_FAIL;
    char *b = body(r, JSON_MAX), out[32], rev_s[16] = "0", moved[100] = "";
    if (!b) return fail(r, BAD, "Too big, or cut off");
    query(r, "rev", rev_s, sizeof(rev_s));
    if (!query(r, "moved", moved, sizeof(moved))) moved[0] = 0;
    uint32_t rev = strtoul(rev_s, NULL, 10);
    const esp_err_t err = stage_library_set(b, &rev, moved);
    free(b);
    if (err == ESP_ERR_INVALID_VERSION) return fail(r, BUSY, "Changed on the controller meanwhile");
    if (err != ESP_OK) return fail(r, BAD, "The controller can't read these songs");
    snprintf(out, sizeof(out), "{\"rev\":%lu}", (unsigned long)rev);
    return send_json(r, strdup(out));
}

static esp_err_t post_play(httpd_req_t *r)
{
    if (!allowed(r)) return ESP_FAIL;
    stage_play(query_int(r, "set", -1), query_int(r, "pos", -1), query_int(r, "part", -1));
    return done(r);
}

static esp_err_t post_jam(httpd_req_t *r)                 // Jam mode with this board; 0 = the first, -1 = back to the song
{
    if (!allowed(r)) return ESP_FAIL;
    stage_jam(query_int(r, "board", 0));
    return done(r);
}

static esp_err_t post_master(httpd_req_t *r)     // the whole master EQ: master_eq_t as hex; or on / off
{
    if (!allowed(r)) return ESP_FAIL;
    char *b = body(r, MASTER_LEN * 2 + 2);
    if (b && (!strcmp(b, "on") || !strcmp(b, "off"))) {
        stage_master_on(b[1] == 'n');
        free(b);
        return done(r);
    }
    master_eq_t eq;
    uint8_t *d = (uint8_t *)&eq;
    bool ok = b && strlen(b) == MASTER_LEN * 2 && strspn(b, "0123456789abcdef") == MASTER_LEN * 2;
    for (int i = 0; ok && i < MASTER_LEN; i++) {
        const char two[3] = { b[i * 2], b[i * 2 + 1], 0 };
        d[i] = (uint8_t)strtoul(two, NULL, 16);
        ok = d[i] <= 127;
    }
    free(b);
    if (!ok) return fail(r, BAD, "The page sent nonsense");
    stage_master_set(&eq);
    return done(r);
}

// The tempo the sound editor hears, x10 (until the song changes); 0 = the song's own again
static esp_err_t post_tempo(httpd_req_t *r)
{
    if (!allowed(r)) return ESP_FAIL;
    const int x10 = query_int(r, "x10", -1);
    if (x10 != 0 && (x10 < 200 || x10 > 4000)) return fail(r, BAD, "A tempo is between 20 and 400 BPM");
    return stage_tempo((uint16_t)x10) == ESP_OK ? done(r) : fail(r, BUSY, "No song is playing");
}

static esp_err_t post_late(httpd_req_t *r)                // how long after beat one tremolos start
{
    if (!allowed(r)) return ESP_FAIL;
    const int ms = query_int(r, "ms", -1);
    if (ms < 0 || ms > ONE_LATE_MAX) return fail(r, BAD, "Tremolos can start 0 to 150 ms after Beat 1");
    stage_one_late(ms - stage_one_late(0));
    return done(r);
}

static esp_err_t post_limiter(httpd_req_t *r)             // the pedal's output limiter
{
    if (!allowed(r)) return ESP_FAIL;
    const int on = query_int(r, "on", -1), ceiling = query_int(r, "ceil", -1);
    if (on < 0 || on > 1 || ceiling < 0 || ceiling > 127) return fail(r, BAD, "The page sent nonsense");
    stage_limiter_set(on, (uint8_t)ceiling);
    return done(r);
}

static esp_err_t post_mode(httpd_req_t *r)                // the pedal's audio mode
{
    if (!allowed(r)) return ESP_FAIL;
    const int v = query_int(r, "v", -1);
    if (v < 0 || v > 1) return fail(r, BAD, "The page sent nonsense");
    stage_mode_set(v);
    return done(r);
}

static esp_err_t post_trim(httpd_req_t *r)                // the guitar's level into every sound
{
    if (!allowed(r)) return ESP_FAIL;
    const int v = query_int(r, "v", -1);
    if (v < 0 || v > 127) return fail(r, BAD, "The page sent nonsense");
    stage_trim_set((uint8_t)v);
    return done(r);
}

// The page asks about 10 times a second while its meters show. With spec=<block>&ss=<number> it also gets the
// loudness of that block's input and output (orl_loudness): "s": {"b": block, "n": newest, "e": [[in, out], ...]}
// and with dyn=<block> what that Dynamic EQ does to its bands now, 64 + 2 x dB: "d": [four of them]
static esp_err_t get_meters(httpd_req_t *r)
{
    if (!allowed(r)) return ESP_FAIL;
    uint8_t v[ORL_METERS];
    char since[16], out[160 + 4 * ORL_METERS + 14 * ORL_SPEC_KEPT];
    const uint32_t n = orl_levels(query(r, "since", since, sizeof(since)) ? strtoul(since, NULL, 10) : UINT32_MAX, v);
    int len = snprintf(out, sizeof(out), "{\"n\":%lu,\"v\":[", (unsigned long)n);
    for (int i = 0; i < ORL_METERS; i++) len += snprintf(out + len, sizeof(out) - len, "%s%d", i ? "," : "", v[i]);
    len += snprintf(out + len, sizeof(out) - len, "]");
    const int block = query_int(r, "spec", -1);
    if (block >= 0 && block < ORL_BLOCKS) {
        int16_t e[ORL_SPEC_KEPT][2];
        int frames;
        const uint32_t sn = orl_loudness((uint8_t)block, query(r, "ss", since, sizeof(since)) ? strtoul(since, NULL, 10) : 0, e, &frames);
        len += snprintf(out + len, sizeof(out) - len, ",\"s\":{\"b\":%d,\"n\":%lu,\"e\":[", block, (unsigned long)sn);
        for (int i = 0; i < frames; i++) len += snprintf(out + len, sizeof(out) - len, "%s[%d,%d]", i ? "," : "", e[i][0], e[i][1]);
        len += snprintf(out + len, sizeof(out) - len, "]}");
    }
    uint8_t d[4];
    if (orl_dyneq_live(query_int(r, "dyn", -1), d)) len += snprintf(out + len, sizeof(out) - len, ",\"d\":[%d,%d,%d,%d]", d[0], d[1], d[2], d[3]);
    snprintf(out + len, sizeof(out) - len, "}");
    return send_json(r, strdup(out));
}

// The live spectrum of an EQ block's input and output, while the page shows that EQ (about 10 times a
// second): {"n": newest, "f": frames in it, "in": 64 bands in hex, "out": the same}. Each call keeps the
// pedal sending it for 3 s more.
static esp_err_t get_spectrum(httpd_req_t *r)
{
    if (!allowed(r)) return ESP_FAIL;
    const int block = query_int(r, "block", -1);
    if (block < 0 || block >= ORL_BLOCKS) return fail(r, BAD, "No such block");
    uint8_t v[2][ORL_SPEC_BANDS];
    char since[16], *out = malloc(64 + 4 * ORL_SPEC_BANDS);
    if (!out) return send_json(r, NULL);
    int frames;
    const uint32_t n = orl_spectrum((uint8_t)block, query(r, "since", since, sizeof(since)) ? strtoul(since, NULL, 10) : UINT32_MAX,
                                    v, &frames);
    int len = sprintf(out, "{\"n\":%lu,\"f\":%d", (unsigned long)n, frames);
    for (int side = 0; side < 2; side++) {
        len += sprintf(out + len, side ? "\",\"out\":\"" : ",\"in\":\"");
        for (int k = 0; k < ORL_SPEC_BANDS; k++) len += sprintf(out + len, "%02x", v[side][k]);
    }
    strcpy(out + len, "\"}");
    return send_json(r, out);
}

static esp_err_t post_tone(httpd_req_t *r)
{
    if (!allowed(r)) return ESP_FAIL;
    char *name = body(r, TONE_NAME_MAX - 1);
    if (!name) return fail(r, BAD, "The name is too long");
    const esp_err_t err = stage_tone_rename(query_int(r, "id", 0), name);
    free(name);
    if (err == ESP_ERR_NOT_FOUND) return fail(r, GONE, "That sound is gone");
    return err == ESP_OK ? done(r) : fail(r, BAD, "Another sound has that name");
}

static esp_err_t delete_tone(httpd_req_t *r)
{
    if (!allowed(r)) return ESP_FAIL;
    return stage_tone_delete(query_int(r, "id", 0)) == ESP_OK ? done(r) : fail(r, GONE, "That sound is gone");
}

static esp_err_t put_tone(httpd_req_t *r)
{
    if (!allowed(r)) return ESP_FAIL;
    char *b = body(r, 4096), out[24];
    if (!b) return fail(r, BAD, "Too big, or cut off");
    uint16_t id = 0;
    const esp_err_t err = stage_tone_put(b, &id);
    free(b);
    if (err == ESP_ERR_NO_MEM) return fail(r, BAD, "There is no room for more sounds");
    if (err != ESP_OK) return fail(r, BAD, "The pedal can't play that combination");
    snprintf(out, sizeof(out), "{\"id\":%u}", id);
    return send_json(r, strdup(out));
}

static uint64_t query_hash(httpd_req_t *r)
{
    char v[20];
    return query(r, "a", v, sizeof(v)) ? strtoull(v, NULL, 16) : 0;
}

static esp_err_t put_capture(httpd_req_t *r)             // body: see stage.h
{
    if (!allowed(r)) return ESP_FAIL;
    uint8_t *b = (uint8_t *)body(r, ORL_ASSET_MAX + 64);
    if (!b) return fail(r, BAD, "Too big, or cut off");
    uint64_t hash = 0;
    char out[40];
    const esp_err_t err = stage_capture_put(b, r->content_len, &hash);
    free(b);
    if (err == ESP_ERR_NO_MEM) return fail(r, BAD, "There is no room for more captures");
    if (err == ESP_ERR_INVALID_ARG) return fail(r, BAD, "The pedal can't use this file");
    if (err != ESP_OK) return fail(r, WRONG, "Could not write it. Is the storage full?");
    snprintf(out, sizeof(out), "{\"hash\":\"%016llx\"}", (unsigned long long)hash);
    return send_json(r, strdup(out));
}

static esp_err_t post_capture(httpd_req_t *r)            // body: its new name
{
    if (!allowed(r)) return ESP_FAIL;
    char *name = body(r, ORL_NAME_MAX - 1);
    if (!name) return fail(r, BAD, "The name is too long");
    const esp_err_t err = stage_capture_rename(query_hash(r), name);
    free(name);
    if (err == ESP_ERR_NOT_FOUND) return fail(r, GONE, "That capture is gone");
    if (err == ESP_ERR_NO_MEM) return fail(r, BAD, "There is no room for more captures");
    return err == ESP_OK ? done(r) : fail(r, BAD, "The name could not be changed");
}

static esp_err_t delete_capture(httpd_req_t *r)
{
    if (!allowed(r)) return ESP_FAIL;
    const esp_err_t err = stage_capture_delete(query_hash(r));
    if (err == ESP_ERR_INVALID_STATE) return fail(r, BUSY, "A sound uses it");
    return err == ESP_OK ? done(r) : fail(r, GONE, "That capture is gone");
}

static esp_err_t post_copy(httpd_req_t *r)
{
    if (!allowed(r)) return ESP_FAIL;
    stage_copy_presets();
    return done(r);
}

static esp_err_t get_edit(httpd_req_t *r)
{
    if (!allowed(r)) return ESP_FAIL;
    char *js = stage_edit_get(query_int(r, "id", 0));
    return js ? send_json(r, js) : fail(r, GONE, "That sound is gone");
}

static esp_err_t post_edit(httpd_req_t *r)
{
    if (!allowed(r)) return ESP_FAIL;
    char *b = body(r, 4096);
    if (!b) return fail(r, BAD, "Too big, or cut off");
    const esp_err_t err = stage_edit_set(b);
    free(b);
    if (err == ESP_ERR_NOT_FOUND) return fail(r, GONE, "That sound is gone");
    return err == ESP_OK ? done(r) : fail(r, BAD, "The pedal can't play that combination");
}

static esp_err_t delete_edit(httpd_req_t *r)
{
    if (!allowed(r)) return ESP_FAIL;
    stage_edit_end();
    return done(r);
}

static esp_err_t post_keep(httpd_req_t *r)               // body: the name of a new sound, or nothing
{
    if (!allowed(r)) return ESP_FAIL;
    char *name = body(r, TONE_NAME_MAX - 1), out[24];
    if (!name) return fail(r, BAD, "The name is too long");
    uint16_t id = 0;
    const esp_err_t err = stage_edit_keep(r->content_len ? name : NULL, &id);
    free(name);
    if (err == ESP_ERR_NOT_FOUND) return fail(r, GONE, "The sound isn't open any more. Change something and save again.");
    if (err == ESP_ERR_NO_MEM) return fail(r, BAD, "There is no room for more sounds");
    if (err != ESP_OK) return fail(r, BAD, "Another sound has that name");
    snprintf(out, sizeof(out), "{\"id\":%u}", id);
    return send_json(r, strdup(out));
}

// ---- backup and restore

static const char *file_name(httpd_req_t *r) { return r->uri + strlen("/api/file/"); }

static esp_err_t get_files(httpd_req_t *r) { return allowed(r) ? send_json(r, store_files_json()) : ESP_FAIL; }

static esp_err_t get_file(httpd_req_t *r)
{
    char path[40];
    if (!allowed(r)) return ESP_FAIL;
    FILE *f = store_backup_path(file_name(r), path, sizeof(path)) ? fopen(path, "rb") : NULL;
    char *b = f ? malloc(CHUNK) : NULL;
    if (!b) {
        if (f) fclose(f);
        return fail(r, GONE, "No such file");
    }
    httpd_resp_set_type(r, "application/octet-stream");
    httpd_resp_set_hdr(r, "Cache-Control", "no-store");
    esp_err_t err = ESP_OK;
    size_t n;
    while (err == ESP_OK && (n = fread(b, 1, CHUNK, f)) > 0) err = httpd_resp_send_chunk(r, b, n);
    if (ferror(f)) err = ESP_FAIL;               // the connection closes early: the browser notices
    if (err == ESP_OK) err = httpd_resp_send_chunk(r, NULL, 0);
    fclose(f);
    free(b);
    return err;
}

static esp_err_t put_file(httpd_req_t *r)
{
    char path[40];
    if (!allowed(r)) return ESP_FAIL;
    if (!store_restore_path(file_name(r), path, sizeof(path))) return fail(r, BAD, "Not a file of this controller");
    char *b = body(r, FILE_LIMIT);
    if (!b) return fail(r, BAD, "Too big, or cut off");
    const bool kept = store_have(file_name(r), b, r->content_len);       // captures rarely differ
    FILE *f = kept ? NULL : fopen(path, "wb");
    bool ok = kept || (f && fwrite(b, 1, r->content_len, f) == r->content_len);
    if (f) ok = fclose(f) == 0 && ok;
    free(b);
    if (!ok) return fail(r, WRONG, "Could not write it. Is the storage full?");
    return store_restore_check(file_name(r)) == ESP_OK ? done(r) : fail(r, BAD, "The file is damaged");
}

static esp_err_t post_restore(httpd_req_t *r)
{
    if (!allowed(r)) return ESP_FAIL;
    if (store_restore_ready() != ESP_OK) return fail(r, BAD, "The backup has no songs");
    restart_soon();
    return done(r);
}

// ---- WiFi, version, updates

static esp_err_t get_info(httpd_req_t *r)
{
    if (!allowed(r)) return ESP_FAIL;
    const esp_app_desc_t *d = esp_app_get_description();
    net_info_t n;
    size_t total = 0, used = 0;
    char sha[17];
    net_get(&n);
    esp_littlefs_info("library", &total, &used);
    esp_app_get_elf_sha256(sha, 9);
    cJSON *o = cJSON_CreateObject();
    cJSON_AddStringToObject(o, "version", d->version);
    cJSON_AddStringToObject(o, "build", sha);
    esp_ota_img_states_t st;
    cJSON_AddBoolToObject(o, "trial", esp_ota_get_state_partition(esp_ota_get_running_partition(), &st) == ESP_OK
                                      && st == ESP_OTA_IMG_PENDING_VERIFY);
    cJSON_AddStringToObject(o, "network", n.name);
    cJSON_AddBoolToObject(o, "hotspot", n.state == NET_HOTSPOT);
    cJSON_AddStringToObject(o, "ip", n.ip);
    cJSON_AddStringToObject(o, "home", n.home);
    cJSON_AddBoolToObject(o, "homeFailed", n.home_failed);
    cJSON_AddNumberToObject(o, "used", used);
    cJSON_AddNumberToObject(o, "total", total);
    cJSON_AddNumberToObject(o, "ram", heap_caps_get_free_size(MALLOC_CAP_INTERNAL));
    cJSON_AddNumberToObject(o, "ramLow", heap_caps_get_minimum_free_size(MALLOC_CAP_INTERNAL));
    char *last = crash_json();
    if (last) cJSON_AddRawToObject(o, "lastRestart", last);
    free(last);
    char *out = cJSON_PrintUnformatted(o);
    cJSON_Delete(o);
    return send_json(r, out);
}

static esp_err_t delete_restart(httpd_req_t *r)          // the last unexpected restart
{
    if (!allowed(r)) return ESP_FAIL;
    crash_clear();
    return done(r);
}

static esp_err_t get_scan(httpd_req_t *r) { return allowed(r) ? send_json(r, net_scan()) : ESP_FAIL; }

static esp_err_t post_wifi(httpd_req_t *r)
{
    if (!allowed(r)) return ESP_FAIL;
    char *b = body(r, 512);
    cJSON *j = b ? cJSON_Parse(b) : NULL;
    const char *name = cJSON_GetStringValue(cJSON_GetObjectItem(j, "name"));
    const char *pass = cJSON_GetStringValue(cJSON_GetObjectItem(j, "pass"));
    const size_t n = pass ? strlen(pass) : 0;
    const bool ok = name && pass && strlen(name) <= 32 && (n == 0 || (n >= 8 && n <= 63));
    if (ok) net_set_home(name, pass);
    cJSON_Delete(j);
    free(b);
    return ok ? done(r) : fail(r, BAD, "A WiFi password has 8 to 63 characters");
}

static esp_err_t post_forget(httpd_req_t *r)
{
    if (!allowed(r)) return ESP_FAIL;
    net_forget_browsers();
    return done(r);
}

// The new version goes to the other half of the flash. It has to prove itself after the restart
// (main.c), or the bootloader returns to this one.
static esp_err_t post_update(httpd_req_t *r)
{
    if (!allowed(r)) return ESP_FAIL;
    const size_t head = sizeof(esp_image_header_t) + sizeof(esp_image_segment_header_t), total = r->content_len;
    const esp_partition_t *to = esp_ota_get_next_update_partition(NULL);
    if (total < 100000 || !to || total > to->size) return fail(r, BAD, "This isn't a controller update");
    char *b = malloc(CHUNK);
    if (!b) return fail(r, WRONG, "Out of memory");
    esp_ota_handle_t h = 0;
    const char *why = receive(r, b, CHUNK) < 0 ? "The connection broke" : NULL;
    if (!why) {
        esp_image_header_t ih;
        esp_app_desc_t d;
        memcpy(&ih, b, sizeof(ih));
        memcpy(&d, b + head, sizeof(d));
        if (ih.magic != ESP_IMAGE_HEADER_MAGIC || ih.chip_id != ESP_CHIP_ID_ESP32S3 || d.magic_word != ESP_APP_DESC_MAGIC_WORD
            || strncmp(d.project_name, esp_app_get_description()->project_name, sizeof(d.project_name)) != 0) {
            why = "This isn't a controller update";
        }
    }
    if (!why) {
        ESP_LOGI(TAG, "Update: %u bytes", (unsigned)total);
        const esp_err_t err = esp_ota_begin(to, OTA_WITH_SEQUENTIAL_WRITES, &h);
        if (err == ESP_ERR_OTA_ROLLBACK_INVALID_STATE) why = "The last update is still being checked. Try again in a minute.";
        else if (err != ESP_OK) why = "The update could not be started";
    }
    size_t at = CHUNK;
    if (!why && esp_ota_write(h, b, CHUNK) != ESP_OK) why = "The update could not be written";
    while (!why && at < total) {
        const size_t n = total - at < CHUNK ? total - at : CHUNK;
        if (receive(r, b, n) < 0) why = "The connection broke";
        else if (esp_ota_write(h, b, n) != ESP_OK) why = "The update could not be written";
        at += n;
    }
    free(b);
    if (why) {
        if (h) esp_ota_abort(h);
        return fail(r, BAD, why);
    }
    if (esp_ota_end(h) != ESP_OK) return fail(r, BAD, "The update arrived damaged");     // checks its SHA-256
    if (esp_ota_set_boot_partition(to) != ESP_OK) return fail(r, WRONG, "The update could not be activated");
    restart_soon();
    return done(r);
}

// ---- test firmware for the pedal (pedalfw.h)

static esp_err_t get_pedal(httpd_req_t *r) { return allowed(r) ? send_json(r, pedalfw_json()) : ESP_FAIL; }

static esp_err_t put_pedal(httpd_req_t *r)                // body: the .orb file
{
    if (!allowed(r)) return ESP_FAIL;
    if (r->content_len > ORL_BUNDLE_MAX) return fail(r, BAD, "That's too big for a pedal firmware");
    char *b = body(r, ORL_BUNDLE_MAX);
    if (!b) return fail(r, BAD, "The connection broke");
    const char *why = pedalfw_put((const uint8_t *)b, r->content_len);
    free(b);
    return why ? fail(r, BAD, why) : send_json(r, pedalfw_json());
}

static esp_err_t delete_pedal(httpd_req_t *r)
{
    if (!allowed(r)) return ESP_FAIL;
    return pedalfw_delete() == ESP_OK ? send_json(r, pedalfw_json()) : fail(r, BUSY, "The pedal is being restarted");
}

static esp_err_t post_pedal(httpd_req_t *r)               // {"do":"start"|"installed"} or {"auto":true|false}
{
    if (!allowed(r)) return ESP_FAIL;
    char *b = body(r, 128);
    cJSON *j = b ? cJSON_Parse(b) : NULL;
    free(b);
    const char *what = cJSON_GetStringValue(cJSON_GetObjectItem(j, "do"));
    const cJSON *on = cJSON_GetObjectItem(j, "auto");
    esp_err_t err = ESP_ERR_INVALID_ARG;
    if (cJSON_IsBool(on)) {
        pedalfw_auto(cJSON_IsTrue(on));
        err = ESP_OK;
    } else if (what && strcmp(what, "start") == 0) {
        err = pedalfw_run();
    } else if (what && strcmp(what, "installed") == 0) {
        err = pedalfw_installed();
    }
    cJSON_Delete(j);
    if (err == ESP_ERR_INVALID_ARG) return fail(r, BAD, "?");
    // a failed start says why in the status; going back needs the pedal connected and running
    if (err == ESP_ERR_INVALID_STATE && what && strcmp(what, "installed") == 0) {
        return fail(r, BUSY, orl_usb_loader_present()
                    ? "The pedal waits in its loader. Unplug it and plug it in again for its installed firmware."
                    : "The pedal isn't connected, or is being restarted");
    }
    return send_json(r, pedalfw_json());
}

// ---- server

// Answers go out at once instead of waiting up to 0.2 s for more: the sound editor's sliders need that
static esp_err_t on_open(httpd_handle_t h, int fd)
{
    (void)h;
    const int one = 1;
    setsockopt(fd, IPPROTO_TCP, TCP_NODELAY, &one, sizeof(one));
    return ESP_OK;
}

bool web_running(void) { return s_server != NULL; }

void web_start(void)
{
    if (s_server) return;
    static const httpd_uri_t URI[] = {
        { .uri = "/", .method = HTTP_GET, .handler = get_page },
        { .uri = "/editor.js", .method = HTTP_GET, .handler = get_script },
        { .uri = "/desk.js", .method = HTTP_GET, .handler = get_script },
        { .uri = "/dyneq.js", .method = HTTP_GET, .handler = get_script },
        { .uri = "/extras.js", .method = HTTP_GET, .handler = get_script },
        { .uri = "/effects.js", .method = HTTP_GET, .handler = get_script },
        { .uri = "/import.js", .method = HTTP_GET, .handler = get_script },
        { .uri = "/presets.js", .method = HTTP_GET, .handler = get_script },
        { .uri = "/jam.js", .method = HTTP_GET, .handler = get_script },
        { .uri = "/moves.js", .method = HTTP_GET, .handler = get_script },
        { .uri = "/songs.js", .method = HTTP_GET, .handler = get_script },
        { .uri = "/api/edit", .method = HTTP_GET, .handler = get_edit },
        { .uri = "/api/edit", .method = HTTP_POST, .handler = post_edit },
        { .uri = "/api/edit", .method = HTTP_DELETE, .handler = delete_edit },
        { .uri = "/api/keep", .method = HTTP_POST, .handler = post_keep },
        { .uri = "/api/pair", .method = HTTP_POST, .handler = post_pair },
        { .uri = "/api/library", .method = HTTP_GET, .handler = get_library },
        { .uri = "/api/library", .method = HTTP_POST, .handler = post_library },
        { .uri = "/api/now", .method = HTTP_GET, .handler = get_now },
        { .uri = "/api/meters", .method = HTTP_GET, .handler = get_meters },
        { .uri = "/api/spectrum", .method = HTTP_GET, .handler = get_spectrum },
        { .uri = "/api/play", .method = HTTP_POST, .handler = post_play },
        { .uri = "/api/jam", .method = HTTP_POST, .handler = post_jam },
        { .uri = "/api/master", .method = HTTP_POST, .handler = post_master },
        { .uri = "/api/tempo", .method = HTTP_POST, .handler = post_tempo },
        { .uri = "/api/late", .method = HTTP_POST, .handler = post_late },
        { .uri = "/api/limiter", .method = HTTP_POST, .handler = post_limiter },
        { .uri = "/api/trim", .method = HTTP_POST, .handler = post_trim },
        { .uri = "/api/mode", .method = HTTP_POST, .handler = post_mode },
        { .uri = "/api/tone", .method = HTTP_POST, .handler = post_tone },
        { .uri = "/api/tone", .method = HTTP_PUT, .handler = put_tone },
        { .uri = "/api/tone", .method = HTTP_DELETE, .handler = delete_tone },
        { .uri = "/api/capture", .method = HTTP_PUT, .handler = put_capture },
        { .uri = "/api/capture", .method = HTTP_POST, .handler = post_capture },
        { .uri = "/api/capture", .method = HTTP_DELETE, .handler = delete_capture },
        { .uri = "/api/copy", .method = HTTP_POST, .handler = post_copy },
        { .uri = "/api/files", .method = HTTP_GET, .handler = get_files },
        { .uri = "/api/file/*", .method = HTTP_GET, .handler = get_file },
        { .uri = "/api/file/*", .method = HTTP_PUT, .handler = put_file },
        { .uri = "/api/restore", .method = HTTP_POST, .handler = post_restore },
        { .uri = "/api/info", .method = HTTP_GET, .handler = get_info },
        { .uri = "/api/restart", .method = HTTP_DELETE, .handler = delete_restart },
        { .uri = "/api/scan", .method = HTTP_GET, .handler = get_scan },
        { .uri = "/api/wifi", .method = HTTP_POST, .handler = post_wifi },
        { .uri = "/api/forget", .method = HTTP_POST, .handler = post_forget },
        { .uri = "/api/update", .method = HTTP_POST, .handler = post_update },
        { .uri = "/api/pedal", .method = HTTP_GET, .handler = get_pedal },
        { .uri = "/api/pedal", .method = HTTP_PUT, .handler = put_pedal },
        { .uri = "/api/pedal", .method = HTTP_POST, .handler = post_pedal },
        { .uri = "/api/pedal", .method = HTTP_DELETE, .handler = delete_pedal },
    };
    httpd_config_t c = HTTPD_DEFAULT_CONFIG();
    c.max_uri_handlers = sizeof(URI) / sizeof(URI[0]);
    c.uri_match_fn = httpd_uri_match_wildcard;
    c.lru_purge_enable = true;
    c.open_fn = on_open;
    c.stack_size = 8192;
    c.task_priority = 3;                         // below the pedal, the switches and the screen
    c.core_id = 1;
    c.recv_wait_timeout = c.send_wait_timeout = 10;
    if (httpd_start(&s_server, &c) != ESP_OK) {
        s_server = NULL;
        ESP_LOGE(TAG, "The web page can't start");
        return;
    }
    for (size_t i = 0; i < sizeof(URI) / sizeof(URI[0]); i++) httpd_register_uri_handler(s_server, &URI[i]);
}

void web_stop(void)
{
    if (s_server) httpd_stop(s_server);
    s_server = NULL;
}
