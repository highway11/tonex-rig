#include "rig_ctl.h"

#include <math.h>
#include <stdio.h>
#include <string.h>

#define TAPS_LEN 22                      // ORL_ST_MTAP: block, flags (1 = fixed times, 2 = the louder scale), 4 x { time hi, lo, feedback, pan, level }
#define TAP_ONE  8192                    // a tap at the block's Time
#define EQ_FLAGS 31

static uint8_t cat_of(const orl_state_t *st, int b) { return b < ORL_BLOCKS ? orl_category(b, orl_fx_c(st, b)[1]) : 0; }
static int type_of(const orl_state_t *st, int b) { return orl_sub(orl_fx_c(st, b)[1]); }
static bool four_tap(const orl_state_t *st, int b) { return cat_of(st, b) == FX_DELAY && type_of(st, b) == 6; }
static int step(int v, int n) { const int s = (v * n + 63) / 127; return s > n ? n : s; }       // a setting with n + 1 choices

// ---- an EQ's bands. web/extras.js: eqStart, setFive

static void band_start(int type, bool five, uint8_t e[32])
{
    static const uint8_t F10[10] = { 8, 21, 34, 46, 59, 72, 85, 97, 110, 123 };
    static const uint8_t F3[3] = { 33, 68, 97 }, Q3[3] = { 24, 38, 24 }, F5[5] = { 25, 46, 68, 88, 106 }, Q5[5] = { 24, 42, 42, 42, 24 };
    static const uint8_t MESA[5] = { 25, 46, 67, 86, 107 };
    for (int i = 0; i < 10; i++) e[i * 3] = F10[i], e[i * 3 + 1] = 64, e[i * 3 + 2] = 50;
    e[30] = 64;
    e[EQ_FLAGS] = EQ_VALID;
    if (type == 4) {
        for (int i = 0; i < 3; i++) e[i * 3] = F3[i], e[i * 3 + 2] = Q3[i];
        e[EQ_FLAGS] |= EQ_LOW_SHELF | EQ_HIGH_SHELF;
    } else if (type == 6 && five) {
        for (int i = 0; i < 5; i++) e[i * 3] = F5[i], e[i * 3 + 2] = Q5[i];
        e[EQ_FLAGS] |= EQ_LOW_SHELF | EQ_HIGH_SHELF | EQ_PARAM5;
    } else if (type == 7) {
        for (int i = 0; i < 5; i++) e[i * 3] = MESA[i];
    }
}

void eq_bands_start(int type, uint8_t e[32]) { band_start(type, false, e); }

void eq_bands_of(const orl_state_t *st, int b, uint8_t e[32])
{
    const uint8_t *has = orl_eq_bands(st, b);
    if (has[EQ_FLAGS] & EQ_VALID) memcpy(e, has, 32);
    else band_start(5, false, e);                        // as the web page does (spreadEqs)
}

static int bands_of(int type, const uint8_t e[32])
{
    return type == 4 ? 3 : type == 7 || (type == 6 && e[EQ_FLAGS] & EQ_PARAM5) ? 5 : 10;
}

static void set_five(uint8_t e[32], bool five)
{
    uint8_t from[32], to[32];
    band_start(6, !five, from);
    band_start(6, five, to);
    if (memcmp(e, from, 30) == 0) memcpy(e, to, 32);
    if (five) e[EQ_FLAGS] |= EQ_PARAM5;
    else e[EQ_FLAGS] &= (uint8_t)~EQ_PARAM5;
}

static void cuts_get(const orl_state_t *st, int b, uint8_t cut[3])       // low, high, slopes. Block 5's are the sound's
{
    if (b != 5) {
        orl_eq_cut(st, b, cut);
        return;
    }
    memcpy(cut, st->b + ORL_ST_EQ_CUT, 2);
    cut[2] = st->b[ORL_ST_FX_TONE + 4] >> 2 & 0x0F;
}

static void cuts_set(orl_state_t *st, int b, const uint8_t cut[3])
{
    uint8_t *flags = st->b + ORL_ST_FX_TONE + 4;
    if (b != 5) {
        orl_eq_set_cut(st, b, cut);
        return;
    }
    memcpy(st->b + ORL_ST_EQ_CUT, cut, 2);
    *flags = (uint8_t)((*flags & ~0x3C) | (cut[2] & 0x0F) << 2);
}

// ---- a 4-tap's taps. Without a unit of its own the block plays these

static const uint8_t TAPS[TAPS_LEN] = { 0x7F, 0, 16, 0, 127, 35, 123, 32, 0, 127, 92, 127, 48, 0, 127, 30, 123, 64, 0, 127, 97, 127 };

static uint8_t *unit_at(orl_state_t *st, int u) { return st->b + ORL_ST_MTAP + u * TAPS_LEN; }
static const uint8_t *unit_of(const orl_state_t *st, int b)
{
    for (int u = 0; u < 2; u++) if (unit_at((orl_state_t *)st, u)[0] == b) return unit_at((orl_state_t *)st, u);
    return TAPS;
}

static uint8_t *unit_own(orl_state_t *st, int b)         // one of its own: one that is free, or left behind by a block that is no 4-tap now
{
    for (int u = 0; u < 2; u++) if (unit_at(st, u)[0] == b) return unit_at(st, u);
    for (int u = 0; u < 2; u++) {
        uint8_t *x = unit_at(st, u);
        if (x[0] < ORL_BLOCKS && four_tap(st, x[0])) continue;
        memcpy(x, TAPS, TAPS_LEN);
        x[0] = (uint8_t)b;
        return x;
    }
    return NULL;
}

// ---- getting and setting

