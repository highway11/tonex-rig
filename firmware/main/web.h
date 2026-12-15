// The web page and its API (see web/README.md). Runs while WiFi is on.
#pragma once

#include <stdbool.h>

void web_start(void);
void web_stop(void);
bool web_running(void);
