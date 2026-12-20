// Where beat one is, from taps on the quarter notes of a known tempo. Plain C.
#pragma once

#include <stdbool.h>
#include <stdint.h>

#define BEAT_TAPS_MAX 8          // the newest count for at least an eighth

typedef struct {
    int64_t  at, last;           // beat one, as the taps so far say (us); the last tap
    uint16_t bpm_x10;
    uint16_t n;                  // taps; 0 = none
} beat_taps_t;

// Counts a tap. True: beat one is this very moment. That is the first tap, and any that can't be one more in the
// row: after 2.5 beats without, more than a quarter of a beat off, or at another tempo. False: t->at is now the
// average, so one early or late tap counts for less.
bool beat_tap(beat_taps_t *t, int64_t now, uint16_t bpm_x10);
int64_t beat_next_one(const beat_taps_t *t, int64_t now);      // the next downbeat after now, in 4/4
