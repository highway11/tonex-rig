// Songs, parts, buttons and setlists. Plain C.
#pragma once

#include <stdbool.h>
#include <stdint.h>

#include "rig_tone.h"

#define SONG_PARTS     6
#define SONG_BUTTONS   6         // 0-2 top row, 3-5 bottom row
#define SONG_NAME_MAX  48
#define PART_NAME_MAX  24
#define SET_SONGS_MAX  80

typedef enum { ROLE_CLEAN, ROLE_DRIVE, ROLE_LEAD, ROLE_AMBIENT, ROLES } role_t;
extern const char *const ROLE_NAME[ROLES];

typedef enum {
    BTN_NONE,
    BTN_PART,                    // arg = part 0-5
    BTN_TAP,
    BTN_TOGGLE,                  // arg = effect category, on/off
    BTN_HOLD,                    // arg = effect category, switched while held
    BTN_ONE,                     // beat one is now: tremolos on the song's tempo start here (orl_beat)
    BTN_TYPES
} btn_type_t;
typedef struct { uint8_t type, arg; } btn_t;

#define TONE_NONE 0xFFFF         // part_t.tone: no sound chosen yet. What played before plays on.

typedef struct {
    char     name[PART_NAME_MAX];
    uint8_t  role;
    bool     cut;                // switching to it cuts the delay and reverb tails of what played before
    uint16_t tone;               // 0 = use the tone chosen for the role, or TONE_NONE
    uint8_t  tweaks;
    tweak_t  tweak[TWEAKS_MAX];
} part_t;

typedef struct {
    uint16_t id;                 // 1..
    char     name[SONG_NAME_MAX];
    uint16_t bpm_x10;
    uint8_t  delay_div;          // rig_tone.h
    uint8_t  parts;
    part_t   part[SONG_PARTS];
    bool     own_buttons;        // else song_default_buttons
    btn_t    button[SONG_BUTTONS];
} song_t;

typedef struct {
    char     name[SONG_NAME_MAX];
    uint16_t count;
    uint16_t song[SET_SONGS_MAX];  // song ids; 0 = break
} setlist_t;

// Parts on the bottom row; tap, delay and Mod 2 on top. Parts 4-6 take the top row from the right,
// so tap tempo is the last to go.
void song_default_buttons(int parts, btn_t out[SONG_BUTTONS]);
void song_buttons(const song_t *s, btn_t out[SONG_BUTTONS]);
role_t role_guess(const char *name);   // which role a tone's name suggests
