// Tones: an OpenRig preset kept in the library, and what it becomes for one song. Plain C.
#pragma once

#include "orl_preset.h"

#define TONE_NAME_MAX 24

typedef struct {
    orl_asset_t a;
    uint64_t    hash;            // of the data and scale; names the file it is kept in
} tone_asset_t;

// What an expression pedal moves in a sound.
#define EXP_PEDALS 2
typedef enum {
    EXP_NOTHING,
    EXP_VOLUME,                  // from silent up to what the sound has: half way is -12 dB
    EXP_WAH,                     // the Pedal of every CryBaby Wah in it
    EXP_VOLUME_LINEAR,           // half way is -6 dB: most of it happens near the heel
    EXP_VOLUME_SLOW,             // half way is -18 dB
    EXP_JOBS
} exp_job_t;
// Besides those: any slider of any block, from one value to another. Several on one pedal move together. Since 3.56.
#define EXP_MOVES 16                                      // for both pedals together
typedef struct {
    uint8_t pedal;               // 1 or 2; 0 = nothing here
    uint8_t block, model, field; // as a tweak_t's: it counts only while the block runs that effect
    uint8_t lo, hi;              // with the heel down and with the toe down. lo may be the higher one
} tone_move_t;

typedef struct {
    uint16_t     id;             // 1.. ; 0 = none
    char         name[TONE_NAME_MAX];
    orl_state_t  st;
    uint16_t     bpm_x10;        // the tempo it is usually played at, heard in the sound editor only; 0 = none.
                                 // Since 3.19, in bytes that were always 0 before
    uint8_t      exp[EXP_PEDALS];        // what each expression pedal moves (exp_job_t). Since 3.35, likewise
    uint8_t      amp;            // 1 = an amp preset: amps, cabs, gate and EQs only (tone_amps_only), for Jam mode and to
                                 // start sounds from. Never a song part's. Since 3.39, likewise
    tone_asset_t asset[ORL_KINDS];
    tone_move_t  move[EXP_MOVES];        // what else the pedals move, in any order. Last, so that an older file is the start of this
} tone_t;
#define TONE_BPM_OK(x10) ((x10) >= 200 && (x10) <= 4000)

// Effect categories, numbered as OpenRig does.
enum { FX_COMP = 2, FX_DRIVE = 3, FX_EQ = 4, FX_FILTER = 5, FX_MOD1 = 6, FX_MOD2 = 7, FX_PITCH = 8, FX_DELAY = 9,
       FX_REVERB = 10, FX_ACOUSTIC = 11, FX_FREEZE = 12, FX_BOOST = 13, FX_FEEDBACK = 14, FX_EXT = 15, FX_AMP = 32, FX_CAB = 33, FX_CATS };

#define tone_category orl_category                        // 0 for amps and cabs
const char *fx_category_name(uint8_t cat);
const char *fx_model_name(uint8_t cat, uint8_t model);    // "?" when unknown. model without its category bits
const char *fx_param_name(uint8_t cat, uint8_t model, int i);     // i 0-3; NULL when unused or unknown
uint8_t fx_param_start(uint8_t cat, uint8_t model, int i);        // its value in a new effect, as OpenRig has it

// Where an expression pedal is, 0 (heel) to 127, from its voltage: `was`, unless it moved more than the reading's
// noise. -1 = none there: its input is held at 0 V, which a pedal behind its resistors never reaches.
int exp_position(int mv, int was);
// The setting (0-3) of a block that expression pedals can move, -1 = none. *value: what it is with the pedals at
// `at` (exp_position), which is the sound's own if none of them moves it or that one isn't there.
int tone_exp(const orl_state_t *st, const uint8_t exp[EXP_PEDALS], const int at[EXP_PEDALS], int block, uint8_t *value);
// The volume is after the amps and before the delays and reverbs, so these ring on. With two paths it is the mixer's
// levels, both at once: finer than the amps' Output, and the paths keep their balance. With a delay, reverb or freeze
// inside a path, or with one path only, it is the Output of the amps (tone_exp).
bool tone_exp_mixer(const orl_state_t *st);
// Level A and B of the mixer with the pedals at `at`: the sound's own where it isn't the mixer that they move.
void tone_exp_levels(const orl_state_t *st, const uint8_t exp[EXP_PEDALS], const int at[EXP_PEDALS], uint8_t level[2]);

