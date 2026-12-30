#include "rig_ctl.h"

#include <math.h>
#include <string.h>

#include "openrig/tempo.h"

const char *const TONE_DIV_NAME[TONE_DIVS] = { "As set in the sound", "1/4", "Dotted 1/8", "1/8", "1/8 triplet", "1/2", "1/16" };

static uint8_t tempo_kind(uint8_t cat, uint8_t model)
{
    return cat == FX_EXT && (model & 7) == 3 ? TEMPO_KIND_LOFI_DELAY : cat == FX_DELAY ? TEMPO_KIND_DELAY : cat == FX_MOD1 && (model & 7) < 5 ? TEMPO_KIND_MOD
         : cat == FX_MOD2 ? TEMPO_KIND_MOD2 : TEMPO_KIND_NONE;
}

static tweak_t *tweak_find(tweak_t *list, int n, int block, int field)
{
    for (int i = 0; i < n; i++) if (list[i].block == block && list[i].field == field) return &list[i];
    return NULL;
}

bool tweak_put(tweak_t *list, uint8_t *n, tweak_t t)
{
    if (t.block > TWEAK_MIX || t.field >= TWEAK_FIELDS || t.value > 127) return false;
    tweak_t *at = tweak_find(list, *n, t.block, t.field);
    if (!at) {
        if (*n == TWEAKS_MAX) return false;
        at = &list[(*n)++];
    }
    *at = t;
    return true;
}

void tweak_drop(tweak_t *list, uint8_t *n, int block, int field)
{
    tweak_t *at = tweak_find(list, *n, block, field);
    if (at) *at = list[--*n];
}

bool tweak_fits(const orl_state_t *st, const tweak_t *t)
{
    return t->block == TWEAK_MIX ? st->b[ORL_ST_SPLIT] != 0 : t->block < ORL_BLOCKS && orl_fx_c(st, t->block)[1] == t->model;
}

void tone_tweak(orl_state_t *st, const tweak_t *list, int n)
{
    for (int i = 0; i < n; i++) if (tweak_fits(st, &list[i])) ctl_set(st, list[i].block, list[i].field, list[i].value);
}

static uint8_t division(const orl_state_t *st, int b, const tone_tempo_t *tempo)
{
    const uint8_t model = orl_fx_c(st, b)[1];
    uint8_t kind = tempo_kind(tone_category(b, model), model), d = tempo_div_valid(st->b[ORL_ST_TEMPO_DIV + b]);
    if (kind == TEMPO_KIND_NONE) return TEMPO_FREE;
    if (kind == TEMPO_KIND_DELAY || kind == TEMPO_KIND_LOFI_DELAY) {
        // A 4-tap on the tempo has a note for each tap, and they are shares of this time: the song's own would move them all
        const bool taps = kind == TEMPO_KIND_DELAY && (model & 7) == 6 && d != TEMPO_FREE;
        if (tempo->delay_div && !taps) return tempo_div_valid(tempo->delay_div);
        if (d == TEMPO_FREE && tempo->tapped) return TEMPO_QUARTER;
    }
    return d;
}

bool tone_follows_tempo(const orl_state_t *st, int block, const tone_tempo_t *tempo)
{
    return division(st, block, tempo) != TEMPO_FREE;
}

void tone_tempo(orl_state_t *st, const tone_tempo_t *tempo)
{
    for (int b = 0; b < ORL_BLOCKS; b++) {
        uint8_t *fx = orl_fx(st, b), d = division(st, b, tempo);
        if (d != TEMPO_FREE) fx[2] = tempo_block_p0(tempo_kind(tone_category(b, fx[1]), fx[1]), orl_sub(fx[1]), 1, d, tempo->bpm_x10);
        const uint8_t kind = tempo_kind(tone_category(b, fx[1]), fx[1]);
        st->b[ORL_ST_TEMPO_DIV + b] = tempo->clock && (kind == TEMPO_KIND_MOD || kind == TEMPO_KIND_MOD2) ? d : TEMPO_FREE;
    }
}

