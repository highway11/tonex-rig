#include "rig_jam.h"

#include <string.h>

static bool holds_effect(int b) { return b < 12 && b != 3 && b != 4; }

int fav_own(const fav_t *f)
{
    const uint8_t cat = fav_category(f);
    if (cat == FX_EXT && orl_sub(f->model) == 0) return ORL_DYNEQ_LEN;
    return cat == FX_EQ ? ORL_EQ_OWN : cat == FX_DELAY && orl_sub(f->model) == 6 ? FAV_TAPS : 0;
}

bool fav_ok(const fav_t *f)
{
    const uint8_t cat = fav_category(f);
    if (!f->id || !f->name[0] || !(f->model >> 3 || f->model == ORL_MODEL_TWIN) || cat < 2) return false;
    if (f->model > 127 || fx_model_name(cat, orl_sub(f->model))[0] == '?') return false;
    for (int i = 0; i < 4; i++) if (f->p[i] > 127 || f->ext[i] > 127) return false;
    for (int i = 0; i < ORL_EQ_OWN; i++) if (f->own[i] > 127) return false;
    for (int i = 0; i < 3; i++) if (f->wide[i] > 127) return false;
    return f->vol <= 127 && f->div < TONE_DIVS;
}

uint16_t jam_free(const orl_state_t *st, int eq)
{
    uint16_t m = 0;
    for (int b = 0; b < ORL_BLOCKS; b++) {
        const uint8_t *fx = orl_fx_c(st, b), cat = orl_category(b, fx[1]);
        if (holds_effect(b) && b != eq && !(fx[0] && (cat == 1 || cat == FX_EQ))) m |= (uint16_t)(1u << b);
    }
    return m;
}

static int most_of(uint8_t cat, uint8_t type)            // that the pedal has memory for, as in tone_ok
{
    switch (cat) {
    case FX_DELAY: case FX_REVERB: case FX_PITCH: return 2;
    case FX_MOD1: return type < 5 ? 2 : ORL_BLOCKS;      // the wideners: as many as there are blocks
    case FX_ACOUSTIC: return type == ORL_SUB_PICKUP ? ORL_BLOCKS : 1;
    case FX_FREEZE: case FX_FEEDBACK: return 1;
    case FX_MOD2: return type == 5 ? 2 : ORL_BLOCKS;     // Rotary
    case FX_EXT: return type && type != 7 ? 2 : ORL_BLOCKS;
    default: return ORL_BLOCKS;
    }
}

int jam_pick(const orl_state_t *st, const fav_t *f, uint16_t pool, const uint32_t used[ORL_BLOCKS])
{
    const uint8_t cat = fav_category(f), type = orl_sub(f->model);
    const bool by_type = cat == FX_EXT || cat == FX_MOD2;                // the limit is the type's, not the category's
    uint16_t same = 0;
    int n = 0;
    for (int b = 0; b < ORL_BLOCKS; b++) {
        const uint8_t model = orl_fx_c(st, b)[1];
        if (orl_category(b, model) != cat || (by_type && orl_sub(model) != type) || (cat == FX_MOD1 && type < 5 && orl_sub(model) >= 5)
            || (cat == FX_ACOUSTIC && type != ORL_SUB_PICKUP && orl_sub(model) == ORL_SUB_PICKUP)) continue;
        same |= (uint16_t)(1u << b);
        n++;
    }
    if (n >= most_of(cat, type)) pool &= same;
    int best = -1;
    for (int b = 0; b < ORL_BLOCKS; b++) {
        if (!(pool >> b & 1) || !holds_effect(b)) continue;
        const bool on = orl_fx_c(st, b)[0];
        if (best < 0 || on < orl_fx_c(st, best)[0] || (on == orl_fx_c(st, best)[0] && used[b] < used[best])) best = b;
    }
    return best;
}

