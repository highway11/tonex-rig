// The show: which song and part is on, what the buttons do, and keeping the pedal's slots loaded
// with what comes next. All functions are safe from any task and return at once.
#pragma once

#include "store.h"

typedef struct {
    uint8_t type;                // btn_type_t
    bool    on;                  // part playing, effect on, or held
    bool    wait;                // part chosen but still loading
    bool    dim;                 // does nothing right now
    char    label[32], sub[40];
} stage_box_t;

typedef struct {
    char        title[SONG_NAME_MAX], pos[16], next[80], note[96];
    bool        is_break, tapped, beat;
    bool        unsaved;         // there are tweaks to keep or undo
    uint32_t    where;           // changes with the song and the part
    uint16_t    bpm_x10;         // 0 = no song
    stage_box_t box[SONG_BUTTONS];
} stage_view_t;

// What the expression pedals move in the sound that plays, for a square that does nothing
#define EXP_ROWS 4
typedef struct {
    int8_t  box;                 // the square; -1 = no pedal moves anything, or every square does something
    int8_t  at[EXP_PEDALS];      // 0-127, -1 = no pedal there
    uint8_t rows[EXP_PEDALS];    // how many controls each moves: the first EXP_ROWS are in row
    struct { char block[24], name[20], range[28]; } row[EXP_PEDALS][EXP_ROWS];           // "Twin Echo", "Mix", "30-38%"
} stage_exp_t;

esp_err_t stage_start(void);     // after store_start and orl_session_init
void stage_view(stage_view_t *out);
void stage_exp_view(stage_exp_t *out);

void stage_button(int box, bool down);
void stage_pedals(const uint16_t *mv);          // the expression pedals' readings; NULL = none
void stage_step(int by);                        // previous / next in the setlist
void stage_goto(int set, int pos);              // set -1 = all songs
void stage_where(int *set, int *pos);

// ---- editing. Changes are saved by themselves a moment later.
void stage_lock(void);                          // to read `lib` and stage_song() safely
void stage_unlock(void);
song_t *stage_song(void);                       // locked only; NULL in a break
void stage_edited(void);                        // locked only: after changing `lib`, reload and save
void stage_set_tone(int part, uint16_t tone);   // locked only. Drops what the part had changed in its old tone.

// ---- tweaks: changes to the part being played, heard at once, until they are kept or undone
typedef struct {
    uint8_t block;               // 0-13
    uint8_t cat, model;          // for fx_model_name and fx_param_name
    bool    on, tempo;           // tempo: the song's tempo sets p[0]
    bool    song;                // and it is the song that says how, not the effect's own note
    uint8_t p[4];
    char    name[40];
} stage_fx_t;

typedef struct {
    int        count;            // 0 = no sound here
    stage_fx_t fx[ORL_BLOCKS];   // in signal order
    orl_state_t st;              // all of it, for rig_ctl.h
    bool       mixer;            // it has two paths, so TWEAK_MIX has settings
    char       part[PART_NAME_MAX], tone[TONE_NAME_MAX];
    bool       own;              // the part has settings of its own saved
    bool       unsaved, elsewhere;       // elsewhere: they belong to another part, keep or undo them first
    uint16_t   id;               // stage_jam_amps: the tone's
    bool       preset;           // stage_jam_amps: these amps are an amp preset, not a song's
    char       unsaved_part[PART_NAME_MAX], unsaved_song[SONG_NAME_MAX], unsaved_tone[TONE_NAME_MAX];
} stage_chain_t;

typedef enum { KEEP_PART, KEEP_SONG, KEEP_TONE, KEEP_NOT } keep_t;

void stage_chain(stage_chain_t *out);
void stage_tweak(int block, int field, uint8_t value);       // rig_ctl.h
bool stage_more(void);                                       // the pedal has 1.4.0's further settings
void stage_tweak_end(keep_t how);
void stage_part_reset(void);                                 // drop the part's own settings
int  stage_box_block(int box);                               // the effect a button switches; -1 = none

