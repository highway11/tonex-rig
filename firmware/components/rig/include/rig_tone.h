// Tones: an OpenRig preset kept in the library, and what it becomes for one song. Plain C.
#pragma once

#include "orl_preset.h"

#define TONE_NAME_MAX 24

typedef struct {
    orl_asset_t a;
    uint64_t    hash;            // of the data and scale; names the file it is kept in
} tone_asset_t;

typedef struct {
    uint16_t     id;             // 1.. ; 0 = none
    char         name[TONE_NAME_MAX];
    orl_state_t  st;
    tone_asset_t asset[ORL_KINDS];
} tone_t;

// Effect categories, numbered as OpenRig does.
enum { FX_COMP = 2, FX_DRIVE = 3, FX_EQ = 4, FX_FILTER = 5, FX_MOD1 = 6, FX_MOD2 = 7, FX_PITCH = 8, FX_DELAY = 9,
       FX_REVERB = 10, FX_ACOUSTIC = 11, FX_FREEZE = 12, FX_BOOST = 13, FX_FEEDBACK = 14, FX_DYNEQ = 15, FX_AMP = 32, FX_CAB = 33, FX_CATS };

uint8_t tone_category(int block, uint8_t model);          // 0 for amps and cabs
const char *fx_category_name(uint8_t cat);
const char *fx_model_name(uint8_t cat, uint8_t model);    // "?" when unknown. model without its category bits
const char *fx_param_name(uint8_t cat, uint8_t model, int i);     // i 0-3; NULL when unused or unknown

// What a song part changes in its tone. A tweak counts only while the block still runs the effect
// it was made for.
#define TWEAKS_MAX 24
enum { TWEAK_ON, TWEAK_P0 };     // field: 0 = on/off, 1-4 = the block's settings
typedef struct { uint8_t block, model, field, value; } tweak_t;

bool tweak_put(tweak_t *list, uint8_t *n, tweak_t t);     // false when the list is full
void tweak_drop(tweak_t *list, uint8_t *n, int block, int field);
void tone_tweak(orl_state_t *st, const tweak_t *list, int n);

// What the song's tempo does to it. Beat divisions are OpenRig's (tempo.h): 1 quarter, 2 dotted
// eighth, 3 eighth, 4 eighth triplet, 5 half, 6 sixteenth (OpenRig 1.5.12; we work the time out
// ourselves, so it plays on any pedal firmware).
typedef struct {
    uint16_t bpm_x10;
    uint8_t  delay_div;          // for every delay in the song; 0 = leave it to the tone
    bool     tapped;             // delays without a division follow a tapped tempo in quarters
} tone_tempo_t;
#define TONE_DIVS 7
extern const char *const TONE_DIV_NAME[TONE_DIVS];

// Works the tempo into Time and Rate, and turns the pedal's own tempo sync off.
void tone_tempo(orl_state_t *st, const tone_tempo_t *tempo);
bool tone_follows_tempo(const orl_state_t *st, int block, const tone_tempo_t *tempo);    // before tone_tempo

// The master EQ: a 3-band EQ in an effect block this tone leaves unused, at the very end. It is
// off, and costs nothing, while flat. `keep`: categories (bits) the song's buttons can switch on.
// Returns that block, or -1 when there is no room and nothing was changed.
#define MASTER_BANDS 4           // bass, mid, treble, presence
extern const uint8_t MASTER_FLAT[MASTER_BANDS];
int tone_master_eq(orl_state_t *st, const uint8_t eq[MASTER_BANDS], uint16_t keep);
float master_eq_db(int band, uint8_t value);

// The pedal keeps Amp 1's Input and block 5's first three settings twice, and plays the second copy
// after every preset change. Here the blocks count: take the copy over from a preset that comes from
// the pedal, and renew it in one that goes there.
void tone_knobs_in(orl_state_t *st);
void tone_knobs_out(orl_state_t *st);

// Whether the pedal can play this: known effects, at most 2 each of Delay, Reverb, Pitch, Mod 1 and
// Rotary and 1 Audio Freeze, Feedbacker and Acoustic Sim, a complete chain, values up to 127.
bool tone_ok(const orl_state_t *st);

uint64_t tone_hash(uint64_t h, const void *d, size_t n);  // FNV-1a; start with TONE_HASH_START
#define TONE_HASH_START 0xCBF29CE484222325ull
uint64_t tone_key(const tone_t *t, const orl_state_t *resolved);   // same key = same sound; never 0
// Same base = the same but for what can be changed while it plays: on/off and the four settings of
// each block, the levels, pans, blend and crossover of the two paths, the EQ bands and cuts, the
// delay and reverb settings of the whole preset (cuts, kill dry, ducking, Shimmer Plate interval...)
// and the 4-tap taps.
uint64_t tone_base(const tone_t *t, const orl_state_t *resolved);