static int rank(uint8_t cat, uint8_t type)   // the usual order of effects
{
    if (cat == FX_MOD1 && type >= 5) return type == 7 ? 14 : 10;       // the Stereo Expander widens all of them
    if (cat == FX_ACOUSTIC && type == ORL_SUB_PICKUP) return 0;        // right after the Gate
    switch (cat) {
    case 1:           return 0;          // Gate
    case FX_FILTER:   return 1;
    case FX_COMP:     return 2;
    case FX_PITCH:    return 3;
    case FX_ACOUSTIC: return 4;
    case FX_BOOST:    return 5;
    case FX_DRIVE:    return 6;
    case FX_FEEDBACK: return 7;
    case FX_MOD1:     return 8;
    case FX_MOD2:     return 9;
    case FX_EXT:      return 10;
    case FX_DELAY:    return 11;
    case FX_FREEZE:   return 12;
    case FX_REVERB:   return 13;
    default:          return 99;         // an EQ stays behind them
    }
}

static int rank_at(const orl_state_t *st, int b) { return rank(orl_category(b, orl_fx_c(st, b)[1]), orl_sub(orl_fx_c(st, b)[1])); }

static void place(orl_state_t *st, int block, bool before)
{
    uint8_t *order = st->b + ORL_ST_ORDER, *lane = st->b + ORL_ST_LANES;
    uint8_t *at = memchr(order, block, ORL_BLOCKS);
    if (!at) return;
    memmove(at, at + 1, order + ORL_BLOCKS - 1 - at);    // the other 13
    const int n = ORL_BLOCKS - 1, mine = rank_at(st, block);
    const bool two = st->b[ORL_ST_SPLIT];
    int first = n, last = -1, to;
    for (int i = 0; i < n; i++) {
        if (holds_effect(order[i])) continue;
        if (first == n) first = i;
        last = i;
    }
    lane[block] = before ? 0 : 3;
    to = before || two ? 0 : last + 1;
    for (int i = to; i < n; i++) {
        const bool here = two ? lane[order[i]] == lane[block] : before ? i < first : i > last;
        if (here && holds_effect(order[i]) && rank_at(st, order[i]) <= mine) to = i + 1;
    }
    memmove(order + to + 1, order + to, n - to);
    order[to] = (uint8_t)block;
}

static void set_cut(orl_state_t *st, int block, const uint8_t *cut)      // NULL = none. Block 5's are the sound's
{
    if (block != 5) {
        orl_eq_set_cut(st, block, cut);
        return;
    }
    uint8_t *flags = st->b + ORL_ST_FX_TONE + 4;
    st->b[ORL_ST_EQ_CUT] = cut ? cut[0] : 0;
    st->b[ORL_ST_EQ_CUT + 1] = cut ? cut[1] : 127;
    *flags = (uint8_t)((*flags & ~0x3C) | (cut ? (cut[2] & 0x0F) << 2 : 0));
}

static void clear(orl_state_t *st, int block)            // what is kept beside the four settings
{
    st->b[ORL_ST_TEMPO_DIV + block] = st->b[ORL_ST_OUT_VOL + block] = 0;
    memset(st->b + ORL_ST_EXT_P + block * 4, 0, 4);
    orl_eq_set_bands(st, block, NULL);
    set_cut(st, block, NULL);
    if (holds_effect(block)) orl_dyneq_set(st, block, NULL);
    for (int u = 0; u < 2; u++) {                        // a 4-tap's taps
        uint8_t *unit = st->b + ORL_ST_MTAP + u * (FAV_TAPS + 1);
        if (unit[0] != block) continue;
        memset(unit, 0, FAV_TAPS + 1);
        unit[0] = 0x7F;
        for (int t = 0; t < 4; t++) unit[2 + t * 5 + 3] = 64;
    }
}

