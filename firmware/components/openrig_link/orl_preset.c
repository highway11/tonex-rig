#include "orl_preset.h"

#include <string.h>

#define CHUNK 168

uint8_t orl_category(int block, uint8_t model)
{
    static const uint8_t DEFAULT[ORL_BLOCKS] = { 1, 2, 3, 0, 0, 4, 6, 9, 10, 8, 5, 7, 0, 0 };   // fx.h
    const uint8_t cat = model >> 3 & 0x0F;
    return DEFAULT[block] == 0 ? 0 : model == ORL_MODEL_TWIN ? 9 : cat ? cat : DEFAULT[block];
}

int orl_ext_used(int block, uint8_t model)
{
    const int m = orl_sub(model);
    switch (orl_category(block, model)) {
    case 1:  return m == 2;                              // the Expander's Max reduction (1.4.4)
    case 9:  return m == ORL_SUB_TWIN ? 4 : 0;           // the Twin Echo's Mod Rate, Saturation and Spacing, from the second
    case 10: return m == 2 || m >= 5;                    // Spring, the plates and Cloud: their modulation (1.4.4)
    case 7:  return m == 3 || m == 4 || m == 6;          // the tremolos' and the Pattern Slicer's shape
    case 8:  return m == 6 ? 3 : 0;                      // the Harmonizer's second voice: interval, balance, spread
    case 11: return 2;                                   // the acoustic body's size, the pick attack (1.4.4)
    case 12: return m == 2 || m == 3;
    case 13: return m == 4 || m == 5 ? 2 : m == 3;       // the Voltage Sag's second: 1.4.4
    case 15: return m == 3 || m == 5 ? 2 : m >= 1 && m <= 6;   // the String Resonator's second: the key of its Sitar
    default: return 0;
    }
}

static unsigned extras_68(const uint8_t *b)
{
    unsigned x = 0;
    if (b[ORL_ST68_NAM_CAL] & 0x3F) x |= ORL_EXTRA_NAM_CAL;
    return x;
}

void orl_lib_layout(orl_state_t *s)
{
    const uint8_t mark = s->b[ORL_ST_LIB_MARK];
    orl_eq_tidy(s);
    if (mark == ORL_LIB_MARK) return;
    if (mark != 2) s->b[ORL_ST_DUCK] = s->b[ORL_ST_MOTION] = 0;      // before 3.7
    s->b[ORL_ST_REV_EXT] = 0;                                       // before 3.9
    s->b[ORL_ST_LIB_MARK] = ORL_LIB_MARK;
}

// 1.3.73: how many Dynamic EQ blocks a reply of `n` bytes (without the envelope) lists, or -1
static int dyneq_blocks_73(const uint8_t *b, size_t n)
{
    if (n < ORL_STATE_LEN_73 || (n - ORL_STATE_LEN_73) % 33 != 0) return -1;
    const size_t count = (n - ORL_STATE_LEN_73) / 33;
    return count <= ORL_DYNEQ_MAX && b[ORL_ST73_DYNEQ_N] == count ? (int)count : -1;
}

// ---- what each EQ block has of its own

static int eq_model(const orl_state_t *s, int b)         // -1: not an EQ
{
    if (b < 0 || b == 3 || b == 4 || b >= ORL_EQ_BLOCKS) return -1;
    const uint8_t model = orl_fx_c(s, b)[1], cat = model >> 3 & 0x0F;
    return cat == 4 || (cat == 0 && b == 5) ? model & 7 : -1;
}

bool orl_is_eq(const orl_state_t *s, int b) { return eq_model(s, b) >= 0; }
bool orl_band_eq(const orl_state_t *s, int b) { return eq_model(s, b) >= 4; }    // dsp_block_is_multiband_eq in OpenRig's dsp.c

static uint8_t *eq_own(orl_state_t *s, int b) { return s->b + ORL_ST_EQ_OWN + b * ORL_EQ_OWN; }

const uint8_t *orl_eq_bands(const orl_state_t *s, int b)
{
    const uint8_t *own = s->b + ORL_ST_EQ_OWN + b * ORL_EQ_OWN;
    return b >= 0 && b < ORL_EQ_BLOCKS && own[31] & ORL_EQ_VALID ? own : s->b + ORL_ST_EQ_EXT;
}