bool tone_move_ok(const tone_move_t *m);                  // a usable one, whatever its block holds
bool tone_moves_any(const tone_move_t mv[EXP_MOVES]);
uint8_t exp_between(uint8_t lo, uint8_t hi, int at);      // at: 0 to 127
// All that the pedals at `at` do to a sound: the moves, then the volume (which so works on top of them) and the wah.
void tone_pedals(orl_state_t *st, const uint8_t exp[EXP_PEDALS], const tone_move_t mv[EXP_MOVES], const int at[EXP_PEDALS]);

// What a song part changes in its tone. A tweak counts only while the block still runs the effect
// it was made for.
#define TWEAKS_MAX 32
enum { TWEAK_ON, TWEAK_P0 };     // field: 0 = on/off, 1-4 = the block's settings, the rest in rig_ctl.h
typedef struct { uint8_t block, model, field, value; } tweak_t;

bool tweak_put(tweak_t *list, uint8_t *n, tweak_t t);     // false when the list is full
void tweak_drop(tweak_t *list, uint8_t *n, int block, int field);
bool tweak_fits(const orl_state_t *st, const tweak_t *t); // the effect it was made for is there (model 0: the mixer)
void tone_tweak(orl_state_t *st, const tweak_t *list, int n);

// What the song's tempo does to it. Beat divisions are OpenRig's (tempo.h): 1 quarter, 2 dotted
// eighth, 3 eighth, 4 eighth triplet, 5 half, 6 sixteenth (OpenRig 1.5.12; we work the time out
// ourselves, so it plays on any pedal firmware).
typedef struct {
    uint16_t bpm_x10;
    uint8_t  delay_div;          // for every delay in the song; 0 = leave it to the tone
    bool     tapped;             // delays without a division follow a tapped tempo in quarters
    bool     clock;              // the pedal has the beat clock: it keeps Mod and Mod 2 exactly on their division
} tone_tempo_t;
#define TONE_DIVS 7
extern const char *const TONE_DIV_NAME[TONE_DIVS];

// Works the tempo into Time and Rate, and turns the pedal's own tempo sync off, except where its beat clock does
// better than Rate's 128 steps (up to about 1 % off: audible as drift).
void tone_tempo(orl_state_t *st, const tone_tempo_t *tempo);
bool tone_follows_tempo(const orl_state_t *st, int block, const tone_tempo_t *tempo);    // before tone_tempo

