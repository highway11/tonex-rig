#include "store.h"

#include <dirent.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/stat.h>
#include <unistd.h>

#include "cJSON.h"
#include "esp_attr.h"
#include "esp_check.h"
#include "esp_heap_caps.h"
#include "esp_littlefs.h"
#include "esp_log.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"

static const char *TAG = "store";

#ifndef ROOT                                     // tools/sim uses a folder on the PC
#define ROOT       "/lib"
#endif
#define SONGS_FILE ROOT "/songs.json"
#define TONE_MAGIC 0x35544C52u                   // "RLT5": bump when tone_t changes
#define TONE_V4    0x34544C52u                   // "RLT4": 3.49 to 3.55, and still any sound without tone_move_t's. The start of a tone_t
#define TONE_V3    0x33544C52u                   // "RLT3": 3.20 to 3.48, and still any sound without a Dynamic EQ's own bands
#define TONE_V2    0x32544C52u                   // "RLT2": 3.17 to 3.19, and still any sound with nothing 1.4.0 added
#define TONE_V1    0x31544C52u                   // "RLT1": before 3.17, and still any sound whose EQs have nothing of their own
#define CAPTURE_MAGIC 0x31434C52u                // "RLC1": same for capture_t

extern const char starter_json_start[] asm("_binary_starter_json_start");
extern const uint8_t starter_bin_start[] asm("_binary_starter_bin_start"), starter_bin_end[] asm("_binary_starter_bin_end");

library_t lib;
static SemaphoreHandle_t s_files;                // one file is written at a time: they share ROOT/tmp

static song_t *song_in(const library_t *l, uint16_t id)
{
    for (int i = 0; id && i < l->songs; i++) if (l->song[i].id == id) return &l->song[i];
    return NULL;
}
song_t *lib_song(uint16_t id) { return song_in(&lib, id); }

tone_t *lib_tone(uint16_t id)
{
    for (int i = 0; id && i < lib.tones; i++) if (lib.tone[i].id == id) return &lib.tone[i];
    return NULL;
}

void lib_tone_order(uint8_t at[MAX_TONES])
{
    bool done[MAX_TONES] = { 0 };
    int n = 0;
    for (int o = 0; o < MAX_TONES; o++) {
        const tone_t *t = lib_tone(lib.order[o]);
        if (!t || done[t - lib.tone]) continue;
        done[t - lib.tone] = true;
        at[n++] = (uint8_t)(t - lib.tone);
    }
    for (int i = 0; i < lib.tones; i++) if (!done[i]) at[n++] = (uint8_t)i;
}

// ---- files

// Through a temporary name, so a power cut leaves the old file or the new one, never half of one.
static esp_err_t write_locked(const char *path, const void *a, size_t na, const void *b, size_t nb)
{
    const char *tmp = ROOT "/tmp";
    FILE *f = fopen(tmp, "wb");
    ESP_RETURN_ON_FALSE(f, ESP_FAIL, TAG, "can't create a file");
    bool ok = fwrite(a, 1, na, f) == na && (nb == 0 || fwrite(b, 1, nb, f) == nb);
    ok = fclose(f) == 0 && ok;
    ESP_RETURN_ON_FALSE(ok && rename(tmp, path) == 0, ESP_FAIL, TAG, "can't write %s (library full?)", path);
    return ESP_OK;
}

static esp_err_t write_file(const char *path, const void *a, size_t na, const void *b, size_t nb)
{
    xSemaphoreTake(s_files, portMAX_DELAY);
    esp_err_t err = write_locked(path, a, na, b, nb);
    xSemaphoreGive(s_files);
    return err;
}

static void *read_file(const char *path, size_t *n)         // one 0 byte added; free() it
{
    struct stat st;
    if (stat(path, &st) != 0) return NULL;
    FILE *f = fopen(path, "rb");
    if (!f) return NULL;
    char *p = heap_caps_malloc(st.st_size + 1, MALLOC_CAP_SPIRAM);
    if (p && fread(p, 1, st.st_size, f) != (size_t)st.st_size) {
        free(p);
        p = NULL;
    }
    fclose(f);
    if (p) p[st.st_size] = 0;
    if (n) *n = st.st_size;
    return p;
}

// ---- captures. a<hash> is the data. c<hash> keeps it in the library, with its name.

typedef struct { uint32_t magic, crc; } head_t;

static bool read_checked(const char *path, uint32_t magic, void *out, size_t size)
{
    size_t n = 0;
    uint8_t *p = read_file(path, &n);
    head_t h;
    bool ok = p && n == sizeof(h) + size;
    if (ok) {
        memcpy(&h, p, sizeof(h));
        memcpy(out, p + sizeof(h), size);
        ok = h.magic == magic && h.crc == orl_crc32(out, size);
    }
    free(p);
    if (!ok) ESP_LOGE(TAG, "%s is damaged", path);
    return ok;
}

static esp_err_t write_checked(const char *path, uint32_t magic, const void *d, size_t size)
{
    const head_t h = { magic, orl_crc32(d, size) };
    return write_file(path, &h, sizeof(h), d, size);
}

uint64_t store_asset_hash(const orl_asset_t *a, const uint8_t *data)
{
    return tone_hash(tone_hash(TONE_HASH_START, a->scale, sizeof(a->scale)), data, a->len);
}