bool orl_eq_cut(const orl_state_t *s, int b, uint8_t cut[3])
{
    const uint8_t *own = s->b + ORL_ST_EQ_OWN + b * ORL_EQ_OWN + 32;
    const bool set = b >= 0 && b < ORL_EQ_BLOCKS && b != 5 && own[2] & ORL_CUT_SET;
    cut[0] = set ? own[0] : 0, cut[1] = set ? own[1] : 127, cut[2] = set ? own[2] & 0x0F : 0;
    return set;
}

void orl_eq_set_bands(orl_state_t *s, int b, const uint8_t *bands)
{
    uint8_t *own = eq_own(s, b);
    if (bands) memmove(own, bands, 32), own[31] |= ORL_EQ_VALID;
    else memset(own, 0, 32);
}

void orl_eq_set_cut(orl_state_t *s, int b, const uint8_t *cut)
{
    uint8_t *own = eq_own(s, b) + 32;
    if (cut) own[0] = cut[0], own[1] = cut[1], own[2] = (cut[2] & 0x0F) | ORL_CUT_SET;
    else memset(own, 0, 3);
}

void orl_eq_tidy(orl_state_t *s)
{
    int first = -1;
    for (int i = 0; i < ORL_BLOCKS && first < 0; i++) if (orl_band_eq(s, s->b[ORL_ST_ORDER + i])) first = s->b[ORL_ST_ORDER + i];
    uint8_t sound[32];
    memcpy(sound, first < 0 ? s->b + ORL_ST_EQ_EXT : orl_eq_bands(s, first), 32);
    for (int b = 0; b < ORL_EQ_BLOCKS; b++) {
        if (!orl_band_eq(s, b) || memcmp(orl_eq_bands(s, b), sound, 32) == 0) orl_eq_set_bands(s, b, NULL);
        else orl_eq_set_bands(s, b, orl_eq_bands(s, b));
        uint8_t cut[3];
        if (!orl_is_eq(s, b) || !orl_eq_cut(s, b, cut) || (cut[0] == 0 && cut[1] == 127)) orl_eq_set_cut(s, b, NULL);
    }
    memcpy(s->b + ORL_ST_EQ_EXT, sound, 32);
    for (int b = 0; b < ORL_EQ_BLOCKS; b++) orl_dyneq_set(s, b, orl_is_dyneq(s, b) ? orl_dyneq(s, b) : NULL);
    s->b[ORL_ST_FXX] &= ORL_FXX_LOG_MIX | ORL_FXX_UNITY;
    s->b[ORL_ST_LOOP_PRE] &= 1;
    for (int b = 0; b < ORL_BLOCKS; b++) {
        if (s->b[ORL_ST_OUT_VOL + b] == 64) s->b[ORL_ST_OUT_VOL + b] = 0;
        for (int i = orl_ext_used(b, orl_fx_c(s, b)[1]); i < 4; i++) s->b[ORL_ST_EXT_P + b * 4 + i] = 0;
        // A delay's first is a Kill Dry of its own. Here that is one switch for the sound, as with the other types.
        if (orl_category(b, orl_fx_c(s, b)[1]) == 9) s->b[ORL_ST_EXT_P + b * 4] = 0;
    }
}

// ---- the Dynamic EQs

// dyneq_cfg_default in OpenRig's fw/dyneq.c (1.3.68): what an empty slot holds
static const uint8_t DYNEQ_DEFAULT[32] = {
    31, 36, 64, 48, 97, 50, 61, 29,  65, 91, 64, 53, 70, 60, 49, 20,
    98, 52, 64, 51, 78, 33, 44, 12,  46, 43, 64, 53, 80, 55, 57, 28,
};

bool orl_is_dyneq(const orl_state_t *s, int b)           // dsp_block_is_dyneq in OpenRig's dsp.c
{
    if (b < 0 || b == 3 || b == 4 || b >= ORL_EQ_BLOCKS) return false;
    const uint8_t model = orl_fx_c(s, b)[1];
    return orl_category(b, model) == 15 && orl_sub(model) == 0;
}

static bool zeros(const uint8_t *p, size_t n)
{
    while (n--) if (*p++) return false;
    return true;
}

const uint8_t *orl_dyneq(const orl_state_t *s, int b)
{
    const uint8_t *own = s->b + ORL_ST_DYNEQ + b * ORL_DYNEQ_LEN;
    return b < 0 || b >= ORL_EQ_BLOCKS || zeros(own, ORL_DYNEQ_LEN) ? DYNEQ_DEFAULT : own;
}

