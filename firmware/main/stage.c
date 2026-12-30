#include "stage.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "board.h"
#include "cJSON.h"
#include "esp_attr.h"
#include "esp_check.h"
#include "esp_heap_caps.h"
#include "esp_log.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "freertos/task.h"
#include "nvs.h"
#include "orl_session.h"
#include "orl_slots.h"
#include "pedalfw.h"
#include "rig_beat.h"
#include "rig_jam.h"
#include "rig_window.h"
#include "tempo.h"

static const char *TAG = "stage";

#define SEC             1000000LL
#define SETTLE_US       (1500 * 1000LL)  // don't reload the other parts while still tapping or turning a knob
#define SAVE_AFTER_US   (2 * SEC)
#define RETRY_US        (1 * SEC)
#define SKIP_BAD_US     (10 * SEC)         // leave a preset that failed to load alone this long
#define NOTE_US         (6 * SEC)
#define MAX_NEEDS       (3 * SONG_PARTS)
// Added to the capture name of everything we load, so that our own slots are never mistaken for
// the pedal's presets after a restart of the controller alone.
#define OURS            '~'

typedef struct {
    const tone_t *tone;
    orl_state_t   st;
} need_ref_t;

typedef struct {                 // a preset found on the pedal
    bool     there;
    unsigned extras;             // ORL_EXTRA_*: newer OpenRig settings that copying leaves out
    tone_t   t;                  // id 0
    uint8_t *data[ORL_KINDS];
} found_t;

static SemaphoreHandle_t s_mux;          // guards everything here and `lib`
static TaskHandle_t s_loader;

// Where we are
static int s_set = -1, s_pos, s_part;
static uint16_t s_bpm;
static bool s_tapped;
static bool s_bpm_set;                   // the web page's sound editor set s_bpm: heard like the song's own tempo
static tempo_tap_t s_tap;
static int64_t s_beat;                   // a moment a beat fell on
static int64_t s_load_after;
static bool s_clocked;                   // the pedal has the beat clock (orl_beat)
static int8_t s_trails = -1;             // what we last set the pedal's Trails to, -1 = not since connecting
static int s_pedal_bpm = -1;             // the tempo it was told, x10; -1 = none yet
static bool s_one;                       // and where beat one is
static beat_taps_t s_ones;               // the presses of Beat 1
static int64_t s_one_due;                // when s_one_timer tells the pedal their average
static esp_timer_handle_t s_one_timer;
static int s_one_late = 50;              // ms: how long after beat one tremolos start

// What is sounding
static bool s_pending;                   // s_part isn't playing yet: still loading
static uint64_t s_pending_key;
static bool s_live_ok;                   // s_live is what the pedal plays
static orl_state_t s_programmed, s_live; // as stored, and with the player's changes
static uint64_t s_live_base;             // what of it can't be changed while it plays
static uint8_t s_exp[EXP_PEDALS];        // what the expression pedals move in it
static tone_move_t s_move[EXP_MOVES];    // and besides that, as far as this pedal firmware can
static int s_exp_at[EXP_PEDALS] = { -1, -1 };      // and where they are (exp_position)
static EXT_RAM_BSS_ATTR stage_exp_t s_exp_say;     // the same in words (exp_say)
static uint16_t s_exp_kinds;             // and the effects that sound has, on or off: a bit for each category
static bool s_held[SONG_BUTTONS];

// Tweaks not kept yet, for one part of one song
static uint16_t s_tw_song;               // 0 = none
static uint8_t s_tw_part, s_tweaks;
static tweak_t s_tweak[TWEAKS_MAX];
static master_eq_t s_master;
static struct { bool ours; uint8_t v; uint32_t epoch; } s_trim;          // likewise. epoch: the connection that has it
static struct { bool ours, on; uint8_t ceiling; } s_limiter;     // ours: set here; until then the pedal's own stays
// The pedal's audio mode (orl_mode_t): ours once it is chosen, set again on each connection because the pedal isn't told to
// keep it. has: this pedal can choose. is: what it does now.
static struct { bool ours, want, has, is; uint8_t tries; int64_t again; } s_mode;
static bool s_master_on = true;         // off: plays as if flat, the settings kept to compare
static eq_own_t s_eq_own = EQ_OWN_CUTS; // what the pedal keeps for each EQ block
static bool s_dyn_own = true;            // its firmware keeps bands for each Dynamic EQ (1.3.73), not one set for all
static bool s_new_fx = true;            // it has 1.4.0's effects and settings
static bool s_loud_taps = true;         // and plays 4-tap delays on the louder scale (1.4.2)
static bool s_twin = true;              // and has the Twin Echo
static bool s_wide = true;              // and the wideners (1.4.18)

// The sound open in the web page's editor. While heard it plays instead of the part we are on.
// solo: 1 or 2 = only path A or B is heard, in the centre (the page's audition). Only what plays has it:
// t, what is kept and shown again, keeps the mixer as it is.
// own: opened by itself, not from a song part, so it is heard at its own tempo if it has one.
static EXT_RAM_BSS_ATTR struct { bool open, heard, own; uint8_t solo; tone_t t; } s_edit;
static int s_eq_block = -1;              // where the master EQ sits in the part playing

// Jam mode. While on it plays instead of the song, which stays where it is.
typedef struct { uint16_t fav, amp; int8_t tile; int64_t at; } jam_last_t;       // the favourite turned on, or the amps left
static struct {
    bool       on;
    uint16_t   board, amp;               // ids: of lib.board, else the one of board_default; and of the amp preset
    jam_in_t   in[ORL_BLOCKS];           // the favourite in each block
    uint16_t   free;                     // the blocks that can hold one
    uint32_t   clock;
    uint64_t   key;                      // of the amps that sound (jam_key), 0 = not ours
    uint16_t   heard;                    // and their id
    jam_exp_t  exp[EXP_PEDALS];
    // CPU, in tenths of a percent (jam_load)
    bool       known, asked;
    int16_t    off, heavy_by;
    uint16_t   heavy;
    uint8_t    extra[128];
    int64_t    changed;                  // since when the pedal does what it does now
    int        samples, sum, over;
    uint32_t   pings;
    jam_last_t last;                     // what is undone if that turns out to be too much
    int8_t     no;                       // the switch that was refused
    int64_t    no_until;
} s_jam;
static bool jam_now(void);
static void jam_play(void);
static void try_gone(void);

// What was changed on the touchscreen in Jam mode and isn't saved: whole favourites, and settings of the amps `amp`
static struct { fav_t fav[JAM_SWITCHES]; int favs; uint16_t amp; tweak_t tweak[TWEAKS_MAX]; uint8_t tweaks; } s_try;

// The pedal's slots
static win_t s_slot[WIN_SLOTS];
static orl_state_t *s_slot_st;           // what we loaded in each
static uint32_t s_clock;
static bool s_writable;                  // connected, snapshot taken, firmware known
static found_t *s_found;

// Loader
static win_t s_need[MAX_NEEDS];
static need_ref_t *s_ref;
static uint64_t s_bad_key;
static int64_t s_bad_until;
static bool s_copy, s_dirty, s_moved, s_master_dirty;
static int64_t s_dirty_at, s_moved_at, s_master_at;
static bool s_tone_dirty[MAX_TONES];     // by place in lib.tone
static uint16_t s_tone_gone[MAX_TONES];  // ids whose files have to go
static int s_gone;
static bool s_saving;
static uint32_t s_rev = 1;
static char s_warn[96], s_note[96];      // lasting / for a few seconds
static int64_t s_note_until;

static void lock(void) { xSemaphoreTake(s_mux, portMAX_DELAY); }
static void unlock(void) { xSemaphoreGive(s_mux); }
void stage_lock(void) { lock(); }
void stage_unlock(void) { unlock(); }
static void wake(void) { if (s_loader) xTaskNotifyGive(s_loader); }

#define NOTE(...) do { snprintf(s_note, sizeof(s_note), __VA_ARGS__); s_note_until = esp_timer_get_time() + NOTE_US; } while (0)

// ---- songs (all locked)

static int set_count(void) { return s_set < 0 ? lib.songs : lib.set[s_set].count; }

static song_t *song_at(int pos)
{
    if (pos < 0 || pos >= set_count()) return NULL;
    return s_set < 0 ? &lib.song[pos] : lib_song(lib.set[s_set].song[pos]);
}

static song_t *neighbour(int step)       // the nearest song that way, past any break
{
    for (int p = s_pos + step; p >= 0 && p < set_count(); p += step) {
        song_t *s = song_at(p);
        if (s) return s;
    }
    return NULL;
}

song_t *stage_song(void) { return song_at(s_pos); }

static const tone_t *part_tone(const part_t *p)      // NULL = none: what played before plays on
{
    if (p->tone == TONE_NONE) return NULL;
    const tone_t *t = lib_tone(p->tone);
    if (!t) t = lib_tone(lib.role[p->role]);
    return t ? t : lib_tone(lib.role[ROLE_CLEAN]);
}

static uint16_t next_id(void);
static tone_t *tone_named(const char *name, bool amp);
static bool own_tempo(void) { return s_edit.heard && s_edit.own && s_edit.t.bpm_x10; }
static uint16_t bpm_now(void) { return own_tempo() ? s_edit.t.bpm_x10 : s_bpm; }       // what is heard

static tone_tempo_t tempo_of(const song_t *s, int part, bool current)
{
    if (current && part == s_part && own_tempo()) return (tone_tempo_t){ s_edit.t.bpm_x10, s->delay_div, false, s_clocked };
    return (tone_tempo_t){ current ? s_bpm : s->bpm_x10, s->delay_div, current && s_tapped, s_clocked };
}

static uint16_t switched(const song_t *s)        // effect categories on this song's buttons, as bits
{
    btn_t b[SONG_BUTTONS];
    uint16_t m = 0;
    song_buttons(s, b);
    for (int i = 0; i < SONG_BUTTONS; i++) {
        if (b[i].type == BTN_TOGGLE || b[i].type == BTN_HOLD) m |= (uint16_t)(1u << (b[i].arg & 15));
    }
    return m;
}

static const tone_t *tweaked(const song_t *s, int part, orl_state_t *out)        // before tempo and master EQ
{
    const part_t *p = &s->part[part];
    if (s_edit.heard && part == s_part && s == stage_song()) {
        *out = s_edit.t.st;
        uint8_t *split = out->b + ORL_ST_SPLIT;              // on, crossover, its frequency, levels, pans, phase, blend
        if (s_edit.solo && split[0]) {
            split[8] = s_edit.solo == 1 ? 0 : 127;           // blend: only A, only B
            split[4 + s_edit.solo] = 64;                     // that path's pan
        }
        return &s_edit.t;
    }
    const tone_t *t = part_tone(p);
    if (!t) return NULL;
    *out = t->st;
    tone_tweak(out, p->tweak, p->tweaks);
    if (s->id == s_tw_song && part == s_tw_part) tone_tweak(out, s_tweak, s_tweaks);
    return t;
}

static const master_eq_t *master_playing(master_eq_t *off)    // what plays: flat while switched off
{
    if (s_master_on) return &s_master;
    *off = s_master;
    master_eq_level(off);
    return off;
}

static const tone_t *resolve(const song_t *s, int part, bool current, orl_state_t *out)
{
    const tone_t *t = tweaked(s, part, out);
    if (t) {
        const tone_tempo_t tempo = tempo_of(s, part, current);
        tone_tempo(out, &tempo);
        tone_fx_fit(out, s_new_fx);
        tone_wide_fit(out, s_wide);
        tone_twin_fit(out, s_twin);
        tone_taps_fit(out, s_loud_taps);
        tone_eq_fit(out, s_eq_own);
        tone_dyneq_fit(out, s_dyn_own);
        master_eq_t off;
        const int eq = tone_master_eq(out, master_playing(&off), switched(s), s_eq_own);
        if (current && part == s_part) s_eq_block = eq;
        tone_knobs_out(out);
    }
    return t;
}

// ---- playing (locked)

static bool take(const orl_state_t *want, int at, int n)     // false = the same already
{
    if (memcmp(s_programmed.b + at, want->b + at, n) == 0) return false;
    memcpy(s_programmed.b + at, want->b + at, n);
    memcpy(s_live.b + at, want->b + at, n);
    return true;
}

// The tempo for the pedal's beat clock. Before the sound that needs it, which may come from a slot loaded for this tempo.
static void tell_tempo(void)
{
    const int bpm = bpm_now();
    if (s_clocked && bpm != s_pedal_bpm && orl_beat(s_one ? 0 : 2, (uint16_t)bpm) == ESP_OK) s_pedal_bpm = bpm;
}

// The expression pedals. s_live has where they put the settings, s_programmed the sound's own. What differs from what the
// pedal has goes out as these messages, sent in this order.
enum {
    M_BANDS,                                             // an EQ's, by block
    M_CUTS  = M_BANDS + ORL_EQ_BLOCKS,
    M_DYNEQ = M_CUTS + ORL_EQ_BLOCKS,
    M_TONE  = M_DYNEQ + ORL_EQ_BLOCKS,                   // what the delays and reverbs have for the whole sound
    M_TAPS,                                              // two 4-taps'
    M_FXX   = M_TAPS + 2,                                // 1.4.0's flags and the output levels
    M_EXT,                                               // the further settings, by block
    M_PARAM = M_EXT + ORL_BLOCKS,                        // the four knobs of each block
    M_SPLIT = M_PARAM + ORL_BLOCKS * 4,
    M_ALL
};
// While a foot moves, two messages at most for each reading (10 ms), taking turns, and the same one again after 20 ms at the
// earliest: each is work for a pedal that may have hardly any time left beside its effects, and it glides over the steps
// (8 ms twice). Only an effect's knob, the smallest, goes out at every reading.
#define EXP_AGAIN_US 18000
#define EXP_AT_ONCE  2
static bool s_exp_owed;                  // not everything is where the pedals are yet
static EXT_RAM_BSS_ATTR orl_state_t s_to;                // where it should be. Only used locked

static void exp_put(orl_state_t *to)
{
    *to = s_programmed;
    tone_pedals(to, s_exp, s_move, s_exp_at);
    if (!jam_now()) return;
    uint8_t v;
    for (int b = 0; b < ORL_BLOCKS; b++) {
        for (int i = 0; i < (s_new_fx ? JEXP_CONTROLS : 4); i++) {
            if (!jam_exp(s_jam.exp, s_exp_at, s_jam.in, b, i, &v)) continue;
            const uint8_t low = ctl_low(to, b, TWEAK_P0 + i);
            if (i < 4) orl_fx(to, b)[2 + i] = v;
            else ctl_set(to, b, TWEAK_P0 + i, v < low ? low : v);
        }
    }
    if (to->b[ORL_ST_SPLIT] && jam_exp_blend(s_jam.exp, s_exp_at, &v)) to->b[ORL_ST_SPLIT + 8] = v;
}

static bool differs(const orl_state_t *to, int at, int n) { return memcmp(s_live.b + at, to->b + at, n) != 0; }

static bool to_send(const orl_state_t *to, int m)
{
    if (m >= M_SPLIT) return differs(to, ORL_ST_SPLIT, 9);
    if (m >= M_PARAM) return differs(to, ORL_ST_FX + (m - M_PARAM) / 4 * 6 + 2 + (m - M_PARAM) % 4, 1);
    if (m >= M_EXT) return s_new_fx && differs(to, ORL_ST_EXT_P + (m - M_EXT) * 4, 4);
    if (m == M_FXX) return s_new_fx && differs(to, ORL_ST_FXX, ORL_ST_EXT_P - ORL_ST_FXX);
    if (m >= M_TAPS) return differs(to, ORL_ST_MTAP + (m - M_TAPS) * 22, 22);
    if (m == M_TONE) return differs(to, ORL_ST_FX_TONE, 5) || differs(to, ORL_ST_LIB_MARK, 1) || differs(to, ORL_ST_DUCK, 2) || differs(to, ORL_ST_REV_EXT, 1);
    if (m >= M_DYNEQ) {
        const int b = m - M_DYNEQ;                       // 1.3.60 has no Dynamic EQ
        return s_eq_own != EQ_SHARED && orl_is_dyneq(to, b) && memcmp(orl_dyneq(&s_live, b), orl_dyneq(to, b), ORL_DYNEQ_LEN) != 0;
    }
    if (m >= M_CUTS) {
        uint8_t was[3], now[3];
        orl_eq_cut(&s_live, m - M_CUTS, was);
        orl_eq_cut(to, m - M_CUTS, now);
        return memcmp(was, now, 3) != 0;
    }
    // 1.3.77 and later: only the EQs that change get a message, so editing one is never heard in another. Block 5's has the
    // sound's cuts too, which are its own.
    if (s_eq_own != EQ_OWN_BANDS) return m == M_BANDS && (differs(to, ORL_ST_EQ_CUT, 2) || differs(to, ORL_ST_EQ_EXT, 32));
    return (m == 5 && differs(to, ORL_ST_EQ_CUT, 2)) || (orl_band_eq(to, m) && memcmp(orl_eq_bands(&s_live, m), orl_eq_bands(to, m), 32) != 0);
}

static void has_now(const orl_state_t *to, int at, int n) { memcpy(s_live.b + at, to->b + at, n); }