static void asset_path(uint64_t hash, char out[32]) { snprintf(out, 32, ROOT "/a%016llx", (unsigned long long)hash); }

esp_err_t store_asset(const tone_asset_t *a, uint8_t *out)
{
    char path[32];
    asset_path(a->hash, path);
    FILE *f = fopen(path, "rb");
    ESP_RETURN_ON_FALSE(f, ESP_ERR_NOT_FOUND, TAG, "capture %s is missing", a->a.name);
    size_t n = fread(out, 1, a->a.len, f);
    fclose(f);
    ESP_RETURN_ON_FALSE(n == a->a.len && store_asset_hash(&a->a, out) == a->hash, ESP_ERR_INVALID_CRC, TAG,
                        "capture %s is damaged", a->a.name);
    return ESP_OK;
}

static bool have_asset(const tone_asset_t *a)
{
    char path[32];
    struct stat st;
    asset_path(a->hash, path);
    return stat(path, &st) == 0 && st.st_size == a->a.len;
}

static esp_err_t write_asset(const tone_asset_t *a, const uint8_t *data)
{
    char path[32];
    if (have_asset(a)) return ESP_OK;
    ESP_RETURN_ON_FALSE(data, ESP_ERR_NOT_FOUND, TAG, "capture %s is missing", a->a.name);
    asset_path(a->hash, path);
    return write_file(path, data, a->a.len, NULL, 0);
}

static void capture_path(uint64_t hash, char out[32]) { snprintf(out, 32, ROOT "/c%016llx", (unsigned long long)hash); }

esp_err_t store_write_capture(const capture_t *c, const uint8_t *data)
{
    char path[32];
    ESP_RETURN_ON_ERROR(write_asset(&c->x, data), TAG, "capture");
    capture_path(c->x.hash, path);
    return write_checked(path, CAPTURE_MAGIC, c, sizeof(*c));
}

void store_delete_capture(uint64_t hash)
{
    char path[32];
    capture_path(hash, path);
    unlink(path);
}

// ---- tones

typedef struct {
    uint16_t     id;
    char         name[TONE_NAME_MAX];
    uint8_t      st[ORL_STATE_LEN];
    uint16_t     bpm_x10;
    tone_asset_t asset[ORL_KINDS];
} tone_v1_t;
typedef struct {
    uint16_t     id;
    char         name[TONE_NAME_MAX];
    uint8_t      st[ORL_ST_FXX];
    uint16_t     bpm_x10;
    uint8_t      exp[EXP_PEDALS];
    uint8_t      amp;
    tone_asset_t asset[ORL_KINDS];
} tone_v2_t;
typedef struct {
    uint16_t     id;
    char         name[TONE_NAME_MAX];
    uint8_t      st[ORL_ST_DYNEQ];
    uint16_t     bpm_x10;
    uint8_t      exp[EXP_PEDALS];
    uint8_t      amp;
    tone_asset_t asset[ORL_KINDS];
} tone_v3_t;
typedef union { tone_v1_t v1; tone_v2_t v2; tone_v3_t v3; } tone_old_t;      // too big for the stack
// The tempo and the pedals sit in what was padding: the files are as long as before 3.19, and older versions read them
// too (an amp preset is an ordinary sound to those before 3.39). The oldest form has room for the tempo only.
_Static_assert(offsetof(tone_v1_t, asset) == 304 && offsetof(tone_v2_t, asset) == 728 && offsetof(tone_v3_t, asset) == 800 && offsetof(tone_t, asset) == 1184 && offsetof(tone_t, move) == 1344 && sizeof(tone_t) == 1440,
               "the sound files' layout");

static bool only(const tone_t *t, int len)               // nothing in the state after `len`
{
    while (len < ORL_STATE_FULL) if (t->st.b[len++]) return false;
    return true;
}

#define COPY_TONE(to, to_st, from, from_st) do { \
    memset(to, 0, sizeof(*(to))); \
    (to)->id = (from)->id; \
    (to)->bpm_x10 = (from)->bpm_x10; \
    memcpy((to)->name, (from)->name, sizeof((to)->name)); \
    memcpy(to_st, from_st, sizeof(to_st) < sizeof(from_st) ? sizeof(to_st) : sizeof(from_st)); \
    memcpy((to)->asset, (from)->asset, sizeof((to)->asset)); \
} while (0)