// The 5-band layout OpenRig starts from (settings::eq_start "p5"): 80 Hz low shelf, 250, 800 and
// 2400 Hz bells, 6.5 kHz high shelf; the other five bands where the 10-band one has them.
const master_eq_t MASTER_FLAT = {
    .ext = { 25, 64, 24,  46, 64, 42,  68, 64, 42,  88, 64, 42,  106, 64, 24,
             72, 64, 50,  85, 64, 50,  97, 64, 50,  110, 64, 50,  123, 64, 50,
             64, EQ_VALID | EQ_PARAM5 | EQ_LOW_SHELF | EQ_HIGH_SHELF },
    .cut = { 0, 127 },
};

bool master_eq_flat(const master_eq_t *eq)
{
    for (int i = 0; i < MASTER_BANDS; i++) if (eq->ext[i * 3 + 1] != 64) return false;
    return eq->ext[30] == 64 && eq->cut[0] == 0 && eq->cut[1] == 127;
}

void master_eq_level(master_eq_t *eq)
{
    for (int i = 0; i < MASTER_BANDS; i++) eq->ext[i * 3 + 1] = 64;
    eq->ext[30] = 64;
    eq->cut[0] = 0;
    eq->cut[1] = 127;
}

void master_eq_clean(master_eq_t *eq)
{
    for (size_t i = 0; i < sizeof(*eq); i++) ((uint8_t *)eq)[i] &= 0x7F;
    eq->ext[31] = (eq->ext[31] & (EQ_LOW_SHELF | EQ_HIGH_SHELF)) | EQ_PARAM5 | EQ_VALID;
    eq->slopes &= 0x0F;
}

float master_band_db(uint8_t gain)                       // eq_cc_to_db in fx.c
{
    return gain == 64 ? 0.0f : (gain - 64) * 12.0f / (gain < 64 ? 64 : 63);
}

float master_band_hz(uint8_t freq) { return 20.0f * powf(1000.0f, freq / 127.0f); }

static uint8_t to_freq(float hz) { return (uint8_t)lroundf(log10f(hz / 20.0f) / 3.0f * 127.0f); }

static uint8_t to_gain(float db)
{
    db = db < -12 ? -12 : db > 12 ? 12 : db;
    return (uint8_t)lroundf(64 + db * (db < 0 ? 64 : 63) / 12.0f);
}

// The old master EQ was the 3-Band EQ (fx_process_eq's tone stack): shelves near 180 Hz and 2.5 kHz,
// presence above about 4.6 kHz. Close enough: a low shelf, two wide bells and a high shelf.
void master_eq_from_old(const uint8_t old[4], master_eq_t *eq)
{
    *eq = MASTER_FLAT;
    static const uint8_t FLAT[4] = { 64, 64, 64, 42 };
    if (!memcmp(old, FLAT, 4)) return;
    float db[4];
    for (int i = 0; i < 4; i++) {
        const float n = (old[i] & 0x7F) / 127.0f;
        db[i] = 20.0f * log10f(i == 3 ? 0.5f + n * 1.5f : n <= 0.5f ? 0.25f + n * 1.5f : 1.0f + (n - 0.5f) * 3.0f);
    }
    static const struct { uint8_t band, old; float hz; uint8_t q; } MAP[] = {
        { 0, 0, 180, 24 }, { 2, 1, 670, 9 }, { 3, 2, 3000, 9 }, { 4, 3, 5000, 24 },
    };
    for (size_t i = 0; i < sizeof(MAP) / sizeof(MAP[0]); i++) {
        uint8_t *b = eq->ext + MAP[i].band * 3;
        b[0] = to_freq(MAP[i].hz);
        b[1] = to_gain(db[MAP[i].old]);
        b[2] = MAP[i].q;
    }
}