// The further settings, as web/extras.js has them (FURTHER). `usual`: what 0 stands for, 0 = itself. Then a choice's names.
typedef struct { uint8_t cat, type, i, usual; const char *name; const char *const *pick; } more_t;
#define ANY 255
#define PICK(...) (const char *const[]){ __VA_ARGS__, NULL }
static const more_t MORE[] = {
    { 1, 2, 0, 0, "Max cut", NULL },
    { FX_MOD2, 3, 0, 64, "Shape", NULL }, { FX_MOD2, 4, 0, 64, "Shape", NULL }, { FX_MOD2, 6, 0, 64, "Attack", NULL },
    { FX_PITCH, 6, 0, 0, "Voice 2", PICK("Off", "-6th", "-5th", "-4th", "-3rd", "+3rd", "+4th", "+5th", "+6th") },
    { FX_PITCH, 6, 1, 64, "Balance", NULL }, { FX_PITCH, 6, 2, 0, "Spread", NULL },
    { FX_DELAY, ORL_SUB_TWIN, 1, 45, "Speed", NULL }, { FX_DELAY, ORL_SUB_TWIN, 2, 39, "Satur.", NULL },
    { FX_DELAY, ORL_SUB_TWIN, 3, 0, "Spacing", PICK("3/4", "2/3", "1/2", "Golden") },
    { FX_REVERB, 2, 0, 0, "Modul.", NULL }, { FX_REVERB, 5, 0, 0, "Modul.", NULL }, { FX_REVERB, 6, 0, 0, "Modul.", NULL }, { FX_REVERB, 7, 0, 0, "Modul.", NULL },
    // The Pickup: first the one that is played, then what it becomes, which the pedal counts on from the Soapbar
    { FX_ACOUSTIC, ORL_SUB_PICKUP, 0, 0, "Yours", PICK("S-Type", "Hot S-Type", "T-Type", "JM-Type", "Stacked SC", "Soapbar", "Hot Soapbar", "Vintage HB",
        "Modern HB", "Hot HB", "Ceramic HB", "Active HB", "FT-Type HB", "Mini HB", "FB-Type HB", "WR-Type HB") },
    { FX_ACOUSTIC, ORL_SUB_PICKUP, 1, 0, "Becomes", PICK("Soapbar", "Hot Soapbar", "Vintage HB", "Modern HB", "Hot HB", "Ceramic HB", "Active HB",
        "FT-Type HB", "Mini HB", "FB-Type HB", "WR-Type HB", "S-Type", "Hot S-Type", "T-Type", "JM-Type", "Stacked SC") },
    { FX_ACOUSTIC, ANY, 0, 64, "Chamber", NULL }, { FX_ACOUSTIC, ANY, 1, 64, "Attack", NULL },
    { FX_FREEZE, 2, 0, 0, "Curve", PICK("Violin", "Straight", "S-curve") },
    { FX_FREEZE, 3, 0, 0, "Grab", PICK("Every attack", "Always, slipping", "While held") },
    { FX_BOOST, 3, 0, 0, "Jitter", NULL },
    { FX_BOOST, 4, 0, 0, "Hiss", NULL }, { FX_BOOST, 4, 1, 0, "Tape", PICK("Studio", "Warm cassette", "Worn VHS") },
    { FX_BOOST, 5, 0, 0, "Sags", PICK("Voltage", "Filter", "Fuzz and gate") }, { FX_BOOST, 5, 1, 77, "Collapse", NULL },
    { FX_EXT, 1, 0, 64, "Bigness", NULL }, { FX_EXT, 2, 0, 0, "Voicing", PICK("Neon", "Rockstar Hall") },
    { FX_EXT, 3, 0, 64, "Interval", NULL }, { FX_EXT, 3, 1, 0, "Degrade", NULL }, { FX_EXT, 4, 0, 0, "Pre-dly", NULL },
    { FX_EXT, 5, 0, 0, "Chord", PICK("Fifths", "Major", "Minor", "Sus4", "Octaves", "Whole", "Sitar") },
    { FX_EXT, 5, 1, 0, "Key", PICK("C", "C#", "D", "D#", "E", "F", "F#", "G", "G#", "A", "A#", "B") },       // the Sitar's
    { FX_EXT, 6, 0, 0, "Loop", PICK("Warm tape", "Hollow", "Chaos") },
};
static const char *const SYNC[] = { "Free", "1/4", "1/8 dot", "1/8", "1/8 trip", "1/2", "1/16", NULL };
static const char *const SHIMMER[] = { "+1 oct", "+5th", "Both", "-1 oct", NULL }, *const OFF_ON[] = { "Off", "On", NULL }, *const KEY[] = { "The chain", "The guitar", NULL };
static const char *const SLOPE[] = { "6 dB", "12 dB", "18 dB", "24 dB", NULL }, *const SHELF[] = { "Bell", "Shelf", NULL }, *const BANDS[] = { "10", "5", NULL };
static const char *const PHASE[] = { "Normal", "Reversed", NULL };

// The String Resonator with its chord at Sitar: another effect with other knobs. A test build of the pedal firmware has it.
#define SITAR 6
static const char *const SITAR_KNOBS[4] = { "Buzz", "Strings", "Tone", "Mix" };
static const uint8_t SITAR_START[4] = { 64, 0, 64, 127 };
static bool resonator(const orl_state_t *st, int b) { return cat_of(st, b) == FX_EXT && type_of(st, b) == 5; }
static bool sitar(const orl_state_t *st, int b) { return resonator(st, b) && st->b[ORL_ST_EXT_P + b * 4] == SITAR; }

static const more_t *more_of(const orl_state_t *st, int b, int i)
{
    const uint8_t cat = cat_of(st, b);
    if (!cat) return NULL;
    const int type = type_of(st, b);
    if (i == 1 && resonator(st, b) && !sitar(st, b)) return NULL;
    for (size_t k = 0; k < sizeof(MORE) / sizeof(MORE[0]); k++) {
        if (MORE[k].cat == cat && (MORE[k].type == ANY || MORE[k].type == type) && MORE[k].i == i) return &MORE[k];
    }
    return NULL;
}

static const char *const *picks(const orl_state_t *st, int b, int field)         // a choice's names
{
    if (field >= TWEAK_EXT && field < TWEAK_VOL) {
        const more_t *m = more_of(st, b, field - TWEAK_EXT);
        return m ? m->pick : NULL;
    }
    switch (field) {
    case TWEAK_DIV: return SYNC;
    case TWEAK_SHIMMER: return SHIMMER;
    case TWEAK_KILL_DRY: case TWEAK_FINE_MIX: case TWEAK_UNITY: return OFF_ON;
    case TWEAK_GATE_KEY: return KEY;
    case TWEAK_SLOPE_LOW: case TWEAK_SLOPE_HIGH: return SLOPE;
    case TWEAK_SHELF_LOW: case TWEAK_SHELF_HIGH: return SHELF;
    case TWEAK_FIVE: return BANDS;
    case TWEAK_MIXER + 7: return PHASE;
    default: return NULL;
    }
}

static bool has(const orl_state_t *st, int b, int field)
{
    if (b == TWEAK_MIX) return field >= TWEAK_MIXER + 2 && field < TWEAK_MIXER + 9 && st->b[ORL_ST_SPLIT];
    if (b < 0 || b > TWEAK_MIX || field < 0) return false;
    const uint8_t cat = cat_of(st, b);
    if (field < TWEAK_EXT) return true;
    if (!cat) return false;                              // an amp or cab
    if (field < TWEAK_VOL) return more_of(st, b, field - TWEAK_EXT) != NULL;
    const bool eq = cat == FX_EQ, bands = orl_band_eq(st, b), wet = cat == FX_DELAY || cat == FX_REVERB;
    switch (field) {
    case TWEAK_VOL: return true;
    case TWEAK_DIV: return cat == FX_DELAY || (cat == FX_MOD1 && type_of(st, b) < 5) || cat == FX_MOD2 || (cat == FX_EXT && type_of(st, b) == 3);
    case TWEAK_LOW: case TWEAK_HIGH: return wet;
    case TWEAK_DUCK: case TWEAK_KILL_DRY: return cat == FX_DELAY;
    case TWEAK_SHIMMER: return cat == FX_REVERB && type_of(st, b) == 7;
    case TWEAK_MOTION: return cat == FX_FREEZE && type_of(st, b) < 2;
    case TWEAK_FINE_MIX: return wet || (cat == FX_EXT && type_of(st, b) >= 1 && type_of(st, b) <= 4);
    case TWEAK_UNITY: return cat == FX_DRIVE || (cat == FX_BOOST && type_of(st, b) < 3);
    case TWEAK_GATE_KEY: return cat == 1;
    case TWEAK_CUT_LOW: case TWEAK_CUT_HIGH: case TWEAK_SLOPE_LOW: case TWEAK_SLOPE_HIGH: return eq;
    case TWEAK_SHELF_LOW: case TWEAK_SHELF_HIGH: return bands && (type_of(st, b) == 4 || type_of(st, b) == 6);
    case TWEAK_FIVE: return bands && type_of(st, b) == 6;
    }
    if (four_tap(st, b)) return (field > TWEAK_OWN && field < TWEAK_OWN + TAPS_LEN) || (field >= TWEAK_TAP_TIME && field < TWEAK_TAP_TIME + 4);
    return (bands || orl_is_dyneq(st, b)) && field >= TWEAK_OWN && field < TWEAK_OWN + 32;
}