void jam_put(orl_state_t *st, int block, const fav_t *f, bool on)
{
    uint8_t *fx = orl_fx(st, block);
    clear(st, block);
    fx[0] = on;
    fx[1] = f->model;
    memcpy(fx + 2, f->p, 4);
    memcpy(st->b + ORL_ST_EXT_P + block * 4, f->ext, 4);
    st->b[ORL_ST_OUT_VOL + block] = f->vol;
    st->b[ORL_ST_TEMPO_DIV + block] = f->div;
    if (fav_category(f) == FX_EQ) {
        if (f->own[31] & ORL_EQ_VALID) orl_eq_set_bands(st, block, f->own);
        if (f->own[34] & ORL_CUT_SET) set_cut(st, block, f->own + 32);
    } else if (orl_is_dyneq(st, block)) {
        memcpy(st->b + ORL_ST_DYNEQ + block * ORL_DYNEQ_LEN, f->own, ORL_DYNEQ_LEN);     // zeros are the usual ones there too
    } else if (fav_own(f) == FAV_TAPS && memcmp(f->own, (const uint8_t[FAV_TAPS]){ 0 }, FAV_TAPS) != 0) {
        for (int u = 0; u < 2; u++) {                    // free, or left behind by a block that is no 4-tap any more
            uint8_t *unit = st->b + ORL_ST_MTAP + u * (FAV_TAPS + 1);
            const uint8_t of = unit[0];
            if (of < ORL_BLOCKS && of != block && orl_category(of, orl_fx_c(st, of)[1]) == FX_DELAY && orl_sub(orl_fx_c(st, of)[1]) == 6) continue;
            unit[0] = (uint8_t)block;
            memcpy(unit + 1, f->own, FAV_TAPS);
            break;
        }
    }
    place(st, block, f->before);
}

static bool in_front(uint8_t cat) { return rank(cat, 0) <= rank(FX_FEEDBACK, 0); }

bool fav_start(fav_t *f, uint8_t cat, uint8_t type)
{
    memset(f, 0, sizeof(*f));
    if (cat < 2 || cat > FX_EXT) return false;
    bool any = cat == FX_EQ;
    for (int i = 0; i < 4; i++) {
        any |= fx_param_name(cat, type, i) != NULL;
        f->p[i] = fx_param_start(cat, type, i);
    }
    const char *name = fx_model_name(cat, type);
    if (!any || name[0] == '?') return false;
    strncpy(f->name, name, sizeof(f->name) - 1);
    f->model = cat == FX_DELAY && type == ORL_SUB_TWIN ? ORL_MODEL_TWIN : FAV_MODEL(cat, type);
    f->before = in_front(cat);
    if (cat == FX_DELAY && type == 6) f->div = 1;        // its taps are notes
    if (cat == FX_EQ && type >= 4) eq_bands_start(type, f->own);
    return true;
}

static bool before_amps(const orl_state_t *st, int block)        // where the block sits
{
    const uint8_t *order = st->b + ORL_ST_ORDER, *lane = st->b + ORL_ST_LANES;
    const bool two = st->b[ORL_ST_SPLIT];
    for (int i = 0, seen = 0; i < ORL_BLOCKS; i++) {
        const int b = order[i];
        if (two && lane[b] != lane[block]) continue;
        if (b == block) seen = 1;
        else if ((b == 3 || b == 4) && orl_fx_c(st, b)[0]) return seen;
    }
    return two ? lane[block] == 0 : in_front(orl_category(block, orl_fx_c(st, block)[1]));
}