static bool on_a_knob(const orl_state_t *st, int block)      // the pedal's own knobs: { block, setting } pairs
{
    for (int i = 0; i < 12; i += 2) if (st->b[ORL_ST_KNOB_MAP + i] == block) return true;
    for (int i = 0; i < 4; i += 2) if (st->b[ORL_ST_KNOB_MAIN + i] == block) return true;
    return false;
}

bool tone_new_fx(int b, uint8_t model)
{
    const int m = model & 7;
    switch (tone_category(b, model)) {
    case FX_MOD2:   return m >= 6;
    case FX_FREEZE: return m >= 2;
    case FX_BOOST:  return m >= 3;
    case FX_EXT:    return m >= 1;
    default:        return false;
    }
}

void tone_fx_fit(orl_state_t *st, bool new_fx)
{
    if (new_fx) return;
    for (int b = 0; b < ORL_BLOCKS; b++) {
        uint8_t *fx = orl_fx(st, b);
        if (tone_new_fx(b, fx[1])) memcpy(fx, (const uint8_t[]){ 0, FX_EQ << 3, 64, 64, 64, 42 }, 6);
    }
    memset(st->b + ORL_ST_FXX, 0, ORL_ST_DYNEQ - ORL_ST_FXX);
}

bool tone_widens(int b, uint8_t model)
{
    const uint8_t cat = tone_category(b, model);
    return (cat == FX_MOD1 && (model & 7) >= 5) || (cat == FX_EXT && (model & 7) == 7);
}

void tone_wide_fit(orl_state_t *st, bool has)
{
    for (int b = 0; b < ORL_BLOCKS && !has; b++) {
        uint8_t *fx = orl_fx(st, b);
        if (!tone_widens(b, fx[1])) continue;
        memcpy(fx, (const uint8_t[]){ 0, FX_EQ << 3, 64, 64, 64, 42 }, 6);
        st->b[ORL_ST_OUT_VOL + b] = 0;
    }
}

void tone_twin_fit(orl_state_t *st, bool twin)
{
    for (int b = 0; b < ORL_BLOCKS && !twin; b++) {
        uint8_t *fx = orl_fx(st, b);
        if (tone_category(b, fx[1]) != FX_DELAY || orl_sub(fx[1]) != ORL_SUB_TWIN) continue;
        fx[1] = FX_DELAY << 3 | 4;
        memset(st->b + ORL_ST_EXT_P + b * 4, 0, 4);
    }
}

void tone_taps_fit(orl_state_t *st, bool loud)
{
    for (int u = 0; u < 2 && !loud; u++) {
        uint8_t *t = st->b + ORL_ST_MTAP + u * 22;           // block, flags, 4 x { time (2), feedback, pan, level }
        if (!(t[1] & 2)) continue;
        t[1] &= ~2;
        for (int i = 6; i < 22; i += 5) t[i] = t[i] >= 38 ? 127 : (uint8_t)((t[i] * 20 + 3) / 6);
    }
}

void tone_eq_fit(orl_state_t *st, eq_own_t own)
{
    orl_eq_tidy(st);
    for (int i = 0; i < ORL_BLOCKS && own < EQ_OWN_BANDS; i++) {
        const int b = st->b[ORL_ST_ORDER + i];
        if (!orl_band_eq(st, b) || !orl_fx(st, b)[0]) continue;
        memmove(st->b + ORL_ST_EQ_EXT, orl_eq_bands(st, b), 32);
        break;
    }
    int cuts = 0;
    for (int b = 0; b < ORL_EQ_BLOCKS; b++) {
        uint8_t cut[3];
        if (own < EQ_OWN_BANDS) orl_eq_set_bands(st, b, NULL);
        if (orl_eq_cut(st, b, cut) && (own < EQ_OWN_CUTS || ++cuts > ORL_CUTS_MAX)) orl_eq_set_cut(st, b, NULL);
    }
}