uint8_t ctl_get(const orl_state_t *st, int b, int field)
{
    if (!has(st, b, field)) return 0;
    if (b == TWEAK_MIX) return field == TWEAK_MIXER + 7 ? st->b[ORL_ST_SPLIT + 7] & 1 : st->b[ORL_ST_SPLIT + field - TWEAK_MIXER];
    if (field < TWEAK_EXT) return orl_fx_c(st, b)[field == TWEAK_ON ? 0 : 1 + field];
    const uint8_t *tone = st->b + ORL_ST_FX_TONE;
    const int cat = cat_of(st, b), wet = cat == FX_REVERB ? 2 : 0;
    uint8_t e[32], cut[3], v;
    if (field < TWEAK_VOL) {
        v = st->b[ORL_ST_EXT_P + b * 4 + field - TWEAK_EXT];
        return v ? v : more_of(st, b, field - TWEAK_EXT)->usual;
    }
    switch (field) {
    case TWEAK_VOL: v = st->b[ORL_ST_OUT_VOL + b]; return v ? v : 64;
    case TWEAK_DIV: return st->b[ORL_ST_TEMPO_DIV + b] < TONE_DIVS ? st->b[ORL_ST_TEMPO_DIV + b] : 0;
    case TWEAK_LOW: return tone[wet];
    case TWEAK_HIGH: return tone[wet + 1];
    case TWEAK_DUCK: return st->b[ORL_ST_DUCK];
    case TWEAK_SHIMMER: return st->b[ORL_ST_REV_EXT] & 3;
    case TWEAK_MOTION: v = st->b[ORL_ST_MOTION]; return v ? v : 33;
    case TWEAK_KILL_DRY: return tone[4] & 1;
    case TWEAK_GATE_KEY: return tone[4] >> 1 & 1;
    case TWEAK_FINE_MIX: return (st->b[ORL_ST_FXX] & ORL_FXX_LOG_MIX) != 0;
    case TWEAK_UNITY: return (st->b[ORL_ST_FXX] & ORL_FXX_UNITY) != 0;
    case TWEAK_CUT_LOW: case TWEAK_CUT_HIGH: cuts_get(st, b, cut); return cut[field - TWEAK_CUT_LOW];
    case TWEAK_SLOPE_LOW: case TWEAK_SLOPE_HIGH:
        cuts_get(st, b, cut);
        v = cut[2] >> (field == TWEAK_SLOPE_LOW ? 0 : 2) & 3;
        return v < 2 ? v ^ 1 : v;                        // the pedal's 0 is 12 dB and its 1 is 6
    }
    if (field >= TWEAK_TAP_TIME) {
        const uint8_t *u = unit_of(st, b), *t = u + 2 + (field - TWEAK_TAP_TIME) * 5;
        const int time = t[0] << 7 | t[1], x = u[1] & 1 ? (time * 127 + 8191) / 16383 : (time * 48 + TAP_ONE / 2) / TAP_ONE;
        return (uint8_t)(x > 127 ? 127 : x);
    }
    if (four_tap(st, b)) return unit_of(st, b)[field - TWEAK_OWN];
    if (orl_is_dyneq(st, b)) return orl_dyneq(st, b)[field - TWEAK_OWN];
    eq_bands_of(st, b, e);
    if (field == TWEAK_SHELF_LOW || field == TWEAK_SHELF_HIGH) return (e[EQ_FLAGS] & (field == TWEAK_SHELF_LOW ? EQ_LOW_SHELF : EQ_HIGH_SHELF)) != 0;
    return field == TWEAK_FIVE ? (e[EQ_FLAGS] & EQ_PARAM5) != 0 : e[field - TWEAK_OWN];
}

uint8_t ctl_low(const orl_state_t *st, int b, int field)
{
    if (field >= TWEAK_EXT && field < TWEAK_VOL) {
        const more_t *m = more_of(st, b, field - TWEAK_EXT);
        return m && m->usual;
    }
    return field == TWEAK_VOL || field == TWEAK_MOTION;
}

bool ctl_sweeps(const orl_state_t *st, int b, int field)
{
    if (!has(st, b, field) || field == TWEAK_ON || picks(st, b, field)) return false;
    if (b == TWEAK_MIX) return field != TWEAK_MIXER + 2 || st->b[ORL_ST_SPLIT + 1];
    const uint8_t cat = cat_of(st, b);
    const bool taps = four_tap(st, b);
    if (field < TWEAK_EXT) {
        const uint8_t names = b == 3 || b == 4 ? FX_AMP : b >= 12 ? FX_CAB : cat, model = cat ? (uint8_t)type_of(st, b) : orl_fx_c(st, b)[1];
        if (field == TWEAK_P0 && (taps || (has(st, b, TWEAK_DIV) && ctl_get(st, b, TWEAK_DIV)))) return false;
        return fx_param_name(names, model, field - TWEAK_P0) != NULL;
    }
    // The Harmonizer's balance and spread are those of its second voice
    if (field == TWEAK_EXT + 1 || field == TWEAK_EXT + 2) return cat != FX_PITCH || type_of(st, b) != 6 || st->b[ORL_ST_EXT_P + b * 4];
    if (field < TWEAK_OWN) return true;
    const int i = field - TWEAK_OWN;
    if (taps) return field < TWEAK_TAP_TIME && i >= 2 && (i - 2) % 5 >= 2;       // not its flags and times
    if (orl_is_dyneq(st, b)) return i % 8 != 7;
    uint8_t e[32];
    eq_bands_of(st, b, e);
    const int type = type_of(st, b);
    return i == 30 || (i / 3 < bands_of(type, e) && (i % 3 == 1 || type == 4 || type == 6 || (type == 7 && e[EQ_FLAGS] & EQ_PARAM5)));
}

const char *ctl_exp_name(uint8_t model, int i)
{
    const uint8_t cat = orl_category(0, model);
    const int type = orl_sub(model);
    if (i < 4) return fx_param_name(cat, (uint8_t)type, i);
    if (i == TWEAK_VOL - TWEAK_P0) return "Output";
    for (size_t k = 0; k < sizeof(MORE) / sizeof(MORE[0]); k++) {
        if (MORE[k].cat == cat && (MORE[k].type == ANY || MORE[k].type == type) && MORE[k].i == i - 4) return MORE[k].pick ? NULL : MORE[k].name;
    }
    return NULL;
}

static void bit(uint8_t *b, uint8_t mask, bool on) { *b = (uint8_t)(on ? *b | mask : *b & ~mask); }