bool fav_take(fav_t *f, const orl_state_t *st, int block)
{
    memset(f, 0, sizeof(*f));
    if (block < 0 || block >= ORL_BLOCKS || !holds_effect(block)) return false;
    const uint8_t *fx = orl_fx_c(st, block), cat = orl_category(block, fx[1]);
    if (cat < 2) return false;
    f->model = fx[1] == ORL_MODEL_TWIN ? fx[1] : FAV_MODEL(cat, orl_sub(fx[1]));
    memcpy(f->p, fx + 2, 4);
    memcpy(f->ext, st->b + ORL_ST_EXT_P + block * 4, 4);
    f->vol = st->b[ORL_ST_OUT_VOL + block] == 64 ? 0 : st->b[ORL_ST_OUT_VOL + block];
    f->div = st->b[ORL_ST_TEMPO_DIV + block];
    f->before = before_amps(st, block);
    if (cat == FX_EQ) {
        if (orl_band_eq(st, block)) {
            eq_bands_of(st, block, f->own);
        }
        uint8_t cut[3];
        orl_eq_cut(st, block, cut);
        if (block == 5) {                                // the sound's (set_cut)
            memcpy(cut, st->b + ORL_ST_EQ_CUT, 2);
            cut[2] = st->b[ORL_ST_FX_TONE + 4] >> 2 & 0x0F;
        }
        if (cut[0] != 0 || cut[1] != 127) {
            memcpy(f->own + 32, cut, 3);
            f->own[34] |= ORL_CUT_SET;
        }
    } else if (orl_is_dyneq(st, block)) {
        memcpy(f->own, st->b + ORL_ST_DYNEQ + block * ORL_DYNEQ_LEN, ORL_DYNEQ_LEN);
    } else if (fav_own(f) == FAV_TAPS) {
        for (int u = 0; u < 2; u++) {
            const uint8_t *unit = st->b + ORL_ST_MTAP + u * (FAV_TAPS + 1);
            if (unit[0] == block) memcpy(f->own, unit + 1, FAV_TAPS);
        }
    }
    const uint8_t *wet = st->b + ORL_ST_FX_TONE + (cat == FX_REVERB ? 2 : 0);
    if (cat == FX_DELAY || cat == FX_REVERB) {
        f->wide[0] = wet[0];
        f->wide[1] = (uint8_t)(127 - wet[1]);
        f->wide[2] = cat == FX_DELAY ? st->b[ORL_ST_DUCK] : orl_sub(fx[1]) == 7 ? st->b[ORL_ST_REV_EXT] & 3 : 0;
    } else if (cat == FX_FREEZE && orl_sub(fx[1]) < 2) {
        f->wide[0] = st->b[ORL_ST_MOTION];
    }
    return true;
}

static void widen(orl_state_t *st, const fav_t *f)       // for all of its kind
{
    const uint8_t cat = fav_category(f);
    uint8_t *wet = st->b + ORL_ST_FX_TONE + (cat == FX_REVERB ? 2 : 0);
    if (cat == FX_DELAY || cat == FX_REVERB) {
        wet[0] = f->wide[0];
        wet[1] = (uint8_t)(127 - f->wide[1]);
        if (cat == FX_DELAY) st->b[ORL_ST_DUCK] = f->wide[2];
        else st->b[ORL_ST_REV_EXT] = f->wide[2] & 3;
    } else if (cat == FX_FREEZE) {
        st->b[ORL_ST_MOTION] = f->wide[0];
    }
}

void fav_state(orl_state_t *st, const fav_t *f)
{
    memset(st, 0, sizeof(*st));
    for (int b = 0; b < ORL_BLOCKS; b++) st->b[ORL_ST_ORDER + b] = (uint8_t)b;
    for (int u = 0; u < 2; u++) st->b[ORL_ST_MTAP + u * (FAV_TAPS + 1)] = 0x7F;
    st->b[ORL_ST_FX_TONE + 1] = st->b[ORL_ST_FX_TONE + 3] = st->b[ORL_ST_EQ_CUT + 1] = 127;
    jam_put(st, 0, f, true);
    if (fav_category(f) == FX_EQ && orl_band_eq(st, 0)) {
        uint8_t e[32];
        eq_bands_of(st, 0, e);                           // its own from here on
        orl_eq_set_bands(st, 0, e);
    }
    widen(st, f);
}

void fav_update(fav_t *f, const orl_state_t *st)
{
    fav_t now;
    if (!fav_take(&now, st, 0)) return;
    memcpy(now.name, f->name, sizeof(now.name));
    now.id = f->id;
    now.before = f->before;
    *f = now;
}