static bool send_one(const orl_state_t *to, int m, bool sure)      // sure: take it for sent, whatever happens
{
    static EXT_RAM_BSS_ATTR orl_state_t was;             // only used locked
    if (m >= M_SPLIT) {
        if (orl_split(to->b + ORL_ST_SPLIT) != ESP_OK && !sure) return false;
        has_now(to, ORL_ST_SPLIT, 9);
    } else if (m >= M_PARAM) {
        const int b = (m - M_PARAM) / 4, i = (m - M_PARAM) % 4;
        if (orl_block_param(b, i, orl_fx_c(to, b)[2 + i]) != ESP_OK && !sure) return false;
        has_now(to, ORL_ST_FX + b * 6 + 2 + i, 1);
    } else if (m >= M_FXX) {
        const int at = m == M_FXX ? ORL_ST_FXX : ORL_ST_EXT_P + (m - M_EXT) * 4, n = m == M_FXX ? ORL_ST_EXT_P - ORL_ST_FXX : 4;
        was = *to;
        memcpy(was.b + at, s_live.b + at, n);
        orl_live_fxx(to, &was);
        has_now(to, at, n);
    } else if (m >= M_TAPS) {
        if (orl_live_settings(to, 6 + m - M_TAPS) != ESP_OK && !sure) return false;
        has_now(to, ORL_ST_MTAP + (m - M_TAPS) * 22, 22);
    } else if (m == M_TONE) {
        if (orl_live_settings(to, 3) != ESP_OK && !sure) return false;
        has_now(to, ORL_ST_FX_TONE, 5), has_now(to, ORL_ST_LIB_MARK, 1), has_now(to, ORL_ST_DUCK, 2), has_now(to, ORL_ST_REV_EXT, 1);
    } else if (m >= M_DYNEQ) {
        // The pedal keeps a block's while it plays another effect, so s_live does too: what is noted there for a block that
        // is no Dynamic EQ now is what it will have when it becomes one again.
        const int b = m - M_DYNEQ;
        if (orl_live_dyneq(to, (uint8_t)b, s_dyn_own) != ESP_OK && !sure) return false;
        for (int o = 0; o < ORL_EQ_BLOCKS; o++) if (o == b || !s_dyn_own) orl_dyneq_set(&s_live, o, orl_dyneq(to, b));
    } else if (m >= M_CUTS) {
        const int b = m - M_CUTS;
        uint8_t cut[3];
        orl_eq_cut(to, b, cut);
        if (orl_live_eq_cut((uint8_t)b, cut[0], cut[1], cut[2]) != ESP_OK && !sure) return false;
        has_now(to, ORL_ST_EQ_OWN + b * ORL_EQ_OWN + 32, 3);
    } else if (s_eq_own != EQ_OWN_BANDS) {
        if (orl_live_settings(to, 1) != ESP_OK && !sure) return false;
        has_now(to, ORL_ST_EQ_CUT, 2), has_now(to, ORL_ST_EQ_EXT, 32);
    } else {
        if (orl_live_eq_bands(to, (uint8_t)m) != ESP_OK && !sure) return false;
        has_now(to, ORL_ST_EQ_OWN + m * ORL_EQ_OWN, 32);
        if (m == 5) has_now(to, ORL_ST_EQ_CUT, 2);
    }
    return true;
}

static int64_t s_sent[M_ALL];

static void send_all(void)
{
    exp_put(&s_to);
    s_exp_owed = false;
    for (int b = 0; b < ORL_EQ_BLOCKS; b++) if (to_send(&s_to, M_BANDS + b)) send_one(&s_to, M_BANDS + b, true);
    for (int b = 0; b < ORL_EQ_BLOCKS; b++) {            // cuts that go first: the pedal has room for three
        uint8_t cut[3];
        if (!orl_eq_cut(&s_to, b, cut) && to_send(&s_to, M_CUTS + b)) send_one(&s_to, M_CUTS + b, true);
    }
    for (int m = M_CUTS; m < M_ALL; m++) if (to_send(&s_to, m)) send_one(&s_to, m, true), s_sent[m] = esp_timer_get_time();
    has_now(&s_to, ORL_ST_EQ_EXT, 32);                   // the same bands may be kept in another place now
    has_now(&s_to, ORL_ST_EQ_OWN, ORL_ST_FXX - ORL_ST_EQ_OWN);
}

static void exp_follow(void)
{
    static int turn;
    s_exp_owed = false;
    if (!s_live_ok || s_pending) return;
    const int64_t t = esp_timer_get_time();
    exp_put(&s_to);
    int left = EXP_AT_ONCE;
    const int from = turn;
    for (int k = 0; k < M_ALL; k++) {
        const int m = (from + k) % M_ALL, b = (m - M_PARAM) / 4;
        if (!to_send(&s_to, m)) continue;
        const bool small = m >= M_PARAM && m < M_SPLIT && b != 3 && b != 4;
        if (!left || (!small && t - s_sent[m] < EXP_AGAIN_US) || !send_one(&s_to, m, false)) {
            s_exp_owed = true;
            continue;
        }
        s_sent[m] = t;
        turn = m + 1;
        left--;
    }
}

static bool exp_uses(const tone_t *t) { return t->exp[0] || t->exp[1] || tone_moves_any(t->move); }

static void exp_watch(void)
{
    bool any = s_edit.open && exp_uses(&s_edit.t);
    for (int i = 0; i < lib.tones && !any; i++) any = exp_uses(&lib.tone[i]);
    for (int i = 0; i < lib.boards && !any; i++) any = lib.board[i].exp[0].job || lib.board[i].exp[1].job;
    board_pedals_watch(PEDALS_STAGE, any);         // for all of them, so a change starts where the pedal is
}

static bool move_plays(const tone_t *t, const tone_move_t *m)      // here, on this pedal firmware
{
    if (!tone_move_ok(m) || m->block == s_eq_block) return false;  // the master EQ has taken the place of an effect that is off
    if (!tweak_fits(&t->st, &(tweak_t){ m->block, m->model, m->field, 0 }) || !ctl_sweeps(&t->st, m->block, m->field)) return false;
    if (m->block == TWEAK_MIX) return !(t == &s_edit.t && s_edit.solo);  // one path alone is being listened to
    if (m->field >= TWEAK_EXT && m->field <= TWEAK_VOL) return s_new_fx;
    if (m->field == TWEAK_CUT_LOW || m->field == TWEAK_CUT_HIGH) return s_eq_own != EQ_SHARED;
    if (orl_band_eq(&t->st, m->block) && m->field >= TWEAK_OWN) return s_eq_own == EQ_OWN_BANDS;
    if (orl_is_dyneq(&t->st, m->block) && m->field >= TWEAK_OWN) return s_dyn_own && s_eq_own != EQ_SHARED;
    return true;
}

static void exp_block(const tone_t *t, int b, char *o, size_t n) // what a block is called, with a number if there are more like it
{
    static const uint8_t EMPTY[6] = { 0, FX_EQ << 3, 64, 64, 64, 64 };           // web/presets.js: isBlank
    o[0] = 0;
    if (b == TWEAK_MIX) return;
    if (b == 3 || b == 4 || b >= 12) {
        snprintf(o, n, "%s %d", b < 12 ? "Amp" : "Cab", b < 12 ? b - 2 : b - 11);
        return;
    }
    const uint8_t model = orl_fx_c(&t->st, b)[1];
    int alike = 0, which = 0;
    for (int i = 0; i < ORL_BLOCKS; i++) {
        const int k = t->st.b[ORL_ST_ORDER + i];
        if (k >= 12 || k == 3 || k == 4 || orl_fx_c(&t->st, k)[1] != model || !memcmp(orl_fx_c(&t->st, k), EMPTY, sizeof(EMPTY))) continue;
        alike++;
        if (k == b) which = alike;
    }
    const char *name = fx_model_name(tone_category(b, model), orl_sub(model));
    if (alike > 1 && which) snprintf(o, n, "%.20s %u", name, which % 16u);
    else snprintf(o, n, "%s", name);
}

static int effect(const orl_state_t *st, uint8_t cat, bool *on, uint8_t *model);
static void exp_say(const tone_t *t, const orl_state_t *st)
{
    stage_exp_t *o = &s_exp_say;
    memset(o, 0, sizeof(*o));
    for (int p = 0; p < EXP_PEDALS; p++) {
        bool wah = false;
        for (int b = 0; b < ORL_BLOCKS; b++) wah |= tone_category(b, orl_fx_c(&t->st, b)[1]) == FX_FILTER && orl_sub(orl_fx_c(&t->st, b)[1]) == 2;
        if (!s_exp[p] || (s_exp[p] == EXP_WAH && !wah)) continue;
        o->rows[p] = 1;
        strcpy(o->row[p][0].name, s_exp[p] == EXP_WAH ? "Wah" : "Volume");
        strcpy(o->row[p][0].range, "0-100%");
    }
    for (int i = 0; i < EXP_MOVES; i++) {
        const tone_move_t *m = &s_move[i];
        if (!m->pedal) continue;
        const int p = m->pedal - 1, k = o->rows[p]++;
        if (k >= EXP_ROWS) continue;
        exp_block(t, m->block, o->row[p][k].block, sizeof(o->row[p][k].block));
        ctl_name(&t->st, m->block, m->field, o->row[p][k].name, sizeof(o->row[p][k].name));
        ctl_range(&t->st, m->block, m->field, m->lo, m->hi, o->row[p][k].range, sizeof(o->row[p][k].range));
    }
    s_exp_kinds = 0;
    for (int cat = 1; cat < 16; cat++) {
        bool on;
        uint8_t model;
        if (effect(st, (uint8_t)cat, &on, &model)) s_exp_kinds |= (uint16_t)(1u << cat);
    }
}

static void exp_use(const tone_t *t, const orl_state_t *st)      // the sound that plays from here on, and what the song makes of it
{
    exp_watch();
    memcpy(s_exp, t->exp, sizeof(s_exp));
    memset(s_move, 0, sizeof(s_move));
    for (int i = 0; i < EXP_MOVES; i++) if (move_plays(t, &t->move[i])) s_move[i] = t->move[i];
    exp_say(t, st);
}

void stage_pedals(const uint16_t *mv)
{
    static uint8_t gone[EXP_PEDALS];
    lock();
    bool moved = false, lost = false;
    for (int i = 0; i < EXP_PEDALS; i++) {
        const int at = mv ? exp_position(mv[i], s_exp_at[i]) : -1;
        gone[i] = at >= 0 ? 0 : gone[i] < 5 ? gone[i] + 1 : 5;
        if (at == s_exp_at[i] || (mv && at < 0 && gone[i] < 5)) continue;      // not for a crackle
        s_exp_at[i] = at;
        moved = true;
        lost |= at < 0;
    }
    if (lost && s_live_ok && !s_pending) send_all();     // there may be no reading after this one
    else if (moved || s_exp_owed) exp_follow();
    unlock();
}

// Changes what is playing to `want`, which must have the same base. Leaves alone what the player
// switched with a button, unless that is what changed.
static void sync_live(const orl_state_t *want)
{
    uint16_t turned = 0;                                 // blocks to switch, when they have their settings
    for (int b = 0; b < ORL_BLOCKS; b++) {
        const uint8_t *w = orl_fx_c(want, b), *was = orl_fx_c(&s_programmed, b), div = want->b[ORL_ST_TEMPO_DIV + b];
        if (take(want, ORL_ST_TEMPO_DIV + b, 1)) orl_live_div(b, div);
        if (div && was[2] != w[2]) orl_fx(&s_live, b)[2] = w[2];   // the pedal works it out, and a Rate sent would end that
        if (was[0] != w[0]) turned |= (uint16_t)(1u << b);
    }
    s_programmed = *want;
    send_all();
    for (int b = 0; b < ORL_BLOCKS; b++) {
        if (!(turned >> b & 1)) continue;
        orl_fx(&s_live, b)[0] = orl_fx_c(want, b)[0];
        orl_block_on(b, orl_fx_c(want, b)[0]);
    }
}

// The same for a state with other effects, or another order, but the same amps and cabs.
#define SWAP_FADE_MS 10                  // the pedal's fade, where it has one, before the effect in a block goes
static void sync_chain(const orl_state_t *want)
{
    uint16_t other = 0;
    bool sounding = false;
    for (int b = 0; b < ORL_BLOCKS; b++) {
        if (orl_fx_c(want, b)[1] == orl_fx_c(&s_live, b)[1]) continue;
        other |= (uint16_t)(1u << b);
        if (!orl_fx_c(&s_live, b)[0]) continue;
        sounding = true;
        orl_block_on(b, false);
    }
    if (sounding) vTaskDelay(pdMS_TO_TICKS(SWAP_FADE_MS));
    for (int b = 0; b < ORL_BLOCKS; b++) {
        if (!(other >> b & 1)) continue;
        uint8_t *was = orl_fx(&s_programmed, b), *live = orl_fx(&s_live, b);
        const uint8_t model = orl_fx_c(want, b)[1];
        orl_block_type(b, model);
        if (orl_category(b, model) != orl_category(b, live[1])) {
            memset(s_live.b + ORL_ST_EXT_P + b * 4, 0, 4);
            // From 1.4.18 on the pedal puts its output level back to 0 dB too: no level, so sync_live sends it
            if (s_new_fx) s_live.b[ORL_ST_OUT_VOL + b] = 0xFF;
        }
        was[0] = live[0] = 0;
        was[1] = live[1] = model;
        memset(was + 2, 0xFF, 4);        // sync_live sends all four
        memset(live + 2, 0xFF, 4);
    }
    if (take(want, ORL_ST_LANES, ORL_BLOCKS)) orl_lanes(s_live.b + ORL_ST_SPLIT, want->b + ORL_ST_LANES);
    if (take(want, ORL_ST_ORDER, ORL_BLOCKS)) orl_order(want->b + ORL_ST_ORDER);
    sync_live(want);                     // and what it switches on, last
}

static void play(int part)
{
    const song_t *s = stage_song();
    memset(s_held, 0, sizeof(s_held));
    if (jam_now()) {
        jam_play();
        return;
    }
    s_jam.key = 0;
    s_pending = false;
    if (!s || part >= s->parts) return;
    s_part = part;
    tell_tempo();

    static EXT_RAM_BSS_ATTR orl_state_t st;               // locked, and big for the stack
    const tone_t *t = resolve(s, part, true, &st);
    if (!t) return;
    exp_use(t, &st);
    uint64_t key = tone_key(t, &st);
    int slot = win_find(s_slot, key);
    if (slot < 0) slot = win_find_base(s_slot, tone_base(t, &st));       // the rest can be changed live
    const bool trails = !s->part[part].cut;  // read by the pedal during the change, so set it first
    if (s_writable && slot >= 0 && s_trails != trails && orl_trails(trails) == ESP_OK) s_trails = trails;
    if (!s_writable || slot < 0 || orl_select(slot) != ESP_OK) {
        s_pending = true;
        s_pending_key = key;
        wake();
        return;
    }
    s_programmed = s_live = s_slot_st[slot];
    s_live_ok = true;
    s_live_base = tone_base(t, &s_live);
    sync_live(&st);
    wake();                              // other slots may have become more useful
}

// After a change to settings: brings the part that is playing up to date without restarting it.
static void update_live(void)
{
    const song_t *s = stage_song();
    static EXT_RAM_BSS_ATTR orl_state_t st;               // locked, and big for the stack
    s_load_after = esp_timer_get_time() + SETTLE_US;
    if (jam_now()) {
        jam_play();
        return;
    }
    if (!s) return;
    if (s_pending || !s_live_ok) {       // still loading: it is this we want now
        play(s_part);
        return;
    }
    tell_tempo();
    const tone_t *t = resolve(s, s_part, true, &st);
    if (!t) return;
    exp_use(t, &st);
    if (tone_base(t, &st) == s_live_base) sync_live(&st);
    else play(s_part);                   // other captures, or the chain itself changed
}

static void start_song(int part)
{
    const song_t *s = stage_song();
    s_edit.heard = false;
    s_tapped = s_bpm_set = false;
    s_tap.n = 0;
    s_one = false;
    s_ones.n = 0;
    s_pedal_bpm = -1;                    // tells the pedal to forget it too
    s_bpm = s ? s->bpm_x10 : 0;
    s_beat = esp_timer_get_time();
    s_load_after = 0;
    s_part = s && part > 0 && part < s->parts ? part : 0;
    s_moved = true;
    s_moved_at = s_beat;
    play(s_part);
    wake();
}

void stage_step(int by)
{
    lock();
    int p = s_pos + by;
    if (p >= 0 && p < set_count()) {
        s_jam.on = false;
        try_gone();
        s_pos = p;
        start_song(0);
    }
    unlock();
}

void stage_goto(int set, int pos)
{
    lock();
    if (set >= -1 && set < lib.sets) {
        s_jam.on = false;
        try_gone();
        s_set = set;
        s_pos = pos >= 0 && pos < set_count() ? pos : 0;
        start_song(0);
    }
    unlock();
}

void stage_where(int *set, int *pos)
{
    lock();
    *set = s_set;
    *pos = s_pos;
    unlock();
}

static void tap(void)
{
    int64_t now = esp_timer_get_time();
    uint16_t bpm = tempo_tap(&s_tap, (uint32_t)(now / 1000));
    s_beat = now;
    if (!bpm || !(stage_song() || s_jam.on)) return;
    s_bpm = bpm;
    s_tapped = true;
    s_bpm_set = false;
    s_edit.own = false;                  // a tap is heard, also over the tempo of the sound being edited
    update_live();
}

static bool one_now(int64_t beat)
{
    const uint16_t bpm = bpm_now();
    if (orl_beat(1, bpm) != ESP_OK) return false;
    s_pedal_bpm = bpm;
    s_one = true;
    s_beat = beat;
    return true;
}

// The pedal can only be told that beat one is now. So what comes later than the press, an average or the
// player's own delay (s_one_late), waits for its moment, at a downbeat: there a small correction is heard the least.
static void one_due(void *arg)
{
    (void)arg;
    lock();
    // Not when the song or the tempo changed, or another press moved it, while this waited
    if (s_ones.n && s_ones.bpm_x10 == bpm_now() && esp_timer_get_time() >= s_one_due - 1000) one_now(s_ones.at);
    unlock();
}

static void one_wait(int64_t now)
{
    const int64_t late = s_one_late * 1000LL;
    esp_timer_stop(s_one_timer);
    s_one_due = beat_next_one(&s_ones, now - late) + late;
    esp_timer_start_once(s_one_timer, (uint64_t)(s_one_due - now));
}