bool ctl_set(orl_state_t *st, int b, int field, uint8_t v)
{
    if (!has(st, b, field) || v > 127) return false;
    const char *const *p = picks(st, b, field);
    for (int n = 0; p && n <= v; n++) if (!p[n]) return false;
    if (b == TWEAK_MIX) {
        if (field == TWEAK_MIXER + 7) bit(st->b + ORL_ST_SPLIT + 7, 1, v);
        else st->b[ORL_ST_SPLIT + field - TWEAK_MIXER] = v;
        return true;
    }
    if (field < TWEAK_EXT) {
        orl_fx(st, b)[field == TWEAK_ON ? 0 : 1 + field] = field == TWEAK_ON ? v != 0 : v;
        return true;
    }
    uint8_t *tone = st->b + ORL_ST_FX_TONE, e[32], cut[3];
    const int cat = cat_of(st, b), wet = cat == FX_REVERB ? 2 : 0;
    if (field < TWEAK_VOL) {
        const bool was = sitar(st, b);
        st->b[ORL_ST_EXT_P + b * 4 + field - TWEAK_EXT] = v;
        if (sitar(st, b) != was) for (int i = 0; i < 4; i++) orl_fx(st, b)[2 + i] = was ? fx_param_start(cat, 5, i) : SITAR_START[i];
        return true;
    }
    switch (field) {
    case TWEAK_VOL: st->b[ORL_ST_OUT_VOL + b] = v == 64 ? 0 : v; return true;
    case TWEAK_DIV: st->b[ORL_ST_TEMPO_DIV + b] = v; return true;
    case TWEAK_LOW: tone[wet] = v; return true;
    case TWEAK_HIGH: tone[wet + 1] = v; return true;
    case TWEAK_DUCK: st->b[ORL_ST_DUCK] = v; return true;
    case TWEAK_SHIMMER: st->b[ORL_ST_REV_EXT] = (uint8_t)((st->b[ORL_ST_REV_EXT] & ~3) | v); return true;
    case TWEAK_MOTION: st->b[ORL_ST_MOTION] = v; return true;
    case TWEAK_KILL_DRY: bit(&tone[4], 1, v); return true;
    case TWEAK_GATE_KEY: bit(&tone[4], 2, v); return true;
    case TWEAK_FINE_MIX: bit(st->b + ORL_ST_FXX, ORL_FXX_LOG_MIX, v); return true;
    case TWEAK_UNITY: bit(st->b + ORL_ST_FXX, ORL_FXX_UNITY, v); return true;
    case TWEAK_CUT_LOW: case TWEAK_CUT_HIGH: case TWEAK_SLOPE_LOW: case TWEAK_SLOPE_HIGH:
        cuts_get(st, b, cut);
        if (field < TWEAK_SLOPE_LOW) {
            cut[field - TWEAK_CUT_LOW] = v;
        } else {
            const int at = field == TWEAK_SLOPE_LOW ? 0 : 2;
            cut[2] = (uint8_t)((cut[2] & ~(3 << at)) | (v < 2 ? v ^ 1 : v) << at);
        }
        cuts_set(st, b, cut);
        return true;
    }
    if (four_tap(st, b)) {
        uint8_t *u = unit_own(st, b);
        if (!u) return false;
        if (field >= TWEAK_TAP_TIME) {
            const int time = u[1] & 1 ? (v * 16383 + 63) / 127 : v * TAP_ONE / 48;
            uint8_t *t = u + 2 + (field - TWEAK_TAP_TIME) * 5;
            t[0] = (uint8_t)((time > 16383 ? 16383 : time) >> 7);
            t[1] = (uint8_t)((time > 16383 ? 16383 : time) & 127);
        } else {
            u[field - TWEAK_OWN] = v;
        }
        return true;
    }
    if (orl_is_dyneq(st, b)) {
        memcpy(e, orl_dyneq(st, b), ORL_DYNEQ_LEN);
        e[field - TWEAK_OWN] = v;
        orl_dyneq_set(st, b, e);
        return true;
    }
    eq_bands_of(st, b, e);
    if (field == TWEAK_FIVE) set_five(e, v);
    else if (field == TWEAK_SHELF_LOW || field == TWEAK_SHELF_HIGH) bit(&e[EQ_FLAGS], field == TWEAK_SHELF_LOW ? EQ_LOW_SHELF : EQ_HIGH_SHELF, v);
    else e[field - TWEAK_OWN] = v;
    orl_eq_set_bands(st, b, e);
    return true;
}

// ---- the list

typedef struct { const orl_state_t *st; int b, n; ctl_t *out; } list_t;

static ctl_t *add(list_t *l, int field, int page, const char *name)
{
    static ctl_t none;
    if (l->n == CTL_MAX) return &none;
    ctl_t *c = &l->out[l->n++];
    memset(c, 0, sizeof(*c));
    c->field = (uint8_t)field;
    c->page = (uint8_t)page;
    snprintf(c->name, sizeof(c->name), "%s", name);
    const char *const *p = picks(l->st, l->b, field);
    c->lo = ctl_low(l->st, l->b, field);
    while (p && p[c->n]) c->n++;
    return c;
}

static void short_hz(float f, char *out, size_t max)
{
    if (f < 1000) snprintf(out, max, "%d", (int)(f + 0.5f));
    else if (f < 9950) snprintf(out, max, "%.1fk", (double)(f / 1000));
    else snprintf(out, max, "%dk", (int)(f / 1000 + 0.5f));
}

const char *ctl_page_name(const orl_state_t *st, int b, int page)
{
    static const char *const EQ[] = { "Gain", "Frequency", "Width", "Cuts, level" }, *const TAPS_PAGE[] = { "Delay", "Taps", "Pan, feedback", "Cuts" };
    if (b < ORL_BLOCKS && orl_band_eq(st, b)) return EQ[page & 3];
    if (b < ORL_BLOCKS && four_tap(st, b)) return TAPS_PAGE[page & 3];
    return !page ? "Settings" : cat_of(st, b) == FX_DELAY ? "Cuts, ducking" : "Cuts";
}

