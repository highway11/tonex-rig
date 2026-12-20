#include "rig_window.h"

int win_find(const win_t slot[WIN_SLOTS], uint64_t key)
{
    for (int s = 0; key && s < WIN_SLOTS; s++) {
        if (slot[s].key == key) return s;
    }
    return -1;
}

int win_find_base(const win_t slot[WIN_SLOTS], uint64_t base)
{
    for (int s = 0; base && s < WIN_SLOTS; s++) {
        if (slot[s].key && slot[s].base == base) return s;
    }
    return -1;
}

static int rank(uint64_t key, const win_t *need, int n)           // n = not needed
{
    for (int i = 0; key && i < n; i++) {
        if (need[i].key == key) return i;
    }
    return n;
}

bool win_next(const win_t slot[WIN_SLOTS], const win_t *need, int n, uint32_t sounding, int *need_i, int *slot_i)
{
    int dual = 0, wide = 0;
    for (int s = 0; s < WIN_SLOTS; s++) {
        dual += slot[s].dual;
        wide += slot[s].wide;
    }
    for (int i = 0; i < n; i++) {
        if (!need[i].key || win_find(slot, need[i].key) >= 0) continue;
        int best = -1, best_rank = 0;
        for (int s = 0; s < WIN_SLOTS; s++) {
            if (sounding >> s & 1) continue;
            if (need[i].dual && dual - slot[s].dual + 1 > WIN_MAX_DUAL) continue;
            if (need[i].wide && wide - slot[s].wide + 1 > WIN_MAX_WIDE) continue;
            int r = rank(slot[s].key, need, n);
            if (r <= i) continue;
            if (best < 0 || r > best_rank || (r == best_rank && slot[s].used < slot[best].used)) {
                best = s;
                best_rank = r;
            }
        }
        if (best >= 0) {
            *need_i = i;
            *slot_i = best;
            return true;
        }
    }
    return false;
}