void jam_empty(orl_state_t *st, int block)
{
    uint8_t *fx = orl_fx(st, block);
    clear(st, block);
    fx[0] = 0;
    fx[1] = FAV_MODEL(FX_EQ, 0);
    memset(fx + 2, 64, 4);
}

// ---- boards

const uint8_t JAM_NUMBER[JAM_SWITCHES] = { 5, 6, 7, 1, 2, 3, 8, 4, 9, 10 };

bool board_ok(const board_t *b)
{
    if (!b->id || !b->name[0]) return false;
    for (int i = 0; i < JAM_SWITCHES; i++) if (b->sw[i].job >= SW_JOBS) return false;
    for (int i = 0; i < EXP_PEDALS; i++) {
        const jam_exp_t *e = &b->exp[i];
        if ((e->job >= EXP_JOBS && e->job < JEXP_FAV) || e->job >= JEXP_JOBS || e->i >= JEXP_CONTROLS || e->lo > 127 || e->hi > 127) return false;
    }
    return true;
}

void board_default(board_t *b, const fav_t *fav, int n)
{
    memset(b, 0, sizeof(*b));
    strcpy(b->name, "Jam");
    for (int i = 0; i < JAM_SWITCHES; i++) {
        const int k = JAM_NUMBER[i] - 1;
        if (k < 8 && k < n) b->sw[i] = (jam_switch_t){ SW_FAV, fav[k].id };
    }
    b->sw[8].job = SW_AMP_DOWN;
    b->sw[9].job = SW_AMP_UP;
}

void jam_amps(orl_state_t *st)
{
    for (int b = 0; b < ORL_BLOCKS; b++) {
        const uint8_t *fx = orl_fx_c(st, b), cat = orl_category(b, fx[1]);
        if (holds_effect(b) && !(fx[0] && (cat == 1 || cat == FX_EQ))) jam_empty(st, b);
    }
    // What the delays and reverbs have for the whole sound: none
    memcpy(st->b + ORL_ST_FX_TONE, (const uint8_t[]){ 0, 127, 0, 127 }, 4);
    st->b[ORL_ST_FX_TONE + 4] &= (uint8_t)~1;            // Kill Dry
    st->b[ORL_ST_DUCK] = st->b[ORL_ST_MOTION] = st->b[ORL_ST_REV_EXT] = st->b[ORL_ST_FXX] = 0;
}

int jam_where(const jam_in_t in[ORL_BLOCKS], uint16_t fav)
{
    for (int b = 0; fav && b < ORL_BLOCKS; b++) if (in[b].fav == fav) return b;
    return -1;
}

int jam_chain(const orl_state_t *st, const jam_in_t in[ORL_BLOCKS], uint16_t hide, const fav_t *const *fav, int n, chain_t out[CHAIN_MAX])
{
    const uint8_t *order = st->b + ORL_ST_ORDER, *lane = st->b + ORL_ST_LANES;
    const bool two = st->b[ORL_ST_SPLIT];
    int in_order[CHAIN_MAX];                             // rank() of each, -1: an amp or cab
    int count = 0, first = ORL_BLOCKS, last = -1;
    for (int i = 0; i < ORL_BLOCKS; i++) {
        if (holds_effect(order[i])) continue;
        if (first == ORL_BLOCKS) first = i;
        last = i;
    }
    for (int i = 0; i < ORL_BLOCKS; i++) {
        const int b = order[i];
        const uint8_t *fx = orl_fx_c(st, b);
        if (hide >> b & 1 || (holds_effect(b) && !in[b].fav && !fx[0])) continue;
        in_order[count] = holds_effect(b) ? rank_at(st, b) : -1;
        out[count++] = (chain_t){ (uint8_t)b, two ? lane[b] : i < first ? 0 : i > last ? 3 : 1, in[b].fav };
    }
    for (int k = 0; k < n; k++) {
        if (jam_where(in, fav[k]->id) >= 0) continue;
        const int mine = rank(fav_category(fav[k]), orl_sub(fav[k]->model));
        const uint8_t to = fav[k]->before ? 0 : 3;
        int at = -1;
        for (int i = 0; i < count; i++) if (out[i].lane == to && in_order[i] >= 0 && in_order[i] <= mine) at = i + 1;      // as place()
        for (int i = 0; i < count && at < 0; i++) if (out[i].lane == to) at = i;
        if (at < 0) at = to ? count : 0;
        memmove(out + at + 1, out + at, (size_t)(count - at) * sizeof(*out));
        memmove(in_order + at + 1, in_order + at, (size_t)(count - at) * sizeof(*in_order));
        out[at] = (chain_t){ CHAIN_OUT, to, fav[k]->id };
        in_order[at] = mine;
        count++;
    }
    return count;
}

