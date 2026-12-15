#pragma once

#include <stdbool.h>

void ui_build(void);                    // with the LVGL lock held
void ui_nav(bool next, bool down);      // the two switches under the screen, from the switch task
