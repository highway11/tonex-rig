// The pedal's 16 slots as a window on the song library: decides what to load where. Plain C.
#pragma once

#include <stdbool.h>
#include <stdint.h>

#define WIN_SLOTS    16
#define WIN_MAX_DUAL 6           // slots with a second amp capture. One more and the pedal silently
#define WIN_MAX_WIDE 4           // drops Amp 2 somewhere else. Same for Cab 2 and long IRs.

typedef struct {
    uint64_t key;                // sound wanted or held; 0 = none or unknown
    uint64_t base;               // same tone, whatever the tempo
    bool     dual, wide;
    uint32_t used;               // slots: when it was last wanted, for choosing what to drop
} win_t;

int win_find(const win_t slot[WIN_SLOTS], uint64_t key);          // -1 = not loaded
int win_find_base(const win_t slot[WIN_SLOTS], uint64_t base);

// The next load, with `need` in order of importance. Never picks a slot in `sounding`, never drops
// something more important, never exceeds the limits. False when there is nothing (more) to do.
bool win_next(const win_t slot[WIN_SLOTS], const win_t *need, int n, uint32_t sounding, int *need_i, int *slot_i);