esp_err_t store_write_tone(const tone_t *t, uint8_t *const data[ORL_KINDS])
{
    char path[32];
    for (int k = 0; k < ORL_KINDS; k++) {
        if (t->asset[k].a.present) ESP_RETURN_ON_ERROR(write_asset(&t->asset[k], data[k]), TAG, "capture");
    }
    snprintf(path, sizeof(path), ROOT "/t%03u", t->id);
    // In the oldest form that loses nothing, so older versions of the controller can read it too.
    if (tone_moves_any(t->move)) return write_checked(path, TONE_MAGIC, t, sizeof(*t));
    if (!only(t, ORL_ST_DYNEQ)) return write_checked(path, TONE_V4, t, offsetof(tone_t, move));
    tone_old_t *o = heap_caps_malloc(sizeof(*o), MALLOC_CAP_SPIRAM);
    if (!o) return ESP_ERR_NO_MEM;
    esp_err_t err;
    if (only(t, ORL_STATE_LEN) && !t->exp[0] && !t->exp[1] && !t->amp) {
        COPY_TONE(&o->v1, o->v1.st, t, t->st.b);
        err = write_checked(path, TONE_V1, &o->v1, sizeof(o->v1));
    } else if (only(t, ORL_ST_FXX)) {
        COPY_TONE(&o->v2, o->v2.st, t, t->st.b);
        memcpy(o->v2.exp, t->exp, sizeof(t->exp));
        o->v2.amp = t->amp;
        err = write_checked(path, TONE_V2, &o->v2, sizeof(o->v2));
    } else {
        COPY_TONE(&o->v3, o->v3.st, t, t->st.b);
        memcpy(o->v3.exp, t->exp, sizeof(t->exp));
        o->v3.amp = t->amp;
        err = write_checked(path, TONE_V3, &o->v3, sizeof(o->v3));
    }
    free(o);
    return err;
}

static bool read_old(const char *path, size_t size, tone_t *t)
{
    tone_old_t *o = heap_caps_malloc(sizeof(*o), MALLOC_CAP_SPIRAM);
    bool ok = false;
    if (o && size == sizeof(o->v1) && (ok = read_checked(path, TONE_V1, &o->v1, sizeof(o->v1)))) {
        COPY_TONE(t, t->st.b, &o->v1, o->v1.st);
    } else if (o && size == sizeof(o->v2) && (ok = read_checked(path, TONE_V2, &o->v2, sizeof(o->v2)))) {
        COPY_TONE(t, t->st.b, &o->v2, o->v2.st);
        memcpy(t->exp, o->v2.exp, sizeof(t->exp));
        t->amp = o->v2.amp;
    } else if (o && size == sizeof(o->v3) && (ok = read_checked(path, TONE_V3, &o->v3, sizeof(o->v3)))) {
        COPY_TONE(t, t->st.b, &o->v3, o->v3.st);
        memcpy(t->exp, o->v3.exp, sizeof(t->exp));
        t->amp = o->v3.amp;
    } else if (o && size != sizeof(o->v1) && size != sizeof(o->v2) && size != sizeof(o->v3)) {     // else it has been said
        ESP_LOGE(TAG, "%s: %u bytes can't be read", path, (unsigned)size);
    }
    free(o);
    return ok;
}

bool store_read_tone(const char *path, tone_t *t)
{
    struct stat st;
    if (stat(path, &st) != 0 || st.st_size <= (long)sizeof(head_t)) return false;
    const size_t size = (size_t)st.st_size - sizeof(head_t);
    memset(t->move, 0, sizeof(t->move));
    if (size == sizeof(*t) ? !read_checked(path, TONE_MAGIC, t, sizeof(*t))
        : size == offsetof(tone_t, move) ? !read_checked(path, TONE_V4, t, size) : !read_old(path, size, t)) return false;
    if (!TONE_BPM_OK(t->bpm_x10)) t->bpm_x10 = 0;
    for (int i = 0; i < EXP_PEDALS; i++) if (t->exp[i] >= EXP_JOBS) t->exp[i] = EXP_NOTHING;
    for (int i = 0; i < EXP_MOVES; i++) if (!tone_move_ok(&t->move[i])) memset(&t->move[i], 0, sizeof(t->move[i]));
    t->amp = t->amp == 1;
    tone_knobs_in(&t->st);
    orl_lib_layout(&t->st);                      // saved before 3.7
    return true;
}

void store_delete_tone(uint16_t id)
{
    char path[32];
    snprintf(path, sizeof(path), ROOT "/t%03u", id);
    unlink(path);
}

static bool load_tones(void)                     // false when one could not be read
{
    bool all = true;
    DIR *d = opendir(ROOT);
    struct dirent *e;
    while (d && (e = readdir(d)) != NULL) {
        if (e->d_name[0] != 't' || strlen(e->d_name) != 4 || lib.tones == MAX_TONES) continue;
        char path[32];
        snprintf(path, sizeof(path), ROOT "/%.8s", e->d_name);
        if (store_read_tone(path, &lib.tone[lib.tones])) lib.tones++;
        else all = false;
    }
    if (d) closedir(d);
    return all && d;
}

// ---- backup and restore

static bool is_hex(const char *s, size_t n) { return strlen(s) == n && strspn(s, "0123456789abcdef") == n; }
static bool is_tone(const char *n) { return n[0] == 't' && strlen(n) == 4 && strspn(n + 1, "0123456789") == 3; }
static bool is_asset(const char *n) { return n[0] == 'a' && is_hex(n + 1, 16); }
static bool is_capture(const char *n) { return n[0] == 'c' && is_hex(n + 1, 16); }

#define RESTORE_SONGS ROOT "/new.json"
#define RESTORE_CAP   ROOT "/newcap"             // a capture's note, until it is checked
#define RESTORE_1     ROOT "/restore1"           // songs of a complete restore: the old tones go...
#define RESTORE_2     ROOT "/restore2"           // ...they are gone, the new ones move in

bool store_backup_path(const char *name, char *path, size_t max)
{
    if (strcmp(name, "songs.json") != 0 && !is_tone(name) && !is_asset(name) && !is_capture(name)) return false;
    return snprintf(path, max, ROOT "/%s", name) < (int)max;
}

