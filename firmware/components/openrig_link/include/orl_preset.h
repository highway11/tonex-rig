// Presets on the wire: reading a slot, and the messages that write one. Plain C, tested on the PC
// against tools/probe/codec.py, which was proven on the pedal.
#pragma once

#include "orl_codec.h"

// The stored-preset reply (0x63) without its envelope, as firmware 1.3.60 sends it. The library
// keeps this layout with any firmware, and what each EQ block has of its own after it. Offsets of what we use.
#define ORL_STATE_LEN 275
enum {
    ORL_ST_NUM_BLOCKS = 3,
    ORL_ST_ORDER      = 4,
    ORL_ST_FX         = 18,      // 14 x { on, model, p0..p3 }
    ORL_ST_LANES      = 102,
    ORL_ST_SPLIT      = 116,     // 9
    ORL_ST_MICS       = 127,     // 24
    ORL_ST_EQ_EXT     = 151,     // 32
    ORL_ST_KNOB_MAP   = 183,     // 12
    ORL_ST_EQ_CUT     = 195,     // 2
    ORL_ST_KNOB_MAIN  = 198,     // 4
    ORL_ST_FX_TONE    = 202,     // 5
    ORL_ST_MTAP       = 208,     // 2 x 22
    ORL_ST_TEMPO_DIV  = 252,     // 14
    ORL_ST_SCALARS    = 268,     // 7
};
// The library's own use of four bytes the pedal sends but the library has no use for: the "taps
// stored" flag (207), the pedal-wide BPM (266, 267) and "Cab 1's IR is long" (197; the library knows
// that from the IR). Where 207 holds ORL_LIB_MARK, 266 and 267 are 1.3.68's delay ducking and freeze
// motion and 197 is 1.3.71's reverb extras. A state from before (mark 2: 3.7 and 3.8, the first two
// only; no mark: none) gets them through orl_lib_layout.
enum {
    ORL_ST_REV_EXT    = 197,     // bits 0-1: the Shimmer Plate's interval (+1 oct, +5th, +1 oct & +5th, -1 oct)
    ORL_ST_LIB_MARK   = 207,
    ORL_ST_DUCK       = 266,     // 0 off, 1-127 more
    ORL_ST_MOTION     = 267,     // 0 = the pedal's default (25%)
};
#define ORL_LIB_MARK 3
// What each EQ block has of its own (1.3.77's bands, 1.3.68's cuts), for blocks 0 to 11, 35 bytes each:
//   32 bands like ORL_ST_EQ_EXT. Without EQ_VALID in the last one (all zeros) the block has the sound's.
//   low cut, high cut, slopes (bits 0-1 low, 2-3 high) | ORL_CUT_SET. All zeros: no cuts. Block 5's are
//   the sound's instead (ORL_ST_EQ_CUT, its slopes in ORL_ST_FX_TONE), as in the pedal.
// orl_eq_tidy puts it into the one form the library keeps. No message of 1.3.60 has any of this.
#define ORL_EQ_BLOCKS  12
#define ORL_EQ_OWN     35
#define ORL_EQ_VALID   0x40
#define ORL_CUT_SET    0x40
#define ORL_DYNEQ_LEN  32
#define ORL_CUTS_MAX   3         // blocks the pedal keeps cuts for, besides 5
enum { ORL_ST_EQ_OWN = ORL_STATE_LEN };
// Then what 1.4.0 added to a preset (its 0x6B messages). All zeros: as before, and so it is kept for a sound
// that uses none of it.
enum {
    ORL_ST_FXX     = ORL_STATE_LEN + ORL_EQ_BLOCKS * ORL_EQ_OWN,     // 695: ORL_FXX_* bits
    ORL_ST_LOOP_PRE,             // the looper in front of the chain instead of after it
    ORL_ST_OUT_VOL,              // 14: each block's output level. 0 and 64 = 0 dB, 1 = -18 dB, 127 = +12 dB
    ORL_ST_EXT_P   = ORL_ST_OUT_VOL + ORL_BLOCKS,                    // 14 x 4: more settings (orl_ext_used). 0 = the usual
    // Then each Dynamic EQ block's own bands (since 3.49), for blocks 0 to 11: 4 x { frequency, Q, gain, range, threshold,
    // attack, release, on | knee << 1 }, as the pedal's 0x57 has them. All zeros: its usual ones (orl_dyneq).
    ORL_ST_DYNEQ   = ORL_ST_EXT_P + ORL_BLOCKS * 4,                  // 767
    ORL_STATE_FULL = ORL_ST_DYNEQ + ORL_EQ_BLOCKS * ORL_DYNEQ_LEN,   // 1151
};
enum {                           // the pedal's preset flags
    ORL_FXX_LOG_MIX = 1,         // the Mix of delays and reverbs goes up like a volume knob
    ORL_FXX_UNITY   = 2,         // drives and boosts play at about the level they get, with Level at half
};
typedef struct { uint8_t b[ORL_STATE_FULL]; } orl_state_t;
void orl_lib_layout(orl_state_t *s);             // a state from any earlier version into today's layout