void tone_dyneq_fit(orl_state_t *st, bool own)
{
    int first = -1;
    for (int i = 0; i < ORL_BLOCKS && !own; i++) {
        const int b = st->b[ORL_ST_ORDER + i];
        if (orl_is_dyneq(st, b) && (first < 0 || (orl_fx(st, b)[0] && !orl_fx(st, first)[0]))) first = b;
    }
    for (int b = 0; b < ORL_EQ_BLOCKS && first >= 0; b++) if (orl_is_dyneq(st, b)) orl_dyneq_set(st, b, orl_dyneq(st, first));
}

int tone_master_eq(orl_state_t *st, const master_eq_t *eq, uint16_t keep, eq_own_t own)
{
    // Least missed first. Block 5 last: the pedal's Bass, Mid and Treble knobs write to it.
    static const uint8_t TRY[] = { 10, 11, 6, 1, 9, 0, 2, 8, 7, 5 };
    uint8_t *const b0 = st->b;
    const bool own_cuts = own >= EQ_OWN_CUTS, own_bands = own >= EQ_OWN_BANDS;
    // Other EQs that can play: before 1.3.77 one with bands would play ours (one set per preset); before 1.3.68 one
    // with cuts would put them on ours, and ours on it.
    bool other = false;
    uint8_t cut[3];
    int have = 0;
    for (int b = 0; b < ORL_BLOCKS; b++) {
        const uint8_t *fx = orl_fx_c(st, b);
        if (b < ORL_EQ_BLOCKS) have += orl_eq_cut(st, b, cut);
        if (tone_category(b, fx[1]) != FX_EQ || !(fx[0] || keep >> FX_EQ & 1)) continue;
        if ((fx[1] & 7) >= 4 && !own_bands) return -1;
        other = true;
    }
    const bool cuts = eq->cut[0] != 0 || eq->cut[1] != 127;
    if (!own_cuts && other && (cuts || b0[ORL_ST_EQ_CUT] != 0 || b0[ORL_ST_EQ_CUT + 1] != 127)) return -1;
    for (size_t i = 0; i < sizeof(TRY); i++) {
        const int b = TRY[i];
        uint8_t *fx = orl_fx(st, b), *order = b0 + ORL_ST_ORDER;
        if (fx[0] || keep >> tone_category(b, fx[1]) & 1 || on_a_knob(st, b)) continue;
        // The pedal keeps cuts for three blocks besides 5
        if (own_cuts && cuts && b != 5 && have - orl_eq_cut(st, b, cut) >= ORL_CUTS_MAX) continue;
        uint8_t *at = memchr(order, b, ORL_BLOCKS);
        if (!at) continue;
        memmove(at, at + 1, order + ORL_BLOCKS - 1 - at);
        order[ORL_BLOCKS - 1] = b;
        fx[0] = !master_eq_flat(eq);
        fx[1] = FX_EQ << 3 | 6;                              // Param EQ 5/10; its four knobs do nothing
        memset(fx + 2, 64, 4);
        if (own_bands) orl_eq_set_bands(st, b, eq->ext);
        else memcpy(b0 + ORL_ST_EQ_EXT, eq->ext, 32);
        b0[ORL_ST_LANES + b] = 3;                            // after the two amp paths merge
        b0[ORL_ST_TEMPO_DIV + b] = b0[ORL_ST_OUT_VOL + b] = 0;
        orl_eq_set_cut(st, b, NULL);
        if (b == 5 || !own_cuts) {                           // the preset's cuts, slopes in fx_tone's flags
            memcpy(b0 + ORL_ST_EQ_CUT, eq->cut, 2);
            uint8_t *flags = b0 + ORL_ST_FX_TONE + 4;
            *flags = (uint8_t)((*flags & ~0x3C) | (eq->slopes & 3) << 2 | (eq->slopes >> 2 & 3) << 4);
        } else if (cuts) {
            orl_eq_set_cut(st, b, (uint8_t[]){ eq->cut[0], eq->cut[1], eq->slopes });
        }
        orl_eq_tidy(st);
        return b;
    }
    return -1;
}