bool store_restore_path(const char *name, char *path, size_t max)
{
    if (!store_backup_path(name, path, max)) return false;
    if (is_tone(name)) path[sizeof(ROOT)] = 'n';
    else if (is_capture(name)) snprintf(path, max, "%s", RESTORE_CAP);
    else if (!is_asset(name)) snprintf(path, max, "%s", RESTORE_SONGS);
    return true;                                 // a capture's data is named by its content: it can go straight in
}

static bool parse_songs(const char *json, library_t *to);
static library_t s_new;                          // what parse_songs fills before it counts

bool store_have(const char *name, const void *d, size_t n)
{
    char path[40];
    size_t have = 0;
    if (!is_asset(name) || !store_backup_path(name, path, sizeof(path))) return false;
    void *p = read_file(path, &have);
    const bool ok = p && have == n && memcmp(p, d, n) == 0;
    free(p);
    return ok;
}

esp_err_t store_restore_check(const char *name)
{
    char path[40];
    if (!store_restore_path(name, path, sizeof(path))) return ESP_ERR_INVALID_ARG;
    bool ok = true;
    if (is_tone(name)) {
        tone_t *t = heap_caps_malloc(sizeof(*t), MALLOC_CAP_SPIRAM);
        ok = t && store_read_tone(path, t) && t->id == atoi(name + 1);
        free(t);
    } else if (is_capture(name)) {
        capture_t c;
        ok = read_checked(path, CAPTURE_MAGIC, &c, sizeof(c)) && c.x.hash == strtoull(name + 1, NULL, 16);
        char to[40];
        if (ok) ok = store_backup_path(name, to, sizeof(to)) && rename(path, to) == 0;
    }
    if (!ok) unlink(path);
    return ok ? ESP_OK : ESP_ERR_INVALID_CRC;
}

esp_err_t store_restore_ready(void)
{
    char *json = read_file(RESTORE_SONGS, NULL);
    cJSON *root = json ? cJSON_Parse(json) : NULL;
    const bool ok = cJSON_GetArraySize(cJSON_GetObjectItemCaseSensitive(root, "songs")) > 0;
    cJSON_Delete(root);
    free(json);
    return ok && rename(RESTORE_SONGS, RESTORE_1) == 0 ? ESP_OK : ESP_ERR_INVALID_ARG;
}

#define FILES_MAX 2000
static void each_file(void (*fn)(const char *name, void *arg), void *arg)
{
    DIR *d = opendir(ROOT);
    struct dirent *e;
    char (*names)[20] = heap_caps_malloc(FILES_MAX * sizeof(*names), MALLOC_CAP_SPIRAM);    // first all names, then act on them
    int n = 0;
    while (d && names && n < FILES_MAX && (e = readdir(d)) != NULL) if (strlen(e->d_name) < 20) strcpy(names[n++], e->d_name);
    if (d) closedir(d);
    for (int i = 0; i < n; i++) fn(names[i], arg);
    free(names);
}

static bool is_waiting(const char *n) { return n[0] == 'n' && strlen(n) == 4 && strspn(n + 1, "0123456789") == 3; }

static void drop_if(const char *name, void *test)
{
    char path[40];
    if (!((bool (*)(const char *))test)(name)) return;
    snprintf(path, sizeof(path), ROOT "/%s", name);
    unlink(path);
}

static void move_in(const char *name, void *arg)
{
    char from[40], to[40];
    (void)arg;
    if (!is_waiting(name)) return;
    snprintf(from, sizeof(from), ROOT "/%s", name);
    snprintf(to, sizeof(to), ROOT "/t%s", name + 1);
    rename(from, to);
}

// Every step can be interrupted by a power cut and repeated at the next start.
static void finish_restore(void)
{
    struct stat st;
    if (stat(RESTORE_1, &st) == 0) {
        each_file(drop_if, is_tone);
        rename(RESTORE_1, RESTORE_2);
    }
    if (stat(RESTORE_2, &st) == 0) {
        each_file(move_in, NULL);
        rename(RESTORE_2, SONGS_FILE);
        ESP_LOGI(TAG, "Backup restored");
    }
    each_file(drop_if, is_waiting);              // of a restore that was never finished
    unlink(RESTORE_SONGS);
}

static void load_capture(const char *name, void *all)
{
    char path[40];
    if (!is_capture(name) || lib.captures == MAX_CAPTURES) return;
    snprintf(path, sizeof(path), ROOT "/%s", name);
    capture_t *c = &lib.capture[lib.captures];
    const bool ok = read_checked(path, CAPTURE_MAGIC, c, sizeof(*c));
    if (!ok) *(bool *)all = false;
    if (ok && have_asset(&c->x)) lib.captures++;
    else unlink(path);                           // damaged, or an older version of this firmware dropped the data
}

static bool is_orphan(const char *name)          // a capture nothing uses and nobody added
{
    if (!is_asset(name)) return false;
    const uint64_t hash = strtoull(name + 1, NULL, 16);
    for (int i = 0; i < lib.captures; i++) if (lib.capture[i].x.hash == hash) return false;
    for (int i = 0; i < lib.tones; i++) {
        for (int k = 0; k < ORL_KINDS; k++) {
            if (lib.tone[i].asset[k].a.present && lib.tone[i].asset[k].hash == hash) return false;
        }
    }
    return true;
}