void orl_dyneq_set(orl_state_t *s, int b, const uint8_t *bands)
{
    uint8_t *own = s->b + ORL_ST_DYNEQ + b * ORL_DYNEQ_LEN;
    if (!bands || memcmp(bands, DYNEQ_DEFAULT, ORL_DYNEQ_LEN) == 0) {
        memset(own, 0, ORL_DYNEQ_LEN);
        return;
    }
    memmove(own, bands, ORL_DYNEQ_LEN);
    if (zeros(own, ORL_DYNEQ_LEN)) own[0] = 1;           // all of it off, which isn't the usual: a band that is off may be at 21 Hz
}

// ---- reading a preset

// 1.3.81: where the list of band EQ blocks starts (its count) in a reply of `n` bytes, or 0
static size_t band_list_81(const uint8_t *b, size_t n)
{
    if (n < ORL_STATE_LEN_81 || b[ORL_ST73_DYNEQ_N] > ORL_DYNEQ_MAX) return 0;
    const size_t at = ORL_ST73_DYNEQ + 33u * b[ORL_ST73_DYNEQ_N];
    return at < n && b[at] <= ORL_DYNEQ_MAX && at + 1 + 33u * b[at] + 7 == n ? at : 0;
}

orl_slot_kind_t orl_parse_state(const uint8_t *m, size_t len, orl_state_t *out, unsigned *extras)
{
    if (extras) *extras = 0;
    if (len == 7) return ORL_SLOT_EMPTY;
    if (len < ORL_STATE_LEN + 6 || m[5 + ORL_ST_NUM_BLOCKS] != ORL_BLOCKS) return ORL_SLOT_UNKNOWN_LAYOUT;
    const uint8_t *b = m + 5;
    const size_t n = len - 6;
    const int dyneq = dyneq_blocks_73(b, n);
    const size_t bands = band_list_81(b, n);                 // no length can be both
    size_t scalars;
    if (n == ORL_STATE_LEN) scalars = ORL_ST_SCALARS;
    else if (n == ORL_STATE_LEN_68) scalars = ORL_ST68_SCALARS;
    else if (dyneq >= 0) scalars = ORL_ST73_DYNEQ + (size_t)dyneq * 33;
    else if (bands) scalars = bands + 1 + 33u * b[bands];
    else return ORL_SLOT_UNKNOWN_LAYOUT;
    memcpy(out->b, b, ORL_ST_SCALARS);
    memcpy(out->b + ORL_ST_SCALARS, b + scalars, 7);
    memset(out->b + ORL_ST_EQ_OWN, 0, ORL_STATE_FULL - ORL_ST_EQ_OWN);
    out->b[ORL_ST_LIB_MARK] = ORL_LIB_MARK;
    out->b[ORL_ST_DUCK] = out->b[ORL_ST_MOTION] = out->b[ORL_ST_REV_EXT] = 0;
    if (n != ORL_STATE_LEN) {                        // all later ones alike up to the scalars of 1.3.68
        out->b[ORL_ST_DUCK] = b[ORL_ST68_DUCK];
        out->b[ORL_ST_MOTION] = b[ORL_ST68_MOTION];
        if (extras) *extras = extras_68(b);
        for (int i = 0; i < ORL_CUTS_MAX; i++) {
            const uint8_t *c = b + ORL_ST68_EQ_CUTS + i * 4;
            if (c[0] < ORL_EQ_BLOCKS) orl_eq_set_cut(out, c[0], c + 1);
        }
    }
    for (int k = 0; n == ORL_STATE_LEN_68 && k < ORL_EQ_BLOCKS; k++) orl_dyneq_set(out, k, b + ORL_ST68_DYNEQ);     // one for all of them
    for (int i = 0; (dyneq >= 0 || bands) && i < b[ORL_ST73_DYNEQ_N]; i++) {
        const uint8_t *e = b + ORL_ST73_DYNEQ + i * 33;
        if (e[0] < ORL_EQ_BLOCKS) orl_dyneq_set(out, e[0], e + 1);
    }
    if (dyneq >= 0 || bands) out->b[ORL_ST_REV_EXT] = b[ORL_ST73_REV_EXT] & 0x0F;
    for (int i = 0; bands && i < b[bands]; i++) {
        const uint8_t *e = b + bands + 1 + i * 33;
        if (e[0] < ORL_EQ_BLOCKS) orl_eq_set_bands(out, e[0], e + 1);
    }
    orl_eq_tidy(out);
    return ORL_SLOT_FILLED;
}

static size_t put(uint8_t *p, size_t at, const uint8_t *src, size_t n)
{
    memcpy(p + at, src, n);
    return at + n;
}

