// OpenRig messages for the ToneX One (pedal firmware 1.3.60, 1.3.68, 1.3.73, 1.3.75, 1.3.81, 1.3.83
// and 1.4.1). Plain C, no ESP-IDF, so it is tested on the PC (test/test_codec.c). Same rules as tools/probe/codec.py.
#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#define ORL_MAX_TO_PEDAL   320   // longest message the pedal accepts, F0..F7
#define ORL_MAX_FROM_PEDAL 700   // longest reply: 669, 1.3.81's preset with ten Dynamic or band EQ blocks
#define ORL_SLOTS          16    // the ones we use: 1.4.1 has 150 presets, the first 16 as before
#define ORL_ELSEWHERE      (1u << ORL_SLOTS)   // in a mask of slots: a preset we don't use is playing
#define ORL_BLOCKS         14
#define ORL_TRIGGER        11    // bytes of the Level Trigger's settings (1.4.4)
#define ORL_NAME_MAX       24

enum {                           // replies
    ORL_RX_PING    = 0x41,
    ORL_RX_METERS  = 0x42,       // 25 times a second while we ping
    ORL_RX_TUNER   = 0x49,
    ORL_RX_PARAM   = 0x5D,       // one pedal setting changed
    ORL_RX_ERROR   = 0x5F,
    ORL_RX_HELLO   = 0x65,
    ORL_RX_PRESETS = 0x66,
    ORL_RX_PARAMS  = 0x77,       // all of them
    ORL_RX_MODE = 0x53,          // the answer to 0x6B; to <10> it starts with 10 (orl_parse_mode)
    ORL_RX_SPECTRUM = 0x7A,      // 25 times a second for 3 s after each 0x53 <block> (1.3.54)
};

enum { ORL_P_VOLUME = 18, ORL_P_ONE_VOLUME = 23, ORL_P_TRIM = 25, ORL_P_TRAILS = 29, ORL_P_TUNER = 30,
       ORL_P_LIMITER = 42, ORL_P_CEILING = 43 };    // pedal settings we use

// ORL_RESTART: only the pedal's two restarts, "into its boot ROM loader" (to start a firmware in RAM,
// orl_bundle.h) and "into the firmware installed in its flash". Neither writes flash.
typedef enum { ORL_READ = 0, ORL_LIVE = 1, ORL_SLOT = 2, ORL_RESTART = 3 } orl_level_t;

// The safety gate. True only for messages we may send: nothing that writes flash (but the output limiter's
// settings, on a pedal with OpenRig installed) or installs firmware, and no slot writes to a slot in `sounding` (bit n = slot n, ORL_ELSEWHERE) or while it is 0.
bool orl_allowed(const uint8_t *m, size_t len, orl_level_t level, uint32_t sounding);

// Builds F0 7D 4E 32 <cmd> <payload> F7. Returns the length, 0 if it does not fit or a payload
// byte is above 0x7F. `out` holds ORL_MAX_TO_PEDAL bytes.
size_t orl_msg(uint8_t *out, uint8_t cmd, const uint8_t *payload, size_t n);

size_t orl_pack7(const uint8_t *raw, size_t n, uint8_t *out);   // returns bytes written
size_t orl_unpack7(const uint8_t *in, size_t n, uint8_t *out);

// Pedal firmware versions this controller was checked against. 1.3.61 and later keep three more
// records per preset (Dynamic EQ, NAM calibration, Low/High Cut of further EQ blocks), which a slot
// write must reset (orl_slot_write), and the stored-preset reply is 55 bytes longer. 1.3.73 adds the
// reverb extras (Shimmer Plate interval) and each Dynamic EQ block's own bands to it; 1.3.75 is the same
// to us. 1.3.77 and later give each graphic or parametric EQ block bands of its own (checked: 1.3.81 and
// 1.3.83). 1.4.0 and later have more effects, and an output level, up to four more settings per block and
// three switches for each preset, which no other message carries or resets (checked: 1.4.1). 1.4.18 has the wideners
// and the Attack Doubler (tone_widens).
typedef enum { ORL_FW_UNKNOWN = 0, ORL_FW_60, ORL_FW_68, ORL_FW_73, ORL_FW_81, ORL_FW_141, ORL_FW_142, ORL_FW_145, ORL_FW_1418 } orl_fw_t;   // in order: compare with >=
orl_fw_t orl_fw(const uint8_t fw[3]);

