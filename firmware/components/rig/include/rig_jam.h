// Jam mode: favourite effects put into the sound playing at the press of a switch, on boards. Plain C.
#pragma once

#include "rig_ctl.h"

#define FAV_NAME_MAX 24
#define FAV_TAPS     21          // a 4-tap's unit (ORL_ST_MTAP) without the block it is for
typedef struct {
    char    name[FAV_NAME_MAX];
    uint8_t model;               // with its category, as in any block: FAV_MODEL, or ORL_MODEL_TWIN
    uint8_t p[4], ext[4];        // its settings, and the further ones (ORL_ST_EXT_P)
    bool    before;              // in front of the amps, else after them
    uint8_t vol, div;            // ORL_ST_OUT_VOL, ORL_ST_TEMPO_DIV
    uint8_t own[ORL_EQ_OWN];     // an EQ's bands and cuts, as in ORL_ST_EQ_OWN, a Dynamic EQ's bands (ORL_ST_DYNEQ) or a 4-tap's FAV_TAPS bytes. Zeros: none
    uint8_t wide[3];             // what the pedal has one of for all delays: low cut, 127 - high cut, ducking; for all reverbs:
                                 // the cuts, the Shimmer Plate's interval; for all freezes: the motion. Zeros: as usual
    uint16_t id;                 // 1..
} fav_t;
#define FAV_MODEL(cat, type) ((uint8_t)((cat) << 3 | (type)))
#define fav_category(f) orl_category(0, (f)->model)
bool fav_ok(const fav_t *f);     // an effect the pedal has, with values it can take, and a name. No gate: that goes with the amps
int fav_own(const fav_t *f);     // how many bytes of `own` this kind of effect uses
// A new one of this kind, named after it. False: not a favourite's kind (a gate, the Dynamic EQ).
bool fav_start(fav_t *f, uint8_t cat, uint8_t type);
bool fav_take(fav_t *f, const orl_state_t *st, int block);       // the effect in that block, without name and id. False: none

void fav_state(orl_state_t *st, const fav_t *f);                 // a state with only this effect, in block 0, to use rig_ctl.h on
void fav_update(fav_t *f, const orl_state_t *st);                // and back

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

// A jam board: what the ten footswitches (numbered as in foot.h) and the expression pedals do.
#define JAM_SWITCHES 10
typedef enum { SW_NOTHING, SW_FAV, SW_AMP_DOWN, SW_AMP_UP, SW_TAP, SW_TUNER, SW_JOBS } jam_job_t;
typedef struct { uint8_t job; uint16_t fav; } jam_switch_t;
// exp_job_t, and what only a board has: one control of a favourite or of the amps, or the blend of the two
#define JEXP_CONTROLS 9          // the four settings, the further ones, the output level
enum { JEXP_FAV = 8, JEXP_AMP1, JEXP_AMP2, JEXP_AMPS, JEXP_BLEND, JEXP_JOBS };
typedef struct {
    uint8_t  job;
    uint16_t fav;                // JEXP_FAV
    uint8_t  i;                  // which control, a field of rig_ctl.h less TWEAK_P0 (JEXP_CONTROLS); not for the blend
    uint8_t  lo, hi;             // its value at heel and toe
} jam_exp_t;
typedef struct {
    uint16_t     id;             // 1..
    char         name[FAV_NAME_MAX];
    uint16_t     amp;            // the amp preset it starts with; 0 = the last one used
    jam_switch_t sw[JAM_SWITCHES];
    jam_exp_t    exp[EXP_PEDALS];
} board_t;
bool board_ok(const board_t *b);
extern const uint8_t JAM_NUMBER[JAM_SWITCHES];               // as the player numbers them: 1-4 the front row, 5-8 behind it, 9 and 10 at the back
void board_default(board_t *b, const fav_t *fav, int n);     // the first eight favourites on 1-8, amp down and up on 9 and 10

typedef struct { uint16_t fav; bool on; uint32_t used; } jam_in_t;       // the favourite in a block, 0 = none
void jam_amps(orl_state_t *st);          // leaves the amps, cabs, the gate and EQs that are on, and the mixer
// Puts the board's favourites (`fav`, n of them, in the order of the switches) into the blocks `free` of a sound with
// amps only. `in` says what is loaded: those that are on go first, each into the block it has if that is free here.
// What the pedal has one of (fav_t.wide) is as the favourite switched on last has it.
// Then more of them, off, while there is room, so that a press only has to switch. Updates `in`. Returns a favourite
// that was on and has no room, 0 = none.
uint16_t jam_fill(orl_state_t *st, uint16_t free, jam_in_t in[ORL_BLOCKS], const fav_t *const *fav, int n);
int jam_where(const jam_in_t in[ORL_BLOCKS], uint16_t fav);  // its block, -1 = not loaded

// What the signal goes through, in order: the blocks of `st` in use, and the board's favourites that have no block now, at the
// place they would get. hide: blocks (bits) to leave out.
typedef struct {
    uint8_t  block, lane;        // CHAIN_OUT = no block. lane: 0 before the amps (or the split), 1 and 2 the paths, 3 after them;
    uint16_t fav;                // with one path the amps and what is between them have 1. fav: 0 = the amps', else the favourite
} chain_t;
#define CHAIN_OUT 0xFF
#define CHAIN_MAX (ORL_BLOCKS + JAM_SWITCHES)
int jam_chain(const orl_state_t *st, const jam_in_t in[ORL_BLOCKS], uint16_t hide, const fav_t *const *fav, int n, chain_t out[CHAIN_MAX]);
// What setting `i` of a block is with the pedals at `at` (exp_position): true if one of them has it
bool jam_exp(const jam_exp_t e[EXP_PEDALS], const int at[EXP_PEDALS], const jam_in_t in[ORL_BLOCKS], int block, int i, uint8_t *value);
bool jam_exp_blend(const jam_exp_t e[EXP_PEDALS], const int at[EXP_PEDALS], uint8_t *value);

// The pedal's CPU load, in tenths of a percent, by OpenRig's table of what each block costs. `t`: its captures.
int jam_cost(const orl_state_t *st, const tone_t *t);
#define JAM_CPU_MOST 95          // percent expected: a press that goes over it is refused
#define JAM_CPU_OVER 97          // percent measured: the last press is undone. The user's sounds play clean at 93