static bool one_kind(const fav_t *a, const fav_t *b)     // that share the pedal's memory, as in jam_pick
{
    const uint8_t cat = fav_category(a);
    return cat == fav_category(b) && (!(cat == FX_EXT || cat == FX_MOD2) || orl_sub(a->model) == orl_sub(b->model));
}

uint16_t jam_fill(orl_state_t *st, uint16_t free, jam_in_t in[ORL_BLOCKS], const fav_t *const *fav, int n)
{
    jam_in_t was[ORL_BLOCKS];
    const fav_t *put[ORL_BLOCKS] = { 0 };
    bool done[JAM_SWITCHES] = { false };
    uint16_t lost = 0, wanted = 0;                       // wanted: blocks one of them has already
    memcpy(was, in, sizeof(was));
    memset(in, 0, sizeof(was));
    for (int i = 0; i < n; i++) {
        const int b = jam_where(was, fav[i]->id);
        if (b >= 0) wanted |= (uint16_t)(1u << b);
    }
    for (int k = 0; k < n; k++) {
        int best = -1, at = -1;                          // on, loaded, not loaded; the last pressed first
        for (int i = 0; i < n; i++) {
            if (done[i]) continue;
            const int b = jam_where(was, fav[i]->id);
            const bool more = best < 0 || (b >= 0 && (at < 0 || was[b].on > was[at].on || (was[b].on == was[at].on && was[b].used > was[at].used)));
            if (more) best = i, at = b;
        }
        const fav_t *f = fav[best];
        int same = 0, to = -1;
        done[best] = true;
        for (int b = 0; b < ORL_BLOCKS; b++) same += put[b] && one_kind(f, put[b]);
        if (same < most_of(fav_category(f), orl_sub(f->model))) {
            if (at >= 0 && free >> at & 1 && !put[at]) to = at;
            for (int pass = 0; pass < 2 && to < 0; pass++) {
                for (int b = 0; b < ORL_BLOCKS && to < 0; b++) {
                    if (free >> b & 1 && holds_effect(b) && !put[b] && (pass || !(wanted >> b & 1))) to = b;
                }
            }
        }
        if (to < 0) {
            if (at >= 0 && was[at].on && !lost) lost = f->id;
            continue;
        }
        put[to] = f;
        in[to] = at >= 0 ? was[at] : (jam_in_t){ .fav = f->id };
    }
    for (int i = 0; i < n; i++) {                        // so that the order in the chain doesn't depend on the presses
        const int b = jam_where(in, fav[i]->id);
        if (b >= 0) jam_put(st, b, fav[i], in[b].on);
    }
    for (int k = 0; k < 3; k++) {
        const uint8_t cat = (const uint8_t[]){ FX_DELAY, FX_REVERB, FX_FREEZE }[k];
        int best = -1;
        for (int b = 0; b < ORL_BLOCKS; b++) {
            if (!put[b] || fav_category(put[b]) != cat || (cat == FX_FREEZE && orl_sub(put[b]->model) > 1)) continue;
            if (best < 0 || in[b].on > in[best].on || (in[b].on == in[best].on && in[b].used > in[best].used)) best = b;
        }
        if (best >= 0) widen(st, put[best]);
    }
    return lost;
}