// ---- Jam mode: an amp preset, and a board of favourite effects put into it at a press. It plays instead of the song,
// which stays where it is. Choosing a song or part leaves it. Kept over a restart.
typedef struct {
    bool     on, wait, beat;     // wait: the amp preset is still loading
    char     board[FAV_NAME_MAX], amp[TONE_NAME_MAX];
    uint16_t amp_id;
    uint8_t  amp_at, amps;       // 2 of 5; 0 of 0 = none made yet, it plays the song's amps
    bool     amp_changed;        // with changes that aren't saved
    uint8_t  cpu;                // percent, 0 = no pedal
    uint16_t bpm_x10;
    struct {
        uint8_t job, cat;        // jam_job_t; a favourite's category
        bool    on, no;          // no: refused just now
        bool    changed;         // the favourite has changes that aren't saved
        uint16_t fav;            // its id
        char    name[24];        // the favourite, or the amp preset it goes to
    } tile[JAM_SWITCHES];
    struct { char name[56]; int8_t at; } exp[EXP_PEDALS];        // "" = moves nothing; at 0-127, -1 = no pedal there
} stage_jam_t;
void stage_jam(int board);                      // starts it with that board, 0 = the first; -1 = back to the song
int  stage_jam_board(void);                     // the board in use, or used last; 0 = no board made yet
bool stage_jamming(void);
void stage_jam_press(int n, bool down);         // a footswitch, numbered as in foot.h
void stage_jam_view(stage_jam_t *out);
// The same as the signal goes through it
typedef struct {
    uint8_t count;
    struct {
        uint8_t block, lane, cat;    // chain_t; cat 0: an amp or a cab
        int8_t  sw;                  // the switch of a favourite: the rest is in stage_jam_t's tile; -1 = the amps', its page is that of `block`
        bool    on;
        char    name[24];
    } item[CHAIN_MAX];
    bool    two;                     // paths
    char    amps[56];                // what the two are called
    struct { char name[20]; uint8_t value; } gain[2], blend;     // "" = isn't there
} stage_jam_chain_t;
void stage_jam_chain(stage_jam_chain_t *out);   // more work than stage_jam_view: not at every screen refresh
bool stage_jam_look(void);                      // the screen shows the chain, not the switches. Kept over a restart
void stage_jam_look_set(bool chain);
board_t *stage_board(void);                     // locked only: the board in use, to change it (then stage_edited)

// Changes to a favourite or to the amps in Jam mode are heard at once. They last until they are saved or undone, or
// until another board or a song is chosen. ESP_ERR_INVALID_ARG: no name, or another has it. ESP_ERR_NO_MEM: no room
bool stage_fav(uint16_t id, fav_t *out);        // as it plays now. False: it's gone
bool stage_fav_changed(uint16_t id);
void stage_fav_try(const fav_t *f);
void stage_fav_undo(uint16_t id);
esp_err_t stage_fav_keep(uint16_t id, const char *name);     // NULL = as it is called; else as a new one, which takes its place on the board
esp_err_t stage_fav_add(fav_t *f);              // a new one: sets its id, and a number behind its name if that is taken
esp_err_t stage_fav_rename(uint16_t id, const char *name);
void stage_fav_delete(uint16_t id);             // from the boards too
esp_err_t stage_fav_from(int block, const char *name);       // the effect in a block of the song part playing

void stage_jam_amps(stage_chain_t *out);        // the amps, cabs, gate and EQs of what plays
void stage_jam_tweak(int block, int field, uint8_t value);
void stage_jam_amps_undo(void);
esp_err_t stage_jam_amps_keep(const char *name);             // likewise. ESP_ERR_INVALID_STATE: no preset yet, it needs a name
void stage_jam_amp(uint16_t id);                // plays this amp preset
// All that plays in Jam mode as one sound, for songs: the amps, the effects loaded (also those that are off), their unsaved
// changes, the tempo, and the pedals' jobs that a sound can have; what else a pedal moves stays where it is now. The board,
// its favourites and the amp preset stay as they are. Errors as above.
esp_err_t stage_jam_sound_keep(const char *name);
void stage_jam_sound_name(char out[TONE_NAME_MAX]);          // one to propose: the amps', numbered if a sound has it. "" = nothing plays
esp_err_t stage_amps_from(const char *name);    // an amp preset of the song part playing