void tone_knobs_in(orl_state_t *st)
{
    const uint8_t *k = st->b + ORL_ST_SCALARS;       // gain, bass, mid, treble
    orl_fx(st, 3)[2] = k[0];
    memcpy(orl_fx(st, 5) + 2, k + 1, 3);
}

void tone_knobs_out(orl_state_t *st)
{
    uint8_t *k = st->b + ORL_ST_SCALARS;
    k[0] = orl_fx(st, 3)[2];
    memcpy(k + 1, orl_fx(st, 5) + 2, 3);
}

bool tone_ok(const orl_state_t *st)
{
    uint8_t n[FX_CATS] = { 0 }, rotary = 0, freeze = 0, grabber = 0, ext[8] = { 0 };
    uint16_t seen = 0;
    for (int i = ORL_ST_ORDER; i < ORL_STATE_FULL; i++) if (st->b[i] > 127) return false;
    for (int b = 0; b < ORL_BLOCKS; b++) {
        const uint8_t *fx = orl_fx_c(st, b), at = st->b[ORL_ST_ORDER + b];
        const uint8_t cat = tone_category(b, fx[1]);
        if (at >= ORL_BLOCKS || fx[0] > 1 || st->b[ORL_ST_LANES + b] > 3) return false;
        seen |= (uint16_t)(1u << at);
        if (cat == 0 ? fx[1] > 16 : fx_model_name(cat, orl_sub(fx[1]))[0] == '?') return false;
        n[cat] += !(cat == FX_MOD1 && (fx[1] & 7) >= 5);     // the wideners have memory for every block, as has the Doubler
        rotary += cat == FX_MOD2 && (fx[1] & 7) == 5;
        freeze += cat == FX_FREEZE && (fx[1] & 7) < 2;
        grabber += cat == FX_FREEZE && (fx[1] & 7) == 3;
        if (cat == FX_EXT && (fx[1] & 7) && (fx[1] & 7) != 7 && ++ext[fx[1] & 7] > 2) return false;             // fx_v16.h: two of each
    }
    return seen == (1u << ORL_BLOCKS) - 1 && n[FX_DELAY] <= 2 && n[FX_REVERB] <= 2 && n[FX_PITCH] <= 2 && n[FX_MOD1] <= 2
        && freeze <= 1 && grabber <= 2 && n[FX_FEEDBACK] <= 1 && n[FX_ACOUSTIC] <= 1 && rotary <= 2;
}

bool tone_amps_only(const orl_state_t *st)
{
    for (int b = 0; b < ORL_BLOCKS; b++) {
        const uint8_t cat = tone_category(b, orl_fx_c(st, b)[1]);
        if (cat > 1 && cat != FX_EQ) return false;       // 0: amps and cabs, 1: the gate
    }
    return true;
}

uint64_t tone_hash(uint64_t h, const void *d, size_t n)
{
    const uint8_t *p = d;
    while (n--) h = (h ^ *p++) * 0x100000001B3ull;
    return h;
}

static uint64_t hash_if_set(uint64_t h, const uint8_t *d, size_t n)
{
    for (size_t i = 0; i < n; i++) if (d[i]) return tone_hash(h, d, n);
    return h;
}