typedef struct {
    uint8_t  fw[3];
    uint8_t  active;             // preset playing: a slot, or 16-149 on 1.4.0 and later
    uint8_t  cpu;                // percent
    uint8_t  temp;               // of the processor in degrees C (1.3.81 on), 0 = not known
    uint16_t filled;             // bit n = slot n holds a preset
    bool     installed;          // running from flash, not a RAM test
} orl_ping_t;

typedef struct {
    uint8_t active;
    char    name[ORL_SLOTS][ORL_NAME_MAX + 1];   // "" = empty slot
} orl_presets_t;

typedef struct {
    bool    known;
    uint8_t volume;
    bool    one_volume;          // one volume for all presets, the pedal's knob (OpenRig's default)
    bool    has_trim;
    uint8_t trim;                // the guitar's level into every sound (orl_trim_db)
    bool    has_limiter;         // it told us these two
    bool    limiter;             // the output limiter, at the very end of every sound (off by default)
    uint8_t ceiling;             // steps of 0.1 dB, 127 = 0 dB
} orl_params_t;

typedef struct {
    bool    on, locked;          // locked = hears a note
    uint8_t note;                // MIDI, 69 = A4
    int8_t  cents;
} orl_tuner_t;

// Highest levels: guitar in, pedal out, then after each block that is on. Steps of 0.5 dB: 127 = 0 dB
// or more, 0 = -63.5 dB or less. Last: how far the pedal's output limiter turned down, also 0.5 dB.
// Then each effect slot's compressor meters (OpenRig's fx_take_comp_meters), slots in block order
// without the two amps (0 1 2 5 6 7 8 9 10 11), 64 when that slot runs no compressor: ORL_COMP_GAIN + slot
// is what it does to the level, out against in, as 64 + 2 x dB (below 64: turned down); ORL_COMP_IN +
// slot and ORL_COMP_OUT + slot are its peak in and out, in the same steps as the levels.
// (1.3.68 adds four Dynamic EQ band meters at the end, 1.3.73 four more per slot: only the newest of those are kept, orl_dyneq_gain.)
#define ORL_COMPS      10
#define ORL_COMP_GAIN  (2 + ORL_BLOCKS + 1)
#define ORL_COMP_IN    (ORL_COMP_GAIN + ORL_COMPS)
#define ORL_COMP_OUT   (ORL_COMP_IN + ORL_COMPS)
#define ORL_METERS     (ORL_COMP_OUT + ORL_COMPS)
#define ORL_METER_KEPT 64        // 2.5 s
typedef struct {
    uint32_t n;                  // how many came in
    uint8_t  v[ORL_METER_KEPT][ORL_METERS];
    uint8_t  dyn[ORL_COMPS][4];  // what each slot's Dynamic EQ does to its bands: 64 + 2 x dB
    bool     has_dyn;
} orl_meters_t;
bool orl_parse_meters(const uint8_t *m, size_t len, orl_meters_t *io);      // adds one
// The highest of each since number `since` (for the compressor gains: the furthest from 64), so nobody
// misses a peak or takes it from another reader.
// A `since` we can't know (first time, or from before a restart) gives the last few.
bool orl_dyneq_gain(const orl_meters_t *in, int block, uint8_t out[4]);      // false: not a block with an effect, or older firmware
void orl_meters_since(const orl_meters_t *in, uint32_t since, uint8_t out[ORL_METERS]);

// The pedal's Input Trim, after its converters: -15 to +15 dB, 64 = 0 dB (dsp_set_input_trim_cc in OpenRig's dsp.c).
#define ORL_TRIM_0 64
float orl_trim_db(uint8_t trim);
// What the guitar's level (the first meter, measured after the trim) says about how it is set.
typedef enum {
    ORL_IN_FINE,
    ORL_IN_LOUD,                 // at the top only because of the trim, as far as we can tell
    ORL_IN_OVER,                 // the guitar is at the top of the converters: no trim can undo that
} orl_input_t;
orl_input_t orl_input(uint8_t level, uint8_t trim, float *guitar_db);     // guitar_db: before the trim; at 127 at least that

