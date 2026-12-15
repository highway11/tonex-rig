// Which footswitch is which: learned once by pressing them in turn, kept in NVS.
#pragma once

#include <stdbool.h>
#include <stdint.h>

#define SWITCHES   8             // 0-2 top row, 3-5 bottom row, 6 and 7 under the screen
#define FOOT_PREV  6
#define FOOT_NEXT  7

void foot_load(void);            // starts learning if nothing is saved yet
int  foot_number(uint8_t pin);   // -1 = not one of ours

void foot_learn(bool start);     // false = cancel
const char *foot_learning(void); // the switch to press now, NULL = not learning
bool foot_learn_press(uint8_t pin);   // true = the press was used for learning