int ctl_list(const orl_state_t *st, int b, bool more, ctl_t out[CTL_MAX])
{
    list_t l = { st, b, 0, out };
    char name[12];
    if (b == TWEAK_MIX) {
        if (!st->b[ORL_ST_SPLIT]) return 0;
        add(&l, TWEAK_BLEND, 0, "Blend")->mid = true;
        add(&l, TWEAK_MIXER + 3, 0, "Level A");
        add(&l, TWEAK_MIXER + 4, 0, "Level B");
        add(&l, TWEAK_MIXER + 5, 0, "Pan A")->mid = true;
        add(&l, TWEAK_MIXER + 6, 0, "Pan B")->mid = true;
        add(&l, TWEAK_MIXER + 7, 0, "Phase B");
        if (st->b[ORL_ST_SPLIT + 1]) add(&l, TWEAK_MIXER + 2, 0, "Split at");
        return l.n;
    }
    const uint8_t cat = cat_of(st, b);
    const int type = cat ? type_of(st, b) : 0;
    const uint8_t names = b == 3 || b == 4 ? FX_AMP : b >= 12 ? FX_CAB : cat, model = cat ? (uint8_t)type : orl_fx_c(st, b)[1];
    const bool taps = four_tap(st, b);
    for (int i = 0; i < 4; i++) {
        const char *of = cat && sitar(st, b) ? SITAR_KNOBS[i] : fx_param_name(names, model, i);
        if (of) add(&l, TWEAK_P0 + i, 0, of);
    }
    if (!cat) return l.n;
    if (orl_band_eq(st, b)) {
        uint8_t e[32];
        eq_bands_of(st, b, e);
        const int n = bands_of(type, e);
        const bool param = type == 4 || type == 6;
        for (int page = 0; page < (param ? 3 : 1); page++) {
            for (int i = 0; i < n; i++) {
                static const uint16_t ISO[10] = { 31, 62, 125, 250, 500, 1000, 2000, 4000, 8000, 16000 }, MESA[5] = { 80, 240, 750, 2200, 6600 };
                if (page == 1) snprintf(name, sizeof(name), "Band %d", i + 1);
                else short_hz(param ? master_band_hz(e[i * 3]) : type == 7 ? MESA[i] : ISO[i], name, sizeof(name));
                add(&l, TWEAK_OWN + i * 3 + (page == 0 ? 1 : page == 1 ? 0 : 2), page, name)->mid = page == 0;
            }
        }
        add(&l, TWEAK_OWN + 30, 0, "Level")->mid = true;
        if (type == 6) add(&l, TWEAK_FIVE, 3, "Bands");
        if (param) add(&l, TWEAK_SHELF_LOW, 3, "First"), add(&l, TWEAK_SHELF_HIGH, 3, "Last");
    }
    const int after = cat == FX_EQ && orl_band_eq(st, b) ? 3 : taps ? 3 : 0, far = after ? after : 1;
    for (int i = 0; i < 4 && more; i++) {
        const more_t *m = more_of(st, b, i);
        if (m) add(&l, TWEAK_EXT + i, 0, m->name);
    }
    if (has(st, b, TWEAK_SHIMMER)) add(&l, TWEAK_SHIMMER, 0, "Interval");
    if (has(st, b, TWEAK_MOTION)) add(&l, TWEAK_MOTION, 0, "Motion");
    if (has(st, b, TWEAK_DIV)) add(&l, TWEAK_DIV, 0, "Sync");
    if (has(st, b, TWEAK_GATE_KEY)) add(&l, TWEAK_GATE_KEY, 0, "Hears");
    if (more) add(&l, TWEAK_VOL, cat == FX_EQ ? after : 0, "Output")->mid = true;
    if (taps) {
        static const struct { uint8_t at, page; const char *name; } T[] = { { 4, 1, "Level" }, { 0, 1, "Time" }, { 3, 2, "Pan" }, { 2, 2, "Fdbk" } };
        for (int k = 0; k < 4; k++) {
            for (int i = 0; i < 4; i++) {
                snprintf(name, sizeof(name), "%s %d", T[k].name, i + 1);
                add(&l, T[k].at ? TWEAK_OWN + 2 + i * 5 + T[k].at : TWEAK_TAP_TIME + i, T[k].page, name)->mid = T[k].at == 3;
            }
        }
    }
    if (cat == FX_EQ) {
        add(&l, TWEAK_CUT_LOW, after, "Low cut");
        add(&l, TWEAK_SLOPE_LOW, after, "Slope");
        add(&l, TWEAK_CUT_HIGH, after, "High cut");
        add(&l, TWEAK_SLOPE_HIGH, after, "Slope");
    }
    if (has(st, b, TWEAK_LOW)) add(&l, TWEAK_LOW, far, "Low cut"), add(&l, TWEAK_HIGH, far, "High cut");
    if (has(st, b, TWEAK_DUCK)) add(&l, TWEAK_DUCK, far, "Ducking");
    if (has(st, b, TWEAK_KILL_DRY)) add(&l, TWEAK_KILL_DRY, far, "Kill dry")->shared = true;
    if (more && has(st, b, TWEAK_FINE_MIX)) add(&l, TWEAK_FINE_MIX, far, "Fine mix")->shared = true;
    if (more && has(st, b, TWEAK_UNITY)) add(&l, TWEAK_UNITY, far, "Unity")->shared = true;
    return l.n;
}

// ---- what a value says. web/editor.js: meaningOf, and extras.js

static int percent(int v) { return (v * 100 + 63) / 127; }

static void hz(float f, char *o, size_t n)
{
    if (f < 1000) snprintf(o, n, "%d Hz", (int)(f + 0.5f));
    else snprintf(o, n, f < 9950 ? "%.1f kHz" : "%.0f kHz", (double)(f / 1000));
}

static void ms(float t, char *o, size_t n)
{
    if (t < 1000) snprintf(o, n, "%d ms", (int)(t + 0.5f));
    else snprintf(o, n, "%.2f s", (double)(t / 1000));
}

static void db(float d, char *o, size_t n) { snprintf(o, n, "%s%.1f dB", d >= 0.05f ? "+" : "", fabsf(d) < 0.05f ? 0.0 : (double)d); }

static void pan(int v, char *o, size_t n)
{
    if (v == 64) snprintf(o, n, "Centre");
    else snprintf(o, n, "%s %d%%", v < 64 ? "L" : "R", v < 64 ? (int)((64 - v) / 0.64f + 0.5f) : (int)((v - 64) / 0.63f + 0.5f));
}

static float delay_ms(int type, int v)                   // fx_curves.h
{
    const float t = v / 127.0f;
    return type == 5 ? 35 + t * 115 : 20 + (type == 7 ? 980 : 1980) * (0.2f * t + 0.8f * t * t);
}

// What the pedal makes of a knob, as OpenRig's own app says it (views/tonex.rs, tonex_comp.rs)

static void fine_ms(float t, char *o, size_t n)
{
    if (t < 10) snprintf(o, n, "%.1f ms", (double)t);
    else ms(t, o, n);
}

static float ratio(float from, float to, float t) { return from * powf(to / from, t); }

static float twelve(int v) { return (v - 64) * (v < 64 ? 12 / 64.0f : 12 / 63.0f); }     // dB, 0 in the middle

static bool gate_text(int type, int i, int v, char *o, size_t n)
{
    const float t = v / 127.0f, r = v / 126.0f;
    if (i == 0) snprintf(o, n, "%.0f dB", (double)(-80 + 60 * t));
    else if (type == 2 && i == 1 && v == 127) snprintf(o, n, "Limiter");
    else if (type == 2 && i == 1) snprintf(o, n, "%.1f:1", (double)(1.5f + 18.5f * r * r));
    else if (type == 2 && i == 2) snprintf(o, n, "%.1f dB", (double)(20 * t));
    else if (type == 2) fine_ms(exp2f(6.90689f * t), o, n);
    else if (i == 1) ms(20 + 480 * t, o, n);
    else if (i == 2) ms(148 * t, o, n);
    else if (v) return false;
    else snprintf(o, n, "Mute");
    return true;
}