// The first press is beat one. Further ones on the quarter notes after it are averaged (beat_tap).
static void beat_one(void)
{
    const int64_t now = esp_timer_get_time();
    if (!stage_song()) return;
    if (!s_clocked) {
        NOTE("Beat 1 needs pedal firmware with the beat clock");
        return;
    }
    if (beat_tap(&s_ones, now, bpm_now()) && !s_one_late) {
        esp_timer_stop(s_one_timer);
        if (!one_now(now)) s_ones.n = 0;
        return;
    }
    s_beat = s_ones.at;
    one_wait(now);
}

int stage_one_late(int by)
{
    lock();
    const int was = s_one_late, to = was + by;
    s_one_late = to < 0 ? 0 : to > ONE_LATE_MAX ? ONE_LATE_MAX : to;
    if (s_one_late != was) {
        s_master_dirty = true;           // saved with the master EQ's settings
        s_master_at = esp_timer_get_time();
        if (s_ones.n && s_ones.bpm_x10 == bpm_now()) one_wait(s_master_at);
    }
    const int late = s_one_late;
    unlock();
    return late;
}

esp_err_t stage_tempo(uint16_t bpm_x10)
{
    esp_err_t err = ESP_ERR_NOT_FOUND;
    lock();
    const song_t *s = stage_song();
    if (s) {
        s_tapped = false;
        s_tap.n = 0;
        s_bpm_set = bpm_x10 != 0;
        s_bpm = bpm_x10 ? bpm_x10 : s->bpm_x10;
        s_beat = esp_timer_get_time();
        update_live();
        err = ESP_OK;
    }
    unlock();
    return err;
}

// How many blocks run this kind of effect, and whether one is on. `model` gets one of them,
// preferably one that is on.
static int effect(const orl_state_t *st, uint8_t cat, bool *on, uint8_t *model)
{
    int n = 0;
    *on = false;
    for (int b = 0; b < ORL_BLOCKS; b++) {
        const uint8_t *fx = orl_fx_c(st, b);
        if (b == s_eq_block || tone_category(b, fx[1]) != cat) continue;
        if (n++ == 0 || (fx[0] && !*on)) *model = orl_sub(fx[1]);
        if (fx[0]) *on = true;
    }
    return n;
}

static void set_effect(uint8_t cat, bool on)
{
    for (int b = 0; b < ORL_BLOCKS; b++) {
        uint8_t *fx = orl_fx(&s_live, b);
        if (b == s_eq_block || tone_category(b, fx[1]) != cat) continue;
        fx[0] = on;
        orl_block_on(b, on);
    }
}

void stage_button(int box, bool down)
{
    lock();
    const song_t *s = stage_song();
    if (s && !s_jam.on && box >= 0 && box < SONG_BUTTONS) {
        btn_t b[SONG_BUTTONS];
        bool on;
        uint8_t model;
        song_buttons(s, b);
        const uint8_t arg = b[box].arg;
        switch (b[box].type) {
        case BTN_PART:
            if (down) {
                s_edit.heard = false;
                play(arg);
            }
            break;
        case BTN_TAP:
            if (down) tap();
            break;
        case BTN_ONE:
            if (down) beat_one();
            break;
        case BTN_TOGGLE:
            if (down && s_live_ok && !s_pending && effect(&s_live, arg, &on, &model)) set_effect(arg, !on);
            break;
        case BTN_HOLD:
            // s_held is cleared by a part change, which already restored the effect.
            if (s_live_ok && down != s_held[box] && effect(&s_programmed, arg, &on, &model)) {
                s_held[box] = down;
                set_effect(arg, down ? !on : on);
            }
            break;
        default:
            break;
        }
    }
    unlock();
}

// ---- Jam mode. What sounds is an amp preset (its slot holds the amps, and effects from when it was loaded), with the
// board's favourites put into its free blocks live.

static bool jam_now(void) { return s_jam.on && !s_edit.heard; }          // the page's sound editor goes first

static const board_t *jam_board(void)
{
    static board_t first;                                // only used locked
    for (int i = 0; i < lib.boards; i++) if (lib.board[i].id == s_jam.board) return &lib.board[i];
    if (lib.boards) return &lib.board[0];                // it was deleted
    board_default(&first, lib.fav, lib.favs);
    return &first;
}

static fav_t *fav_saved(uint16_t id)
{
    for (int i = 0; id && i < lib.favs; i++) if (lib.fav[i].id == id) return &lib.fav[i];
    return NULL;
}

static int fav_tried(uint16_t id)        // its place in s_try, -1 = not changed
{
    for (int i = 0; i < s_try.favs; i++) if (s_try.fav[i].id == id) return i;
    return -1;
}

static const fav_t *fav_of(uint16_t id)  // as it plays
{
    const fav_t *f = fav_saved(id);
    const int i = f ? fav_tried(id) : -1;
    return i >= 0 ? &s_try.fav[i] : f;
}

static bool amps_tried(const tone_t *t) { return t && s_try.amp == t->id && s_try.tweaks; }
static void amps_try(const tone_t *t, orl_state_t *st)
{
    if (!amps_tried(t)) return;
    tone_tweak(st, s_try.tweak, s_try.tweaks);
}
static void amps_try_gone(void)
{
    s_try.amp = s_try.tweaks = 0;
}

static void try_gone(void)               // another board, or a song
{
    if (s_try.favs || s_try.tweaks) NOTE("The changes that weren't saved are gone");
    s_try.favs = 0;
    amps_try_gone();
}

static void try_check(void)              // after `lib` changed: only what is still there
{
    for (int i = s_try.favs - 1; i >= 0; i--) if (!fav_saved(s_try.fav[i].id)) s_try.fav[i] = s_try.fav[--s_try.favs];
    if (s_try.amp && !lib_tone(s_try.amp)) amps_try_gone();
}

static int jam_favs(const fav_t *fav[JAM_SWITCHES])      // the board's, each once
{
    const board_t *b = jam_board();
    int n = 0;
    for (int i = 0; i < JAM_SWITCHES; i++) {
        const fav_t *f = b->sw[i].job == SW_FAV ? fav_of(b->sw[i].fav) : NULL;
        for (int k = 0; k < n && f; k++) if (fav[k] == f) f = NULL;
        if (f) fav[n++] = f;
    }
    return n;
}

static int jam_list(uint16_t id[MAX_TONES], int *at)     // the amp presets as sorted; at: the one chosen
{
    uint8_t place[MAX_TONES];
    int n = 0;
    *at = 0;
    lib_tone_order(place);
    for (int i = 0; i < lib.tones; i++) {
        const tone_t *t = &lib.tone[place[i]];
        if (!t->amp) continue;
        if (t->id == s_jam.amp) *at = n;
        id[n++] = t->id;
    }
    return n;
}

static const tone_t *jam_amp(int by)     // the amp preset `by` places on, round and round; NULL = no sounds at all
{
    uint16_t id[MAX_TONES];
    int at;
    const int n = jam_list(id, &at);
    if (n) return lib_tone(id[((at + by) % n + n) % n]);
    const song_t *s = stage_song();                      // none made yet: the amps of the song's part
    const tone_t *t = s && s_part < s->parts ? part_tone(&s->part[s_part]) : lib_tone(lib.role[ROLE_CLEAN]);
    return t ? t : lib.tones ? &lib.tone[0] : NULL;
}

static __attribute__((noinline)) uint64_t jam_key(const tone_t *t)                 // of its amps only: effects are no reason to load it again
{
    orl_state_t st = t->st;
    jam_amps(&st);
    const uint64_t k = tone_key(t, &st) ^ 0x6A616D6A616D6A61ull;         // never a song part's
    return k ? k : 1;
}

static uint16_t jam_build(const tone_t *t, jam_in_t in[ORL_BLOCKS], orl_state_t *st, int *eq, uint16_t *free)      // as jam_fill
{
    const fav_t *fav[JAM_SWITCHES];
    const int n = jam_favs(fav);
    master_eq_t off;
    const master_eq_t *m = master_playing(&off);
    *st = t->st;
    jam_amps(st);
    amps_try(t, st);
    *eq = master_eq_flat(m) ? -1 : tone_master_eq(st, m, 0, s_eq_own);
    *free = jam_free(st, *eq);
    const uint16_t lost = jam_fill(st, *free, in, fav, n);
    const tone_tempo_t tempo = { s_bpm, 0, s_tapped, s_clocked };
    tone_tempo(st, &tempo);
    tone_fx_fit(st, s_new_fx);
    tone_wide_fit(st, s_wide);
    tone_twin_fit(st, s_twin);
    tone_taps_fit(st, s_loud_taps);
    tone_eq_fit(st, s_eq_own);
    tone_dyneq_fit(st, s_dyn_own);
    tone_knobs_out(st);
    return lost;
}

static void jam_measure(void)            // the CPU, from now on
{
    s_jam.changed = esp_timer_get_time();
    s_jam.samples = s_jam.sum = s_jam.over = 0;
    s_jam.asked = false;
}

static void jam_sync(const tone_t *t)    // these are the amps that sound
{
    static EXT_RAM_BSS_ATTR orl_state_t st;               // locked, and big for the stack
    const uint16_t lost = jam_build(t, s_jam.in, &st, &s_eq_block, &s_jam.free);
    const fav_t *f = fav_of(lost);
    if (f) NOTE("No room for %s beside these amps", f->name);
    const board_t *b = jam_board();
    memcpy(s_jam.exp, b->exp, sizeof(s_jam.exp));
    for (int i = 0; i < EXP_PEDALS; i++) s_exp[i] = b->exp[i].job < EXP_JOBS ? b->exp[i].job : EXP_NOTHING;
    memset(s_move, 0, sizeof(s_move));
    memset(&s_exp_say, 0, sizeof(s_exp_say));            // Jam mode has its own screen
    exp_watch();
    sync_chain(&st);
    jam_measure();
}

static void jam_play(void)               // what is chosen now, whatever plays
{
    s_pending = false;
    const tone_t *t = jam_amp(0);
    if (!t) return;
    tell_tempo();
    const uint64_t key = jam_key(t);
    if (key != s_jam.key || !s_live_ok) {
        const int slot = win_find(s_slot, key);
        if (s_writable && slot >= 0 && s_trails != 1 && orl_trails(true) == ESP_OK) s_trails = 1;
        if (!s_writable || slot < 0 || orl_select(slot) != ESP_OK) {
            s_pending = true;
            s_pending_key = key;
            wake();
            const tone_t *was = s_live_ok && s_jam.key ? lib_tone(s_jam.heard) : NULL;
            if (was && jam_key(was) == s_jam.key) jam_sync(was);         // the effects don't wait for it
            return;
        }
        s_programmed = s_live = s_slot_st[slot];
        s_live_ok = true;
        s_live_base = 0;                                 // no song part's
        s_jam.key = key;
        s_jam.heard = t->id;
    }
    jam_sync(t);
    wake();
}

// The load to expect, in tenths of a percent: OpenRig's table, set right by what the pedal says (off) and by what
// turned out heavier than it says (extra, heavy)
static int jam_load(const orl_state_t *st, const tone_t *t)
{
    int sum = jam_cost(st, t) + s_jam.off + (t->id == s_jam.heavy ? s_jam.heavy_by : 0);
    for (int b = 0; b < 12; b++) if (b != 3 && b != 4 && orl_fx_c(st, b)[0]) sum += s_jam.extra[orl_fx_c(st, b)[1] & 127];
    return sum;
}

static bool jam_fits(const tone_t *t, jam_in_t in[ORL_BLOCKS], int *percent)     // in: changed as by jam_fill
{
    orl_state_t st;
    int eq;
    uint16_t free;
    jam_build(t, in, &st, &eq, &free);
    *percent = (jam_load(&st, t) + 5) / 10;
    return !s_jam.known || *percent <= JAM_CPU_MOST;
}

static void jam_no(int tile)
{
    s_jam.no = (int8_t)tile;
    s_jam.no_until = esp_timer_get_time() + 1500000;
}

static void jam_toggle(int tile, const fav_t *f)
{
    jam_in_t in[ORL_BLOCKS];
    const tone_t *t = lib_tone(s_jam.heard);
    int b = jam_where(s_jam.in, f->id), percent;
    if (!s_live_ok || !s_jam.key || !t) return;          // no pedal, or nothing sounds yet
    memcpy(in, s_jam.in, sizeof(in));
    if (b < 0) {
        uint32_t used[ORL_BLOCKS];
        for (int i = 0; i < ORL_BLOCKS; i++) used[i] = in[i].used;
        b = jam_pick(&s_programmed, f, s_jam.free, used);
        if (b < 0) {
            NOTE("No room for %s", f->name);
            jam_no(tile);
            return;
        }
        in[b] = (jam_in_t){ .fav = f->id };
    }
    in[b].on ^= 1;
    in[b].used = ++s_jam.clock;
    const bool on = in[b].on;
    if (on && !jam_fits(t, in, &percent)) {
        NOTE("%s would take the pedal to %d%% CPU. Turn something off first", f->name, percent);
        jam_no(tile);
        return;
    }
    memcpy(s_jam.in, in, sizeof(in));
    s_jam.last = on ? (jam_last_t){ .fav = f->id, .tile = (int8_t)tile, .at = esp_timer_get_time() } : (jam_last_t){ 0 };
    jam_play();
}

static void jam_to(int tile, const tone_t *t)            // these amps. tile: the switch pressed, -1 = none
{
    jam_in_t in[ORL_BLOCKS];
    const tone_t *was = jam_amp(0);
    int percent;
    if (!t || !t->amp) {
        NOTE("No amp presets yet. Tap Edit, then Amps, and save these as the first one");
        return;
    }
    if (t == was) return;
    memcpy(in, s_jam.in, sizeof(in));
    if (s_live_ok && !jam_fits(t, in, &percent)) {
        NOTE("%s would take the pedal to %d%% CPU. Turn an effect off first", t->name, percent);
        jam_no(tile);
        return;
    }
    s_jam.last = (jam_last_t){ .amp = was->amp ? was->id : 0, .tile = (int8_t)tile, .at = esp_timer_get_time() };
    s_jam.amp = t->id;
    s_moved = true;                      // kept over a restart
    s_moved_at = s_jam.last.at;
    jam_play();
}

// What the pedal says about its CPU after a change. Too much: the last press is undone.
#define CPU_SAMPLES 3                    // each is one millisecond of the pedal's work
static void jam_judge(void)
{
    const tone_t *t = lib_tone(s_jam.heard);
    if (!t) return;
    const int mean = s_jam.sum * 10 / s_jam.samples, more = mean - jam_load(&s_programmed, t);
    const jam_last_t last = s_jam.last;
    s_jam.last = (jam_last_t){ 0 };
    if (s_jam.over >= 2 && last.at && esp_timer_get_time() - last.at < 4 * SEC) {
        const int b = jam_where(s_jam.in, last.fav);
        const fav_t *f = fav_of(last.fav);
        if (f && b >= 0) {
            uint8_t *extra = &s_jam.extra[f->model & 127];
            s_jam.in[b].on = false;
            if (s_jam.known && more > 0) *extra = (uint8_t)(*extra + more > 250 ? 250 : *extra + more);
            NOTE("%s is off again: it took the pedal to %d%% CPU", f->name, mean / 10);
        } else if (last.amp && lib_tone(last.amp)) {
            if (s_jam.known && more > 0) s_jam.heavy = t->id, s_jam.heavy_by = (int16_t)more;
            NOTE("Back to %s: %s took the pedal to %d%% CPU", lib_tone(last.amp)->name, t->name, mean / 10);
            s_jam.amp = last.amp;
        } else {
            return;
        }
        jam_no(last.tile);
        jam_play();
        return;
    }
    s_jam.off = (int16_t)(s_jam.off + more);
    s_jam.known = true;
}

static void jam_watch(const orl_status_t *link)          // every 50 ms, from the loader
{
    lock();
    if (!jam_now() || !s_live_ok || !s_jam.key || s_pending || link->tuner.on) {
        jam_measure();                   // its CPU says nothing about the sound now
    } else if (s_jam.samples < CPU_SAMPLES && s_jam.over < 2 && esp_timer_get_time() - s_jam.changed >= 250000) {
        if (s_jam.asked && link->pings != s_jam.pings) {
            s_jam.asked = false;
            s_jam.sum += link->ping.cpu;
            s_jam.over += link->ping.cpu >= JAM_CPU_OVER;
            if (++s_jam.samples == CPU_SAMPLES || s_jam.over == 2) {
                jam_judge();
                unlock();
                return;
            }
        }
        if (!s_jam.asked) {
            s_jam.asked = true;
            s_jam.pings = link->pings;
            orl_ping_soon();
        }
    }
    unlock();
}

void stage_jam_press(int n, bool down)
{
    if (!down || n < 0 || n >= JAM_SWITCHES) return;
    bool tuner = false;
    lock();
    if (s_jam.on) {
        if (s_edit.heard) {              // from the sound open on the web page back to the board
            s_edit.heard = false;
            jam_play();
        }
        const jam_switch_t w = jam_board()->sw[n];
        const fav_t *f = fav_of(w.fav);
        if (w.job == SW_FAV && f) jam_toggle(n, f);
        else if (w.job == SW_AMP_UP || w.job == SW_AMP_DOWN) jam_to(n, jam_amp(w.job == SW_AMP_UP ? 1 : -1));
        else if (w.job == SW_TAP) tap();
        tuner = w.job == SW_TUNER;
    }
    unlock();
    if (tuner) orl_tuner(true);
}

bool stage_jamming(void) { return s_jam.on; }

void stage_jam(int board)
{
    lock();
    const bool was = s_jam.on;
    s_edit.heard = false;
    if (board != s_jam.board) try_gone();
    if (board < 0) {
        const song_t *s = stage_song();
        s_jam.on = false;
        if (was) {
            s_tapped = s_bpm_set = false;
            s_tap.n = 0;
            if (s) s_bpm = s->bpm_x10;
            play(s_part);
        }
    } else {
        s_jam.on = true;
        s_jam.board = (uint16_t)board;
        if (!board && lib.boards) s_jam.board = lib.board[0].id;
        const tone_t *t = lib_tone(jam_board()->amp);
        if (t && t->amp) s_jam.amp = t->id;
        if (!s_bpm) s_bpm = 1200;                        // from a break
        s_jam.last = (jam_last_t){ 0 };
        jam_play();
    }
    s_moved = true;
    s_moved_at = esp_timer_get_time();
    unlock();
}