bool orl_is_eq(const orl_state_t *s, int block);
// A graphic or parametric EQ (4 and 5 bands, 10 bands): its bands are 0x3B's, not its four knobs.
bool orl_band_eq(const orl_state_t *s, int block);
const uint8_t *orl_eq_bands(const orl_state_t *s, int block);             // 32: its own or the sound's
bool orl_eq_cut(const orl_state_t *s, int block, uint8_t cut[3]);         // { low, high, slopes }; false = none (not for 5)
void orl_eq_set_bands(orl_state_t *s, int block, const uint8_t *bands);   // NULL = the sound's
void orl_eq_set_cut(orl_state_t *s, int block, const uint8_t *cut);       // NULL = none
// The sound's bands become those of the first band EQ in the chain, a block has its own only where they
// differ, and what no EQ uses goes. Likewise what no block uses of 1.4.0's settings. What plays stays the same.
void orl_eq_tidy(orl_state_t *s);

bool orl_is_dyneq(const orl_state_t *s, int block);
const uint8_t *orl_dyneq(const orl_state_t *s, int block);                // its 32 bytes: its own or the usual ones
void orl_dyneq_set(orl_state_t *s, int block, const uint8_t *bands);      // NULL = the usual ones

uint8_t orl_category(int block, uint8_t model);          // the effect's, numbered as OpenRig does; 0 for amps and cabs
// The type within its category: 0..7, and 8 for the Twin Echo, the Delay's ninth. Its number is one the Gate doesn't use.
#define ORL_MODEL_TWIN 11
#define ORL_SUB_TWIN    8
#define ORL_SUB_PICKUP  6                       // of the Acoustic Sim: one pickup made to sound like another (a test build of the pedal has it)
static inline uint8_t orl_sub(uint8_t model) { return model == ORL_MODEL_TWIN ? ORL_SUB_TWIN : model & 7; }
int orl_ext_used(int block, uint8_t model);              // how many of its four further settings an effect has

static inline uint8_t *orl_fx(orl_state_t *s, int block) { return s->b + ORL_ST_FX + block * 6; }
static inline const uint8_t *orl_fx_c(const orl_state_t *s, int block) { return s->b + ORL_ST_FX + block * 6; }

// 1.3.68 sends 55 more bytes between the tempo and the scalars.
#define ORL_STATE_LEN_68 330
enum {
    ORL_ST68_DYNEQ       = 268,  // 4 bands x 8
    ORL_ST68_NAM_CAL     = 300,  // flags, then 4 x 2 bytes
    ORL_ST68_EQ_CUTS     = 309,  // 3 x { block or 0x7F, low cut, high cut, slopes }
    ORL_ST68_DUCK        = 321,
    ORL_ST68_MOTION      = 322,
    ORL_ST68_SCALARS     = 323,
};
// 1.3.73 puts the reverb extras and each Dynamic EQ block's own bands in front of the scalars:
// { count, count x { block, 32 bytes } }. 332 bytes and 33 more for each Dynamic EQ block.
#define ORL_STATE_LEN_73 332
#define ORL_DYNEQ_MAX    10      // blocks that can hold an effect
enum {
    ORL_ST73_REV_EXT     = 323,
    ORL_ST73_DYNEQ_N     = 324,
    ORL_ST73_DYNEQ       = 325,  // then the scalars
};
// 1.3.77 adds each band EQ block's own bands, in the same form, between those and the scalars.
#define ORL_STATE_LEN_81 333
// Settings from 1.3.61 on that the library does not keep yet: a preset using them is copied without.
// (Delay ducking and freeze motion are kept since 3.7, each EQ's bands and cuts since 3.17, a Dynamic EQ's bands since 3.49.)
enum {
    ORL_EXTRA_TRIGGER = 4,       // 1.4.4's Level Trigger: switched off in what we write
    ORL_EXTRA_NAM_CAL = 2,       // NAM Input Cal or an Output other than Raw
};

typedef enum { ORL_SLOT_EMPTY, ORL_SLOT_FILLED, ORL_SLOT_UNKNOWN_LAYOUT } orl_slot_kind_t;
// extras (may be NULL): ORL_EXTRA_* that the preset uses.
orl_slot_kind_t orl_parse_state(const uint8_t *m, size_t len, orl_state_t *out, unsigned *extras);

// The pedal settings of a preset as ORL_STATE_MSGS messages, to send in order. With slot 0x7F,
// messages 1 (EQ bands and cuts), 3 (delay and reverb cuts, kill dry, ducking, Shimmer Plate
// interval...) and 6, 7 (the 4-tap delays' own taps) change the preset playing instead, until the
// next preset change. Message 3 has all 1.3.73 takes; older firmware ignores what it doesn't know.
#define ORL_STATE_MSGS 9
#define ORL_PLAYING 0x7F
size_t orl_state_msg(const orl_state_t *s, uint8_t slot, int i, uint8_t *cmd, uint8_t *payload, uint8_t *ack);