static uint64_t key_of(const tone_t *t, const uint8_t *b, bool all)      // all: with what is after ORL_STATE_LEN
{
    // Skip the slot number, "capture loaded" flags and the pedal's BPM: they are not the sound.
    uint64_t h = tone_hash(TONE_HASH_START, b + ORL_ST_ORDER, 125 - ORL_ST_ORDER);
    h = tone_hash(h, b + ORL_ST_MICS, 197 - ORL_ST_MICS);
    h = tone_hash(h, b + ORL_ST_KNOB_MAIN, 9);
    h = tone_hash(h, b + ORL_ST_MTAP, ORL_ST_DUCK - ORL_ST_MTAP);
    const uint8_t mark = b[ORL_ST_LIB_MARK];            // 2: 3.7's layout, ORL_LIB_MARK: 3.9's (orl_lib_layout)
    const bool marked = mark == 2 || mark == ORL_LIB_MARK;
    const uint8_t later[2] = { marked ? b[ORL_ST_DUCK] : 0, marked ? b[ORL_ST_MOTION] : 0 };
    h = tone_hash(h, later, 2);
    const uint8_t rev = mark == ORL_LIB_MARK ? b[ORL_ST_REV_EXT] & 0x0F : 0;
    if (rev) h = tone_hash(h, &rev, 1);                  // only when set: keys from before 3.9 stay
    h = tone_hash(h, b + ORL_ST_SCALARS, 7);
    if (all) h = hash_if_set(h, b + ORL_ST_EQ_OWN, ORL_ST_FXX - ORL_ST_EQ_OWN);            // likewise: from before 3.17
    if (all) h = hash_if_set(h, b + ORL_ST_FXX, ORL_ST_DYNEQ - ORL_ST_FXX);                // and 3.20
    if (all) h = hash_if_set(h, b + ORL_ST_DYNEQ, ORL_STATE_FULL - ORL_ST_DYNEQ);          // and 3.49
    for (int k = 0; k < ORL_KINDS; k++) {
        uint64_t a = t->asset[k].a.present ? t->asset[k].hash : 0;
        h = tone_hash(h, &a, sizeof(a));
    }
    return h ? h : 1;
}

uint64_t tone_key(const tone_t *t, const orl_state_t *s) { return key_of(t, s->b, true); }

uint64_t tone_base(const tone_t *t, const orl_state_t *s)
{
    uint8_t x[ORL_STATE_LEN];                            // not what comes after: each block's own is changed live
    memcpy(x, s->b, sizeof(x));
    for (int b = 0; b < ORL_BLOCKS; b++) {
        uint8_t *fx = x + ORL_ST_FX + b * 6;
        fx[0] = 0;
        memset(fx + 2, 0, 4);
    }
    memset(x + ORL_ST_SCALARS, 0, 4);                  // copies of block settings
    memset(x + ORL_ST_SPLIT + 2, 0, 5);                // crossover, levels, pans; not 7, the phase
    x[ORL_ST_SPLIT + 8] = 0;                           // blend
    memset(x + ORL_ST_EQ_EXT, 0, 32);                  // the preset's own messages (orl_live_settings)
    memset(x + ORL_ST_EQ_CUT, 0, 2);
    memset(x + ORL_ST_FX_TONE, 0, 5);
    memset(x + ORL_ST_MTAP, 0, 44);
    memset(x + ORL_ST_TEMPO_DIV, 0, ORL_BLOCKS);       // orl_live_div
    x[ORL_ST_DUCK] = x[ORL_ST_MOTION] = x[ORL_ST_REV_EXT] = 0;
    return key_of(t, x, false);
}

// ---- expression pedals

#define EXP_GONE_MV 150                                  // the heel is at about 270
#define EXP_HEEL_MV 300                                  // both ends a little inside the throw, so each is reached for sure
#define EXP_TOE_MV  2900
#define EXP_NOISE   1.0f                                 // steps: less, and a foot resting between two would flicker

int exp_position(int mv, int was)
{
    if (mv < EXP_GONE_MV) return -1;
    float at = (float)(mv - EXP_HEEL_MV) * 127 / (EXP_TOE_MV - EXP_HEEL_MV);
    at = at < 0 ? 0 : at > 127 ? 127 : at;
    const float moved = at - (float)was;
    return was >= 0 && moved < EXP_NOISE && moved > -EXP_NOISE ? was : (int)(at + 0.5f);
}