int stage_jam_board(void)                // the last one used
{
    lock();
    const int id = jam_board()->id;
    unlock();
    return id;
}

static void exp_name(const jam_exp_t *e, char *out, size_t max)
{
    const fav_t *f = fav_of(e->fav);
    const tone_t *t = jam_amp(0);
    const int amp = e->job == JEXP_AMP2;
    const char *name = NULL;
    out[0] = 0;
    if (e->job == EXP_WAH) strcpy(out, "Wah");
    else if (e->job && e->job < EXP_JOBS) strcpy(out, "Volume");
    else if (e->job == JEXP_BLEND) strcpy(out, "Blend of the amps");
    else if (e->job == JEXP_FAV && f && (name = ctl_exp_name(f->model, e->i))) snprintf(out, max, "%s: %s", f->name, name);
    else if (e->job >= JEXP_AMP1 && t && (name = fx_param_name(FX_AMP, orl_fx_c(&t->st, 3 + amp)[1], e->i))) {
        snprintf(out, max, "%s: %s", e->job == JEXP_AMPS ? "Both amps" : amp ? "Amp 2" : "Amp 1", name);
    }
}

void stage_jam_view(stage_jam_t *o)
{
    memset(o, 0, sizeof(*o));
    orl_status_t link;
    orl_get_status(&link);
    const int64_t now = esp_timer_get_time();
    lock();
    o->on = s_jam.on;
    if (s_jam.on) {
        const board_t *b = jam_board();
        const tone_t *t = jam_amp(0);
        uint16_t id[MAX_TONES];
        int at;
        o->amps = (uint8_t)jam_list(id, &at);
        o->amp_at = (uint8_t)(o->amps ? at + 1 : 0);
        snprintf(o->board, sizeof(o->board), "%s", b->name);
        snprintf(o->amp, sizeof(o->amp), "%s", t ? t->name : "No sounds yet");
        o->amp_id = t ? t->id : 0;
        o->amp_changed = amps_tried(t);
        o->wait = s_pending;
        o->bpm_x10 = s_bpm;
        o->beat = s_bpm && (now - s_beat) % (600 * SEC / s_bpm) < 90000;
        o->cpu = link.link == ORL_READY ? link.ping.cpu : 0;
        for (int i = 0; i < JAM_SWITCHES; i++) {
            const jam_switch_t w = b->sw[i];
            const fav_t *f = w.job == SW_FAV ? fav_of(w.fav) : NULL;
            o->tile[i].job = w.job == SW_FAV && !f ? SW_NOTHING : w.job;
            o->tile[i].no = i == s_jam.no && now < s_jam.no_until;
            o->tile[i].fav = f ? f->id : 0;
            o->tile[i].changed = f && fav_tried(f->id) >= 0;
            if (f) {
                const int k = jam_where(s_jam.in, f->id);
                strcpy(o->tile[i].name, f->name);
                o->tile[i].cat = fav_category(f);
                o->tile[i].on = k >= 0 && s_jam.in[k].on;
            } else if ((w.job == SW_AMP_UP || w.job == SW_AMP_DOWN) && o->amps > 1) {
                snprintf(o->tile[i].name, sizeof(o->tile[i].name), "%s", jam_amp(w.job == SW_AMP_UP ? 1 : -1)->name);
            }
        }
        for (int i = 0; i < EXP_PEDALS; i++) {
            exp_name(&b->exp[i], o->exp[i].name, sizeof(o->exp[i].name));
            o->exp[i].at = (int8_t)s_exp_at[i];
        }
    }
    unlock();
}

static void block_name(const tone_t *t, stage_fx_t *f);
static const char *after_colon(const char *name)          // "Amp 1: Twin" -> "Twin"
{
    const char *c = strchr(name, ':');
    return c ? c + 2 : name;
}

void stage_jam_chain(stage_jam_chain_t *o)
{
    static EXT_RAM_BSS_ATTR orl_state_t st;                               // these two only used locked
    static chain_t chain[CHAIN_MAX];
    memset(o, 0, sizeof(*o));
    lock();
    const tone_t *t = s_jam.on ? jam_amp(0) : NULL;
    if (t) {
        const board_t *board = jam_board();
        const fav_t *fav[JAM_SWITCHES];
        jam_in_t in[ORL_BLOCKS];
        int eq;
        uint16_t free, hide = 0;
        memcpy(in, s_jam.in, sizeof(in));
        jam_build(t, in, &st, &eq, &free);
        if (eq >= 0) hide |= (uint16_t)(1u << eq);       // the master EQ isn't the sound's
        for (int k = 0; k < 4; k++) {
            const int b = k < 2 ? 3 + k : 10 + k;
            if (orl_fx_c(&st, b)[1] == 0 && !t->asset[k].a.present) hide |= (uint16_t)(1u << b);
        }
        char name_of[2][24] = { "", "" };
        const int n = jam_favs(fav), count = jam_chain(&st, in, hide, fav, n, chain);
        o->two = st.b[ORL_ST_SPLIT] != 0;
        for (int i = 0; i < count; i++) {
            const chain_t *c = &chain[i];
            o->item[i].block = c->block;
            o->item[i].lane = c->lane;
            o->item[i].sw = -1;
            if (c->fav) {
                const fav_t *f = fav_of(c->fav);
                for (int k = JAM_SWITCHES - 1; k >= 0; k--) if (board->sw[k].job == SW_FAV && board->sw[k].fav == c->fav) o->item[i].sw = (int8_t)k;
                o->item[i].cat = fav_category(f);
                o->item[i].on = c->block != CHAIN_OUT && in[c->block].on;
                snprintf(o->item[i].name, sizeof(o->item[i].name), "%s", f->name);
                continue;
            }
            const uint8_t *fx = orl_fx_c(&st, c->block);
            stage_fx_t f = { .block = c->block, .model = fx[1] };
            block_name(t, &f);
            o->item[i].cat = f.cat < FX_AMP ? f.cat : 0;
            o->item[i].on = fx[0];
            snprintf(o->item[i].name, sizeof(o->item[i].name), "%.23s", after_colon(f.name));
            if (f.cat != FX_AMP) continue;
            strcpy(name_of[c->block - 3], o->item[i].name);
            const char *name = fx_param_name(FX_AMP, f.model, 0);
            const orl_state_t *now = s_live_ok && s_jam.heard == t->id ? &s_live : &st;      // an expression pedal may move it
            snprintf(o->gain[c->block - 3].name, sizeof(o->gain[0].name), "%s %d", name ? name : "Amp", c->block - 2);
            o->gain[c->block - 3].value = orl_fx_c(now, c->block)[2];
        }
        if (o->two && o->gain[0].name[0] && o->gain[1].name[0]) {
            strcpy(o->blend.name, "Blend");
            o->blend.value = (s_live_ok && s_jam.heard == t->id ? &s_live : &st)->b[ORL_ST_SPLIT + 8];
        } else if (o->gain[0].name[0] != o->gain[1].name[0]) {               // only one
            for (int k = 0; k < 2; k++) if (o->gain[k].name[0]) o->gain[k].name[strlen(o->gain[k].name) - 2] = 0;
        }
        snprintf(o->amps, sizeof(o->amps), "%s%s%s", name_of[0], name_of[0][0] && name_of[1][0] ? "  +  " : "", name_of[1]);
        o->count = (uint8_t)count;
    }
    unlock();
}

static bool s_look;                      // stage_jam_look
bool stage_jam_look(void) { return s_look; }
void stage_jam_look_set(bool chain)
{
    lock();
    s_look = chain;
    s_moved = true;
    s_moved_at = esp_timer_get_time();
    unlock();
}

static void changed(void)
{
    s_rev++;
    s_dirty = true;
    s_dirty_at = esp_timer_get_time();
    try_check();
}

void stage_edited(void)
{
    const song_t *s = stage_song();
    changed();
    s_edit.heard = false;
    if (s && !s_tapped && !s_bpm_set) s_bpm = s->bpm_x10;
    if (s || s_jam.on) play(s && s_part < s->parts ? s_part : 0);    // hear the change straight away
    wake();
}

// ---- tweaks

static void block_name(const tone_t *t, stage_fx_t *f)
{
    if (f->block == 3 || f->block == 4 || f->block >= 12) {
        const bool amp = f->block < 12;
        const int kind = amp ? f->block - 3 : f->block - 10;
        f->cat = amp ? FX_AMP : FX_CAB;
        snprintf(f->name, sizeof(f->name), "%s %d: %.23s", amp ? "Amp" : "Cab", kind % 2 + 1,
                 f->model == 0 && t->asset[kind].a.present ? t->asset[kind].a.name : fx_model_name(f->cat, f->model));
    } else {
        f->cat = tone_category(f->block, f->model);
        f->model = orl_sub(f->model);
        snprintf(f->name, sizeof(f->name), "%s: %s", fx_category_name(f->cat), fx_model_name(f->cat, f->model));
    }
}

void stage_chain(stage_chain_t *o)
{
    memset(o, 0, sizeof(*o));
    lock();
    const song_t *s = stage_song();
    orl_state_t st;
    const tone_t *t = s ? tweaked(s, s_part, &st) : NULL;
    if (s) snprintf(o->part, sizeof(o->part), "%s", s->part[s_part].name);
    if (t) {
        const tone_tempo_t tempo = tempo_of(s, s_part, true);
        o->st = st;
        o->mixer = st.b[ORL_ST_SPLIT] != 0;
        snprintf(o->tone, sizeof(o->tone), "%s", t->name);
        o->own = s->part[s_part].tweaks > 0;
        for (int i = 0; i < ORL_BLOCKS; i++) {
            const int b = st.b[ORL_ST_ORDER + i];
            if (b >= ORL_BLOCKS) continue;
            const uint8_t *fx = orl_fx_c(&st, b);
            // An amp or cab without a capture does nothing
            const int kind = b == 3 || b == 4 ? b - 3 : b >= 12 ? b - 10 : -1;
            if (kind >= 0 && fx[1] == 0 && !t->asset[kind].a.present) continue;
            stage_fx_t *f = &o->fx[o->count++];
            *f = (stage_fx_t){ .block = b, .model = fx[1], .on = fx[0], .tempo = tone_follows_tempo(&st, b, &tempo) };
            memcpy(f->p, fx + 2, 4);
            block_name(t, f);
            f->song = f->tempo && (!st.b[ORL_ST_TEMPO_DIV + b] || ((f->cat == FX_DELAY || f->cat == FX_EXT) && s->delay_div));
        }
    }
    const song_t *u = lib_song(s_tw_song);
    if (u && s_tw_part < u->parts) {
        const tone_t *ut = part_tone(&u->part[s_tw_part]);
        o->unsaved = true;
        o->elsewhere = u != s || s_tw_part != s_part;
        snprintf(o->unsaved_part, sizeof(o->unsaved_part), "%s", u->part[s_tw_part].name);
        snprintf(o->unsaved_song, sizeof(o->unsaved_song), "%s", u->name);
        snprintf(o->unsaved_tone, sizeof(o->unsaved_tone), "%s", ut ? ut->name : "?");
    }
    unlock();
}

int stage_box_block(int box)
{
    int at = -1;
    lock();
    const song_t *s = stage_song();
    orl_state_t st;
    btn_t b[SONG_BUTTONS];
    if (s && tweaked(s, s_part, &st)) {
        song_buttons(s, b);
        for (int k = 0; k < ORL_BLOCKS && (b[box].type == BTN_TOGGLE || b[box].type == BTN_HOLD); k++) {
            const uint8_t *fx = orl_fx_c(&st, k);
            if (tone_category(k, fx[1]) == b[box].arg && (at < 0 || (fx[0] && !orl_fx_c(&st, at)[0]))) at = k;
        }
    }
    unlock();
    return at;
}

static void tweaks_gone(void)
{
    s_tw_song = 0;
    s_tweaks = 0;
}

bool stage_more(void) { return s_new_fx; }

void stage_tweak(int block, int field, uint8_t value)
{
    lock();
    const song_t *s = stage_song();
    static EXT_RAM_BSS_ATTR orl_state_t st;               // locked, and big for the stack
    if (s_edit.heard) NOTE("%s is open on the web page: change it there", s_edit.t.name);
    const bool ours = s && !s_edit.heard && !s_jam.on && (s_tw_song == 0 || (s_tw_song == s->id && s_tw_part == s_part));
    if (ours && block >= 0 && block <= TWEAK_MIX && tweaked(s, s_part, &st)) {
        if (!tweak_put(s_tweak, &s_tweaks, (tweak_t){ block, block < ORL_BLOCKS ? orl_fx_c(&st, block)[1] : 0, field, value })) {
            NOTE("That's too many changes at once: keep these first");
        } else {
            s_tw_song = s->id;
            s_tw_part = s_part;
            // Asked for on or off by name: also when a button had switched it already
            if (field == TWEAK_ON && s_live_ok && !s_pending && orl_fx(&s_live, block)[0] != value
                && orl_fx(&s_live, block)[1] == orl_fx_c(&st, block)[1]) {
                orl_fx(&s_live, block)[0] = orl_fx(&s_programmed, block)[0] = value;
                orl_block_on(block, value);
            }
            update_live();
        }
    }
    unlock();
}

void stage_set_tone(int part, uint16_t tone)
{
    song_t *s = stage_song();
    if (!s || part < 0 || part >= s->parts) return;
    s->part[part].tone = tone;
    s->part[part].tweaks = 0;
    if (s_tw_song == s->id && s_tw_part == part) tweaks_gone();
}

static void edited(void)                 // `lib` changed, and the player hears it already or soon will
{
    changed();
    update_live();
    wake();
}

void stage_tweak_end(keep_t how)
{
    lock();
    song_t *s = lib_song(s_tw_song);
    if (s && s_tw_part < s->parts) {
        part_t *mine = &s->part[s_tw_part];
        tone_t *t = (tone_t *)part_tone(mine);
        bool full = false;
        for (int i = 0; i < s_tweaks && how != KEEP_NOT; i++) {
            const tweak_t w = s_tweak[i];
            if (how == KEEP_TONE && t) {
                tone_tweak(&t->st, &w, 1);
                orl_eq_tidy(&t->st);
                tone_knobs_out(&t->st);
                s_tone_dirty[t - lib.tone] = true;
                tweak_drop(mine->tweak, &mine->tweaks, w.block, w.field);
            }
            for (int p = 0; p < s->parts && how != KEEP_TONE; p++) {
                part_t *o = &s->part[p];
                const tone_t *ot = part_tone(o);
                // Whole song: every part with the same effect in the same place
                if (o == mine || (how == KEEP_SONG && ot && tweak_fits(&ot->st, &w))) {
                    full |= !tweak_put(o->tweak, &o->tweaks, w);
                }
            }
        }
        if (full) NOTE("A part has too many settings of its own: some were not kept");
        else if (how != KEEP_NOT) NOTE("Kept for %s", how == KEEP_PART ? mine->name : how == KEEP_SONG ? "the whole song" : t ? t->name : "");
    }
    tweaks_gone();
    if (how == KEEP_NOT) update_live();
    else edited();
    unlock();
}

void stage_part_reset(void)
{
    lock();
    song_t *s = stage_song();
    if (s && s_part < s->parts) {
        s->part[s_part].tweaks = 0;
        edited();
    }
    unlock();
}

void stage_master(master_eq_t *eq, bool *fits, bool *on)
{
    lock();
    *on = s_master_on;
    const song_t *s = stage_song();
    orl_state_t st;
    *eq = s_master;
    if (jam_now()) {
        const tone_t *t = jam_amp(0);
        if (t) st = t->st, jam_amps(&st);
        *fits = !t || tone_master_eq(&st, &s_master, 0, s_eq_own) >= 0;
        unlock();
        return;
    }
    *fits = !s || !tweaked(s, s_part, &st) || tone_master_eq(&st, &s_master, switched(s), s_eq_own) >= 0;
    unlock();
}

void stage_master_set(const master_eq_t *eq)
{
    lock();
    s_master = *eq;
    master_eq_clean(&s_master);
    s_master_dirty = true;
    s_master_at = esp_timer_get_time();
    update_live();
    unlock();
}

void stage_master_on(bool on)
{
    lock();
    if (on != s_master_on) {
        s_master_on = on;
        s_master_dirty = true;
        s_master_at = esp_timer_get_time();
        update_live();
    }
    unlock();
}

// Every pedal that connects gets our setting, once we have one. Sends nothing if the pedal has it already.
static void limiter_sync(void) { if (s_limiter.ours) orl_limiter(s_limiter.on, s_limiter.ceiling); }

void stage_limiter_set(bool on, uint8_t ceiling)
{
    lock();
    s_limiter.ours = true;
    s_limiter.on = on;
    s_limiter.ceiling = ceiling;
    s_master_dirty = true;               // saved with the master EQ's settings
    s_master_at = esp_timer_get_time();
    limiter_sync();
    unlock();
}

static void trim_sync(void)              // locked. To each pedal that connects; after that the pedal may change it too
{
    orl_status_t st;
    orl_get_status(&st);
    if (!s_trim.ours || st.link != ORL_READY || !st.params.has_trim) return;
    if (s_trim.epoch != st.epoch) {
        if (orl_input_trim(s_trim.v) == ESP_OK) s_trim.epoch = st.epoch;
    } else if (st.params.trim != s_trim.v) {
        s_trim.v = st.params.trim;
        s_master_dirty = true;
        s_master_at = esp_timer_get_time();
    }
}

bool stage_trim(uint8_t *trim)
{
    orl_status_t st;
    lock();
    orl_get_status(&st);
    const bool ours = s_trim.ours, theirs = st.link == ORL_READY && st.params.has_trim;
    *trim = theirs && (!ours || s_trim.epoch == st.epoch) ? st.params.trim : ours ? s_trim.v : ORL_TRIM_0;
    unlock();
    return ours || theirs;
}