static void list_file(const char *name, void *arg)
{
    char path[40];
    struct stat st;
    if (!store_backup_path(name, path, sizeof(path)) || stat(path, &st) != 0) return;
    cJSON *f = cJSON_CreateArray();
    cJSON_AddItemToArray(f, cJSON_CreateString(name));
    cJSON_AddItemToArray(f, cJSON_CreateNumber(st.st_size));
    cJSON_AddItemToArray(arg, f);
}

char *store_files_json(void)
{
    cJSON *a = cJSON_CreateArray();
    each_file(list_file, a);
    char *out = cJSON_PrintUnformatted(a);
    cJSON_Delete(a);
    return out;
}

static esp_err_t write_starter_tones(void)      // made by tools/make_starter.py
{
    static EXT_RAM_BSS_ATTR tone_t t;                             // too big for the stack; called once
    for (const uint8_t *p = starter_bin_start; p < starter_bin_end;) {
        uint8_t *data[ORL_KINDS] = { 0 };
        memset(&t, 0, sizeof(t));
        t.id = *p++;
        memcpy(t.name, p, TONE_NAME_MAX);
        memcpy(t.st.b, p + TONE_NAME_MAX, ORL_STATE_LEN);
        tone_knobs_in(&t.st);
        orl_lib_layout(&t.st);
        p += TONE_NAME_MAX + ORL_STATE_LEN;
        for (int k = 0; k < ORL_KINDS; k++) {
            orl_asset_t *a = &t.asset[k].a;
            a->present = p[0];
            a->len = (uint16_t)(p[1] | p[2] << 8);
            memcpy(a->scale, p + 3, 4);
            memcpy(a->name, p + 7, ORL_NAME_MAX);
            p += 7 + ORL_NAME_MAX;
            data[k] = (uint8_t *)p;
            if (a->present) t.asset[k].hash = store_asset_hash(a, p);
            p += a->len;
        }
        ESP_RETURN_ON_ERROR(store_write_tone(&t, data), TAG, "starter sound %s", t.name);
    }
    return ESP_OK;
}

// ---- songs

static int num(const cJSON *o, const char *key, int max)     // missing or out of range = 0
{
    const cJSON *v = cJSON_GetObjectItemCaseSensitive(o, key);
    return cJSON_IsNumber(v) && v->valuedouble >= 0 && v->valuedouble <= max ? (int)(v->valuedouble + 0.5) : 0;
}

static void str(const cJSON *o, const char *key, char *out, size_t max)
{
    const cJSON *v = cJSON_GetObjectItemCaseSensitive(o, key);
    snprintf(out, max, "%s", cJSON_IsString(v) ? v->valuestring : "?");
}

static bool parse_song(const cJSON *j, song_t *s)
{
    memset(s, 0, sizeof(*s));
    s->id = num(j, "id", UINT16_MAX);
    str(j, "name", s->name, sizeof(s->name));
    const cJSON *bpm = cJSON_GetObjectItemCaseSensitive(j, "bpm"), *i;
    s->bpm_x10 = cJSON_IsNumber(bpm) && bpm->valuedouble >= 20 && bpm->valuedouble <= 400
               ? (uint16_t)(bpm->valuedouble * 10 + 0.5) : 1200;
    s->delay_div = num(j, "delay", TONE_DIVS - 1);
    cJSON_ArrayForEach(i, cJSON_GetObjectItemCaseSensitive(j, "parts")) {
        if (s->parts == SONG_PARTS) break;
        part_t *p = &s->part[s->parts++];
        str(i, "name", p->name, sizeof(p->name));
        p->role = num(i, "role", ROLES - 1);
        p->cut = cJSON_IsTrue(cJSON_GetObjectItemCaseSensitive(i, "cut"));
        p->tone = num(i, "tone", UINT16_MAX);
        uint8_t v[4], n = 0;
        const cJSON *x;
        cJSON_ArrayForEach(x, cJSON_GetObjectItemCaseSensitive(i, "tweaks")) {
            v[n++] = cJSON_IsNumber(x) && x->valueint >= 0 && x->valueint < 256 ? (uint8_t)x->valueint : 255;
            if (n == 4) {
                n = 0;
                tweak_put(p->tweak, &p->tweaks, (tweak_t){ v[0], v[1], v[2], v[3] });
            }
        }
    }
    const cJSON *b = cJSON_GetObjectItemCaseSensitive(j, "buttons");
    if (cJSON_GetArraySize(b) == SONG_BUTTONS * 2) {
        int n = 0;
        s->own_buttons = true;
        cJSON_ArrayForEach(i, b) {
            uint8_t v = cJSON_IsNumber(i) ? (uint8_t)i->valueint : 0;
            if (n % 2) s->button[n / 2].arg = v;
            else s->button[n / 2].type = v < BTN_TYPES ? v : BTN_NONE;
            n++;
        }
    }
    return s->id != 0 && s->parts > 0;
}