// 1.3.77 and later: the bands of one band EQ block alone, to a slot or with ORL_PLAYING live. After
// message 1, which sets every block's. It carries the sound's cuts too: the pedal takes them for block 5.
size_t orl_eq_bands_msg(const orl_state_t *s, uint8_t slot, uint8_t block, uint8_t *cmd, uint8_t *payload, uint8_t *ack);

// 1.3.68 and later: a Dynamic EQ's bands, to a slot or with ORL_PLAYING live. `own`: for that block alone (1.3.73 and
// later; the pedal then sets it); without, for every block.
size_t orl_dyneq_msg(const orl_state_t *s, uint8_t slot, uint8_t block, bool own, uint8_t *cmd, uint8_t *payload, uint8_t *ack);

// 1.3.68 and later: after the settings, put what the library doesn't keep, and every block's Dynamic EQ bands, back to an empty slot's values,
// so nothing is left from the preset that was in the slot before.
#define ORL_RESET_MSGS 2
size_t orl_reset_msg(uint8_t slot, int i, uint8_t *cmd, uint8_t *payload, uint8_t *ack);   // 0x57, 0x59
// The EQ cuts: ask with 0x5C <slot> (reply 0x4E), then clear each block found with orl_clear_eq_cut.
// Returns how many blocks, -1 for a reply that isn't one.
int orl_parse_eq_cuts(const uint8_t *m, size_t len, uint8_t slot, uint8_t blocks[3]);
size_t orl_clear_eq_cut(uint8_t slot, uint8_t block, uint8_t *cmd, uint8_t *payload, uint8_t *ack);
// Then a block's own: 0 when it has none.
size_t orl_eq_cut_msg(const orl_state_t *s, uint8_t slot, uint8_t block, uint8_t *cmd, uint8_t *payload, uint8_t *ack);

// 1.4.0 and later: the part from ORL_ST_FXX, which 0x35 neither carries nor resets. Ask for a preset's with
// 0x6B <7> <slot> (reply ORL_RX_FXX); then send the messages that aren't 0 bytes long: what differs between
// the two states, to a slot or with ORL_PLAYING live. Each is answered with ORL_RX_FXX and the slot at 6.
#define ORL_RX_FXX   0x53
#define ORL_FXX_MSGS (3 + ORL_BLOCKS)
// As the pedal has it, not tidy. `trigger`: 1.4.4's Level Trigger is on (0x6B <8>), which we don't keep.
bool orl_parse_fxx(const uint8_t *m, size_t len, uint8_t slot, orl_state_t *io, bool *trigger);
size_t orl_fxx_msg(const orl_state_t *s, const orl_state_t *was, uint8_t slot, int i, uint8_t *cmd, uint8_t *payload);

// Captures and IRs. kind: 0 amp 1, 1 amp 2, 2 cab 1, 3 cab 2.
#define ORL_KINDS        4
#define ORL_NAM_BYTES    (1871 * 4)
#define ORL_IR_BYTES     (1024 * 2)
#define ORL_IR_LONG      (2048 * 2)
#define ORL_ASSET_MAX    ORL_NAM_BYTES
#define ORL_READ_CHUNK   256

typedef struct {
    bool     present;
    uint16_t len;
    uint8_t  scale[4];           // float32 as stored; IRs only
    char     name[ORL_NAME_MAX];
} orl_asset_t;

bool orl_parse_assets(const uint8_t *m, size_t len, orl_asset_t out[ORL_KINDS]);
bool orl_asset_ok(int kind, const orl_asset_t *a);

size_t orl_asset_read_payload(uint8_t slot, int kind, size_t off, size_t n, uint8_t *payload);
bool orl_parse_asset_read(const uint8_t *m, size_t len, uint8_t slot, int kind, size_t off, size_t n, uint8_t *out);

// Upload = begin, orl_upload_chunks() chunks, commit.
typedef struct {
    uint8_t  slot;
    int      kind;
    const orl_asset_t *a;
    const uint8_t *data;         // a->len bytes
} orl_upload_t;
size_t orl_upload_begin(const orl_upload_t *u, uint8_t *cmd, uint8_t *payload, uint8_t *ack);
int    orl_upload_chunks(const orl_upload_t *u);
size_t orl_upload_chunk(const orl_upload_t *u, int i, uint8_t *payload);            // command 0x11
// The reply's byte at *status_at must be 0.
size_t orl_upload_commit(const orl_upload_t *u, uint8_t *cmd, uint8_t *payload, uint8_t *ack, uint8_t *status_at);
// Amp 1 can't be cleared, only replaced: returns 0.
size_t orl_clear_asset(uint8_t slot, int kind, uint8_t *cmd, uint8_t *payload, uint8_t *ack);

uint32_t orl_crc32(const uint8_t *d, size_t n);
