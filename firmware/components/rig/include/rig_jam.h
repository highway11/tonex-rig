// Favourite effects: put into a block of the sound playing at the press of a switch. Plain C.
#pragma once

#include "rig_tone.h"

#define FAV_NAME_MAX 24
typedef struct {
    char    name[FAV_NAME_MAX];
    uint8_t model;               // with its category, as in any block: FAV_MODEL, or ORL_MODEL_TWIN
    uint8_t p[4], ext[4];        // its settings, and the further ones (ORL_ST_EXT_P)
    bool    before;              // in front of the amps, else after them
} fav_t;
#define FAV_MODEL(cat, type) ((uint8_t)((cat) << 3 | (type)))
#define fav_category(f) orl_category(0, (f)->model)

// The blocks (bits) that can hold an effect and that `st` doesn't need: not its gate and EQs that are on, nor `eq`
// (the master EQ's, -1 = none).
uint16_t jam_free(const orl_state_t *st, int eq);
// Which block of `pool` a favourite goes into: one that is off, the one switched longest ago (`used`), or else the
// one on for longest. When the pedal has no memory for one more of its kind, one of that kind. -1 = none.
int jam_pick(const orl_state_t *st, const fav_t *f, uint16_t pool, const uint32_t used[ORL_BLOCKS]);
// Puts it there, on or off, at its place in the chain: before the amps filter, compressor, pitch, drive; after them
// modulation, delay, reverb. With two paths it is outside both.
void jam_put(orl_state_t *st, int block, const fav_t *f, bool on);
void jam_empty(orl_state_t *st, int block);              // off, and of a kind the pedal has no limit for
