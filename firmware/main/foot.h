// Which footswitch is which: learned once by pressing them in turn, kept in NVS.
#pragma once

#include <stdbool.h>
#include <stdint.h>

#define SWITCHES   10            // 0-2 top row, 3-5 bottom row, 6 and 7 change song, 8 and 9 extra (not every board has them)
#define FOOT_MIN   8
#define FOOT_PREV  6
#define FOOT_NEXT  7

void foot_load(void);            // starts learning if nothing is saved yet
int  foot_number(uint8_t pin);   // -1 = not one of ours

void foot_learn(bool start);     // false = stop. Kept then: what was learned, if only extra ones are missing, else what was before
void foot_learn_extra(void);     // only those two
bool foot_learn_done(void);      // stopping now would keep what was learned
const char *foot_learning(void); // the switch to press now, NULL = not learning
bool foot_learn_press(uint8_t pin);   // true = the press was used for learning