// Live spectrum of one block's input and output, for the EQ graph (OpenRig's spectrum.h): 64 log bands
// from 20 Hz to 20 kHz, band k from 20 * 1000^(k/64) Hz, energy per band. 0 = -96 dBFS, 127 = 0 dBFS.
#define ORL_SPEC_BANDS 64
#define ORL_SPEC_KEPT  8         // 0.3 s
typedef struct {
    uint32_t n;                  // how many came in
    uint8_t  block;              // of the newest
    uint8_t  v[ORL_SPEC_KEPT][2][ORL_SPEC_BANDS];   // input, output
    int16_t  k[ORL_SPEC_KEPT][2];                   // their loudness (orl_spectrum_kdb)
} orl_spectrum_t;
bool orl_parse_spectrum(const uint8_t *m, size_t len, orl_spectrum_t *io);  // adds one; a new block starts over
// The highest of each band since number `since` (as orl_meters_since). Returns how many there were.
int orl_spectrum_since(const orl_spectrum_t *in, uint32_t since, uint8_t out[2][ORL_SPEC_BANDS]);
// The loudness of one frame's input or output, for the web page's level column: the bands' energy summed
// with the K weighting of ITU-R BS.1770 (its two filters at 48 kHz, taken at the middle of each band), in
// tenths of a dB against a full-scale sine. A frame covers 43 ms. ORL_SPEC_SILENT: every band at the bottom.
#define ORL_SPEC_SILENT (-1000)
int16_t orl_spectrum_kdb(const uint8_t bands[ORL_SPEC_BANDS]);
// Each frame's loudness since number `since`, oldest first, [input, output]. A `since` past the newest
// (the block changed, so the numbers started over) gives all that are kept. Returns how many.
int orl_spectrum_loud(const orl_spectrum_t *in, uint32_t since, int16_t out[ORL_SPEC_KEPT][2]);

bool orl_parse_params(const uint8_t *m, size_t len, orl_params_t *io);      // changes only what it finds
bool orl_parse_tuner(const uint8_t *m, size_t len, orl_tuner_t *out);
bool orl_parse_beat(const uint8_t *m, size_t len);   // the answer to hello: it has the beat clock (0x4F 04)
bool orl_parse_twin(const uint8_t *m, size_t len);   // likewise: a test build of ours that has the Twin Echo
// The Twin Echo came with 1.4.16. Our test build has it too, and reports 1.4.14 like the official one without it: `says`.
bool orl_has_twin(const uint8_t fw[3], bool says);

// How many samples the pedal works on at a time (OpenRig's pull request 176; its number, 1.4.20, says nothing: the one
// released under it doesn't have this). Low Latency: 12, the converters at 192 kHz. High Headroom: 48 at 48 kHz, which
// takes less CPU and adds about 3 ms. False: this pedal can't choose.
typedef struct { bool high; uint8_t block; } orl_mode_t;
bool orl_parse_mode(const uint8_t *m, size_t len, orl_mode_t *out);
bool orl_parse_ping(const uint8_t *m, size_t len, orl_ping_t *out);
bool orl_parse_presets(const uint8_t *m, size_t len, orl_presets_t *out);

// USB-MIDI carries SysEx in 4-byte packets.
size_t orl_usb_pack(const uint8_t *m, size_t len, uint8_t *out, size_t max);   // 0 = no room

typedef struct {
    uint8_t buf[ORL_MAX_FROM_PEDAL];
    size_t  len;
    bool    open;
} orl_rx_t;

typedef void (*orl_on_msg_t)(const uint8_t *m, size_t len, void *arg);

// Feeds USB-MIDI packets; calls `cb` for every complete OpenRig message.
void orl_usb_unpack(orl_rx_t *rx, const uint8_t *data, size_t n, orl_on_msg_t cb, void *arg);
