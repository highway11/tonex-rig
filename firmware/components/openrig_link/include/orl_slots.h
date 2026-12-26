// Whole presets in and out of the pedal's 16 slots (RAM only). For one background task: every call
// waits for the pedal.
#pragma once

#include "esp_err.h"
#include "orl_preset.h"

esp_err_t orl_slot_assets(uint8_t slot, orl_asset_t out[ORL_KINDS]);
esp_err_t orl_slot_state(uint8_t slot, orl_slot_kind_t *kind, orl_state_t *out, unsigned *extras);   // ORL_EXTRA_*, may be NULL
esp_err_t orl_slot_fxx(uint8_t slot, orl_state_t *io, bool *trigger);         // 1.4.0 and later: fills in the part from ORL_ST_FXX, as the pedal has it
esp_err_t orl_slot_data(uint8_t slot, int kind, size_t len, uint8_t *out);     // a capture or IR, checksummed

typedef struct {
    const orl_state_t *state;                             // only what the pedal's firmware can keep (tone_fx_fit, tone_eq_fit)
    const orl_asset_t *asset[ORL_KINDS];                  // NULL = none
    const uint8_t *(*data)(int kind, void *arg);          // asset[kind]->len bytes, valid until the next call
    bool (*stop)(void *arg);                              // checked every few ms; true = give up
    void *arg;
} orl_slot_write_t;

// Makes `slot` exactly this preset. After any error the slot's contents are unknown.
// ESP_ERR_NOT_FINISHED = stop() said so.
esp_err_t orl_slot_write(uint8_t slot, const orl_slot_write_t *w);

esp_err_t orl_autosave_on(bool *on);

// The audio mode (orl_mode_t) as it is now; orl_mode_set changes it until the pedal is switched off, silent for about
// 0.1 s. ESP_ERR_INVALID_RESPONSE: the pedal can't choose, or for orl_mode_set, not at this moment: try again.
esp_err_t orl_mode_get(orl_mode_t *out);
esp_err_t orl_mode_set(bool high, orl_mode_t *out);