// { id, name, m: model, p: [4 settings], ... }; what is left out is 0. False = nothing the pedal can play.
static void bytes_in(const cJSON *j, const char *key, uint8_t *out, int n)
{
    const cJSON *x;
    int i = 0;
    cJSON_ArrayForEach(x, cJSON_GetObjectItemCaseSensitive(j, key)) {
        if (i < n) out[i++] = cJSON_IsNumber(x) && x->valueint >= 0 && x->valueint < 128 ? (uint8_t)x->valueint : 255;
    }
}

static bool parse_fav(const cJSON *j, fav_t *f)
{
    memset(f, 0, sizeof(*f));
    f->id = num(j, "id", UINT16_MAX);
    str(j, "name", f->name, sizeof(f->name));
    f->model = num(j, "m", 127);
    f->before = cJSON_IsTrue(cJSON_GetObjectItemCaseSensitive(j, "before"));
    f->vol = num(j, "vol", 127);
    f->div = num(j, "div", TONE_DIVS - 1);
    bytes_in(j, "p", f->p, 4);
    bytes_in(j, "ext", f->ext, 4);
    bytes_in(j, "own", f->own, fav_own(f));
    bytes_in(j, "wide", f->wide, 3);
    return fav_ok(f);
}

static void bytes_out(cJSON *j, const char *key, const uint8_t *d, int n)
{
    int set = 0;
    for (int i = 0; i < n; i++) set |= d[i];
    if (!set) return;
    cJSON *a = cJSON_AddArrayToObject(j, key);
    for (int i = 0; i < n; i++) cJSON_AddItemToArray(a, cJSON_CreateNumber(d[i]));
}

// { id, name, amp, sw: [[job, favourite], ...], exp: [[job, favourite, control, heel, toe], ...] }
static bool parse_board(const cJSON *j, board_t *b)
{
    memset(b, 0, sizeof(*b));
    b->id = num(j, "id", UINT16_MAX);
    str(j, "name", b->name, sizeof(b->name));
    b->amp = num(j, "amp", UINT16_MAX);
    const cJSON *x, *y;
    int i = 0;
    #define AT(k) (cJSON_IsNumber(y = cJSON_GetArrayItem(x, k)) && y->valueint >= 0 && y->valueint <= UINT16_MAX ? y->valueint : 0)
    #define SMALL(k) ((uint8_t)(AT(k) > 255 ? 255 : AT(k)))
    cJSON_ArrayForEach(x, cJSON_GetObjectItemCaseSensitive(j, "sw")) {
        if (i < JAM_SWITCHES) b->sw[i++] = (jam_switch_t){ SMALL(0), (uint16_t)AT(1) };
    }
    i = 0;
    cJSON_ArrayForEach(x, cJSON_GetObjectItemCaseSensitive(j, "exp")) {
        if (i < EXP_PEDALS) b->exp[i++] = (jam_exp_t){ SMALL(0), (uint16_t)AT(1), SMALL(2), SMALL(3), SMALL(4) };
    }
    #undef SMALL
    #undef AT
    return board_ok(b);
}

static void add_row(cJSON *a, const int *v, int n) { cJSON_AddItemToArray(a, cJSON_CreateIntArray(v, n)); }

static int by_name(const void *a, const void *b) { return strcasecmp(((const song_t *)a)->name, ((const song_t *)b)->name); }

static bool parse_songs(const char *json, library_t *to)
{
    cJSON *root = cJSON_Parse(json), *i;
    if (!root) return false;
    to->songs = to->sets = 0;
    memset(to->role, 0, sizeof(to->role));
    memset(to->order, 0, sizeof(to->order));
    cJSON_ArrayForEach(i, cJSON_GetObjectItemCaseSensitive(root, "songs")) {
        if (to->songs < MAX_SONGS && parse_song(i, &to->song[to->songs])
            && !song_in(to, to->song[to->songs].id)) to->songs++;
    }
    qsort(to->song, to->songs, sizeof(song_t), by_name);
    cJSON_ArrayForEach(i, cJSON_GetObjectItemCaseSensitive(root, "sets")) {
        if (to->sets == MAX_SETS) break;
        setlist_t *l = &to->set[to->sets++];
        memset(l, 0, sizeof(*l));
        str(i, "name", l->name, sizeof(l->name));
        const cJSON *n;
        cJSON_ArrayForEach(n, cJSON_GetObjectItemCaseSensitive(i, "songs")) {
            uint16_t id = cJSON_IsNumber(n) ? (uint16_t)n->valueint : 0;
            if (l->count < SET_SONGS_MAX && (id == 0 || song_in(to, id))) l->song[l->count++] = id;
        }
    }
    int r = 0;
    cJSON_ArrayForEach(i, cJSON_GetObjectItemCaseSensitive(root, "roles")) {
        if (r < ROLES) to->role[r++] = cJSON_IsNumber(i) ? (uint16_t)i->valueint : 0;
    }
    int o = 0;
    cJSON_ArrayForEach(i, cJSON_GetObjectItemCaseSensitive(root, "order")) {
        if (o < MAX_TONES) to->order[o++] = cJSON_IsNumber(i) ? (uint16_t)i->valueint : 0;
    }
    const cJSON *favs = cJSON_GetObjectItemCaseSensitive(root, "favs");
    to->favs = favs ? 0 : -1;                    // -1: it says nothing about them
    cJSON_ArrayForEach(i, favs) {
        if (to->favs == MAX_FAVS) break;
        bool ok = parse_fav(i, &to->fav[to->favs]);
        for (int k = 0; k < to->favs; k++) ok &= to->fav[k].id != to->fav[to->favs].id;
        to->favs += ok;
    }
    const cJSON *boards = cJSON_GetObjectItemCaseSensitive(root, "boards");
    to->boards = boards ? 0 : -1;                // likewise
    cJSON_ArrayForEach(i, boards) {
        if (to->boards == MAX_BOARDS) break;
        bool ok = parse_board(i, &to->board[to->boards]);
        for (int k = 0; k < to->boards; k++) ok &= to->board[k].id != to->board[to->boards].id;
        to->boards += ok;
    }
    cJSON_Delete(root);
    return to->songs > 0;
}