static bool comp_text(int type, int i, int v, char *o, size_t n)
{
    static const char *const FET[] = { "4:1", "8:1", "12:1", "20:1", "All" };
    static const uint8_t DRIVE[8] = { 30, 0, 30, 30, 30, 36, 36, 24 };
    const float t = v / 127.0f;
    if (i == 3) {
        db((v - 64) * (type == 1 ? 12 : 15) / 63.0f, o, n);
        return true;
    }
    if (i == 0 && type != 1) {
        snprintf(o, n, "+%.0f dB", (double)(DRIVE[type & 7] * t));
        return true;
    }
    switch (type << 4 | i) {
    case 0x01: fine_ms(2000 * powf(0.15f, t), o, n); return true;
    case 0x10: snprintf(o, n, "%.0f dB", (double)(-10 - 40 * t)); return true;
    case 0x11:
        if (v == 127) snprintf(o, n, "Limiter");
        else snprintf(o, n, "%.1f:1", (double)(1.5f + 18.5f * t * t));
        return true;
    case 0x12: fine_ms(ratio(0.3f, 60, t), o, n); return true;
    case 0x21: case 0x31: fine_ms(ratio(1, 25, t), o, n); return true;
    case 0x22: case 0x32:
        if (v) hz(type == 2 ? ratio(4500, 12000, t) : ratio(6000, 14000, t), o, n);
        else snprintf(o, n, "Stock");
        return true;
    case 0x42: db((v - 64) * 8 / 63.0f, o, n); return true;
    case 0x51: fine_ms(ratio(0.5f, 40, t), o, n); return true;
    case 0x52: db((v - 64) * 10 / 63.0f, o, n); return true;
    case 0x61: snprintf(o, n, "%s", FET[v * 5 / 128]); return true;
    case 0x62: fine_ms(ratio(50, 1100, t), o, n); return true;
    case 0x71: hz(ratio(2500, 10000, t), o, n); return true;
    }
    return false;
}

static void curve_db(int v, bool steep, char *o, size_t n)       // fx.c: eq_curve, and the amps' input (steep)
{
    const float t = v / 127.0f, up = (t - 0.5f) * 2;
    if (v == 64) snprintf(o, n, "0.0 dB");
    else db(20 * log10f(t <= 0.5f ? 0.25f + 1.5f * t : 1 + (steep ? 3 * up * up : 1.5f * up)), o, n);
}

static void amp_text(int block, int model, int i, int v, char *o, size_t n)      // the percentage is there already
{
    const float t = v / 127.0f;
    if (block >= 12) {                                   // a cab
        if (i == 2) db(twelve(v), o, n);
        else if (i == 3) snprintf(o, n, "%.2f ms", (double)(5 * t));
        else if (i == 0 ? v <= 1 : v >= 126) snprintf(o, n, "Off");
        else hz(i ? 2000 * powf(9, t) : 20 * powf(15, t), o, n);
    } else if (model) {                                  // built in
        if (i == 2) db((v - 64) * 6 / 64.0f, o, n);
        else if (i == 3) db(twelve(v), o, n);
    } else if (i == 0) {
        curve_db(v, true, o, n);
    } else if (i == 1) {
        if (v) db(20 * log10f(v / 64.0f), o, n);
        else snprintf(o, n, "Mute");
    } else if (i == 3) {
        snprintf(o, n, "%.2f ms", (double)(v <= 80 ? v * 5 / 80.0f : 5 + (v - 80) * 35 / 47.0f));
    }
}

static float unit(int v) { return v <= 64 ? v / 128.0f : 0.5f + (v - 64) / 126.0f; }      // fx_v16.c: 64 is the exact middle

static bool param_text(uint8_t cat, int type, int i, int v, char *o, size_t n)   // false: a percentage
{
    static const char *const NOTE[] = { "C", "C#", "D", "Eb", "E", "F", "F#", "G", "Ab", "A", "Bb", "B" };
    static const char *const SCALE[] = { "Major", "Minor", "Harm min", "Dorian", "Mixolyd", "Penta" };
    static const char *const HARMONY[] = { "-6th", "-5th", "-4th", "-3rd", "+3rd", "+4th", "+5th", "+6th" };
    static const char *const FLIP[] = { "None", "Left", "Right", "Both" };
    static const char *const DROP[] = { "Std", "-1 (Eb)", "-2 (D)", "-3 (C#)", "-4 (C)", "-5 (B)", "-6 (Bb)", "-7 (A)", "-8 st", "-9 st", "-10 st", "-11 st", "-1 oct" };
    const float t = v / 127.0f;
    const int at = cat << 8 | type << 4 | i;
    if (cat == 1) return gate_text(type, i, v, o, n);
    if (cat == FX_COMP) return comp_text(type, i, v, o, n);
    if (cat == FX_EQ) {
        if (i < 3) curve_db(v, false, o, n);
        else db(20 * log10f(0.5f + 1.5f * t), o, n);
        return true;
    }
    if (cat == FX_FEEDBACK && i < 3) {
        if (i == 0) snprintf(o, n, "%.0f%%", (double)(160 * t * t));
        else if (i == 1) ms(100 * exp2f(5 * t), o, n);
        else snprintf(o, n, "%.0f dB", (double)(-12 - 48 * t));
        return true;
    }
    if (cat == FX_FREEZE && type < 2 && i < 3) {
        if (i == 0) snprintf(o, n, "%.0f%%", (double)(150 * t));
        else fine_ms(i == 1 ? 5 * exp2f(8.2288f * t) : 20 * exp2f(7.2288f * t), o, n);
        return true;
    }
    if (cat == FX_ACOUSTIC && type == ORL_SUB_PICKUP && (i == 1 || i == 2)) {
        db(i == 1 ? (v - 64) * 6.0f / 64 : twelve(v), o, n);
        return true;
    }
    if (cat == FX_ACOUSTIC && i == 1 && v != 64) {
        snprintf(o, n, "%s %d%%", v < 64 ? "Dark" : "Bright", v < 64 ? (int)((64 - v) / 0.64f + 0.5f) : (int)((v - 64) / 0.63f + 0.5f));
        return true;
    }
    if (cat == FX_ACOUSTIC && i == 1) {
        snprintf(o, n, "Centre");
        return true;
    }
    if (cat == FX_ACOUSTIC && i == 3) {
        db(twelve(v), o, n);
        return true;
    }
    #define AT(c, s, k) ((c) << 8 | (s) << 4 | (k))
    switch (at) {
    case AT(FX_MOD2, 6, 0): snprintf(o, n, "%.1f Hz", (double)(0.5f + 11.5f * t)); return true;
    case AT(FX_MOD2, 6, 3): snprintf(o, n, "P%d", step(v, 15) + 1); return true;
    case AT(FX_PITCH, 3, 0): snprintf(o, n, "%d cent", (int)(5.5f + 30 * t)); return true;
    case AT(FX_PITCH, 4, 0): snprintf(o, n, "%+.1f st", (double)((v - 64) * 12.0f / (v < 64 ? 64 : 63))); return true;
    case AT(FX_PITCH, 5, 0): snprintf(o, n, "%s", DROP[step(v, 12)]); return true;
    case AT(FX_PITCH, 6, 0): snprintf(o, n, "%s", NOTE[step(v, 11)]); return true;
    case AT(FX_PITCH, 6, 1): snprintf(o, n, "%s", SCALE[step(v, 5)]); return true;
    case AT(FX_PITCH, 6, 2): snprintf(o, n, "%s", HARMONY[step(v, 7)]); return true;
    case AT(FX_PITCH, 7, 0): {
        const int st = (int)((v * 48 + 63.5f) / 127) - 24;
        if (st && st % 12 == 0) snprintf(o, n, "%+d oct", st / 12);
        else snprintf(o, n, "%+d st", st);
        return true;
    }
    case AT(FX_PITCH, 7, 1): case AT(FX_PITCH, 7, 2): ms(5 + 1995 * t * t, o, n); return true;
    case AT(FX_FREEZE, 2, 1): ms(20 * exp2f(6.643856f * t), o, n); return true;
    case AT(FX_FREEZE, 3, 0): ms(15 * exp2f(6.058894f * t), o, n); return true;
    case AT(FX_FREEZE, 3, 1): snprintf(o, n, "%+.1f st", (double)(-12 + 24 * t)); return true;
    case AT(FX_FILTER, 4, 0): snprintf(o, n, "%.1f Hz", (double)(0.25f + 7.5f * t)); return true;
    case AT(FX_BOOST, 0, 0): db(20 * log10f(1 + 9 * t * t), o, n); return true;
    case AT(FX_BOOST, 0, 1): case AT(FX_BOOST, 0, 3): db((v - 64) * 15 / 63.0f, o, n); return true;
    case AT(FX_EXT, 0, 1): case AT(FX_EXT, 0, 2): db(twelve(v), o, n); return true;      // the Dynamic EQ
    case AT(FX_BOOST, 3, 0): snprintf(o, n, "%d bits", step(v, 14) > 14 ? 2 : 16 - step(v, 14)); return true;
    case AT(FX_BOOST, 3, 1): hz(48000 * exp2f(-6.321928f * t), o, n); return true;
    case AT(FX_BOOST, 3, 3): hz(600 * exp2f(4.736966f * t), o, n); return true;
    case AT(FX_BOOST, 5, 2): ms(10 * exp2f(6.321928f * t), o, n); return true;
    case AT(FX_EXT, 3, 0): ms(20 + 1480 * t * t, o, n); return true;
    case AT(FX_EXT, 3, 1): snprintf(o, n, "%d%%", v * 95 / 127); return true;
    case AT(FX_EXT, 3, 2): snprintf(o, n, v <= 42 ? "Crush" : v <= 84 ? "Pitch" : "Stutter"); return true;
    case AT(FX_EXT, 4, 0): snprintf(o, n, "%.1f s", (double)(0.4f + 9.6f * t)); return true;
    case AT(FX_EXT, 5, 1): snprintf(o, n, "%s%d", NOTE[step(v, 23) % 12], 2 + step(v, 23) / 12); return true;
    case AT(FX_EXT, 6, 1): ms(2 * exp2f(7.965784f * t), o, n); return true;
    case AT(FX_EXT, 7, 0): snprintf(o, n, "%.1f ms", (double)(3 + 17 * t)); return true;
    case AT(FX_EXT, 7, 1): db(-12 + 18 * t, o, n); return true;
    case AT(FX_EXT, 7, 2): snprintf(o, n, v < 64 ? "Guitar" : "Block"); return true;
    case AT(FX_MOD1, 5, 0): snprintf(o, n, "%.1f ms", (double)(2 + 18 * unit(v))); return true;
    case AT(FX_MOD1, 5, 2): hz(20 + 380 * unit(v), o, n); return true;
    case AT(FX_MOD1, 5, 3): hz(20000 - 18000 * sqrtf(unit(v)), o, n); return true;
    case AT(FX_MOD1, 6, 0): snprintf(o, n, "%.1f ms", (double)(20 * unit(v))); return true;
    case AT(FX_MOD1, 6, 1): snprintf(o, n, "%s", FLIP[step(v, 3)]); return true;
    case AT(FX_MOD1, 7, 0): snprintf(o, n, "%.0f%%", (double)(v <= 42 ? v * 100 / 42.0f : v <= 85 ? 100 + (v - 42) * 100 / 43.0f : 200 + (v - 85) * 100 / 42.0f)); return true;
    }
    #undef AT
    if (i) return false;
    if (cat == FX_DELAY) ms(delay_ms(type, v), o, n);
    else if (cat == FX_MOD1 && type < 5) snprintf(o, n, "%.1f Hz", (double)(0.12f + (type == 4 ? 8.5f : 5.5f) * t));
    else if (cat == FX_MOD2) snprintf(o, n, "%.1f Hz", (double)(type == 5 ? 0.8f + 7.2f * t : 0.15f + (type == 3 || type == 4 ? 10.5f : 6.5f) * t));
    else return false;
    return true;
}