void stage_trim_set(uint8_t trim)
{
    lock();
    s_trim.ours = true;
    s_trim.v = trim;
    s_trim.epoch = 0;                    // connections count from 1
    s_master_dirty = true;               // saved with the master EQ's settings
    s_master_at = esp_timer_get_time();
    trim_sync();
    unlock();
}

void stage_mode(int *want, int *is)
{
    orl_status_t st;
    lock();
    orl_get_status(&st);
    *want = s_mode.ours ? s_mode.want : -1;
    *is = st.link == ORL_READY && s_mode.has ? s_mode.is : -1;
    unlock();
}

void stage_mode_set(bool high)
{
    lock();
    s_mode.ours = true;
    s_mode.want = high;
    s_mode.tries = 0;
    s_mode.again = 0;
    s_master_dirty = true;               // saved with the master EQ's settings
    s_master_at = esp_timer_get_time();
    wake();
    unlock();
}

#define MODE_TRIES 10                    // half a second apart: it refuses while it changes to another preset
static void mode_sync(void)              // from the loader, which waits for the pedal
{
    lock();
    const bool high = s_mode.want;
    const bool due = s_mode.ours && s_mode.has && s_mode.is != high && s_mode.tries < MODE_TRIES && esp_timer_get_time() >= s_mode.again;
    unlock();
    if (!due) return;
    orl_mode_t now;
    const esp_err_t err = orl_mode_set(high, &now);
    lock();
    if (err == ESP_OK) {
        s_mode.is = now.high;
        ESP_LOGI(TAG, "Audio mode: %d samples at a time", now.block);
        jam_measure();                   // the same sound takes more or less CPU from here on
        s_jam.known = false;
    }
    s_mode.again = esp_timer_get_time() + SEC / 2;
    if (++s_mode.tries == MODE_TRIES && s_mode.is != high) NOTE("The pedal didn't change its latency setting");
    unlock();
}

// ---- Jam mode's boards, favourites and amps, changed on the touchscreen

board_t *stage_board(void)
{
    for (int i = 0; i < lib.boards; i++) if (lib.board[i].id == s_jam.board) return &lib.board[i];
    if (!lib.boards) {                                   // the first change makes the board it has by itself a real one
        board_default(&lib.board[0], lib.fav, lib.favs);
        lib.board[0].id = 1;
        lib.boards = 1;
    }
    s_jam.board = lib.board[0].id;
    return &lib.board[0];
}

bool stage_fav(uint16_t id, fav_t *out)
{
    lock();
    const fav_t *f = fav_of(id);
    if (f) *out = *f;
    unlock();
    return f != NULL;
}

bool stage_fav_changed(uint16_t id)
{
    lock();
    const bool yes = fav_saved(id) && fav_tried(id) >= 0;
    unlock();
    return yes;
}

static void hear(void) { if (jam_now()) jam_play(); }

void stage_fav_try(const fav_t *f)
{
    lock();
    int i = fav_tried(f->id);
    if (fav_saved(f->id) && fav_ok(f) && (i >= 0 || s_try.favs < JAM_SWITCHES)) {
        s_try.fav[i >= 0 ? i : s_try.favs++] = *f;
        hear();
    }
    unlock();
}

static void fav_untry(uint16_t id)
{
    const int i = fav_tried(id);
    if (i >= 0) s_try.fav[i] = s_try.fav[--s_try.favs];
}

void stage_fav_undo(uint16_t id)
{
    lock();
    fav_untry(id);
    hear();
    unlock();
}

static const fav_t *fav_named(const char *name)
{
    for (int i = 0; i < lib.favs; i++) if (!strcmp(lib.fav[i].name, name)) return &lib.fav[i];
    return NULL;
}

static esp_err_t fav_new(fav_t *f)       // with its name, into the library
{
    if (!f->name[0] || fav_named(f->name)) return ESP_ERR_INVALID_ARG;
    if (lib.favs >= MAX_FAVS) return ESP_ERR_NO_MEM;
    f->id = 1;
    for (int i = 0; i < lib.favs; i++) if (lib.fav[i].id >= f->id) f->id = (uint16_t)(lib.fav[i].id + 1);
    if (!fav_ok(f)) return ESP_ERR_INVALID_ARG;
    lib.fav[lib.favs++] = *f;
    return ESP_OK;
}

esp_err_t stage_fav_keep(uint16_t id, const char *name)
{
    esp_err_t err = ESP_ERR_NOT_FOUND;
    lock();
    const fav_t *now = fav_of(id);
    if (now && !name) {
        fav_t *to = fav_saved(id);
        char was[FAV_NAME_MAX];
        memcpy(was, to->name, sizeof(was));              // it may have been renamed meanwhile
        *to = *now;
        memcpy(to->name, was, sizeof(was));
        err = ESP_OK;
    } else if (now) {
        fav_t f = *now;
        snprintf(f.name, sizeof(f.name), "%s", name);
        err = fav_new(&f);
        if (err == ESP_OK) {
            board_t *b = stage_board();
            for (int i = 0; i < JAM_SWITCHES; i++) if (b->sw[i].job == SW_FAV && b->sw[i].fav == id) b->sw[i].fav = f.id;
            for (int i = 0; i < EXP_PEDALS; i++) if (b->exp[i].job == JEXP_FAV && b->exp[i].fav == id) b->exp[i].fav = f.id;
            for (int k = 0; k < ORL_BLOCKS; k++) if (s_jam.in[k].fav == id) s_jam.in[k].fav = f.id;        // it plays on
        }
    }
    if (err == ESP_OK) {
        fav_untry(id);
        edited();
    }
    unlock();
    return err;
}

esp_err_t stage_fav_add(fav_t *f)
{
    char name[FAV_NAME_MAX];
    lock();
    memcpy(name, f->name, sizeof(name));
    for (int n = 2; n < MAX_FAVS + 2 && fav_named(f->name); n++) snprintf(f->name, sizeof(f->name), "%.19s %d", name, n);
    const esp_err_t err = fav_new(f);
    if (err == ESP_OK) edited();
    unlock();
    return err;
}

esp_err_t stage_fav_rename(uint16_t id, const char *name)
{
    esp_err_t err = ESP_ERR_NOT_FOUND;
    lock();
    fav_t *f = fav_saved(id);
    const fav_t *other = fav_named(name);
    const int i = fav_tried(id);
    if (f && (!name[0] || (other && other != f))) err = ESP_ERR_INVALID_ARG;
    else if (f) {
        snprintf(f->name, sizeof(f->name), "%s", name);
        if (i >= 0) memcpy(s_try.fav[i].name, f->name, sizeof(f->name));
        edited();
        err = ESP_OK;
    }
    unlock();
    return err;
}

void stage_fav_delete(uint16_t id)
{
    lock();
    fav_t *f = fav_saved(id);
    if (f) {
        fav_untry(id);
        memmove(f, f + 1, (size_t)(&lib.fav[lib.favs] - f - 1) * sizeof(*f));
        lib.favs--;
        for (int k = 0; k < lib.boards; k++) {
            board_t *b = &lib.board[k];
            for (int i = 0; i < JAM_SWITCHES; i++) if (b->sw[i].job == SW_FAV && b->sw[i].fav == id) b->sw[i] = (jam_switch_t){ 0 };
            for (int i = 0; i < EXP_PEDALS; i++) if (b->exp[i].job == JEXP_FAV && b->exp[i].fav == id) b->exp[i] = (jam_exp_t){ .hi = 127 };
        }
        edited();
    }
    unlock();
}

esp_err_t stage_fav_from(int block, const char *name)
{
    esp_err_t err = ESP_ERR_NOT_FOUND;
    lock();
    const song_t *s = stage_song();
    orl_state_t st;
    fav_t f;
    if (s && s_part < s->parts && tweaked(s, s_part, &st) && fav_take(&f, &st, block)) {
        snprintf(f.name, sizeof(f.name), "%s", name);
        err = fav_new(&f);
        if (err == ESP_OK) changed();
    }
    unlock();
    return err;
}

void stage_jam_amps(stage_chain_t *o)
{
    memset(o, 0, sizeof(*o));
    lock();
    const tone_t *t = jam_amp(0);
    if (t) {
        orl_state_t st = t->st;
        jam_amps(&st);
        amps_try(t, &st);
        o->st = st;
        o->mixer = st.b[ORL_ST_SPLIT] != 0;
        snprintf(o->tone, sizeof(o->tone), "%s", t->name);
        o->id = t->id;
        o->preset = t->amp;
        o->unsaved = amps_tried(t);
        for (int i = 0; i < ORL_BLOCKS; i++) {
            const int b = st.b[ORL_ST_ORDER + i];
            if (b >= ORL_BLOCKS) continue;
            const uint8_t *fx = orl_fx_c(&st, b);
            const int kind = b == 3 || b == 4 ? b - 3 : b >= 12 ? b - 10 : -1;
            if (kind >= 0 ? fx[1] == 0 && !t->asset[kind].a.present : !fx[0]) continue;
            stage_fx_t *f = &o->fx[o->count++];
            *f = (stage_fx_t){ .block = (uint8_t)b, .model = fx[1], .on = fx[0] };
            memcpy(f->p, fx + 2, 4);
            block_name(t, f);
        }
    }
    unlock();
}

void stage_jam_tweak(int block, int field, uint8_t value)
{
    lock();
    const tone_t *t = jam_amp(0);
    if (t && jam_now() && value <= 127) {
        if (s_try.amp != t->id) {                        // one preset's at a time
            amps_try_gone();
            s_try.amp = t->id;
        }
        const uint8_t model = block >= 0 && block < ORL_BLOCKS ? orl_fx_c(&t->st, block)[1] : 0;
        if (!tweak_put(s_try.tweak, &s_try.tweaks, (tweak_t){ (uint8_t)block, model, (uint8_t)field, value })) NOTE("That's too many changes at once: save these first");
        jam_play();
    }
    unlock();
}

void stage_jam_amps_undo(void)
{
    lock();
    amps_try_gone();
    hear();
    unlock();
}

static esp_err_t tone_new(const tone_t *from, const orl_state_t *st, const char *name, bool amp, tone_t **out)      // with its captures
{
    if (!name[0] || tone_named(name, amp)) return ESP_ERR_INVALID_ARG;
    const uint16_t id = next_id();
    if (!id) return ESP_ERR_NO_MEM;
    tone_t *to = &lib.tone[lib.tones++];
    *to = *from;
    to->id = id;
    to->amp = amp;
    to->bpm_x10 = 0;
    memset(to->exp, 0, sizeof(to->exp));
    memset(to->move, 0, sizeof(to->move));
    snprintf(to->name, sizeof(to->name), "%s", name);
    to->st = *st;
    orl_eq_tidy(&to->st);
    tone_knobs_out(&to->st);
    s_tone_dirty[to - lib.tone] = true;
    *out = to;
    return ESP_OK;
}

esp_err_t stage_jam_amps_keep(const char *name)
{
    esp_err_t err = ESP_ERR_INVALID_STATE;
    lock();
    tone_t *t = (tone_t *)jam_amp(0), *to = t;
    if (t && (name || t->amp)) {
        const bool plays = s_jam.heard == t->id && s_jam.key == jam_key(t);
        static EXT_RAM_BSS_ATTR orl_state_t st;                           // only used locked: this comes from deep in the keyboard's events
        st = t->st;
        jam_amps(&st);
        amps_try(t, &st);
        err = ESP_OK;
        if (name) {
            err = tone_new(t, &st, name, true, &to);
        } else {
            t->st = st;
            orl_eq_tidy(&t->st);
            tone_knobs_out(&t->st);
            s_tone_dirty[t - lib.tone] = true;
        }
        if (err == ESP_OK) {
            amps_try_gone();
            s_jam.amp = to->id;
            s_moved = true;
            s_moved_at = esp_timer_get_time();
            if (plays) {                                 // it is what sounds already: no reason to load it
                s_jam.heard = to->id;
                s_jam.key = jam_key(to);
            }
            edited();
        }
    }
    unlock();
    return err;
}

// What plays, before the tempo is worked in and without the master EQ. Each setting as the favourite or the amps have it, and in
// `move` what the board's pedals move (the volume and the wah are the caller's).
static void jam_sound(const tone_t *t, orl_state_t *st, tone_move_t move[EXP_MOVES])
{
    static EXT_RAM_BSS_ATTR orl_state_t heard;                            // only used locked: this comes from deep in the keyboard's events
    const fav_t *fav[JAM_SWITCHES];
    const int n = jam_favs(fav);
    const tone_tempo_t tempo = { s_bpm, 0, s_tapped, s_clocked };
    jam_in_t in[ORL_BLOCKS];
    int eq, n_moves = 0;                                 // two amps for each pedal at the most
    uint16_t free;
    memset(move, 0, EXP_MOVES * sizeof(*move));
    memcpy(in, s_jam.in, sizeof(in));
    jam_build(t, in, &heard, &eq, &free);                // each effect in the block it has, and the master EQ's left out
    *st = t->st;
    jam_amps(st);
    amps_try(t, st);
    jam_fill(st, free, in, fav, n);
    heard = *st;
    tone_tempo(&heard, &tempo);
    for (int b = 0; b < ORL_BLOCKS; b++) {
        uint8_t *fx = orl_fx(st, b), *div = &st->b[ORL_ST_TEMPO_DIV + b];
        if (!*div) fx[2] = orl_fx(&heard, b)[2];         // a delay without a note value plays the tapped tempo
        for (int p = 0; p < EXP_PEDALS; p++) {
            const jam_exp_t *e = &s_jam.exp[p];
            uint8_t v;
            if (!jam_exp(e, (const int[EXP_PEDALS]){ 0, -1 }, in, b, e->i, &v)) continue;      // it isn't this block's
            if (e->i == 0) *div = 0, fx[2] = orl_fx(&heard, b)[2];         // the pedal has its time or rate, not the tempo
            if (ctl_sweeps(st, b, TWEAK_P0 + e->i)) {
                move[n_moves++] = (tone_move_t){ (uint8_t)(p + 1), (uint8_t)b, fx[1], (uint8_t)(TWEAK_P0 + e->i), e->lo, e->hi };
            } else if (jam_exp(e, (const int[EXP_PEDALS]){ s_exp_at[p], -1 }, in, b, e->i, &v)) {
                ctl_set(st, b, TWEAK_P0 + e->i, v);      // a 4-tap's Time: a sound's pedal can't have it, so where it is now
            }
        }
    }
    for (int p = 0; p < EXP_PEDALS && st->b[ORL_ST_SPLIT]; p++) {
        const jam_exp_t *e = &s_jam.exp[p];
        if (e->job == JEXP_BLEND) move[n_moves++] = (tone_move_t){ (uint8_t)(p + 1), TWEAK_MIX, 0, TWEAK_BLEND, e->lo, e->hi };
    }
}

esp_err_t stage_jam_sound_keep(const char *name)
{
    static EXT_RAM_BSS_ATTR orl_state_t st;                               // likewise
    tone_move_t move[EXP_MOVES];
    esp_err_t err = ESP_ERR_INVALID_STATE;
    tone_t *to;
    lock();
    const tone_t *t = s_jam.on ? jam_amp(0) : NULL;
    if (t) {
        jam_sound(t, &st, move);
        err = tone_new(t, &st, name, false, &to);
    }
    if (err == ESP_OK) {
        const board_t *b = jam_board();
        if (TONE_BPM_OK(s_bpm)) to->bpm_x10 = (uint16_t)s_bpm;
        for (int i = 0; i < EXP_PEDALS; i++) to->exp[i] = b->exp[i].job < EXP_JOBS ? b->exp[i].job : EXP_NOTHING;
        memcpy(to->move, move, sizeof(move));
        edited();
        NOTE("Saved as a sound: %s", to->name);
    }
    unlock();
    return err;
}

void stage_jam_sound_name(char out[TONE_NAME_MAX])
{
    lock();
    const tone_t *t = s_jam.on ? jam_amp(0) : NULL;
    snprintf(out, TONE_NAME_MAX, "%s", t ? t->name : "");
    for (int n = 2; t && tone_named(out, false) && n <= MAX_TONES + 1; n++) snprintf(out, TONE_NAME_MAX, "%.*s %d", TONE_NAME_MAX - 5, t->name, n);
    unlock();
}

void stage_jam_amp(uint16_t id)
{
    lock();
    if (s_jam.on) jam_to(-1, lib_tone(id));
    unlock();
}

esp_err_t stage_amps_from(const char *name)
{
    esp_err_t err = ESP_ERR_NOT_FOUND;
    lock();
    const song_t *s = stage_song();
    orl_state_t st;
    tone_t *to;
    const tone_t *t = s && s_part < s->parts ? tweaked(s, s_part, &st) : NULL;
    if (t) {
        jam_amps(&st);
        err = tone_new(t, &st, name, true, &to);
        if (err == ESP_OK) {
            changed();
            wake();
        }
    }
    unlock();
    return err;
}

// ---- for the web page

static void add_hash(cJSON *a, const tone_asset_t *x)
{
    char h[17] = "";
    if (x->a.present) snprintf(h, sizeof(h), "%016llx", (unsigned long long)x->hash);
    cJSON_AddItemToArray(a, cJSON_CreateString(h));
}

static capture_t *added(uint64_t hash)
{
    for (int i = 0; i < lib.captures; i++) if (lib.capture[i].x.hash == hash) return &lib.capture[i];
    return NULL;
}

// Its name and size, from where it was added or from any tone that uses it
static const tone_asset_t *capture(uint64_t hash)
{
    const capture_t *c = added(hash);
    if (c) return &c->x;
    for (int i = 0; i <= lib.tones; i++) {
        const tone_t *t = i < lib.tones ? &lib.tone[i] : &s_edit.t;
        for (int k = 0; k < ORL_KINDS; k++) if (t->asset[k].a.present && t->asset[k].hash == hash) return &t->asset[k];
    }
    return NULL;
}

