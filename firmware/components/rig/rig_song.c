#include "rig_song.h"

#include <ctype.h>
#include <string.h>

const char *const ROLE_NAME[ROLES] = { "Clean", "Drive", "Lead", "Ambient" };

void song_default_buttons(int parts, btn_t out[SONG_BUTTONS])
{
    static const btn_t TOP[3] = { { BTN_TAP, 0 }, { BTN_TOGGLE, 9 }, { BTN_TOGGLE, 7 } };
    memset(out, 0, sizeof(btn_t) * SONG_BUTTONS);
    memcpy(out, TOP, sizeof(TOP));
    for (int p = 0; p < parts && p < 3; p++) out[3 + p] = (btn_t){ BTN_PART, (uint8_t)p };
    int first = 6 - parts;                                  // 4 parts: top right. 5: top middle and right.
    for (int p = 3; p < parts && p < SONG_PARTS; p++) out[first + p - 3] = (btn_t){ BTN_PART, (uint8_t)p };
}

void song_buttons(const song_t *s, btn_t out[SONG_BUTTONS])
{
    if (s->own_buttons) memcpy(out, s->button, sizeof(s->button));
    else song_default_buttons(s->parts, out);
}

static bool has(const char *s, const char *word)
{
    size_t n = strlen(word);
    for (; *s; s++) {
        size_t i = 0;
        while (i < n && tolower((unsigned char)s[i]) == word[i]) i++;
        if (i == n) return true;
    }
    return false;
}

role_t role_guess(const char *name)
{
    if (has(name, "lead") || has(name, "solo")) return ROLE_LEAD;
    if (has(name, "ambient") || has(name, "delay") || has(name, "swell")) return ROLE_AMBIENT;
    if (has(name, "crunch") || has(name, "drive") || has(name, "dist") || has(name, "fuzz") || has(name, "rhythm"))
        return ROLE_DRIVE;
    return ROLE_CLEAN;
}