static bool more_text(const more_t *m, int v, char *o, size_t n)
{
    const int of99 = (int)((v - 1) * 100 / 126.0f + 0.5f);
    switch (m->cat << 8 | m->type << 4 | m->i) {
    case 1 << 8 | 2 << 4:
        if (v) snprintf(o, n, "%d dB", (int)lroundf((v - 1) * 54 / 126.0f - 60));
        else snprintf(o, n, "No limit");
        return true;
    case FX_MOD2 << 8 | 3 << 4: case FX_MOD2 << 8 | 4 << 4: snprintf(o, n, v < 43 ? "Triangle" : v < 85 ? "Sine" : "Square"); return true;
    case FX_PITCH << 8 | 6 << 4 | 1:
        if (v == 64) snprintf(o, n, "Equal");
        else snprintf(o, n, "%s %d%%", v < 64 ? "2:" : "1:", v < 64 ? (int)((v - 1) * 100 / 63.0f + 0.5f) : (int)((127 - v) * 100 / 63.0f + 0.5f));
        return true;
    case FX_DELAY << 8 | ORL_SUB_TWIN << 4 | 1: snprintf(o, n, "%.1f Hz", (double)(0.1f * powf(100, (v - 1) / 126.0f))); return true;
    case FX_DELAY << 8 | ORL_SUB_TWIN << 4 | 2: case FX_BOOST << 8 | 5 << 4 | 1: snprintf(o, n, "%d%%", of99); return true;
    case FX_EXT << 8 | 3 << 4: snprintf(o, n, "%+d st", (int)lroundf((v - 64) * 12 / 63.0f)); return true;
    case FX_EXT << 8 | 4 << 4: snprintf(o, n, "%d ms", v * 120 / 127); return true;
    }
    if (m->cat == FX_REVERB) {
        if (v) snprintf(o, n, "%d%%", of99);
        else snprintf(o, n, "Usual");
        return true;
    }
    if (m->cat == FX_ACOUSTIC && m->i == 1) {
        snprintf(o, n, "%d%%", (int)((v - 1) * 200 / 126.0f + 0.5f));
        return true;
    }
    return false;
}

static void tap_time(const orl_state_t *st, int b, int v, char *o, size_t n)
{
    static const struct { uint8_t at; const char *name; } NOTE[] = { { 6, "1/32" }, { 8, "1/16 t" }, { 12, "1/16" }, { 16, "1/8 t" }, { 18, "1/16 d" }, { 24, "1/8" },
        { 32, "1/4 t" }, { 36, "1/8 d" }, { 48, "1/4" }, { 64, "1/2 t" }, { 72, "1/4 d" }, { 96, "1/2" }, { 144, "1/2 d" }, { 192, "1/1" } };
    static const uint8_t DIV48[TONE_DIVS] = { 0, 48, 36, 24, 16, 96, 12 };       // in 48ths of a quarter note
    const uint8_t div = ctl_get(st, b, TWEAK_DIV);
    if (unit_of(st, b)[1] & 1) {
        ms(v * 2000 / 127.0f, o, n);
        return;
    }
    if (div && v * DIV48[div] % 48 == 0) {
        for (size_t k = 0; k < sizeof(NOTE) / sizeof(NOTE[0]); k++) {
            if (NOTE[k].at != v * DIV48[div] / 48) continue;
            snprintf(o, n, "%s", NOTE[k].name);
            return;
        }
    }
    if (div) snprintf(o, n, "%.2f x 1/4", (double)(v * DIV48[div] / 2304.0f));
    else snprintf(o, n, "%d%%", (v * 100 + 24) / 48);
}