bool store_replace_songs(const char *json)
{
    if (!parse_songs(json, &s_new)) return false;
    memcpy(lib.song, s_new.song, s_new.songs * sizeof(song_t));
    memcpy(lib.set, s_new.set, s_new.sets * sizeof(setlist_t));
    memcpy(lib.role, s_new.role, sizeof(lib.role));
    memcpy(lib.order, s_new.order, sizeof(lib.order));
    lib.songs = s_new.songs;
    lib.sets = s_new.sets;
    if (s_new.favs >= 0) {                       // a page that was open since before 3.39 doesn't know them
        memcpy(lib.fav, s_new.fav, s_new.favs * sizeof(fav_t));
        lib.favs = s_new.favs;
    }
    if (s_new.boards >= 0) {                     // and one from before 3.40 not these
        memcpy(lib.board, s_new.board, s_new.boards * sizeof(board_t));
        lib.boards = s_new.boards;
    }
    return true;
}

char *store_songs_json(void)
{
    cJSON *root = cJSON_CreateObject(), *a = cJSON_AddArrayToObject(root, "roles");
    cJSON_AddNumberToObject(root, "v", 1);
    for (int r = 0; r < ROLES; r++) cJSON_AddItemToArray(a, cJSON_CreateNumber(lib.role[r]));
    uint8_t at[MAX_TONES];
    lib_tone_order(at);
    a = cJSON_AddArrayToObject(root, "order");
    for (int i = 0; i < lib.tones; i++) cJSON_AddItemToArray(a, cJSON_CreateNumber(lib.tone[at[i]].id));
    a = cJSON_AddArrayToObject(root, "songs");
    for (int n = 0; n < lib.songs; n++) {
        const song_t *s = &lib.song[n];
        cJSON *o = cJSON_CreateObject();
        cJSON_AddItemToArray(a, o);
        cJSON_AddNumberToObject(o, "id", s->id);
        cJSON_AddStringToObject(o, "name", s->name);
        cJSON_AddNumberToObject(o, "bpm", s->bpm_x10 / 10.0);
        if (s->delay_div) cJSON_AddNumberToObject(o, "delay", s->delay_div);
        cJSON *ps = cJSON_AddArrayToObject(o, "parts");
        for (int k = 0; k < s->parts; k++) {
            cJSON *p = cJSON_CreateObject();
            cJSON_AddItemToArray(ps, p);
            cJSON_AddStringToObject(p, "name", s->part[k].name);
            cJSON_AddNumberToObject(p, "role", s->part[k].role);
            if (s->part[k].tone) cJSON_AddNumberToObject(p, "tone", s->part[k].tone);
            if (s->part[k].cut) cJSON_AddTrueToObject(p, "cut");
            if (s->part[k].tweaks == 0) continue;
            cJSON *l = cJSON_AddArrayToObject(p, "tweaks");
            for (int n = 0; n < s->part[k].tweaks; n++) {
                const tweak_t *t = &s->part[k].tweak[n];
                const uint8_t v[4] = { t->block, t->model, t->field, t->value };
                for (int x = 0; x < 4; x++) cJSON_AddItemToArray(l, cJSON_CreateNumber(v[x]));
            }
        }
        if (s->own_buttons) {
            cJSON *b = cJSON_AddArrayToObject(o, "buttons");
            for (int k = 0; k < SONG_BUTTONS; k++) {
                cJSON_AddItemToArray(b, cJSON_CreateNumber(s->button[k].type));
                cJSON_AddItemToArray(b, cJSON_CreateNumber(s->button[k].arg));
            }
        }
    }
    a = cJSON_AddArrayToObject(root, "sets");
    for (int n = 0; n < lib.sets; n++) {
        cJSON *o = cJSON_CreateObject();
        cJSON_AddItemToArray(a, o);
        cJSON_AddStringToObject(o, "name", lib.set[n].name);
        cJSON *l = cJSON_AddArrayToObject(o, "songs");
        for (int k = 0; k < lib.set[n].count; k++) cJSON_AddItemToArray(l, cJSON_CreateNumber(lib.set[n].song[k]));
    }
    a = cJSON_AddArrayToObject(root, "favs");
    for (int n = 0; n < lib.favs; n++) {
        const fav_t *f = &lib.fav[n];
        cJSON *o = cJSON_CreateObject();
        cJSON_AddItemToArray(a, o);
        cJSON_AddNumberToObject(o, "id", f->id);
        cJSON_AddStringToObject(o, "name", f->name);
        cJSON_AddNumberToObject(o, "m", f->model);
        if (f->before) cJSON_AddTrueToObject(o, "before");
        if (f->vol) cJSON_AddNumberToObject(o, "vol", f->vol);
        if (f->div) cJSON_AddNumberToObject(o, "div", f->div);
        bytes_out(o, "p", f->p, 4);
        bytes_out(o, "ext", f->ext, 4);
        bytes_out(o, "own", f->own, fav_own(f));
        bytes_out(o, "wide", f->wide, 3);
    }
    a = cJSON_AddArrayToObject(root, "boards");
    for (int n = 0; n < lib.boards; n++) {
        const board_t *b = &lib.board[n];
        cJSON *o = cJSON_CreateObject();
        cJSON_AddItemToArray(a, o);
        cJSON_AddNumberToObject(o, "id", b->id);
        cJSON_AddStringToObject(o, "name", b->name);
        if (b->amp) cJSON_AddNumberToObject(o, "amp", b->amp);
        cJSON *l = cJSON_AddArrayToObject(o, "sw");
        for (int k = 0; k < JAM_SWITCHES; k++) add_row(l, (const int[]){ b->sw[k].job, b->sw[k].fav }, 2);
        l = cJSON_AddArrayToObject(o, "exp");
        for (int k = 0; k < EXP_PEDALS; k++) {
            const jam_exp_t *e = &b->exp[k];
            add_row(l, (const int[]){ e->job, e->fav, e->i, e->lo, e->hi }, 5);
        }
    }
    char *out = cJSON_PrintUnformatted(root);
    cJSON_Delete(root);
    return out;
}