static uint8_t between(const jam_exp_t *e, int at) { return exp_between(e->lo, e->hi, at); }

bool jam_exp(const jam_exp_t e[EXP_PEDALS], const int at[EXP_PEDALS], const jam_in_t in[ORL_BLOCKS], int block, int i, uint8_t *value)
{
    bool hit = false;
    for (int p = 0; p < EXP_PEDALS; p++) {
        const uint8_t job = e[p].job;
        const bool mine = job == JEXP_FAV ? e[p].fav && in[block].fav == e[p].fav
                        : (block == 3 && (job == JEXP_AMP1 || job == JEXP_AMPS)) || (block == 4 && (job == JEXP_AMP2 || job == JEXP_AMPS));
        if (!mine || e[p].i != i || at[p] < 0) continue;
        *value = between(&e[p], at[p]);
        hit = true;
    }
    return hit;
}

bool jam_exp_blend(const jam_exp_t e[EXP_PEDALS], const int at[EXP_PEDALS], uint8_t *value)
{
    bool hit = false;
    for (int p = 0; p < EXP_PEDALS; p++) {
        if (e[p].job != JEXP_BLEND || at[p] < 0) continue;
        *value = between(&e[p], at[p]);
        hit = true;
    }
    return hit;
}

// ---- CPU. OpenRig's figures (pod-midi/src/tonex_cpu.rs, MIT), measured on a ToneX One with 1.4.2; the Twin Echo's is a guess.

int jam_cost(const orl_state_t *st, const tone_t *t)
{
    static const uint8_t AMP[16] = { 50, 60, 44, 70, 60, 70, 70, 70, 90, 80, 80, 90, 90, 80, 60, 70 };
    static const uint8_t FX[16][9] = {
        [1] = { 10, 10, 10, 10, 10, 10, 10, 10 },
        [FX_COMP] = { 20, 20, 20, 20, 20, 20, 20, 20 },
        [FX_DRIVE] = { 10, 10, 10, 10, 10, 10, 10, 10 },
        [FX_EQ] = { 11, 12, 11, 11, 10, 30, 30, 20 },
        [FX_FILTER] = { 20, 20, 20, 20, 20, 20, 20, 20 },
        [FX_MOD1] = { 10, 10, 10, 10, 10, 10, 5, 5 },
        [FX_MOD2] = { 20, 20, 20, 10, 10, 10, 10, 10 },
        [FX_PITCH] = { 20, 20, 38, 40, 20, 29, 55, 20 },
        [FX_DELAY] = { 50, 30, 30, 40, 30, 28, 51, 31, 50 },
        [FX_REVERB] = { 70, 70, 70, 70, 101, 30, 34, 49 },
        [FX_ACOUSTIC] = { 49, 48, 49, 49, 80, 80, 10, 49 },
        [FX_FREEZE] = { 50, 50, 10, 30, 50, 50, 50, 50 },
        [FX_BOOST] = { 10, 10, 10, 10, 41, 30, 10, 10 },
        [FX_FEEDBACK] = { 50, 60, 70, 65, 55, 40, 60, 55 },
        [FX_EXT] = { 10, 200, 141, 60, 100, 120, 51, 5 },
    };
    const bool wide = t->asset[2].a.present && t->asset[2].a.len == ORL_IR_LONG && orl_fx_c(st, 12)[1] == 0;
    int sum = 30;                                        // the pedal with nothing on
    for (int b = 0; b < ORL_BLOCKS; b++) {
        const uint8_t *fx = orl_fx_c(st, b);
        if (!fx[0]) continue;
        if (b == 3 || b == 4) sum += fx[1] ? AMP[(fx[1] - 1) & 15] : t->asset[b - 3].a.present ? 309 : 0;
        else if (b == 12) sum += wide ? 105 : 60;
        else if (b == 13) sum += wide ? 0 : 60;
        else sum += FX[orl_category(b, fx[1]) & 15][orl_sub(fx[1])];
    }
    return sum;
}
