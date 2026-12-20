#include "rig_beat.h"

#include <math.h>

static double quarter(uint16_t bpm_x10) { return 600e6 / bpm_x10; }

bool beat_tap(beat_taps_t *t, int64_t now, uint16_t bpm_x10)
{
    if (t->n && bpm_x10 && t->bpm_x10 == bpm_x10) {
        const double q = quarter(bpm_x10), since = (double)(now - t->at), off = since - q * round(since / q);
        if (now - t->last < 2.5 * q && fabs(off) < q / 4) {
            if (t->n < UINT16_MAX) t->n++;
            t->at += llround(off / (t->n < BEAT_TAPS_MAX ? t->n : BEAT_TAPS_MAX));
            t->last = now;
            return false;
        }
    }
    *t = (beat_taps_t){ now, now, bpm_x10, 1 };
    return true;
}

int64_t beat_next_one(const beat_taps_t *t, int64_t now)
{
    const double bar = 4 * quarter(t->bpm_x10);
    return t->at + llround(bar * (floor((double)(now - t->at) / bar) + 1));
}
