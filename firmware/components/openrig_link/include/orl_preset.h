// Presets on the wire: reading a slot, and the messages that write one. Plain C, tested on the PC
// against tools/probe/codec.py, which was proven on the pedal.
#pragma once

#include "orl_codec.h"

// The stored-preset reply (0x63) without its envelope, as firmware 1.3.60 sends it. The library
// keeps this layout with either firmware. Offsets of what we use.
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
// Only in a state worked out to play, never in one the library keeps: the cuts of one EQ block other
// than 5, which 1.3.68 and later keep apart (0x5B, after the settings). In bytes that hold the slot
// number and "capture loaded" flags in what the pedal sends, and that no message sends back.
// tone_key leaves them out: they are put right live (orl_live_eq_cut) whenever a slot plays.
enum {
    ORL_ST_CUT_BLOCK  = 0,       // ORL_NO_BLOCK: none
    ORL_ST_CUT_LO     = 1,       // 0 = off
    ORL_ST_CUT_HI     = 2,       // 127 = off
    ORL_ST_CUT_SLOPES = 125,     // bits 0-1 low, 2-3 high
    // Likewise ("Cab 2's IR is loaded" in what the pedal sends), for 1.3.77 and later: the band EQ block
    // whose bands aren't the preset's (ORL_ST_EQ_EXT) but come beside the state: the master EQ's
    // (orl_eq_bands_msg). ORL_NO_BLOCK: none.
    ORL_ST_BANDS_BLOCK = 126,
};
#define ORL_NO_BLOCK 0x7F
typedef struct { uint8_t b[ORL_STATE_LEN]; } orl_state_t;
void orl_lib_layout(orl_state_t *s);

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
// A graphic or parametric EQ (4 and 5 bands, 10 bands): its bands are 0x3B's, not its four knobs.
bool orl_band_eq(const orl_state_t *s, int block);
// Settings from 1.3.61 on that the library does not keep yet: a preset using them is copied without.
// (Delay ducking and freeze motion are kept since 3.7.)
enum {
    ORL_EXTRA_DYNEQ   = 1,       // a Dynamic EQ block (its bands go back to the pedal's defaults)
    ORL_EXTRA_NAM_CAL = 2,       // NAM Input Cal or an Output other than Raw
    ORL_EXTRA_EQ_CUTS = 4,       // Low/High Cut on an EQ block other than the first
    ORL_EXTRA_EQ_BANDS = 8,      // 1.3.77: band EQs with different bands (all get the first one's in the chain)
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
// message 1, which sets every block's. It carries the state's cuts too: block 5's are the preset's.
size_t orl_eq_bands_msg(const orl_state_t *s, uint8_t slot, uint8_t block, const uint8_t bands[32],
                        uint8_t *cmd, uint8_t *payload, uint8_t *ack);

// 1.3.68 and later: after the settings, put what the library doesn't keep back to an empty slot's values,
// so nothing is left from the preset that was in the slot before.
#define ORL_RESET_MSGS 2
size_t orl_reset_msg(uint8_t slot, int i, uint8_t *cmd, uint8_t *payload, uint8_t *ack);   // 0x57, 0x59
// The EQ cuts: ask with 0x5C <slot> (reply 0x4E), then clear each block found with orl_clear_eq_cut.
// Returns how many blocks, -1 for a reply that isn't one.
int orl_parse_eq_cuts(const uint8_t *m, size_t len, uint8_t slot, uint8_t blocks[3]);
size_t orl_clear_eq_cut(uint8_t slot, uint8_t block, uint8_t *cmd, uint8_t *payload, uint8_t *ack);
// Then the state's own (ORL_ST_CUT_BLOCK), to the slot or with ORL_PLAYING live: 0 when it has none.
size_t orl_eq_cut_msg(const orl_state_t *s, uint8_t slot, uint8_t *cmd, uint8_t *payload, uint8_t *ack);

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
