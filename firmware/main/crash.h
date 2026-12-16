// Why the controller last restarted when nobody asked it to: a crash, a watchdog or a dip in power.
// Kept over the restart in memory that survives it, and then in NVS until the next one.
#pragma once

#include <stdbool.h>
#include <stddef.h>

void crash_start(void);                  // first thing after nvs_flash_init
void crash_restarting(void);             // just before a restart we asked for
bool crash_wifi_off(void);               // crashed twice in a row in a short time: leave WiFi off
void crash_wifi_back(void);              // switched on again all the same
// "A crash (LoadProhibited) in stage after 2 h 14 min, version 3.8", or "" if there was none.
void crash_text(char *out, size_t n);
char *crash_json(void);                  // {"text","count","code","build"} or null; free() it
void crash_clear(void);                  // forget it, the count too (web page)