static void add_capture(cJSON *list, const tone_asset_t *x, float lufs, bool kept)
{
    cJSON *c = cJSON_CreateArray();
    add_hash(c, x);
    cJSON_AddItemToArray(c, cJSON_CreateString(x->a.name));
    cJSON_AddItemToArray(c, cJSON_CreateNumber(x->a.len));
    cJSON_AddItemToArray(c, isfinite(lufs) ? cJSON_CreateNumber(lufs) : cJSON_CreateNull());
    cJSON_AddItemToArray(c, cJSON_CreateNumber(kept));
    cJSON_AddItemToArray(list, c);
}

static cJSON *captures_json(void)        // [[hash, name, bytes, loudness, whether it stays without a tone], ...]
{
    cJSON *list = cJSON_CreateArray();
    for (int i = 0; i < lib.captures; i++) add_capture(list, &lib.capture[i].x, lib.capture[i].lufs, true);
    for (int i = 0; i < lib.tones; i++) {
        for (int k = 0; k < ORL_KINDS; k++) {
            const tone_asset_t *x = &lib.tone[i].asset[k];
            if (x->a.present && capture(x->hash) == x) add_capture(list, x, NAN, false);         // once each
        }
    }
    return list;
}

char *stage_library(void)
{
    lock();
    cJSON *root = cJSON_CreateObject(), *a = cJSON_AddArrayToObject(root, "tones");
    cJSON_AddNumberToObject(root, "rev", s_rev);
    uint8_t at[MAX_TONES];
    lib_tone_order(at);
    for (int i = 0; i < lib.tones; i++) {
        const tone_t *from = &lib.tone[at[i]];
        cJSON *t = cJSON_CreateObject();
        cJSON_AddItemToArray(a, t);
        cJSON_AddNumberToObject(t, "id", from->id);
        cJSON_AddStringToObject(t, "name", from->name);
        cJSON *h = cJSON_AddArrayToObject(t, "a");
        for (int k = 0; k < ORL_KINDS; k++) add_hash(h, &from->asset[k]);
        if (from->amp) cJSON_AddNumberToObject(t, "amp", 1);
    }
    cJSON_AddItemToObject(root, "captures", captures_json());
    char *songs = store_songs_json();
    unlock();
    cJSON_AddRawToObject(root, "lib", songs ? songs : "null");
    char *out = cJSON_PrintUnformatted(root);
    cJSON_Delete(root);
    free(songs);
    return out;
}

// Which parts the page put in another place: "<song>.<old places in the new order>", like "12.201", more songs after a comma.
// The part that plays goes on, and so do changes to a part that aren't kept yet.
static void parts_moved(const char *moved, uint16_t playing)
{
    for (const char *m = moved; m && *m; m = strchr(m, ',') ? strchr(m, ',') + 1 : NULL) {
        char *order;
        const unsigned long id = strtoul(m, &order, 10);
        const song_t *s = id && id < 0xFFFF ? lib_song((uint16_t)id) : NULL;
        if (!s || *order++ != '.' || strcspn(order, ",") != s->parts) continue;
        int part = -1, tw = -1;
        for (int i = 0; i < s->parts; i++) {
            if (order[i] - '0' == s_part) part = i;
            if (order[i] - '0' == s_tw_part) tw = i;
        }
        if (id == playing && part >= 0 && part != s_part) {
            s_part = part;
            s_moved = true;
            s_moved_at = esp_timer_get_time();
        }
        if (id == s_tw_song) {
            if (tw >= 0) s_tw_part = (uint8_t)tw;
            else tweaks_gone();
        }
    }
}

esp_err_t stage_library_set(const char *json, uint32_t *rev, const char *moved)
{
    esp_err_t err = ESP_OK;
    lock();
    const song_t *s = stage_song();
    const uint16_t id = s ? s->id : 0;
    if (*rev != s_rev) {
        err = ESP_ERR_INVALID_VERSION;
    } else if (!store_replace_songs(json)) {
        err = ESP_ERR_INVALID_ARG;
    } else {
        // Stay on the song that is playing, wherever it went. Nothing restarts unless it has to.
        if (s_set >= lib.sets) s_set = -1;
        s = stage_song();
        for (int p = 0; id && (!s || s->id != id) && p < set_count(); p++) {
            const song_t *o = song_at(p);
            if (o && o->id == id) s_pos = p, s = o;
        }
        if (s_pos >= set_count()) s_pos = 0;
        s = stage_song();
        parts_moved(moved, id);
        if ((s ? s->id : 0) != id) start_song(0);
        else if (s && !s_tapped && !s_bpm_set) s_bpm = s->bpm_x10;
        if (s && s_part >= s->parts) {
            s_part = 0;                  // also for after Jam mode
            play(0);
        }
        const song_t *u = lib_song(s_tw_song);
        if (!u || s_tw_part >= u->parts) tweaks_gone();
        edited();
    }
    *rev = s_rev;
    unlock();
    return err;
}

char *stage_now(void)
{
    stage_view_t v;
    master_eq_t eq;
    bool fits, on;
    char hex[MASTER_LEN * 2 + 1];
    stage_view(&v);
    stage_master(&eq, &fits, &on);
    for (int i = 0; i < MASTER_LEN; i++) snprintf(hex + i * 2, 3, "%02x", ((const uint8_t *)&eq)[i]);
    cJSON *o = cJSON_CreateObject();
    lock();
    if (s_jam.on) {
        const tone_t *t = jam_amp(0);
        cJSON *j = cJSON_AddObjectToObject(o, "jam");
        cJSON_AddNumberToObject(j, "board", jam_board()->id);
        cJSON_AddStringToObject(j, "name", jam_board()->name);
        cJSON_AddStringToObject(j, "amp", t ? t->name : "");
    }
    const song_t *s = stage_song();
    cJSON_AddNumberToObject(o, "eqBlock", fits ? s_eq_block : -1);     // where the master EQ plays
    cJSON_AddNumberToObject(o, "rev", s_rev);
    cJSON_AddNumberToObject(o, "set", s_set);
    cJSON_AddNumberToObject(o, "pos", s_pos);
    cJSON_AddNumberToObject(o, "song", s ? s->id : 0);
    cJSON_AddNumberToObject(o, "part", s_part);
    cJSON_AddNumberToObject(o, "bpm", bpm_now() / 10.0);
    cJSON_AddStringToObject(o, "tempo", own_tempo() ? "sound" : s_tapped ? "tapped" : s_bpm_set ? "set" : "song");
    cJSON_AddNumberToObject(o, "edit", s_edit.heard ? s_edit.t.id : 0);
    const bool ours = s_limiter.ours;
    int lim[2] = { s_limiter.on, s_limiter.ceiling };
    unlock();
    orl_status_t link;
    orl_get_status(&link);
    cJSON_AddNumberToObject(o, "cpu", link.link == ORL_READY ? link.ping.cpu : 0);
    cJSON_AddNumberToObject(o, "temp", link.link == ORL_READY ? link.ping.temp : 0);     // degrees C, 0 = not known
    char fw[16] = "";                                    // the pedal's firmware, "" while not connected
    if (link.link == ORL_READY) snprintf(fw, sizeof(fw), "%d.%d.%d", link.ping.fw[0], link.ping.fw[1], link.ping.fw[2]);
    cJSON_AddStringToObject(o, "pedal", fw);
    cJSON_AddBoolToObject(o, "twin", link.link != ORL_READY || orl_has_twin(link.ping.fw, link.twin));
    int mode[2];
    stage_mode(&mode[0], &mode[1]);
    cJSON_AddItemToObject(o, "mode", cJSON_CreateIntArray(mode, 2));
    cJSON_AddStringToObject(o, "note", v.note);
    cJSON_AddStringToObject(o, "eq", hex);                   // master_eq_t
    cJSON_AddBoolToObject(o, "eqFits", fits);
    cJSON_AddBoolToObject(o, "eqOn", on);
    cJSON_AddNumberToObject(o, "oneLate", stage_one_late(0));
    // The pedal's volume, 0-127: the page's level column takes it out of what it measures
    if (link.link == ORL_READY && link.params.known) cJSON_AddNumberToObject(o, "volume", link.params.volume);
    else cJSON_AddNullToObject(o, "volume");
    if (!ours) lim[0] = link.params.limiter, lim[1] = link.params.ceiling;
    if (ours || (link.link == ORL_READY && link.params.has_limiter)) cJSON_AddItemToObject(o, "limiter", cJSON_CreateIntArray(lim, 2));
    else cJSON_AddNullToObject(o, "limiter");            // not set here, and no pedal to ask
    uint8_t trim;
    if (stage_trim(&trim)) cJSON_AddNumberToObject(o, "trim", trim);
    else cJSON_AddNullToObject(o, "trim");
    char *out = cJSON_PrintUnformatted(o);
    cJSON_Delete(o);
    return out;
}

// Goes straight to the part: a second switch while the pedal still makes the first one pops.
void stage_play(int set, int pos, int part)
{
    lock();
    if (set < 0 && s_set >= 0 && pos >= 0 && pos < lib.songs) {      // stay in the setlist if it has this song
        for (int p = 0; p < set_count() && set < 0; p++) {
            if (lib.set[s_set].song[p] == lib.song[pos].id) set = s_set, pos = p;
        }
    }
    if (set >= -1 && set < lib.sets && pos >= 0 && pos < (set < 0 ? lib.songs : lib.set[set].count)) {
        const song_t *was = stage_song();
        s_jam.on = false;
        try_gone();
        s_set = set;
        s_pos = pos;
        if (was && was == stage_song() && part >= 0) {
            s_moved = true;
            s_moved_at = esp_timer_get_time();
            s_edit.heard = false;
            play(part);
        } else {
            start_song(part);
        }
    }
    unlock();
}

// ---- the web page's sound editor. A sound is its settings as hex, and its captures by hash.

static cJSON *sound_json(const tone_t *t)
{
    static EXT_RAM_BSS_ATTR char hex[ORL_STATE_FULL * 2 + 1];             // only used locked
    for (int i = 0; i < ORL_STATE_FULL; i++) snprintf(hex + i * 2, 3, "%02x", t->st.b[i]);
    cJSON *o = cJSON_CreateObject();
    cJSON_AddStringToObject(o, "st", hex);
    cJSON *a = cJSON_AddArrayToObject(o, "a");
    for (int k = 0; k < ORL_KINDS; k++) add_hash(a, &t->asset[k]);
    cJSON_AddNumberToObject(o, "bpm", t->bpm_x10 / 10.0);
    cJSON *exp = cJSON_AddArrayToObject(o, "exp");
    for (int i = 0; i < EXP_PEDALS; i++) cJSON_AddItemToArray(exp, cJSON_CreateNumber(t->exp[i]));
    cJSON *mv = cJSON_AddArrayToObject(o, "mv");
    for (int i = 0; i < EXP_MOVES; i++) {
        const tone_move_t *m = &t->move[i];
        if (m->pedal) cJSON_AddItemToArray(mv, cJSON_CreateIntArray((const int[]){ m->pedal, m->block, m->model, m->field, m->lo, m->hi }, 6));
    }
    return o;
}

static uint16_t sound_bpm(const cJSON *j, const tone_t *was)     // a page or file that says nothing about it keeps it
{
    const cJSON *b = cJSON_GetObjectItem(j, "bpm");
    if (!cJSON_IsNumber(b)) return was ? was->bpm_x10 : 0;
    const double x10 = b->valuedouble * 10 + 0.5;
    return TONE_BPM_OK(x10) ? (uint16_t)x10 : 0;
}

static void sound_exp(const cJSON *j, const tone_t *was, tone_t *t)      // likewise
{
    const cJSON *e = cJSON_GetObjectItem(j, "exp");
    for (int i = 0; i < EXP_PEDALS; i++) {
        const cJSON *x = cJSON_GetArrayItem(e, i);
        t->exp[i] = !e ? (was ? was->exp[i] : EXP_NOTHING)
                  : cJSON_IsNumber(x) && x->valueint > 0 && x->valueint < EXP_JOBS ? (uint8_t)x->valueint : EXP_NOTHING;
    }
    const cJSON *mv = cJSON_GetObjectItem(j, "mv"), *x;  // [pedal, block, model, field, heel, toe]
    memset(t->move, 0, sizeof(t->move));
    if (!mv && was) memcpy(t->move, was->move, sizeof(t->move));
    int n = 0;
    cJSON_ArrayForEach(x, mv) {
        uint8_t v[6];
        int i = 0;
        for (const cJSON *y = x->child; y && i < 6 && cJSON_IsNumber(y) && y->valueint >= 0 && y->valueint < 256; y = y->next) v[i++] = (uint8_t)y->valueint;
        const tone_move_t m = { v[0], v[1], v[2], v[3], v[4], v[5] };
        if (i == 6 && n < EXP_MOVES && tone_move_ok(&m)) t->move[n++] = m;
    }
}

char *stage_edit_get(uint16_t id)
{
    char *out = NULL;
    lock();
    const tone_t *t = lib_tone(id);
    if (t) {
        cJSON *o = sound_json(t);
        cJSON_AddStringToObject(o, "name", t->name);
        if (s_edit.open && s_edit.t.id == id) cJSON_AddItemToObject(o, "draft", sound_json(&s_edit.t));
        out = cJSON_PrintUnformatted(o);
        cJSON_Delete(o);
    }
    unlock();
    return out;
}

static bool sound_from(const cJSON *j, tone_t *t)        // locked
{
    const char *hex = cJSON_GetStringValue(cJSON_GetObjectItem(j, "st"));
    const cJSON *a = cJSON_GetObjectItem(j, "a");
    const size_t n = hex ? strlen(hex) : 0;
    // A page from before 3.17 sends the first part only, those from before 3.20 and 3.49 a little more each
    if ((n != ORL_STATE_LEN * 2 && n != ORL_ST_FXX * 2 && n != ORL_ST_DYNEQ * 2 && n != ORL_STATE_FULL * 2) || strspn(hex, "0123456789abcdef") != n) return false;
    memset(&t->st, 0, sizeof(t->st));
    for (size_t i = 0; i < n / 2; i++) {
        const char two[3] = { hex[i * 2], hex[i * 2 + 1], 0 };
        t->st.b[i] = (uint8_t)strtoul(two, NULL, 16);
    }
    for (int k = 0; k < ORL_KINDS; k++) {
        const char *h = cJSON_GetStringValue(cJSON_GetArrayItem(a, k));
        memset(&t->asset[k], 0, sizeof(t->asset[k]));
        if (!h || !h[0]) continue;
        const tone_asset_t *x = capture(strtoull(h, NULL, 16));
        if (!x || !orl_asset_ok(k, &x->a)) return false;
        t->asset[k] = *x;
    }
    // The pedal can't empty Amp 1, and a long IR in Cab 1 takes Cab 2's place
    if (!t->asset[0].a.present || (t->asset[2].a.len == ORL_IR_LONG && t->asset[3].a.present)) return false;
    tone_knobs_out(&t->st);
    orl_lib_layout(&t->st);                      // a page from before 3.7
    return tone_ok(&t->st);
}

esp_err_t stage_edit_set(const char *json)
{
    esp_err_t err = ESP_ERR_INVALID_ARG;
    static EXT_RAM_BSS_ATTR tone_t t;                                     // only used locked
    cJSON *j = cJSON_Parse(json);
    const int id = cJSON_IsNumber(cJSON_GetObjectItem(j, "id")) ? cJSON_GetObjectItem(j, "id")->valueint : 0;
    lock();
    const tone_t *was = lib_tone((uint16_t)id);
    if (!was) {
        err = ESP_ERR_NOT_FOUND;
    } else if (sound_from(j, &t) && (!was->amp || tone_amps_only(&t.st))) {
        t.id = was->id;
        t.amp = was->amp;
        memcpy(t.name, was->name, sizeof(t.name));
        t.bpm_x10 = sound_bpm(j, was);
        sound_exp(j, was, &t);
        s_edit.t = t;
        s_edit.own = cJSON_IsTrue(cJSON_GetObjectItem(j, "own"));
        s_edit.open = true;
        s_edit.heard = stage_song() && cJSON_IsTrue(cJSON_GetObjectItem(j, "hear"));
        const cJSON *solo = cJSON_GetObjectItem(j, "solo");
        s_edit.solo = cJSON_IsNumber(solo) && (solo->valueint == 1 || solo->valueint == 2) ? (uint8_t)solo->valueint : 0;
        update_live();
        err = ESP_OK;
    }
    unlock();
    cJSON_Delete(j);
    return err;
}

static uint16_t next_id(void)            // 0 = no room for another tone
{
    uint16_t next = 1;
    for (int i = 0; i < lib.tones; i++) if (lib.tone[i].id >= next) next = lib.tone[i].id + 1;
    for (int i = 0; i < s_gone; i++) if (s_tone_gone[i] >= next) next = s_tone_gone[i] + 1;
    return lib.tones == MAX_TONES || next > 999 ? 0 : next;
}

static tone_t *tone_named(const char *name, bool amp)      // a sound and an amp preset may have the same name
{
    for (int i = 0; i < lib.tones; i++) if (lib.tone[i].amp == amp && strcmp(lib.tone[i].name, name) == 0) return &lib.tone[i];
    return NULL;
}

esp_err_t stage_edit_keep(const char *name, uint16_t *id)
{
    esp_err_t err = ESP_OK;
    lock();
    tone_t *t = lib_tone(s_edit.t.id);
    if (!s_edit.open || !t) {
        err = ESP_ERR_NOT_FOUND;
    } else if (name) {
        const uint16_t next = next_id();
        if (!name[0] || tone_named(name, s_edit.t.amp)) err = ESP_ERR_INVALID_ARG;
        else if (!next) err = ESP_ERR_NO_MEM;
        if (err == ESP_OK) {
            s_edit.t.id = next;
            snprintf(s_edit.t.name, sizeof(s_edit.t.name), "%s", name);
            t = &lib.tone[lib.tones++];
        }
    } else {
        memcpy(s_edit.t.name, t->name, sizeof(t->name));         // it may have been renamed meanwhile
    }
    if (err == ESP_OK) {
        *t = s_edit.t;
        s_tone_dirty[t - lib.tone] = true;
        *id = t->id;
        edited();
    }
    unlock();
    return err;
}