esp_err_t store_write_songs(const char *json) { return write_file(SONGS_FILE, json, strlen(json), NULL, 0); }

static void *big(size_t n) { return heap_caps_malloc(n, MALLOC_CAP_SPIRAM); }

esp_err_t store_start(void)
{
    cJSON_InitHooks(&(cJSON_Hooks){ .malloc_fn = big, .free_fn = free });      // keep internal RAM free
    lib.song = heap_caps_calloc(MAX_SONGS, sizeof(song_t), MALLOC_CAP_SPIRAM);
    lib.set = heap_caps_calloc(MAX_SETS, sizeof(setlist_t), MALLOC_CAP_SPIRAM);
    lib.tone = heap_caps_calloc(MAX_TONES, sizeof(tone_t), MALLOC_CAP_SPIRAM);
    lib.capture = heap_caps_calloc(MAX_CAPTURES, sizeof(capture_t), MALLOC_CAP_SPIRAM);
    s_new.song = heap_caps_calloc(MAX_SONGS, sizeof(song_t), MALLOC_CAP_SPIRAM);
    s_new.set = heap_caps_calloc(MAX_SETS, sizeof(setlist_t), MALLOC_CAP_SPIRAM);
    lib.fav = heap_caps_calloc(MAX_FAVS, sizeof(fav_t), MALLOC_CAP_SPIRAM);
    s_new.fav = heap_caps_calloc(MAX_FAVS, sizeof(fav_t), MALLOC_CAP_SPIRAM);
    lib.board = heap_caps_calloc(MAX_BOARDS, sizeof(board_t), MALLOC_CAP_SPIRAM);
    s_new.board = heap_caps_calloc(MAX_BOARDS, sizeof(board_t), MALLOC_CAP_SPIRAM);
    s_files = xSemaphoreCreateMutex();
    ESP_RETURN_ON_FALSE(lib.song && lib.set && lib.tone && lib.capture && lib.fav && lib.board && s_new.song && s_new.set && s_new.fav && s_new.board && s_files, ESP_ERR_NO_MEM, TAG, "library");

    const esp_vfs_littlefs_conf_t fs = { .base_path = ROOT, .partition_label = "library", .format_if_mount_failed = true };
    esp_err_t err = esp_vfs_littlefs_register(&fs);
    if (err != ESP_OK) ESP_LOGE(TAG, "Library storage: %s. Changes won't be kept.", esp_err_to_name(err));

    if (err == ESP_OK) finish_restore();
    char *json = err == ESP_OK ? read_file(SONGS_FILE, NULL) : NULL;
    if (json && parse_songs(json, &lib)) {
        ESP_LOGI(TAG, "Library loaded");
    } else {
        if (json) {                                       // keep the unreadable one to look at later
            ESP_LOGE(TAG, "songs.json can't be read, starting over");
            rename(SONGS_FILE, ROOT "/songs.bad");
        }
        ESP_RETURN_ON_FALSE(parse_songs(starter_json_start, &lib), ESP_FAIL, TAG, "built-in songs");
        // Sounds first: the songs file marks the library as complete.
        if (err == ESP_OK && write_starter_tones() == ESP_OK) store_write_songs(starter_json_start);
        ESP_LOGI(TAG, "New library");
    }
    free(json);
    if (lib.favs < 0) lib.favs = 0;              // a library from before 3.39
    if (lib.boards < 0) lib.boards = 0;          // or 3.40
    if (err == ESP_OK) {
        bool all = true;
        each_file(load_capture, &all);
        all = load_tones() && all;
        if (all && lib.tones > 0) each_file(drop_if, is_orphan);
    }
    ESP_LOGI(TAG, "%d songs, %d setlists, %d tones, %d captures", lib.songs, lib.sets, lib.tones, lib.captures);
    return ESP_OK;
}
