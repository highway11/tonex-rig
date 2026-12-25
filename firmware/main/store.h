// The song library in the controller's flash: songs, setlists and tones. stage.c guards `lib`.
// Functions that only touch files may be called from any task.
#pragma once

#include "esp_err.h"
#include "rig_jam.h"
#include "rig_song.h"
#include "rig_tone.h"

#define MAX_SONGS 200
#define MAX_SETS  30
#define MAX_TONES 200
#define MAX_CAPTURES 250
#define MAX_FAVS  60
#define MAX_BOARDS 20

typedef struct {                 // a capture or IR added from the web page: it stays without a tone that uses it
    tone_asset_t x;
    float        lufs;           // how loud its maker measured it; NAN = not known
} capture_t;

typedef struct {
    song_t    *song;             // sorted by name
    setlist_t *set;
    tone_t    *tone;
    capture_t *capture;
    fav_t     *fav;              // favourite effects, as the player sorted them
    board_t   *board;            // jam boards, likewise
    int        songs, sets, tones, captures, favs, boards;
    uint16_t   role[ROLES];      // tone for parts that follow their role
    uint16_t   order[MAX_TONES]; // tone ids as the player sorted them; 0 = nothing. Tones not in it come last
} library_t;
extern library_t lib;

esp_err_t store_start(void);     // first start: fills the library from library/starter.*
song_t *lib_song(uint16_t id);   // NULL if there is none
tone_t *lib_tone(uint16_t id);
void lib_tone_order(uint8_t at[MAX_TONES]);      // places in lib.tone, lib.tones of them, as the player sorted them

char *store_songs_json(void);                    // free() it
esp_err_t store_write_songs(const char *json);
bool store_replace_songs(const char *json);      // songs, setlists and roles in `lib`. False = unusable, nothing changed

esp_err_t store_asset(const tone_asset_t *a, uint8_t *out);        // a->a.len bytes, checked
// Writes the tone and those of its captures that aren't stored yet. Doesn't touch `lib`.
bool store_read_tone(const char *path, tone_t *t);     // also one saved by any earlier version
esp_err_t store_write_tone(const tone_t *t, uint8_t *const data[ORL_KINDS]);
uint64_t store_asset_hash(const orl_asset_t *a, const uint8_t *data);
void store_delete_tone(uint16_t id);             // the file only
esp_err_t store_write_capture(const capture_t *c, const uint8_t *data);         // data NULL: only its name changed
void store_delete_capture(uint64_t hash);        // its data stays until the next start

// ---- backup and restore. Names: songs.json, tNNN (tones), a<16 hex> (captures), c<16 hex> (their names).
char *store_files_json(void);                    // [["name",bytes],...]; free() it
bool store_backup_path(const char *name, char *path, size_t max);        // false = not a library file
// Restored files wait beside the library. store_restore_ready makes the next start switch to them.
bool store_restore_path(const char *name, char *path, size_t max);
bool store_have(const char *name, const void *d, size_t n);               // a capture we have already, unchanged
esp_err_t store_restore_check(const char *name);                         // after writing one
esp_err_t store_restore_ready(void);