void stage_edit_end(void)
{
    lock();
    const bool heard = s_edit.heard;
    s_edit.open = s_edit.heard = false;
    s_edit.solo = 0;
    if (heard) update_live();
    unlock();
}

bool stage_saved(void)
{
    lock();
    const bool ok = !s_dirty && !s_moved && !s_master_dirty && !s_saving;
    unlock();
    return ok;
}

esp_err_t stage_tone_put(const char *json, uint16_t *id)
{
    esp_err_t err = ESP_ERR_INVALID_ARG;
    static EXT_RAM_BSS_ATTR tone_t t;                                     // only used locked
    cJSON *j = cJSON_Parse(json);
    const char *name = cJSON_GetStringValue(cJSON_GetObjectItem(j, "name"));
    lock();
    memset(&t, 0, sizeof(t));
    t.amp = cJSON_IsNumber(cJSON_GetObjectItem(j, "amp")) && cJSON_GetObjectItem(j, "amp")->valueint == 1;
    if (name && name[0] && strlen(name) < sizeof(t.name) && sound_from(j, &t) && (!t.amp || tone_amps_only(&t.st))) {
        strcpy(t.name, name);
        tone_t *to = tone_named(name, t.amp);
        t.id = to ? to->id : next_id();
        t.bpm_x10 = sound_bpm(j, to);
        sound_exp(j, to, &t);
        if (!t.id) {
            err = ESP_ERR_NO_MEM;
        } else {
            if (!to) to = &lib.tone[lib.tones++];
            else if (s_edit.t.id == t.id) s_edit.open = s_edit.heard = false;
            *to = t;
            s_tone_dirty[to - lib.tone] = true;
            *id = t.id;
            edited();
            err = ESP_OK;
        }
    }
    unlock();
    cJSON_Delete(j);
    return err;
}

// ---- captures

// Also where tones have copied the name. Locked.
static void name_capture(uint64_t hash, const char *name)
{
    for (int i = 0; i <= lib.tones; i++) {
        tone_t *t = i < lib.tones ? &lib.tone[i] : &s_edit.t;
        for (int k = 0; k < ORL_KINDS; k++) {
            tone_asset_t *x = &t->asset[k];
            if (!x->a.present || x->hash != hash || strcmp(x->a.name, name) == 0) continue;
            snprintf(x->a.name, sizeof(x->a.name), "%s", name);
            if (i < lib.tones) s_tone_dirty[i] = true;
        }
    }
}

static esp_err_t keep_capture(const capture_t *c, const uint8_t *data)
{
    lock();
    const bool room = added(c->x.hash) || lib.captures < MAX_CAPTURES;
    unlock();
    if (!room) return ESP_ERR_NO_MEM;
    if (store_write_capture(c, data) != ESP_OK) return ESP_FAIL;
    lock();
    capture_t *to = added(c->x.hash);
    if (!to) to = &lib.capture[lib.captures++];
    *to = *c;
    name_capture(c->x.hash, c->x.a.name);
    changed();
    unlock();
    return ESP_OK;
}

static bool good_name(const char *s)
{
    size_t n = 0;
    while (n < ORL_NAME_MAX && s[n] >= ' ' && s[n] <= '~') n++;
    return n > 0 && n < ORL_NAME_MAX && s[n] == 0;
}

esp_err_t stage_capture_put(const uint8_t *d, size_t n, uint64_t *hash)
{
    enum { SCALE = ORL_NAME_MAX, LUFS = SCALE + 4, DATA = LUFS + 4 };
    capture_t c;
    float scale;
    memset(&c, 0, sizeof(c));                            // the gaps too: it goes to a file
    if (n <= DATA || !good_name((const char *)d)) return ESP_ERR_INVALID_ARG;
    const bool amp = n - DATA == ORL_NAM_BYTES;
    memcpy(c.x.a.name, d, ORL_NAME_MAX);
    memcpy(c.x.a.scale, d + SCALE, 4);
    memcpy(&scale, d + SCALE, 4);
    memcpy(&c.lufs, d + LUFS, 4);
    c.x.a.present = true;
    c.x.a.len = (uint16_t)(n - DATA);
    if (n - DATA > ORL_ASSET_MAX || !orl_asset_ok(amp ? 0 : 2, &c.x.a)) return ESP_ERR_INVALID_ARG;
    if (amp ? scale != 0 : !(isfinite(scale) && scale > 0)) return ESP_ERR_INVALID_ARG;
    for (size_t i = DATA; amp && i < n; i += 4) {        // one bad number and the pedal would go silent or howl
        float w;
        memcpy(&w, d + i, 4);
        if (!isfinite(w)) return ESP_ERR_INVALID_ARG;
    }
    c.x.hash = *hash = store_asset_hash(&c.x.a, d + DATA);
    return keep_capture(&c, d + DATA);
}

esp_err_t stage_capture_rename(uint64_t hash, const char *name)
{
    capture_t c;
    memset(&c, 0, sizeof(c));
    c.lufs = NAN;
    if (!good_name(name)) return ESP_ERR_INVALID_ARG;
    lock();
    const capture_t *a = added(hash);
    const tone_asset_t *x = capture(hash);
    if (a) c = *a;
    else if (x) c.x = *x;                                // known from a tone only: from now on it stays by itself
    unlock();
    if (!x) return ESP_ERR_NOT_FOUND;
    memset(c.x.a.name, 0, sizeof(c.x.a.name));
    strcpy(c.x.a.name, name);
    return keep_capture(&c, NULL);
}

esp_err_t stage_capture_delete(uint64_t hash)
{
    esp_err_t err = ESP_OK;
    lock();
    capture_t *c = added(hash);
    if (!c) err = ESP_ERR_NOT_FOUND;
    for (int i = 0; i <= lib.tones; i++) {
        const tone_t *t = i < lib.tones ? &lib.tone[i] : &s_edit.t;
        if (i == lib.tones && !s_edit.open) break;
        for (int k = 0; k < ORL_KINDS; k++) if (t->asset[k].a.present && t->asset[k].hash == hash) err = ESP_ERR_INVALID_STATE;
    }
    if (err == ESP_OK) {
        memmove(c, c + 1, (size_t)(&lib.capture[--lib.captures] - c) * sizeof(*c));
        changed();
    }
    unlock();
    if (err == ESP_OK) store_delete_capture(hash);
    return err;
}

esp_err_t stage_tone_rename(uint16_t id, const char *name)
{
    lock();
    tone_t *t = lib_tone(id);
    bool taken = !name[0];
    for (int i = 0; i < lib.tones; i++) taken |= lib.tone[i].id != id && t && lib.tone[i].amp == t->amp && strcmp(lib.tone[i].name, name) == 0;
    if (t && !taken) {
        snprintf(t->name, sizeof(t->name), "%s", name);
        s_tone_dirty[t - lib.tone] = true;
        changed();
    }
    unlock();
    return !t ? ESP_ERR_NOT_FOUND : taken ? ESP_ERR_INVALID_ARG : ESP_OK;
}

esp_err_t stage_tone_delete(uint16_t id)
{
    lock();
    tone_t *t = lib_tone(id);
    if (t && s_gone < MAX_TONES) {
        // Every part that played it has no sound now, also those that followed their role to it:
        // another sound in its place would hide that they need one.
        for (int i = 0; i < lib.songs; i++) {
            for (int p = 0; p < lib.song[i].parts; p++) {
                part_t *o = &lib.song[i].part[p];
                if (part_tone(o) != t) continue;
                o->tone = TONE_NONE;
                o->tweaks = 0;
                if (s_tw_song == lib.song[i].id && s_tw_part == p) tweaks_gone();
            }
        }
        for (int r = 0; r < ROLES; r++) if (lib.role[r] == id) lib.role[r] = 0;
        for (int i = 0; i < MAX_TONES; i++) if (lib.order[i] == id) lib.order[i] = 0;        // the id may be used again
        const int at = (int)(t - lib.tone), after = lib.tones - at - 1;
        memmove(t, t + 1, after * sizeof(*t));
        memmove(&s_tone_dirty[at], &s_tone_dirty[at + 1], after * sizeof(s_tone_dirty[0]));
        s_tone_dirty[--lib.tones] = false;
        s_tone_gone[s_gone++] = id;
        for (int i = 0; i < lib.boards; i++) if (lib.board[i].amp == id) lib.board[i].amp = 0;
        if (s_jam.amp == id) s_jam.amp = 0;
        if (s_edit.t.id == id) s_edit.open = s_edit.heard = false;
        edited();
    }
    unlock();
    return t ? ESP_OK : ESP_ERR_NOT_FOUND;
}

void stage_copy_presets(void)
{
    lock();
    s_copy = true;
    unlock();
    wake();
}

// ---- what the screen shows

static void view_box(const song_t *s, btn_t b, stage_box_t *o)
{
    o->type = b.type;
    bool on = false;
    uint8_t model = 0;
    switch (b.type) {
    case BTN_PART:
        if (b.arg >= s->parts) {
            o->dim = true;
            break;
        }
        snprintf(o->label, sizeof(o->label), "%s", s->part[b.arg].name);
        const tone_t *t = part_tone(&s->part[b.arg]);
        snprintf(o->sub, sizeof(o->sub), "%s", t ? t->name : "no sound yet");
        o->on = b.arg == s_part;
        o->wait = o->on && s_pending;
        break;
    case BTN_TAP:
        strcpy(o->label, "TAP");
        snprintf(o->sub, sizeof(o->sub), "%d BPM%s", (bpm_now() + 5) / 10, own_tempo() ? "  the sound's" : s_tapped ? "  tapped" : s_bpm_set ? "  from the page" : "");
        break;
    case BTN_ONE:
        strcpy(o->label, "BEAT 1");
        char late[16] = "";
        if (s_one_late) snprintf(late, sizeof(late), ", +%d ms", s_one_late);
        if (s_clocked && s_one && s_ones.n > 1) snprintf(o->sub, sizeof(o->sub), "%d taps%s", s_ones.n, late);
        else if (s_clocked && s_one) snprintf(o->sub, sizeof(o->sub), "set%s", late);
        else strcpy(o->sub, !s_clocked ? "not with this pedal firmware" : "press on the one");
        o->on = s_one;
        o->dim = !s_clocked;
        break;
    case BTN_TOGGLE:
    case BTN_HOLD:
        // Delay and Reverb are known by their kind; for the others the model says more.
        if (!s_live_ok || !effect(&s_live, b.arg, &on, &model)) {
            snprintf(o->label, sizeof(o->label), "%s", fx_category_name(b.arg));
            o->dim = true;
            break;
        }
        bool kind = b.arg == FX_DELAY || b.arg == FX_REVERB;
        snprintf(o->label, sizeof(o->label), "%s", kind ? fx_category_name(b.arg) : fx_model_name(b.arg, model));
        snprintf(o->sub, sizeof(o->sub), "%s%s", on ? "ON" : "off", b.type == BTN_HOLD ? "  (hold)" : "");
        o->on = on;
        break;
    default:
        o->dim = true;
        break;
    }
}

void stage_view(stage_view_t *v)
{
    memset(v, 0, sizeof(*v));
    orl_status_t link;
    orl_get_status(&link);
    const int64_t now = esp_timer_get_time();
    lock();
    const song_t *s = stage_song(), *nx = neighbour(1);
    int total = 0, at = 0;
    for (int i = 0; i < set_count(); i++) {
        if (!song_at(i)) continue;
        total++;
        if (i <= s_pos) at++;
    }
    if (s) {
        btn_t b[SONG_BUTTONS];
        song_buttons(s, b);
        snprintf(v->title, sizeof(v->title), "%s", s->name);
        snprintf(v->pos, sizeof(v->pos), "%d/%d", at, total);
        const uint16_t bpm = bpm_now();
        v->bpm_x10 = bpm;
        v->tapped = s_tapped && !own_tempo();
        v->where = (uint32_t)s->id << 8 | (uint32_t)s_part;
        v->beat = bpm && (now - s_beat) % (600 * SEC / bpm) < 90000;
        for (int i = 0; i < SONG_BUTTONS; i++) view_box(s, b[i], &v->box[i]);
        if (nx) snprintf(v->next, sizeof(v->next), "%s%s", song_at(s_pos + 1) ? "Next: " : "Break, then: ", nx->name);
        else strcpy(v->next, "Last song");
    } else {
        v->is_break = true;
        strcpy(v->title, "BREAK");
        if (nx) snprintf(v->next, sizeof(v->next), "Next: %s", nx->name);
        for (int i = 0; i < SONG_BUTTONS; i++) v->box[i].dim = true;
    }

    v->unsaved = s_tw_song != 0;

    const char *note = "";
    char buf[96];
    const song_t *u = lib_song(s_tw_song);
    char pf[sizeof(v->note)];
    if (pedalfw_note(pf, sizeof(pf))) note = pf;         // starting test firmware on the pedal
    else if (link.link == ORL_NO_PEDAL) note = "No pedal connected";
    else if (link.link == ORL_CONNECTING) note = "Connecting to the pedal...";
    else if (now < s_note_until) note = s_note;
    else if (s_warn[0]) note = s_warn;
    else if (!s_writable) note = "Reading the pedal's presets...";
    else if (s_edit.heard) {
        snprintf(buf, sizeof(buf), "Editing %s on the web page. CPU %d%%", s_edit.t.name, link.ping.cpu);
        note = buf;
    } else if (s_jam.on) note = "";
    else if (lib.tones == 0) note = "No sounds yet: Menu > Sounds > Copy the pedal's presets";
    else if (u && s_tw_part < u->parts) {
        snprintf(buf, sizeof(buf), "Changes not kept yet: %s, %s", u->part[s_tw_part].name, u->name);
        note = buf;
    } else {
        snprintf(buf, sizeof(buf), "Pedal CPU %d%%", link.ping.cpu);
        note = buf;
    }
    snprintf(v->note, sizeof(v->note), "%s", note);
    unlock();
}

static int exp_box(void)                 // a square that nothing is lost in: the last one, or else another that does nothing
{
    static const uint8_t TRY[SONG_BUTTONS] = { 5, 2, 1, 0, 4, 3 };
    const song_t *s = stage_song();
    if (!s || s_jam.on || !(s_exp_say.rows[0] || s_exp_say.rows[1])) return -1;
    btn_t b[SONG_BUTTONS];
    song_buttons(s, b);
    for (int i = 0; i < SONG_BUTTONS; i++) {
        const btn_t k = b[TRY[i]];
        if (k.type == BTN_NONE || (k.type == BTN_PART && k.arg >= s->parts)) return TRY[i];
    }
    for (int i = 0; i < SONG_BUTTONS; i++) {             // an effect that this sound doesn't have
        const btn_t k = b[TRY[i]];
        if ((k.type == BTN_TOGGLE || k.type == BTN_HOLD) && !(k.arg < 16 && s_exp_kinds >> k.arg & 1)) return TRY[i];
    }
    return -1;
}

void stage_exp_view(stage_exp_t *o)
{
    lock();
    *o = s_exp_say;
    o->box = (int8_t)exp_box();
    for (int i = 0; i < EXP_PEDALS; i++) o->at[i] = (int8_t)s_exp_at[i];
    unlock();
}

// ---- loader task: the only one that waits for the pedal or writes files

static int add_song(const song_t *s, bool current, int n)
{
    for (int i = 0; s && i < s->parts && n < MAX_NEEDS; i++) {
        int part = current ? (s_part + i) % s->parts : i;           // the chosen part first
        const tone_t *t = resolve(s, part, current, &s_ref[n].st);
        if (!t) continue;
        s_ref[n].tone = t;
        const tone_asset_t *a = t->asset;
        s_need[n] = (win_t){
            .key = tone_key(t, &s_ref[n].st),
            .base = tone_base(t, &s_ref[n].st),
            .dual = a[1].a.present,
            .wide = a[3].a.present || (a[2].a.present && a[2].a.len == ORL_IR_LONG),
        };
        n++;
    }
    return n;
}

static int add_jam(int n)                // the amp preset chosen, and those a press or two away
{
    static const int8_t BY[] = { 0, 1, -1, 2, -2 };
    uint16_t id[MAX_TONES], free;
    int at, eq;
    const int count = jam_list(id, &at);
    for (int k = 0; k < (int)sizeof(BY) && k < (count ? count : 1) && n < MAX_NEEDS; k++) {
        const tone_t *t = jam_amp(BY[k]);
        if (!t) break;
        jam_in_t in[ORL_BLOCKS];
        memcpy(in, s_jam.in, sizeof(in));
        jam_build(t, in, &s_ref[n].st, &eq, &free);
        s_ref[n].tone = t;
        const tone_asset_t *a = t->asset;
        s_need[n++] = (win_t){ .key = jam_key(t), .dual = a[1].a.present, .wide = a[3].a.present || (a[2].a.present && a[2].a.len == ORL_IR_LONG) };
    }
    return n;
}

typedef struct {
    tone_t      tone;
    orl_state_t st;
    uint64_t    key;
    uint8_t    *buf;
} job_t;
static job_t *s_job;

static const uint8_t *job_data(int kind, void *arg)
{
    job_t *j = arg;
    return store_asset(&j->tone.asset[kind], j->buf) == ESP_OK ? j->buf : NULL;
}

static bool job_stop(void *arg)          // something more urgent came up
{
    job_t *j = arg;
    lock();
    bool stop = s_pending && s_pending_key != j->key;
    unlock();
    return stop;
}

