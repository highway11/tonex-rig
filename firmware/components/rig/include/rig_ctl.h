// Everything an effect, an amp or the mixer can be set to: the list of its controls, what each one says, and getting and
// setting it in a state. The touchscreen shows these; a tweak (rig_tone.h) keeps one. Plain C.
#pragma once

#include "rig_tone.h"

// `field` of a tweak and of a control. TWEAK_ON and TWEAK_P0 to P0 + 3 are the ones there were before 3.42.
// Kept in songs.json, and web/presets.js has the same (ctlSet): never renumber.
enum {
    TWEAK_EXT       = TWEAK_P0 + 4,  // 5-8: the further settings (ORL_ST_EXT_P)
    TWEAK_VOL       = 9,             // the block's output level
    TWEAK_DIV,                       // the note of the tempo it follows
    // One for all delays, reverbs or freezes in the sound
    TWEAK_LOW,                       // 11: a delay's or reverb's low cut
    TWEAK_HIGH,
    TWEAK_DUCK,
    TWEAK_SHIMMER,                   // 14: the Shimmer Plate's interval
    TWEAK_MOTION,
    TWEAK_KILL_DRY,
    TWEAK_FINE_MIX,                  // 17: ORL_FXX_LOG_MIX
    TWEAK_UNITY,
    TWEAK_GATE_KEY,                  // 19: the gate listens to the guitar
    // An EQ's
    TWEAK_CUT_LOW,
    TWEAK_CUT_HIGH,
    TWEAK_SLOPE_LOW,                 // 22: 0-3 = 6, 12, 18, 24 dB
    TWEAK_SLOPE_HIGH,
    TWEAK_SHELF_LOW,
    TWEAK_SHELF_HIGH,                // 25
    TWEAK_FIVE,                      // the parametric with 5 bands instead of 10
    TWEAK_OWN       = 32,            // 32-63: a byte of an EQ's or a Dynamic EQ's bands, or 33-53 of a 4-tap's unit (ORL_ST_MTAP)
    TWEAK_TAP_TIME  = 72,            // 72-75: a tap's time, in 48ths of the block's Time, or of 2 s if it is fixed (in 127ths)
    TWEAK_MIXER     = 80,            // 80-88, with TWEAK_MIX as the block: ORL_ST_SPLIT's bytes
    TWEAK_FIELDS    = TWEAK_MIXER + 9
};
#define TWEAK_MIX   ORL_BLOCKS       // as the block: the mixer of the two paths
#define TWEAK_BLEND (TWEAK_MIXER + 8)

typedef struct {
    uint8_t field;
    uint8_t page;                    // ctl_page_name
    uint8_t lo;                      // its lowest value
    uint8_t n;                       // 0 = up to 127, else a choice: 0 to n - 1
    bool    mid;                     // 64 is neither up nor down
    bool    shared;                  // one for the whole sound, so not a favourite's
    char    name[12];
} ctl_t;
#define CTL_MAX 40
// The controls of a block that `st` has, in order. `more`: the pedal has 1.4.0's further settings.
int ctl_list(const orl_state_t *st, int block, bool more, ctl_t out[CTL_MAX]);
const char *ctl_page_name(const orl_state_t *st, int block, int page);
void eq_bands_start(int type, uint8_t bands[32]);        // of a new EQ of that type
void eq_bands_of(const orl_state_t *st, int block, uint8_t bands[32]);     // that it plays, also if none were ever set
uint8_t ctl_get(const orl_state_t *st, int block, int field);
uint8_t ctl_low(const orl_state_t *st, int block, int field);              // its lowest value
bool ctl_set(orl_state_t *st, int block, int field, uint8_t value);      // false = this block has no such thing
// Whether an expression pedal can sweep it in a sound: no switch or choice, nor a time that follows the tempo.
bool ctl_sweeps(const orl_state_t *st, int block, int field);
// Setting `i` (field TWEAK_P0 + i) of an effect if an expression pedal can move it, else NULL: a choice can't be swept.
const char *ctl_exp_name(uint8_t model, int i);
void ctl_text(const orl_state_t *st, int block, int field, uint8_t value, char *out, size_t max);        // "420 ms"
// What an expression pedal moves, by itself on a line: the control as "Band 2 gain", and "20-85%" for from heel to toe.
// Not from two tasks at once
void ctl_name(const orl_state_t *st, int block, int field, char *out, size_t max);
void ctl_range(const orl_state_t *st, int block, int field, uint8_t heel, uint8_t toe, char *out, size_t max);