size_t orl_state_msg(const orl_state_t *s, uint8_t slot, int i, uint8_t *cmd, uint8_t *p, uint8_t *ack)
{
    const uint8_t *b = s->b;
    size_t n = 0;
    p[n++] = slot;
    switch (i) {
    case 0:
        *cmd = 0x35, *ack = 0x75;
        n = put(p, n, b + ORL_ST_SCALARS, 7);
        n = put(p, n, b + ORL_ST_ORDER, ORL_BLOCKS);
        n = put(p, n, b + ORL_ST_FX, ORL_BLOCKS * 6);
        n = put(p, n, b + ORL_ST_LANES, ORL_BLOCKS);
        n = put(p, n, b + ORL_ST_SPLIT, 9);
        return put(p, n, b + ORL_ST_MICS, 24);
    case 1:
        *cmd = 0x3B, *ack = 0x7B;
        n = put(p, n, b + ORL_ST_EQ_EXT, 32);
        return put(p, n, b + ORL_ST_EQ_CUT, 2);
    case 2:
        *cmd = 0x3C, *ack = 0x7C;
        n = put(p, n, b + ORL_ST_KNOB_MAP, 12);
        return put(p, n, b + ORL_ST_KNOB_MAIN, 4);
    case 3:                      // 1.3.60 takes the first five, 1.3.68 seven: each ignores the rest
        *cmd = 0x3F, *ack = 0x7F;
        n = put(p, n, b + ORL_ST_FX_TONE, 5);
        p[n++] = b[ORL_ST_LIB_MARK] == ORL_LIB_MARK ? b[ORL_ST_DUCK] : 0;
        p[n++] = b[ORL_ST_LIB_MARK] == ORL_LIB_MARK ? b[ORL_ST_MOTION] : 0;
        p[n++] = b[ORL_ST_LIB_MARK] == ORL_LIB_MARK ? b[ORL_ST_REV_EXT] & 0x0F : 0;
        return n;
    // Free both multi-tap units first: the pedal moves a block that is already on the other unit,
    // so writing them one after the other could erase the first.
    case 4:
    case 5:
        *cmd = 0x4B, *ack = 0x64;
        p[n++] = (uint8_t)(i - 4);
        memset(p + n, 0, 22);
        p[n] = 0x7F;
        return n + 22;
    case 6:
    case 7:
        *cmd = 0x4B, *ack = 0x64;
        p[n++] = (uint8_t)(i - 6);
        return put(p, n, b + ORL_ST_MTAP + (i - 6) * 22, 22);
    case 8:
        *cmd = 0x4F, *ack = 0x73;
        p[0] = 3;
        p[1] = slot;
        return put(p, 2, b + ORL_ST_TEMPO_DIV, ORL_BLOCKS);
    default:
        return 0;
    }
}

size_t orl_dyneq_msg(const orl_state_t *s, uint8_t slot, uint8_t block, bool own, uint8_t *cmd, uint8_t *p, uint8_t *ack)
{
    *cmd = 0x57, *ack = 0x4C;
    p[0] = slot;
    size_t n = put(p, 1, orl_dyneq(s, block), ORL_DYNEQ_LEN);
    if (own) p[n++] = block;
    return n;
}

size_t orl_reset_msg(uint8_t slot, int i, uint8_t *cmd, uint8_t *p, uint8_t *ack)
{
    p[0] = slot;
    switch (i) {
    case 0:
        *cmd = 0x57, *ack = 0x4C;
        memcpy(p + 1, DYNEQ_DEFAULT, 32);
        return 33;
    case 1:                      // Input Cal off, Output Raw; four 0.0 dB values, each 240 + dB x 10 in two 7-bit bytes
        *cmd = 0x59, *ack = 0x4D;
        p[1] = 0;
        for (int k = 0; k < 4; k++) p[2 + k * 2] = 240 >> 7, p[3 + k * 2] = 240 & 0x7F;
        return 10;
    default:
        return 0;
    }
}

int orl_parse_eq_cuts(const uint8_t *m, size_t len, uint8_t slot, uint8_t blocks[3])
{
    if (len != 19 || m[4] != 0x4E || m[5] != slot) return -1;
    int n = 0;
    for (int i = 0; i < 3; i++) {
        uint8_t blk = m[6 + i * 4];
        if (blk == 0x7F || blk == 5) continue;       // 5, the first EQ, keeps its cuts in the settings (0x3B)
        if (blk >= 12 || blk == 3 || blk == 4) return -1;
        blocks[n++] = blk;
    }
    return n;
}