// The master EQ on everything. Kept over a restart.
// Switched off it plays as if flat, so the settings stay to compare.
void stage_master(master_eq_t *eq, bool *fits, bool *on);    // fits: the part playing has room for it
void stage_master_set(const master_eq_t *eq);
void stage_master_on(bool on);
// The pedal's output limiter (orl_limiter), on everything. Kept over a restart; left as the pedal has it until set here.
void stage_limiter_set(bool on, uint8_t ceiling);
// The guitar's level into every sound, the pedal's Input Trim (orl_trim_db). Likewise; when a knob on the pedal changes it,
// that is the new one.
bool stage_trim(uint8_t *trim);                  // false: not set here, and no pedal to ask
void stage_trim_set(uint8_t trim);
// The pedal's audio mode (orl_mode_t): 0 Low Latency, 1 High Headroom, for every sound. Kept over a restart and set on each
// pedal that connects and can. want: -1 = not chosen here. is: -1 = no pedal, or one that can't choose.
void stage_mode(int *want, int *is);
void stage_mode_set(bool high);

// ---- for the web page
// The whole library apart from the tones' contents. `rev` goes up with every change made anywhere.
char *stage_library(void);                       // {"rev":..,"tones":[{id,name,a,amp}],"lib":{songs.json}}; free() it
// ESP_ERR_INVALID_VERSION: it was changed elsewhere since `rev`. ESP_ERR_INVALID_ARG: unusable.
esp_err_t stage_library_set(const char *json, uint32_t *rev, const char *moved);   // moved: see parts_moved, "" = none
char *stage_now(void);                           // what is playing, as JSON; free() it
void stage_play(int set, int pos, int part);     // part -1 = start the song; set as in stage_goto
#define ONE_LATE_MAX 150
int stage_one_late(int by);              // how long after beat one tremolos start, ms: changed by this much, heard from the next bar
esp_err_t stage_tempo(uint16_t bpm_x10);         // until the song changes; 0 = the song's own. ESP_ERR_NOT_FOUND: no song

// Editing a sound: a copy that plays instead of the current part while `hear` is true. A part or song
// change goes back to the real parts. {"st":"<settings, hex>","a":["<hash>" or "", x4]}
char *stage_edit_get(uint16_t id);               // + "name", "draft" if it is open
esp_err_t stage_edit_set(const char *json);      // + "id", "hear". ESP_ERR_INVALID_ARG: the pedal can't play that
esp_err_t stage_edit_keep(const char *name, uint16_t *id);   // NULL = overwrite it, else as a new sound. Stays open
void stage_edit_end(void);                       // drops what wasn't kept

bool stage_saved(void);                          // nothing waits to be written
// A sound made elsewhere: { name, st, a }, or an amp preset: + "amp": 1. Replaces the one with that name, or is a new one.
esp_err_t stage_tone_put(const char *json, uint16_t *id);
esp_err_t stage_tone_rename(uint16_t id, const char *name);
esp_err_t stage_tone_delete(uint16_t id);        // parts that played it have no sound then (TONE_NONE)

// Captures and IRs. `d`: name (24 bytes), scale and loudness (floats; NAN = not known), then the data.
// Only one task may add and rename.
esp_err_t stage_capture_put(const uint8_t *d, size_t n, uint64_t *hash);
esp_err_t stage_capture_rename(uint64_t hash, const char *name);
esp_err_t stage_capture_delete(uint64_t hash);   // ESP_ERR_INVALID_STATE: a sound uses it

void stage_copy_presets(void);                  // the pedal's own presets -> tones
