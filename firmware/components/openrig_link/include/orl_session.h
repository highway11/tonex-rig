// The live connection to the pedal: keeps it alive and knows what it is playing.
#pragma once

#include "esp_err.h"
#include "orl_codec.h"
#include "orl_preset.h"

typedef enum {
    ORL_NO_PEDAL,                // nothing plugged in, or not running OpenRig
    ORL_CONNECTING,
    ORL_READY,
} orl_link_t;

typedef struct {
    orl_link_t    link;
    orl_ping_t    ping;          // valid when link is ORL_READY
    uint32_t      pings;         // how many have come
    orl_presets_t presets;
    orl_params_t  params;
    bool          beat;          // it keeps tempo-following LFOs on a beat clock (orl_beat)
    bool          twin;          // a test build that has the Twin Echo: orl_has_twin
    orl_tuner_t   tuner;         // also when it was started on the pedal itself
    uint8_t       playing;       // slot we asked for last, else what the pedal reports (16-149: not one of ours)
    uint32_t      version;       // goes up with every change
    uint32_t      epoch;         // goes up with every connection: the slots may hold anything again
} orl_status_t;

esp_err_t orl_session_init(void);     // first, before anything else here
esp_err_t orl_session_start(void);    // takes over the USB port

void orl_get_status(orl_status_t *out);
void orl_ping_soon(void);             // asks for `ping` at once instead of within 1.5 s
uint32_t orl_levels(uint32_t since, uint8_t out[ORL_METERS]);     // orl_meters_since; returns the newest number
bool orl_dyneq_live(int block, uint8_t out[4]);   // orl_dyneq_gain
// The live spectrum of `block` (orl_spectrum_since). Asks the pedal for it when it isn't the block
// being sent, and at least once a second, so it stops 3 s after the last call. Returns the newest
// number; *frames = how many were in `out` (0 = none yet, or no pedal).
uint32_t orl_spectrum(uint8_t block, uint32_t since, uint8_t out[2][ORL_SPEC_BANDS], int *frames);
// The same analysis as loudness for the page's level column (orl_spectrum_loud): each frame of `block`
// since number `since`. Asks the pedal as orl_spectrum does, so the two are never used at the same time.
// Returns the newest number, 0 while the frames are another block's; *frames = how many are in `out`.
uint32_t orl_loudness(uint8_t block, uint32_t since, int16_t out[ORL_SPEC_KEPT][2], int *frames);

// Plays a stored preset. Returns at once; safe from any task.
esp_err_t orl_select(uint8_t slot);

// Changes to what is playing now, forgotten at the next orl_select. Safe from any task.
esp_err_t orl_block_on(uint8_t block, bool on);
esp_err_t orl_block_param(uint8_t block, uint8_t index, uint8_t value);
// Another effect in a block (not 3, 4, 12, 13: the amps and cabs). It keeps the four settings of the old one, and
// loses the further ones (ORL_ST_EXT_P) when it is of another category: send them after it.
esp_err_t orl_block_type(uint8_t block, uint8_t model);
esp_err_t orl_order(const uint8_t order[ORL_BLOCKS]);
esp_err_t orl_lanes(const uint8_t split[9], const uint8_t lanes[ORL_BLOCKS]);
// orl_state_msg's message i (1, 3, 6 or 7) of `s`, for the preset playing.
esp_err_t orl_live_settings(const orl_state_t *s, int i);
// 1.3.68 and later: the low and high cut of one EQ block other than 5 (as ORL_ST_CUT_*)
esp_err_t orl_live_eq_cut(uint8_t block, uint8_t lo, uint8_t hi, uint8_t slopes);
// 1.3.77 and later: the bands of one band EQ block (orl_eq_bands_msg)
esp_err_t orl_live_eq_bands(const orl_state_t *s, uint8_t block);
// The bands of a Dynamic EQ: `own` as in orl_dyneq_msg
esp_err_t orl_live_dyneq(const orl_state_t *s, uint8_t block, bool own);
// 1.4.0 and later: what of ORL_ST_FXX differs from `was`, the state playing
void orl_live_fxx(const orl_state_t *s, const orl_state_t *was);

// Only with orl_status_t.beat. Plays at this tempo, and: 1 = beat one is now, tremolos on the tempo start here and
// stay on it through part changes; 2 = forget that; 0 = neither.
esp_err_t orl_beat(uint8_t what, uint16_t bpm_x10);
esp_err_t orl_live_div(uint8_t block, uint8_t div);      // the note value a block's speed follows (ORL_ST_TEMPO_DIV)

// For the whole pedal, not a preset. Only orl_limiter can be written to the pedal's flash.
esp_err_t orl_split(const uint8_t split[9]);       // of the sound playing, as in orl_state_t
esp_err_t orl_volume(uint8_t value);
esp_err_t orl_trails(bool on);        // delays and reverbs ring on through a preset change (OpenRig's Trails); RAM only
esp_err_t orl_tuner(bool on);         // the pedal mutes itself meanwhile, unless set otherwise in OpenRig
esp_err_t orl_input_trim(uint8_t value);       // orl_trim_db. Sends it only if the pedal has another; the pedal doesn't save it
// The output limiter: ceiling 0-127 in steps of 0.1 dB, 127 = 0 dB. Sends only what the pedal doesn't have yet: with
// OpenRig installed it saves a change to its flash a second later. Started in RAM it writes nothing.
esp_err_t orl_limiter(bool on, uint8_t ceiling);

// Restarts the pedal: to_loader into its boot ROM loader (orl_usb_loader_run then starts a firmware in
// its RAM), else into the firmware installed in its flash. Neither writes flash. The link drops.
esp_err_t orl_restart(bool to_loader);

uint32_t orl_sounding(void);          // bit n = slot n may be audible, ORL_ELSEWHERE another preset; 0 = not known

// ---- For one background task only: these wait for the pedal's answers.

// Sends a command and waits for its answer. match_at >= 0 also wants reply[match_at] == match.
esp_err_t orl_request(orl_level_t level, uint8_t cmd, const uint8_t *payload, size_t n, uint8_t ack, int match_at,
                      uint8_t match, uint8_t reply[ORL_MAX_FROM_PEDAL], size_t *len);
// Sends without waiting. orl_barrier returns once the pedal has handled everything sent before it.
esp_err_t orl_post(orl_level_t level, uint8_t cmd, const uint8_t *payload, size_t n);
esp_err_t orl_barrier(void);