size_t orl_clear_eq_cut(uint8_t slot, uint8_t block, uint8_t *cmd, uint8_t *p, uint8_t *ack)
{
    *cmd = 0x5B, *ack = 0x4E;
    p[0] = slot, p[1] = block, p[2] = 0, p[3] = 127, p[4] = 0;     // both cuts off, slopes 0
    return 5;
}

size_t orl_eq_cut_msg(const orl_state_t *s, uint8_t slot, uint8_t block, uint8_t *cmd, uint8_t *p, uint8_t *ack)
{
    if (!orl_eq_cut(s, block, p + 2)) return 0;
    *cmd = 0x5B, *ack = 0x4E;
    p[0] = slot, p[1] = block;
    return 5;
}

size_t orl_eq_bands_msg(const orl_state_t *s, uint8_t slot, uint8_t block, uint8_t *cmd, uint8_t *p, uint8_t *ack)
{
    *cmd = 0x3B, *ack = 0x7B;
    p[0] = slot;
    size_t n = put(p, 1, orl_eq_bands(s, block), 32);
    n = put(p, n, s->b + ORL_ST_EQ_CUT, 2);
    p[n++] = block;
    return n;
}

bool orl_parse_fxx(const uint8_t *m, size_t len, uint8_t slot, orl_state_t *io, bool *trigger)
{
    const size_t vols = 10, ext = vols + ORL_BLOCKS;         // F0 7D 4E 32 53 07 <slot> <flags, 2> <looper> ...
    const size_t trig = ext + ORL_BLOCKS * 4;                // 1.4.4 and later: the Level Trigger, bit 0 = on
    if ((len != trig + 1 && len != trig + ORL_TRIGGER + 1) || m[4] != ORL_RX_FXX || m[5] != 7 || m[6] != slot) return false;
    *trigger = len > trig + 1 && (m[trig] & 1);
    io->b[ORL_ST_FXX] = m[7] | (m[8] ? 0x40 : 0);            // bits we don't know count as a difference
    io->b[ORL_ST_LOOP_PRE] = m[9];
    memcpy(io->b + ORL_ST_OUT_VOL, m + vols, ORL_BLOCKS);
    memcpy(io->b + ORL_ST_EXT_P, m + ext, ORL_BLOCKS * 4);
    for (int b = 0; b < ORL_BLOCKS; b++) if (io->b[ORL_ST_OUT_VOL + b] == 64) io->b[ORL_ST_OUT_VOL + b] = 0;
    return true;
}

size_t orl_fxx_msg(const orl_state_t *s, const orl_state_t *was, uint8_t slot, int i, uint8_t *cmd, uint8_t *p)
{
    const int b = i - 3;
    const int at = i == 0 ? ORL_ST_FXX : i == 1 ? ORL_ST_OUT_VOL : i == 2 ? ORL_ST_LOOP_PRE : ORL_ST_EXT_P + b * 4;
    const size_t n = i == 1 ? ORL_BLOCKS : i > 2 ? 4 : 1;
    if (i < 0 || i >= ORL_FXX_MSGS || memcmp(s->b + at, was->b + at, n) == 0) return 0;
    *cmd = 0x6B;
    p[0] = i == 0 ? 1 : i == 1 ? 2 : i == 2 ? 4 : 3;
    p[1] = 1, p[2] = slot;
    size_t k = 3;
    if (i == 1) p[k++] = 0x7F;                               // all 14 at once
    if (i > 2) p[k++] = (uint8_t)b;
    k = put(p, k, s->b + at, n);
    if (i == 0) p[k++] = 0;                                  // flags 7 to 13
    return k;
}

bool orl_parse_assets(const uint8_t *m, size_t len, orl_asset_t out[ORL_KINDS])
{
    if (len < 8 || m[4] != 0x1E) return false;
    size_t i = 6, end = len - 1;
    for (int k = 0; k < ORL_KINDS; k++) {
        if (i + 9 > end) return false;
        orl_asset_t *a = &out[k];
        memset(a, 0, sizeof(*a));
        a->present = m[i] & 1;
        a->len = (uint16_t)(m[i + 1] << 7 | m[i + 2]);
        orl_unpack7(m + i + 3, 5, a->scale);
        size_t n = m[i + 8];
        if (i + 9 + n > end) return false;
        memcpy(a->name, m + i + 9, n < ORL_NAME_MAX - 1 ? n : ORL_NAME_MAX - 1);
        i += 9 + n;
    }
    return i == end;
}