void ctl_text(const orl_state_t *st, int b, int field, uint8_t v, char *o, size_t n)
{
    const char *const *p = has(st, b, field) ? picks(st, b, field) : NULL;
    const uint8_t cat = cat_of(st, b);
    int count = 0;
    while (p && p[count]) count++;
    if (count) {
        snprintf(o, n, "%s", v < count ? p[v] : "?");
        return;
    }
    snprintf(o, n, "%d%%", percent(v));                  // what most of them are
    if (b == TWEAK_MIX) {
        if (field == TWEAK_BLEND) {
            if (v == 64) snprintf(o, n, "Both");
            else if (v == 0 || v == 127) snprintf(o, n, v ? "Only B" : "Only A");
            else snprintf(o, n, v < 64 ? "B %d%%" : "A %d%%", v < 64 ? (int)(v / 0.64f + 0.5f) : (int)((127 - v) / 0.63f + 0.5f));
        } else if (field == TWEAK_MIXER + 3 || field == TWEAK_MIXER + 4) {
            if (v) db(20 * log10f(v / 96.0f), o, n);
            else snprintf(o, n, "Off");
        } else if (field == TWEAK_MIXER + 5 || field == TWEAK_MIXER + 6) {
            pan(v, o, n);
        } else {
            hz(80 * powf(50, v / 127.0f), o, n);
        }
        return;
    }
    if (!has(st, b, field)) return;
    if (!cat && field < TWEAK_EXT) amp_text(b, orl_fx_c(st, b)[1], field - TWEAK_P0, v, o, n);
    if (!cat) return;
    if (field < TWEAK_EXT && field >= TWEAK_P0 && sitar(st, b)) {
        snprintf(o, n, "%d%%", (v * 100 + 63) / 127);
        return;
    }
    if (field < TWEAK_EXT) {
        param_text(cat, type_of(st, b), field - TWEAK_P0, v, o, n);
        return;
    }
    if (field < TWEAK_VOL) {
        more_text(more_of(st, b, field - TWEAK_EXT), v, o, n);
        return;
    }
    switch (field) {
    case TWEAK_VOL: db((v - 64) * (v < 64 ? 18 : 12) / 63.0f, o, n); return;
    case TWEAK_LOW: if (v) hz(20 * powf(50, v / 127.0f), o, n); else snprintf(o, n, "Off"); return;
    case TWEAK_HIGH: if (v < 127) hz(800 * powf(20, v / 126.0f), o, n); else snprintf(o, n, "Off"); return;
    case TWEAK_DUCK: if (!v) snprintf(o, n, "Off"); return;
    case TWEAK_MOTION: snprintf(o, n, "%d%%", (int)((v - 1) * 100 / 126.0f + 0.5f)); return;
    case TWEAK_CUT_LOW: if (v) hz(20 * powf(30, v / 127.0f), o, n); else snprintf(o, n, "Off"); return;
    case TWEAK_CUT_HIGH: if (v < 127) hz(1500 * powf(20000 / 1500.0f, v / 126.0f), o, n); else snprintf(o, n, "Off"); return;
    }
    if (field >= TWEAK_TAP_TIME) {
        tap_time(st, b, v, o, n);
    } else if (four_tap(st, b)) {
        const int what = (field - TWEAK_OWN - 2) % 5;
        if (what == 3) pan(v, o, n);
        else if (what == 4 && !v) snprintf(o, n, "Off");
        else if (what == 4) db(20 * log10f(v / 127.0f * (unit_of(st, b)[1] & 2 ? 2.0f : 0.6f)), o, n);
    } else if (orl_is_dyneq(st, b)) {                    // web/dyneq.js: DYN_ROWS
        switch ((field - TWEAK_OWN) % 8) {
        case 0: hz(master_band_hz(v), o, n); return;
        case 1: snprintf(o, n, "%.2f", (double)(0.4f * powf(25, v / 127.0f))); return;
        case 2: db(master_band_db(v), o, n); return;
        case 3: db(2 * master_band_db(v), o, n); return;
        case 4: snprintf(o, n, "%.1f dB", (double)(v * 60 / 127.0f - 60)); return;
        case 5: fine_ms(0.5f * powf(200, v / 127.0f), o, n); return;
        case 6: fine_ms(10 * powf(100, v / 127.0f), o, n); return;
        }
    } else if (field == TWEAK_OWN + 30 || (field - TWEAK_OWN) % 3 == 1) {
        db(master_band_db(v), o, n);
    } else if ((field - TWEAK_OWN) % 3 == 0) {
        hz(master_band_hz(v), o, n);
    } else {
        snprintf(o, n, "%.2f", (double)(0.4f * powf(25, v / 127.0f)));
    }
}

void ctl_name(const orl_state_t *st, int b, int field, char *o, size_t n)
{
    static const char *const DYN[] = { "freq", "Q", "gain", "range", "thresh", "attack", "release", "" };
    static ctl_t c[CTL_MAX];                             // big for the stack
    const int own = field - TWEAK_OWN, in = field >= TWEAK_OWN && field < TWEAK_OWN + 30 && b < ORL_BLOCKS;
    snprintf(o, n, "?");
    if (b < ORL_BLOCKS && field >= TWEAK_OWN && field < TWEAK_OWN + 32 && orl_is_dyneq(st, b)) {
        snprintf(o, n, "Band %d %s", own / 8 + 1, DYN[own % 8]);
        return;
    }
    const int count = ctl_list(st, b, true, c);
    for (int i = 0; i < count; i++) {
        if (c[i].field != field) continue;
        // An EQ's bands are called by their frequency on their page: "250", "1.0k"
        if (in && orl_band_eq(st, b) && own % 3) snprintf(o, n, "%s%s%s", c[i].name, strchr(c[i].name, 'k') ? "Hz" : " Hz", own % 3 == 2 ? " Q" : "");
        else snprintf(o, n, "%s", c[i].name);
        return;
    }
}

void ctl_range(const orl_state_t *st, int b, int field, uint8_t heel, uint8_t toe, char *o, size_t n)
{
    char x[24], y[24];
    const uint8_t low = ctl_low(st, b, field);
    ctl_text(st, b, field, heel < low ? low : heel, x, sizeof(x));
    ctl_text(st, b, field, toe < low ? low : toe, y, sizeof(y));
    const size_t nx = strspn(x, "+-.0123456789"), ny = strspn(y, "+-.0123456789");
    const bool plain = nx && ny && !strpbrk(x, "+-:") && !strpbrk(y, "+-:");         // numbers without a sign: a dash will do
    if (strcmp(x, y) == 0) snprintf(o, n, "%s", x);
    else snprintf(o, n, "%.*s%s%s", nx && ny && strcmp(x + nx, y + ny) == 0 ? (int)nx : (int)strlen(x), x, plain ? "-" : " to ", y);
}
