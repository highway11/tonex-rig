// Test firmware for the pedal: an OpenRig build (tools/pedal_bundle.py) that the controller starts in
// the pedal's RAM through its boot ROM loader. Nothing is written to the pedal's flash: switching the
// pedal off, or "back to installed", brings back the firmware installed there. All safe from any task.
#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "esp_err.h"

void pedalfw_start(void);                        // after store_start and orl_session_init

// NULL = kept, else why not (for people), also while a start is under way.
const char *pedalfw_put(const uint8_t *d, size_t n);
esp_err_t pedalfw_delete(void);
esp_err_t pedalfw_run(void);                     // restart the pedal with the test firmware
esp_err_t pedalfw_installed(void);               // restart the pedal with its installed firmware
void pedalfw_auto(bool on);                      // start it whenever the pedal comes up installed (once per power-up)

char *pedalfw_json(void);                        // free() it
bool pedalfw_note(char *out, size_t max);        // what the screen says while it works; false = nothing