bool orl_asset_ok(int kind, const orl_asset_t *a)
{
    if (kind < 2) return a->len == ORL_NAM_BYTES;
    return a->len == ORL_IR_BYTES || (kind == 2 && a->len == ORL_IR_LONG);
}

static size_t hi_lo(uint8_t *p, size_t at, size_t v)
{
    p[at] = (uint8_t)(v >> 7 & 0x7F);
    p[at + 1] = v & 0x7F;
    return at + 2;
}

size_t orl_asset_read_payload(uint8_t slot, int kind, size_t off, size_t n, uint8_t *p)
{
    p[0] = slot;
    p[1] = (uint8_t)kind;
    return hi_lo(p, hi_lo(p, 2, off), n);
}

uint32_t orl_crc32(const uint8_t *d, size_t n)
{
    uint32_t c = ~0u;
    while (n--) {
        c ^= *d++;
        for (int k = 0; k < 8; k++) c = c >> 1 ^ (0xEDB88320u & -(c & 1));
    }
    return ~c;
}

bool orl_parse_asset_read(const uint8_t *m, size_t len, uint8_t slot, int kind, size_t off, size_t n, uint8_t *out)
{
    uint8_t want[6], raw[ORL_READ_CHUNK + 16];
    orl_asset_read_payload(slot, kind, off, n, want);
    if (len < 13 || m[4] != 0x1F || m[5] != 0 || memcmp(m + 6, want, sizeof(want)) != 0) return false;
    size_t packed = len - 13;
    if (n > ORL_READ_CHUNK || packed > sizeof(raw) + sizeof(raw) / 8) return false;
    if (orl_unpack7(m + 12, packed, raw) != n + 4) return false;
    uint32_t crc = raw[n] | raw[n + 1] << 8 | raw[n + 2] << 16 | (uint32_t)raw[n + 3] << 24;
    if (orl_crc32(raw, n) != crc) return false;
    memcpy(out, raw, n);
    return true;
}

static uint8_t ir_unit(const orl_upload_t *u) { return u->a->len == ORL_IR_LONG ? 2 : (uint8_t)(u->kind - 2); }

size_t orl_upload_begin(const orl_upload_t *u, uint8_t *cmd, uint8_t *p, uint8_t *ack)
{
    size_t max = 23, n = 0;
    p[n++] = u->slot;
    if (u->kind < 2) {
        *cmd = 0x13, *ack = 0x50;
        p[n++] = (uint8_t)u->kind;
    } else {
        *cmd = 0x15, *ack = 0x55;
        p[n++] = ir_unit(u);
        if (u->a->len == ORL_IR_LONG) max = 22;
    }
    for (size_t i = 0; i < max && u->a->name[i]; i++) p[n++] = u->a->name[i] & 0x7F;
    return n;
}

static size_t prefix(const orl_upload_t *u) { return u->kind < 2 ? 0 : 4; }   // an IR starts with its scale

int orl_upload_chunks(const orl_upload_t *u) { return (int)((u->a->len + prefix(u) + CHUNK - 1) / CHUNK); }

size_t orl_upload_chunk(const orl_upload_t *u, int i, uint8_t *p)
{
    uint8_t raw[CHUNK];
    size_t pre = prefix(u), total = u->a->len + pre, off = (size_t)i * CHUNK, n = 0;
    for (; n < CHUNK && off + n < total; n++) {
        size_t at = off + n;
        raw[n] = at < pre ? u->a->scale[at] : u->data[at - pre];
    }
    p[0] = u->slot;
    return hi_lo(p, 1, off) + orl_pack7(raw, n, p + 3);
}

size_t orl_upload_commit(const orl_upload_t *u, uint8_t *cmd, uint8_t *p, uint8_t *ack, uint8_t *status_at)
{
    p[0] = u->slot | 0x40;       // silent
    if (u->kind < 2) {
        *cmd = 0x12, *ack = 0x52, *status_at = 6;
        return 1;
    }
    *cmd = 0x16, *ack = 0x56, *status_at = 7;
    p[1] = ir_unit(u);
    return 2;
}

size_t orl_clear_asset(uint8_t slot, int kind, uint8_t *cmd, uint8_t *p, uint8_t *ack)
{
    p[0] = slot;
    if (kind == 1) {
        *cmd = 0x14, *ack = 0x54;
        return 1;
    }
    if (kind != 2 && kind != 3) return 0;
    *cmd = 0x17, *ack = 0x57;
    p[1] = (uint8_t)(kind - 2);
    return 2;
}