static uint8_t exp_volume(uint8_t own, const uint8_t exp[EXP_PEDALS], const int at[EXP_PEDALS])
{
    float v = own;
    for (int i = 0; i < EXP_PEDALS; i++) {               // two on the volume: one after the other
        const float x = at[i] / 127.0f;
        if (at[i] < 0) continue;
        if (exp[i] == EXP_VOLUME) v *= x * x;
        if (exp[i] == EXP_VOLUME_LINEAR) v *= x;
        if (exp[i] == EXP_VOLUME_SLOW) v *= x * x * x;
    }
    return (uint8_t)(v + 0.5f);
}

bool tone_exp_mixer(const orl_state_t *st)
{
    if (!st->b[ORL_ST_SPLIT]) return false;
    for (int b = 0; b < ORL_BLOCKS; b++) {
        const uint8_t lane = st->b[ORL_ST_LANES + b], cat = tone_category(b, orl_fx_c(st, b)[1]);
        if ((lane == 1 || lane == 2) && (cat == FX_DELAY || cat == FX_REVERB || cat == FX_FREEZE)) return false;
    }
    return true;
}

void tone_exp_levels(const orl_state_t *st, const uint8_t exp[EXP_PEDALS], const int at[EXP_PEDALS], uint8_t level[2])
{
    const bool mixer = tone_exp_mixer(st);
    for (int i = 0; i < 2; i++) {
        const uint8_t own = st->b[ORL_ST_SPLIT + 3 + i];
        level[i] = mixer ? exp_volume(own, exp, at) : own;
    }
}

int tone_exp(const orl_state_t *st, const uint8_t exp[EXP_PEDALS], const int at[EXP_PEDALS], int block, uint8_t *value)
{
    const uint8_t *fx = orl_fx_c(st, block);
    const bool amp = block == 3 || block == 4;
    if (!amp && !(tone_category(block, fx[1]) == FX_FILTER && (fx[1] & 7) == 2)) return -1;
    if (amp) {
        *value = tone_exp_mixer(st) ? fx[3] : exp_volume(fx[3], exp, at);
        return 1;
    }
    *value = fx[2];
    for (int i = 0; i < EXP_PEDALS; i++) if (at[i] >= 0 && exp[i] == EXP_WAH) *value = (uint8_t)at[i];
    return 0;
}

bool tone_move_ok(const tone_move_t *m)
{
    return m->pedal >= 1 && m->pedal <= EXP_PEDALS && m->block <= TWEAK_MIX && m->field < TWEAK_FIELDS && m->lo <= 127 && m->hi <= 127;
}

bool tone_moves_any(const tone_move_t mv[EXP_MOVES])
{
    for (int i = 0; i < EXP_MOVES; i++) if (mv[i].pedal) return true;
    return false;
}

uint8_t exp_between(uint8_t lo, uint8_t hi, int at) { return (uint8_t)(lo + ((hi - lo) * at + (hi > lo ? 63 : -63)) / 127); }

void tone_pedals(orl_state_t *st, const uint8_t exp[EXP_PEDALS], const tone_move_t mv[EXP_MOVES], const int at[EXP_PEDALS])
{
    for (int i = 0; i < EXP_MOVES; i++) {
        const tone_move_t *m = &mv[i];
        if (!tone_move_ok(m) || at[m->pedal - 1] < 0 || !tweak_fits(st, &(tweak_t){ m->block, m->model, m->field, 0 }) || !ctl_sweeps(st, m->block, m->field)) continue;
        const uint8_t v = exp_between(m->lo, m->hi, at[m->pedal - 1]), low = ctl_low(st, m->block, m->field);
        ctl_set(st, m->block, m->field, v < low ? low : v);
    }
    uint8_t level[2], v;
    tone_exp_levels(st, exp, at, level);
    memcpy(st->b + ORL_ST_SPLIT + 3, level, 2);
    for (int b = 0; b < ORL_BLOCKS; b++) {
        const int i = tone_exp(st, exp, at, b, &v);
        if (i >= 0) orl_fx(st, b)[2 + i] = v;
    }
}