// The master EQ: OpenRig's Param EQ 5/10 with 5 bands, its level and its own low and high cut, in an
// effect block this tone leaves unused, at the very end. The pedal runs only the bands that boost or
// cut; while flat the block is off and costs nothing.
// `ext` is the pedal's band set (ORL_ST_EQ_EXT): 10 x { frequency, gain, Q }, of which 5 play, the
// level and the flags. One set per preset, shared by every parametric and graphic EQ in it, so the
// master EQ only goes where no other one can play.
#define MASTER_BANDS     5
#define MASTER_LEN       35      // as the web page sends it: ext, cut, slopes
#define EQ_LOW_SHELF     0x01    // band 1 a shelf instead of a bell
#define EQ_HIGH_SHELF    0x02    // band 5
#define EQ_PARAM5        0x04
#define EQ_VALID         0x40
typedef struct {
    uint8_t ext[32];
    uint8_t cut[2];              // low cut (0 = off), high cut (127 = off)
    uint8_t slopes;              // bits 0-1 low, 2-3 high: 0 = 12, 1 = 6, 2 = 18, 3 = 24 dB/oct (as 0x5B)
} master_eq_t;
_Static_assert(sizeof(master_eq_t) == MASTER_LEN, "the page's layout");
extern const master_eq_t MASTER_FLAT;
bool master_eq_flat(const master_eq_t *eq);
void master_eq_level(master_eq_t *eq);                        // every gain, the level and the cuts to flat
void master_eq_clean(master_eq_t *eq);                        // into what the pedal can play
void master_eq_from_old(const uint8_t old[4], master_eq_t *eq);   // the 3-band master EQ of 3.13 and before
float master_band_db(uint8_t gain);
float master_band_hz(uint8_t freq);
// What the pedal keeps for each EQ block. Shared: the preset's cuts and bands are every EQ's. Own cuts:
// from 1.3.68. Own bands too: from 1.3.77, so a sound's own band EQ and the master EQ can both play.
typedef enum { EQ_SHARED, EQ_OWN_CUTS, EQ_OWN_BANDS } eq_own_t;
// Leaves what this pedal can keep of what each EQ has of its own. With shared bands all play those of the
// first one in the chain that is on.
void tone_eq_fit(orl_state_t *st, eq_own_t own);
// Before 1.3.73 (`own` false) the pedal has one set of bands for all Dynamic EQs: those of the first in the chain that is on.
void tone_dyneq_fit(orl_state_t *st, bool own);
// What came with pedal firmware 1.4.0, out of a state for an older pedal: the new effects are off there, as a
// flat EQ (so no button brings anything up in their place), and the further settings are gone. Before tone_eq_fit.
void tone_fx_fit(orl_state_t *st, bool new_fx);
// 4-tap taps on the louder scale (pedal firmware 1.4.2, up to 2 instead of 0.6), back onto the old one for an
// older pedal, as far as it goes.
void tone_taps_fit(orl_state_t *st, bool loud);
// The Twin Echo, for a pedal that doesn't have it (it would play a noise gate): the Modulated Delay, the nearest one,
// with the same time, feedback and mix. After tone_tempo.
void tone_twin_fit(orl_state_t *st, bool twin);
bool tone_new_fx(int block, uint8_t model);               // an effect that came with 1.4.0
// The two wideners, the Stereo Expander and the Attack Doubler came with 1.4.18. An older pedal plays a chorus or
// nothing in their place: there they are off, like tone_fx_fit's.
bool tone_widens(int block, uint8_t model);
void tone_wide_fit(orl_state_t *st, bool has);
// Places it, after tone_eq_fit. `keep`: categories (bits) the song's buttons can switch on. Returns that
// block, or -1 when there is no room and nothing was changed.
int tone_master_eq(orl_state_t *st, const master_eq_t *eq, uint16_t keep, eq_own_t own);

// The pedal keeps Amp 1's Input and block 5's first three settings twice, and plays the second copy
// after every preset change. Here the blocks count: take the copy over from a preset that comes from
// the pedal, and renew it in one that goes there.
void tone_knobs_in(orl_state_t *st);
void tone_knobs_out(orl_state_t *st);

// Whether the pedal can play this: known effects, at most 2 each of Delay, Reverb, Pitch, Mod 1, Rotary and
// 1.4.0's larger ones and 1 Audio Freeze, Feedbacker and Acoustic Sim, a complete chain, values up to 127.
bool tone_ok(const orl_state_t *st);
bool tone_amps_only(const orl_state_t *st);               // no effect block holds anything but a gate or an EQ

uint64_t tone_hash(uint64_t h, const void *d, size_t n);  // FNV-1a; start with TONE_HASH_START
#define TONE_HASH_START 0xCBF29CE484222325ull
uint64_t tone_key(const tone_t *t, const orl_state_t *resolved);   // same key = same sound; never 0
// Same base = the same but for what can be changed while it plays: on/off and the four settings of
// each block, the levels, pans, blend and crossover of the two paths, the EQ bands and cuts, the
// delay and reverb settings of the whole preset (cuts, kill dry, ducking, Shimmer Plate interval...),
// the 4-tap taps and all that 1.4.0 added (ORL_ST_FXX).
uint64_t tone_base(const tone_t *t, const orl_state_t *resolved);