// Loads one preset. Returns false when there is nothing to do.
static bool load_one(void)
{
    int i, slot;
    uint32_t sounding = orl_sounding();
    lock();
    if (!s_pending && esp_timer_get_time() < s_load_after) {
        unlock();
        return false;
    }
    int n = 0;
    if (jam_now()) {
        n = add_jam(0);
        n = add_song(stage_song(), false, n);            // to go back to
    } else {
        n = add_song(stage_song(), true, 0);
        n = add_song(neighbour(1), false, n);
        n = add_song(neighbour(-1), false, n);
    }
    s_clock++;
    for (int k = 0; k < n; k++) {
        if (s_need[k].key == s_bad_key && esp_timer_get_time() < s_bad_until) s_need[k].key = 0;
        int at = win_find(s_slot, s_need[k].key);
        if (at >= 0) s_slot[at].used = s_clock;
    }
    if (!sounding || !win_next(s_slot, s_need, n, sounding, &i, &slot)) {
        unlock();
        return false;
    }
    const win_t want = s_need[i];
    s_job->tone = *s_ref[i].tone;
    s_job->st = s_ref[i].st;
    s_job->key = want.key;
    s_slot[slot].key = s_slot[slot].base = 0;       // can't be chosen while we write it
    s_slot[slot].dual |= want.dual;
    s_slot[slot].wide |= want.wide;
    unlock();

    orl_slot_write_t w = { .state = &s_job->st, .data = job_data, .stop = job_stop, .arg = s_job };
    orl_asset_t named = s_job->tone.asset[0].a;
    size_t len = strnlen(named.name, 22);
    named.name[len] = OURS;
    named.name[len + 1] = 0;
    for (int k = 0; k < ORL_KINDS; k++) {
        if (s_job->tone.asset[k].a.present) w.asset[k] = k == 0 ? &named : &s_job->tone.asset[k].a;
    }
    int64_t t0 = esp_timer_get_time();
    esp_err_t err = orl_slot_write(slot, &w);
    if (err == ESP_ERR_NOT_FINISHED) return true;

    lock();
    if (err == ESP_OK) {
        s_slot[slot] = want;
        s_slot[slot].used = s_clock;
        s_slot_st[slot] = s_job->st;
        if (s_pending && s_pending_key == want.key) play(s_part);
    } else {
        s_bad_key = want.key;
        s_bad_until = esp_timer_get_time() + SKIP_BAD_US;
        NOTE("Loading \"%s\" failed, trying again soon", s_job->tone.name);
    }
    unlock();
    if (err == ESP_OK) {
        ESP_LOGI(TAG, "Slot %d: %s, %d ms", slot + 1, s_job->tone.name, (int)((esp_timer_get_time() - t0) / 1000));
    } else {
        ESP_LOGE(TAG, "Slot %d: %s", slot + 1, esp_err_to_name(err));
    }
    return true;
}

static void forget_found(void)
{
    for (int s = 0; s < ORL_SLOTS; s++) {
        for (int k = 0; k < ORL_KINDS; k++) free(s_found[s].data[k]);
        memset(&s_found[s], 0, sizeof(s_found[s]));
    }
}

// Right after connecting, before we overwrite anything: what is in the slots, with all captures.
static esp_err_t look_at_pedal(void)
{
    static uint8_t reply[ORL_MAX_FROM_PEDAL];
    orl_status_t st;
    orl_get_status(&st);
    const uint8_t *fw = st.ping.fw;
    if (orl_fw(fw) == ORL_FW_UNKNOWN) {                  // a new version may store presets differently
        lock();
        snprintf(s_warn, sizeof(s_warn), "OpenRig firmware %d.%d.%d isn't tested with this controller: songs are off",
                 fw[0], fw[1], fw[2]);
        unlock();
        return ESP_OK;
    }
    lock();
    s_new_fx = orl_fw(fw) >= ORL_FW_141;
    s_loud_taps = orl_fw(fw) >= ORL_FW_142;
    s_twin = orl_has_twin(fw, st.twin);
    s_wide = orl_fw(fw) >= ORL_FW_1418;
    s_clocked = st.beat;
    s_trails = -1;
    s_pedal_bpm = -1;
    s_one = false;
    s_ones.n = 0;
    s_dyn_own = orl_fw(fw) >= ORL_FW_73;
    s_eq_own = orl_fw(fw) >= ORL_FW_81 ? EQ_OWN_BANDS : orl_fw(fw) >= ORL_FW_68 ? EQ_OWN_CUTS : EQ_SHARED;
    unlock();
    orl_mode_t mode = { 0 };
    const bool modes = s_wide && orl_mode_get(&mode) == ESP_OK;                // one without them answers with an error
    lock();
    s_mode.has = modes;
    s_mode.is = mode.high;
    s_mode.tries = 0;
    s_mode.again = 0;
    unlock();
    ESP_RETURN_ON_ERROR(orl_request(ORL_READ, 0x2A, NULL, 0, ORL_RX_PRESETS, -1, 0, reply, NULL), TAG, "names");
    orl_get_status(&st);
    bool autosave = false;
    ESP_RETURN_ON_ERROR(orl_autosave_on(&autosave), TAG, "auto-save");

    win_t slot[WIN_SLOTS] = { 0 };
    forget_found();
    for (int s = 0; s < ORL_SLOTS; s++) {
        found_t *f = &s_found[s];
        orl_slot_kind_t kind;
        orl_asset_t a[ORL_KINDS];
        ESP_RETURN_ON_ERROR(orl_slot_state(s, &kind, &f->t.st, &f->extras), TAG, "slot %d", s + 1);
        ESP_RETURN_ON_FALSE(kind != ORL_SLOT_UNKNOWN_LAYOUT, ESP_ERR_NOT_SUPPORTED, TAG, "unknown preset layout");
        if (kind == ORL_SLOT_EMPTY) continue;
        if (s_new_fx) {
            bool trigger;
            ESP_RETURN_ON_ERROR(orl_slot_fxx(s, &f->t.st, &trigger), TAG, "slot %d", s + 1);
            if (trigger) f->extras |= ORL_EXTRA_TRIGGER;
            orl_eq_tidy(&f->t.st);
        }
        ESP_RETURN_ON_ERROR(orl_slot_assets(s, a), TAG, "slot %d", s + 1);
        slot[s].dual = a[1].present;
        slot[s].wide = a[3].present || (a[2].present && a[2].len == ORL_IR_LONG);
        size_t len = strlen(a[0].name);
        if (!a[0].present || (len && a[0].name[len - 1] == OURS)) continue;

        bool ok = true;
        for (int k = 0; k < ORL_KINDS && ok; k++) {
            if (!a[k].present) continue;
            ok = orl_asset_ok(k, &a[k]) && (f->data[k] = heap_caps_malloc(a[k].len, MALLOC_CAP_SPIRAM)) != NULL;
            if (!ok) break;
            ESP_RETURN_ON_ERROR(orl_slot_data(s, k, a[k].len, f->data[k]), TAG, "slot %d", s + 1);
            f->t.asset[k].a = a[k];
            f->t.asset[k].hash = store_asset_hash(&a[k], f->data[k]);
        }
        bool twin = false;               // two presets with one name: tell them apart by slot
        for (int o = 0; o < s; o++) twin |= strcmp(st.presets.name[o], st.presets.name[s]) == 0;
        if (twin) snprintf(f->t.name, sizeof(f->t.name), "%.18s (%d)", st.presets.name[s], s + 1);
        else snprintf(f->t.name, sizeof(f->t.name), "%.23s", st.presets.name[s]);
        tone_knobs_in(&f->t.st);
        f->there = ok;
    }

    lock();
    memcpy(s_slot, slot, sizeof(s_slot));
    s_writable = true;
    strcpy(s_warn, autosave ? "Auto-save is ON in the pedal: turn it off in OpenRig" : "");
    s_live_ok = false;
    play(s_part);
    unlock();
    return ESP_OK;
}

static void copy_presets(void)
{
    int added = 0, changed = 0, same = 0, failed = 0, partly = 0;
    for (int s = 0; s < ORL_SLOTS; s++) {
        found_t *f = &s_found[s];
        if (!f->there) continue;
        partly += f->extras != 0;
        lock();
        tone_t *old = NULL;
        uint16_t next = 1;
        for (int i = 0; i < lib.tones; i++) {
            if (!lib.tone[i].amp && strcmp(lib.tone[i].name, f->t.name) == 0) old = &lib.tone[i];
            if (lib.tone[i].id >= next) next = lib.tone[i].id + 1;
        }
        for (int i = 0; i < s_gone; i++) if (s_tone_gone[i] >= next) next = s_tone_gone[i] + 1;
        bool is_same = old && tone_key(old, &old->st) == tone_key(&f->t, &f->t.st);
        bool room = old || lib.tones < MAX_TONES;
        f->t.id = old ? old->id : next;
        f->t.bpm_x10 = old ? old->bpm_x10 : 0;           // the pedal's presets have none
        for (int i = 0; i < EXP_PEDALS; i++) f->t.exp[i] = old ? old->exp[i] : EXP_NOTHING;
        if (old) memcpy(f->t.move, old->move, sizeof(old->move));      // one whose effect has changed does nothing
        else memset(f->t.move, 0, sizeof(f->t.move));
        unlock();
        if (is_same) {
            same++;
        } else if (!room || store_write_tone(&f->t, f->data) != ESP_OK) {
            failed++;
        } else {
            lock();
            if (old) {
                *old = f->t;             // same id: every part using it follows
                s_tone_dirty[old - lib.tone] = false;
            }
            else lib.tone[lib.tones++] = f->t;
            role_t r = role_guess(f->t.name);
            if (!lib_tone(lib.role[r])) lib.role[r] = f->t.id;
            if (old) changed++;
            else added++;
            unlock();
        }
    }
    lock();
    if (failed) NOTE("%d sounds could not be saved", failed);
    else if (added + changed + same == 0) NOTE("No presets found. Power the pedal off and on, then try again");
    else if (partly) NOTE("Sounds: %d new, %d updated, %d unchanged, %d partly copied",     // newer OpenRig settings left out
                          (uint8_t)added, (uint8_t)changed, (uint8_t)same, (uint8_t)partly);      // at most 16 each
    else NOTE("Sounds: %d new, %d updated, %d unchanged", added, changed, same);
    if (added + changed) stage_edited();
    unlock();
}

static void save_tones(void)             // those changed with "everywhere"
{
    static EXT_RAM_BSS_ATTR tone_t t;
    for (int i = 0; i < MAX_TONES; i++) {
        lock();
        const bool due = i < lib.tones && s_tone_dirty[i];
        if (due) t = lib.tone[i];
        s_tone_dirty[i] = false;
        unlock();
        uint8_t *const none[ORL_KINDS] = { 0 };          // its captures are stored already
        if (due && store_write_tone(&t, none) != ESP_OK) {
            lock();
            NOTE("Could not save %s", t.name);
            unlock();
        }
    }
}

static void save_blob(const char *key, const void *d, size_t n)
{
    nvs_handle_t h;
    if (nvs_open("rig", NVS_READWRITE, &h) != ESP_OK) return;
    nvs_set_blob(h, key, d, n);
    nvs_commit(h);
    nvs_close(h);
}

static void save_if_due(void)
{
    int64_t now = esp_timer_get_time();
    char *json = NULL;
    int at[2] = { 0 };
    uint16_t jam[3] = { 0 };
    uint8_t look = 0;
    lock();
    if (s_dirty && now - s_dirty_at > SAVE_AFTER_US) {
        s_dirty = false;
        json = store_songs_json();
    }
    bool moved = s_moved && now - s_moved_at > SAVE_AFTER_US;
    if (moved) {
        s_moved = false;
        at[0] = s_set;
        at[1] = s_pos;
        look = s_look;
        jam[0] = s_jam.on, jam[1] = s_jam.board, jam[2] = s_jam.amp;
    }
    const bool master = s_master_dirty && now - s_master_at > SAVE_AFTER_US;
    const master_eq_t eq = s_master;
    const uint8_t off = !s_master_on, late = (uint8_t)s_one_late;
    const uint8_t limiter[2] = { s_limiter.on, s_limiter.ceiling };
    const bool ours = s_limiter.ours, trimmed = s_trim.ours, chosen = s_mode.ours;
    const uint8_t trim = s_trim.v, high = s_mode.want;
    if (master) s_master_dirty = false;
    s_saving = json || moved || master;
    unlock();
    if (json) {
        uint16_t gone[MAX_TONES];
        lock();
        const int n = s_gone;
        memcpy(gone, s_tone_gone, sizeof(gone));
        s_gone = 0;
        unlock();
        for (int i = 0; i < n; i++) store_delete_tone(gone[i]);      // here, where tones are written too
        save_tones();
        esp_err_t err = store_write_songs(json);
        free(json);
        if (err != ESP_OK) {
            lock();
            NOTE("Could not save the changes");
            unlock();
        }
    }
    if (moved) save_blob("at", at, sizeof(at));        // to carry on here after a restart
    if (moved) save_blob("jam", jam, sizeof(jam));
    if (moved) save_blob("jam_look", &look, 1);
    if (master) save_blob("master_eq", &eq, sizeof(eq));
    if (master) save_blob("master_off", &off, 1);
    if (master) save_blob("one_late", &late, 1);
    if (master && ours) save_blob("limiter", limiter, sizeof(limiter));
    if (master && trimmed) save_blob("trim", &trim, 1);
    if (master && chosen) save_blob("mode", &high, 1);
    s_saving = false;
}

static void loader_task(void *arg)
{
    (void)arg;
    uint32_t epoch = 0;
    bool ready = false;
    for (;;) {
        ulTaskNotifyTake(pdTRUE, pdMS_TO_TICKS(50));
        save_if_due();
        orl_status_t st;
        orl_get_status(&st);
        if (st.link != ORL_READY || st.epoch != epoch) {
            lock();
            s_writable = s_live_ok = false;
            s_mode.has = false;
            unlock();
            ready = false;
        }
        if (st.link != ORL_READY) continue;
        if (!ready) {
            epoch = st.epoch;
            if (look_at_pedal() != ESP_OK) {
                vTaskDelay(pdMS_TO_TICKS(RETRY_US / 1000));
                continue;
            }
            ready = true;
        }
        lock();
        bool copy = s_copy, writable = s_writable;
        s_copy = false;
        limiter_sync();
        trim_sync();
        unlock();
        mode_sync();
        jam_watch(&st);
        if (copy) copy_presets();
        while (writable && load_one()) {
            mode_sync();
            orl_get_status(&st);
            if (st.link != ORL_READY || st.epoch != epoch) break;
        }
    }
}

esp_err_t stage_start(void)
{
    s_mux = xSemaphoreCreateMutex();
    s_slot_st = heap_caps_calloc(WIN_SLOTS, sizeof(*s_slot_st), MALLOC_CAP_SPIRAM);
    s_found = heap_caps_calloc(ORL_SLOTS, sizeof(*s_found), MALLOC_CAP_SPIRAM);
    s_ref = heap_caps_calloc(MAX_NEEDS, sizeof(*s_ref), MALLOC_CAP_SPIRAM);
    s_job = heap_caps_calloc(1, sizeof(*s_job), MALLOC_CAP_SPIRAM);
    if (s_job) s_job->buf = heap_caps_malloc(ORL_ASSET_MAX, MALLOC_CAP_SPIRAM);
    ESP_RETURN_ON_FALSE(s_mux && s_slot_st && s_found && s_ref && s_job && s_job->buf, ESP_ERR_NO_MEM, TAG, "memory");

    const esp_timer_create_args_t one = { .callback = one_due, .name = "beat one" };
    ESP_RETURN_ON_ERROR(esp_timer_create(&one, &s_one_timer), TAG, "timer");
    s_master = MASTER_FLAT;
    int at[2] = { lib.sets ? 0 : -1, 0 };
    uint16_t jam[3] = { 0 };
    size_t n = sizeof(at);
    nvs_handle_t h;
    if (nvs_open("rig", NVS_READONLY, &h) == ESP_OK) {
        nvs_get_blob(h, "at", at, &n);
        n = sizeof(jam);
        if (nvs_get_blob(h, "jam", jam, &n) != ESP_OK || n != sizeof(jam)) memset(jam, 0, sizeof(jam));
        master_eq_t eq;
        uint8_t old[4];
        n = sizeof(eq);
        if (nvs_get_blob(h, "master_eq", &eq, &n) == ESP_OK && n == sizeof(eq)) {
            s_master = eq;
            master_eq_clean(&s_master);
        } else if ((n = sizeof(old), nvs_get_blob(h, "master", old, &n)) == ESP_OK && n == sizeof(old)) {
            master_eq_from_old(old, &s_master);              // 3.13 and before: the 3-band master EQ
        }
        uint8_t off = 0, look = 0;
        n = 1;
        nvs_get_blob(h, "master_off", &off, &n);
        n = 1;
        nvs_get_blob(h, "jam_look", &look, &n);
        s_look = look;
        uint8_t late;
        n = 1;
        if (nvs_get_blob(h, "one_late", &late, &n) == ESP_OK && n == 1 && late <= ONE_LATE_MAX) s_one_late = late;
        s_master_on = !off;
        uint8_t limiter[2];
        n = sizeof(limiter);
        if (nvs_get_blob(h, "limiter", limiter, &n) == ESP_OK && n == sizeof(limiter) && limiter[1] <= 127) {
            s_limiter.ours = true;
            s_limiter.on = limiter[0];
            s_limiter.ceiling = limiter[1];
        }
        uint8_t trim;
        n = 1;
        if (nvs_get_blob(h, "trim", &trim, &n) == ESP_OK && n == 1 && trim <= 127) s_trim.ours = true, s_trim.v = trim;
        uint8_t high;
        n = 1;
        if (nvs_get_blob(h, "mode", &high, &n) == ESP_OK && n == 1) s_mode.ours = true, s_mode.want = high == 1;
        nvs_close(h);
    }
    stage_goto(at[0], at[1]);
    s_jam.board = jam[1];
    s_jam.amp = jam[2];
    s_jam.on = jam[0] == 1;
    // Below the session and the switches: a button press always gets in between.
    return xTaskCreatePinnedToCore(loader_task, "loader", 8192, NULL, 4, &s_loader, 0) == pdPASS ? ESP_OK : ESP_ERR_NO_MEM;
}
