#include "rig_jam.h"

#include <string.h>

static bool holds_effect(int b) { return b < 12 && b != 3 && b != 4; }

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
    case FX_DELAY: case FX_REVERB: case FX_PITCH: case FX_MOD1: return 2;
    case FX_ACOUSTIC: case FX_FREEZE: case FX_FEEDBACK: return 1;
    case FX_MOD2: return type == 5 ? 2 : ORL_BLOCKS;     // Rotary
    case FX_EXT: return type ? 2 : ORL_BLOCKS;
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
        if (orl_category(b, model) != cat || (by_type && orl_sub(model) != type)) continue;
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

static int rank(uint8_t cat)             // the usual order of effects
{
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

static void place(orl_state_t *st, int block, bool before)
{
    uint8_t *order = st->b + ORL_ST_ORDER, *lane = st->b + ORL_ST_LANES;
    uint8_t *at = memchr(order, block, ORL_BLOCKS);
    if (!at) return;
    memmove(at, at + 1, order + ORL_BLOCKS - 1 - at);    // the other 13
    const int n = ORL_BLOCKS - 1, mine = rank(orl_category(block, orl_fx_c(st, block)[1]));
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
        if (here && holds_effect(order[i]) && rank(orl_category(order[i], orl_fx_c(st, order[i])[1])) <= mine) to = i + 1;
    }
    memmove(order + to + 1, order + to, n - to);
    order[to] = (uint8_t)block;
}

static void clear(orl_state_t *st, int block)            // what is kept beside the four settings
{
    st->b[ORL_ST_TEMPO_DIV + block] = st->b[ORL_ST_OUT_VOL + block] = 0;
    memset(st->b + ORL_ST_EXT_P + block * 4, 0, 4);
    orl_eq_set_bands(st, block, NULL);
    if (block != 5) orl_eq_set_cut(st, block, NULL);
}

void jam_put(orl_state_t *st, int block, const fav_t *f, bool on)
{
    uint8_t *fx = orl_fx(st, block);
    clear(st, block);
    fx[0] = on;
    fx[1] = f->model;
    memcpy(fx + 2, f->p, 4);
    memcpy(st->b + ORL_ST_EXT_P + block * 4, f->ext, 4);
    place(st, block, f->before);
}

void jam_empty(orl_state_t *st, int block)
{
    uint8_t *fx = orl_fx(st, block);
    clear(st, block);
    fx[0] = 0;
    fx[1] = FAV_MODEL(FX_EQ, 0);
    memset(fx + 2, 64, 4);
}
