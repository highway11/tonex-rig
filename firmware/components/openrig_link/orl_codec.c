#include "orl_codec.h"

#include <math.h>
#include <stdlib.h>
#include <string.h>

static const uint8_t HEADER[4] = { 0xF0, 0x7D, 0x4E, 0x32 };

size_t orl_msg(uint8_t *out, uint8_t cmd, const uint8_t *payload, size_t n)
{
    if (n + 6 > ORL_MAX_TO_PEDAL || cmd > 0x7F) return 0;
    memcpy(out, HEADER, 4);
    out[4] = cmd;
    for (size_t i = 0; i < n; i++) {
        if (payload[i] > 0x7F) return 0;
        out[5 + i] = payload[i];
    }
    out[5 + n] = 0xF7;
    return n + 6;
}

size_t orl_pack7(const uint8_t *raw, size_t n, uint8_t *out)
{
    size_t o = 0;
    for (size_t i = 0; i < n; i += 7) {
        size_t grp = (n - i < 7) ? n - i : 7, msbs = o++;
        out[msbs] = 0;
        for (size_t k = 0; k < grp; k++) {
            if (raw[i + k] & 0x80) out[msbs] |= (uint8_t)(1u << k);
            out[o++] = raw[i + k] & 0x7F;
        }
    }
    return o;
}

size_t orl_unpack7(const uint8_t *in, size_t n, uint8_t *out)
{
    size_t o = 0;
    for (size_t i = 0; i < n; i += 8) {
        for (size_t k = 0; k < 7 && i + 1 + k < n; k++) {
            out[o++] = (uint8_t)(in[i + 1 + k] | (((in[i] >> k) & 1u) << 7));
        }
    }
    return o;
}

static bool one_of(uint8_t v, const uint8_t *list, size_t n)
{
    return memchr(list, v, n) != NULL;
}
#define ONE_OF(v, ...) one_of((v), (const uint8_t[]){ __VA_ARGS__ }, sizeof((uint8_t[]){ __VA_ARGS__ }))

bool orl_allowed(const uint8_t *m, size_t len, orl_level_t level, uint32_t sounding)
{
    if (len < 6 || len > ORL_MAX_TO_PEDAL || memcmp(m, HEADER, 4) != 0 || m[len - 1] != 0xF7) return false;
    for (size_t i = 1; i < len - 1; i++) {
        if (m[i] > 0x7F) return false;
    }
    const uint8_t cmd = m[4], *p = m + 5;
    const size_t n = len - 6;

    // Restarts: 0x7F "SDP" (boot ROM loader, RAM only) and 0x7F "RUN" (the installed firmware), nothing else
    if (cmd == 0x7F) {
        return level == ORL_RESTART && n == 3 && (memcmp(p, "SDP", 3) == 0 || memcmp(p, "RUN", 3) == 0);
    }
    if (level == ORL_RESTART) return false;

    // Reads
    if (ONE_OF(cmd, 0x01, 0x19, 0x22, 0x25, 0x28, 0x2A, 0x2C, 0x2D, 0x33, 0x4C, 0x55, 0x56)) return true;
    if (cmd == 0x5C) return n == 1;                  // 1.3.68: which EQ blocks have their own cuts
    if (cmd == 0x53) return n == 1 && (p[0] < ORL_BLOCKS || p[0] == 0x7F);   // live spectrum of a block, 0x7F off
    if (cmd == 0x36) return n == 2 && p[0] == 5;     // the other sub-commands write flash
    // 1.4.0's settings: <what> <0 ask, 1 set> <slot or 0x7F> <values>, or <7> <slot> to ask for all of a preset's.
    // Only these sets: 5 and 6, the pedal's footswitch, are written to flash at once.
    // The audio mode (orl_parse_mode): <10> <0> asks, <10> <1> <mode> <0> sets it until the pedal is switched off. A 1 at
    // the end, or nothing there, would write it to flash.
    if (cmd == 0x6B && n == 2) return (p[0] == 7 && (p[1] < ORL_SLOTS || p[1] == 0x7F)) || (p[0] == 10 && p[1] == 0);
    if (cmd == 0x6B && p[0] == 10) return level >= ORL_LIVE && n == 4 && p[1] == 1 && p[2] <= 1 && p[3] == 0;
    const bool fxx = cmd == 0x6B && n > 3 && p[1] == 1
        && ((p[0] == 1 && n == 5) || (p[0] == 2 && n == 4 + ORL_BLOCKS && p[3] == 0x7F) ||
            (p[0] == 3 && n == 8 && p[3] < ORL_BLOCKS) || (p[0] == 4 && n == 4) || (p[0] == 8 && n == 3 + ORL_TRIGGER));
    if (cmd == 0x6B && !fxx) return false;
    for (size_t i = 3; p[0] == 8 && fxx && i < n; i++) if (p[i]) return false;       // the Level Trigger: only switched off
    if (fxx && p[2] == 0x7F) return level >= ORL_LIVE;                                 // of the preset playing: RAM only
    // 0x02 (audio counters) is harmless to flash but stalls the audio for 12 ms: not here.

    // Changes to the sound being played
    if (ONE_OF(cmd, 0x18, 0x27, 0x30, 0x31)) return level >= ORL_LIVE;
    // The split, also with each block's lane; the chain's order; another effect in a block (0x37, without the
    // pedal's own rules and memory of 0x18). All RAM only (dsp_set_split_cfg, dsp_set_chain_order, dsp_set_fx_model).
    if (cmd == 0x38) {
        for (size_t i = 9; i < n; i++) if (p[i] > 3) return false;
        return level >= ORL_LIVE && (n == 9 || n == 9 + ORL_BLOCKS);
    }
    if (cmd == 0x32) {
        uint32_t seen = 0;
        for (size_t i = 0; i < n; i++) seen |= p[i] < ORL_BLOCKS ? 1u << p[i] : 0;
        return level >= ORL_LIVE && n == ORL_BLOCKS && seen == (1u << ORL_BLOCKS) - 1;
    }
    if (cmd == 0x37) return level >= ORL_LIVE && n == 2 && p[0] < 12 && p[0] != 3 && p[0] != 4;     // not the amps and cabs
    // Others persist (29, Trails: RAM only; 25, Input Trim: not saved by itself, dsp_set_input_trim_cc). So do 42 and 43, the
    // output limiter, when the pedal runs from its flash: the one exception, which the user chose. It rewrites the pedal's settings, never its presets (persist_save_header_settings).
    if (cmd == 0x26) return level >= ORL_LIVE && n == 2 && ONE_OF(p[0], 18, 23, ORL_P_TRIM, 29, 30, ORL_P_LIMITER, ORL_P_CEILING);
    // EQ bands and cuts, delay and reverb settings, 4-tap taps of the preset playing (0x7F): RAM only
    // (dsp_set_eq_ext, dsp_set_fx_tone, dsp_set_mtap with -1 in OpenRig's dsp.c), gone at the next change
    // (0x3F has 9 bytes since 3.9: the 9th, the Shimmer Plate's interval, is ignored before 1.3.71)
    // 0x3B with a 36th byte (1.3.77): the bands of that EQ block alone
    if (cmd == 0x3B && n == 36 && (p[35] >= 12 || p[35] == 3 || p[35] == 4)) return false;
    if (cmd == 0x3B && n == 36 && p[0] == 0x7F) return level >= ORL_LIVE;
    if (ONE_OF(cmd, 0x3B, 0x3F, 0x4B) && n > 0 && p[0] == 0x7F) {
        return level >= ORL_LIVE && n == (cmd == 0x3B ? 35u : cmd == 0x3F ? 9u : 24u);
    }
    // 0x57: the bands of the Dynamic EQs of the preset playing (dsp_set_dyneq with -1), with a 34th byte of that block alone: RAM only
    if (cmd == 0x57 && n == 34 && (p[33] >= 12 || p[33] == 3 || p[33] == 4)) return false;
    if (cmd == 0x57 && n > 0 && p[0] == 0x7F) return level >= ORL_LIVE && (n == 33 || n == 34);
    // The beat clock (orl_parse_beat): 4 <what> [<BPM x 10>] and 2 <0x7F> <block> <division>, RAM only. 0 and 1 store the BPM.
    if (cmd == 0x4F && n > 1 && p[0] == 4) return level >= ORL_LIVE && p[1] <= 2 && (n == 2 || n == 4);
    if (cmd == 0x4F && n == 4 && p[0] == 2 && p[1] == 0x7F) return level >= ORL_LIVE && p[2] < ORL_BLOCKS && p[3] <= 6;
    // 1.3.68: the cuts of one EQ block of the preset playing (dsp_set_eq_cut_block with -1), RAM only
    if (cmd == 0x5B && n > 0 && p[0] == 0x7F) {
        return level >= ORL_LIVE && n == 5 && p[1] < 12 && p[1] != 3 && p[1] != 4;
    }

    // Slot writes
    if (level < ORL_SLOT || n == 0) return false;
    uint8_t slot;
    if ((cmd == 0x57 && n != 33 && n != 34) || (cmd == 0x59 && n != 10) || (cmd == 0x5B && n != 5)) return false;
    if (ONE_OF(cmd, 0x10, 0x11, 0x13, 0x14, 0x15, 0x17, 0x35, 0x3B, 0x3C, 0x3F, 0x4B, 0x57, 0x59, 0x5B)) {
        slot = p[0];                                 // 0x7F would be the live preset: refused below
    } else if (fxx) {
        slot = p[2];
    } else if (cmd == 0x12 || cmd == 0x16) {
        if (!(p[0] & 0x40)) return false;            // commits must be silent
        slot = p[0] & 0x3F;
    } else if (cmd == 0x4F) {
        if (n != 2 + ORL_BLOCKS || p[0] != 3) return false;   // ops 0 and 1 write flash later
        slot = p[1];
    } else {
        return false;
    }
    return slot < ORL_SLOTS && sounding != 0 && !(sounding & (1u << slot));
}

orl_fw_t orl_fw(const uint8_t fw[3])
{
    if (fw[0] == 1 && fw[1] == 4) {
        return fw[2] == 1 ? ORL_FW_141 : fw[2] == 2 ? ORL_FW_142 : fw[2] == 4 || fw[2] == 5 || (fw[2] >= 7 && fw[2] <= 9) || fw[2] == 11 || fw[2] == 12 || fw[2] == 14 || fw[2] == 16 || fw[2] == 17 ? ORL_FW_145
             : fw[2] >= 18 && fw[2] <= 20 ? ORL_FW_1418 : ORL_FW_UNKNOWN;
    }
    if (fw[0] != 1 || fw[1] != 3) return ORL_FW_UNKNOWN;
    switch (fw[2]) {
    case 60: return ORL_FW_60;
    case 68: return ORL_FW_68;
    case 73:
    case 75: return ORL_FW_73;
    case 81:
    case 83: return ORL_FW_81;
    default: return ORL_FW_UNKNOWN;
    }
}

bool orl_parse_ping(const uint8_t *m, size_t len, orl_ping_t *out)
{
    // 24 bytes up to 1.3.73. Later ones add to the end (1.3.75: the board and the chip's number, 43;
    // 1.3.81: its temperature, 44; 1.4.0: the high bits of the preset playing, 45), so a newer pedal still
    // connects and orl_fw decides what it may do.
    if (len < 24 || m[4] != ORL_RX_PING || (len < 45 && m[8] >= ORL_SLOTS)) return false;
    const unsigned active = m[8] | (len >= 45 ? m[43] << 7 : 0);
    if (active > 255) return false;
    out->fw[0] = m[5];
    out->fw[1] = m[6];
    out->fw[2] = m[21];
    out->active = (uint8_t)active;
    out->cpu = m[9];
    out->filled = (uint16_t)(m[10] | (m[11] << 7) | (m[12] << 14));
    out->installed = m[22] == 1;
    out->temp = len >= 44 && m[42] < 127 ? m[42] : 0;        // 127: the pedal can't tell
    return true;
}

bool orl_parse_beat(const uint8_t *m, size_t len)
{
    return len >= 18 && m[4] == ORL_RX_HELLO && (m[15] & 1);         // features: 7 bits each, this is the eighth
}

bool orl_parse_twin(const uint8_t *m, size_t len)
{
    return len >= 18 && m[4] == ORL_RX_HELLO && (m[15] & 0x40);      // the fourteenth
}

bool orl_has_twin(const uint8_t fw[3], bool says)
{
    if (fw[0] != 1 || fw[1] != 4) return fw[0] > 1 || (fw[0] == 1 && fw[1] > 4);
    return fw[2] >= 16 || (fw[2] == 14 && says);
}

bool orl_parse_mode(const uint8_t *m, size_t len, orl_mode_t *out)
{
    if (len < 14 || m[4] != ORL_RX_MODE || m[5] != 10 || m[6] > 1 || (m[11] & 3) != 3) return false;
    *out = (orl_mode_t){ .high = m[6], .block = m[7] };
    return true;
}

bool orl_parse_presets(const uint8_t *m, size_t len, orl_presets_t *out)
{
    if (len < 8 || m[4] != ORL_RX_PRESETS || m[5] >= ORL_SLOTS || m[6] != ORL_SLOTS) return false;
    memset(out, 0, sizeof(*out));
    out->active = m[5];
    size_t i = 7, end = len - 1;
    for (int s = 0; s < ORL_SLOTS; s++) {
        if (i + 2 > end) return false;
        uint8_t flags = m[i], n = m[i + 1];
        i += 2;
        if (i + n > end) return false;
        if (flags & 1) {
            size_t keep = n < ORL_NAME_MAX ? n : ORL_NAME_MAX;
            memcpy(out->name[s], m + i, keep);
            if (keep == 0) strcpy(out->name[s], "?");   // filled, but unnamed
        }
        i += n;
    }
    return i == end;
}

size_t orl_usb_pack(const uint8_t *m, size_t len, uint8_t *out, size_t max)
{
    size_t o = 0;
    for (size_t i = 0; i < len; i += 3, o += 4) {
        size_t left = len - i, n = left < 3 ? left : 3;
        if (o + 4 > max) return 0;
        out[o] = left > 3 ? 0x04 : (uint8_t)(0x04 + n);   // 5/6/7 = ends with 1/2/3 bytes
        out[o + 1] = m[i];
        out[o + 2] = n > 1 ? m[i + 1] : 0;
        out[o + 3] = n > 2 ? m[i + 2] : 0;
    }
    return o;
}

void orl_usb_unpack(orl_rx_t *rx, const uint8_t *data, size_t n, orl_on_msg_t cb, void *arg)
{
    for (size_t i = 0; i + 4 <= n; i += 4) {
        uint8_t cin = data[i] & 0x0F;
        size_t k = cin == 0x04 || cin == 0x07 ? 3 : cin == 0x06 ? 2 : cin == 0x05 ? 1 : 0;
        for (size_t j = 0; j < k; j++) {
            uint8_t b = data[i + 1 + j];
            if (b == 0xF0) {
                rx->len = 0;
                rx->open = true;
            }
            if (!rx->open) continue;
            if (rx->len >= sizeof(rx->buf)) {     // too long to be ours: drop the whole message
                rx->open = false;
                continue;
            }
            rx->buf[rx->len++] = b;
            if (b == 0xF7) {
                rx->open = false;
                if (rx->len >= 6 && memcmp(rx->buf, HEADER, 4) == 0) cb(rx->buf, rx->len, arg);
            }
        }
    }
}

bool orl_parse_params(const uint8_t *m, size_t len, orl_params_t *io)
{
    const uint8_t *v;
    int first, n;
    if (len == 8 && m[4] == ORL_RX_PARAM) first = m[5], n = 1, v = m + 6;
    else if (len >= 8 && m[4] == ORL_RX_PARAMS && len == (size_t)m[6] + 8) first = m[5], n = m[6], v = m + 7;
    else return false;
    for (int i = 0; i < n; i++) {
        if (first + i == ORL_P_VOLUME) io->volume = v[i];
        else if (first + i == ORL_P_ONE_VOLUME) io->one_volume = v[i] >= 64;
        else if (first + i == ORL_P_TRIM) io->trim = v[i], io->has_trim = true;
        else if (first + i == ORL_P_LIMITER) io->limiter = v[i] >= 64;
        else if (first + i == ORL_P_CEILING) io->ceiling = v[i], io->has_limiter = true;
    }
    if (m[4] == ORL_RX_PARAMS) io->known = true;
    return true;
}

bool orl_parse_meters(const uint8_t *m, size_t len, orl_meters_t *io)
{
    // in, out, 3 x 10 for compressors, 3 for loops, 14 blocks, limiter (send_meters_sysex in main.c),
    // since 1.3.61 four Dynamic EQ bands, and since 1.3.73 four for each of the 10 effect blocks,
    // and since 1.4.4 the Level Trigger
    if ((len != 56 && len != 60 && len != 100 && len != 101) || m[4] != ORL_RX_METERS) return false;
    uint8_t *v = io->v[io->n++ % ORL_METER_KEPT];
    memcpy(v, m + 5, 2);
    memcpy(v + 2, m + 40, ORL_BLOCKS + 1);
    memcpy(v + ORL_COMP_GAIN, m + 7, 3 * ORL_COMPS);
    io->has_dyn = len >= 100;
    if (io->has_dyn) memcpy(io->dyn, m + 59, sizeof(io->dyn));
    return true;
}

bool orl_dyneq_gain(const orl_meters_t *in, int block, uint8_t out[4])
{
    if (!in->has_dyn || block < 0 || block >= 12 || block == 3 || block == 4) return false;
    memcpy(out, in->dyn[block < 3 ? block : block - 2], 4);              // fx_slot_index in OpenRig
    return true;
}

void orl_meters_since(const orl_meters_t *in, uint32_t since, uint8_t out[ORL_METERS])
{
    uint32_t count = since > in->n ? 3 : in->n - since;
    if (count > ORL_METER_KEPT) count = ORL_METER_KEPT;
    if (count > in->n) count = in->n;
    memset(out, 0, ORL_METERS);
    memset(out + ORL_COMP_GAIN, 64, ORL_COMPS);
    for (uint32_t i = in->n - count; i < in->n; i++) {
        const uint8_t *v = in->v[i % ORL_METER_KEPT];
        for (int k = 0; k < ORL_METERS; k++) {
            if (k >= ORL_COMP_GAIN && k < ORL_COMP_IN) {
                if (abs(v[k] - 64) > abs(out[k] - 64)) out[k] = v[k];
            } else if (v[k] > out[k]) out[k] = v[k];
        }
    }
}

float orl_trim_db(uint8_t trim) { return (trim - ORL_TRIM_0) * 15.0f / (trim <= ORL_TRIM_0 ? 64 : 63); }

orl_input_t orl_input(uint8_t level, uint8_t trim, float *guitar_db)
{
    const float db = (level - 127) * 0.5f, guitar = db - orl_trim_db(trim);
    if (guitar_db) *guitar_db = guitar;
    return guitar >= -0.5f ? ORL_IN_OVER : level >= 126 ? ORL_IN_LOUD : ORL_IN_FINE;
}

bool orl_parse_spectrum(const uint8_t *m, size_t len, orl_spectrum_t *io)
{
    // F0 7D 4E 32 7A <block> <64 in> <64 out> F7 (spectrum_tick in OpenRig's main.c). 0x7A is also
    // the USB host info reply, which has another length and which we never ask for.
    if (len != 6 + 2 * ORL_SPEC_BANDS + 1 || m[4] != ORL_RX_SPECTRUM || m[5] >= ORL_BLOCKS) return false;
    if (io->n && io->block != m[5]) io->n = 0;
    io->block = m[5];
    const uint32_t at = io->n++ % ORL_SPEC_KEPT;
    memcpy(io->v[at][0], m + 6, ORL_SPEC_BANDS);
    memcpy(io->v[at][1], m + 6 + ORL_SPEC_BANDS, ORL_SPEC_BANDS);
    for (int side = 0; side < 2; side++) io->k[at][side] = orl_spectrum_kdb(io->v[at][side]);
    return true;
}

// |H|^2 of a biquad (b0 b1 b2, a1 a2; a0 = 1) at w radians a sample
static double biquad_power(const double c[5], double w)
{
    const double c1 = cos(w), s1 = sin(w), c2 = cos(2 * w), s2 = sin(2 * w);
    const double nr = c[0] + c[1] * c1 + c[2] * c2, ni = c[1] * s1 + c[2] * s2;
    const double dr = 1 + c[3] * c1 + c[4] * c2, di = c[3] * s1 + c[4] * s2;
    return (nr * nr + ni * ni) / (dr * dr + di * di);
}

int16_t orl_spectrum_kdb(const uint8_t bands[ORL_SPEC_BANDS])
{
    // BS.1770's K filter at 48 kHz: a high shelf (+4 dB above about 1.5 kHz), then a high-pass at about 38 Hz
    static const double SHELF[5] = { 1.53512485958697, -2.69169618940638, 1.19839281085285, -1.69065929318241, 0.73248077421585 };
    static const double HIGH_PASS[5] = { 1.0, -2.0, 1.0, -1.99004745483398, 0.99007225036621 };
    static float weight[ORL_SPEC_BANDS], power[128];
    static bool ready;
    if (!ready) {                            // the same numbers whoever gets here first
        for (int k = 0; k < ORL_SPEC_BANDS; k++) {
            const double w = 2 * 3.14159265358979 * 20 * pow(1000, (k + 0.5) / ORL_SPEC_BANDS) / 48000;
            weight[k] = (float)(biquad_power(SHELF, w) * biquad_power(HIGH_PASS, w));
        }
        for (int v = 1; v < 128; v++) power[v] = (float)pow(10, (v * 96.0 / 127 - 96) / 10);   // a band: 0 = -96 dB, 127 = 0 dB
        ready = true;
    }
    float sum = 0;
    for (int k = 0; k < ORL_SPEC_BANDS; k++) if (bands[k]) sum += weight[k] * power[bands[k] & 0x7F];
    if (sum <= 0) return ORL_SPEC_SILENT;
    const float db10 = 100 * log10f(sum);
    return (int16_t)(db10 < ORL_SPEC_SILENT + 1 ? ORL_SPEC_SILENT + 1 : lrintf(db10));
}

int orl_spectrum_loud(const orl_spectrum_t *in, uint32_t since, int16_t out[ORL_SPEC_KEPT][2])
{
    uint32_t count = since > in->n ? in->n : in->n - since;
    if (count > ORL_SPEC_KEPT) count = ORL_SPEC_KEPT;
    for (uint32_t i = 0; i < count; i++) memcpy(out[i], in->k[(in->n - count + i) % ORL_SPEC_KEPT], sizeof(out[i]));
    return (int)count;
}

int orl_spectrum_since(const orl_spectrum_t *in, uint32_t since, uint8_t out[2][ORL_SPEC_BANDS])
{
    uint32_t count = since > in->n ? 1 : in->n - since;
    if (count > ORL_SPEC_KEPT) count = ORL_SPEC_KEPT;
    if (count > in->n) count = in->n;
    memset(out, 0, 2 * ORL_SPEC_BANDS);
    for (uint32_t i = in->n - count; i < in->n; i++) {
        for (int side = 0; side < 2; side++) {
            const uint8_t *v = in->v[i % ORL_SPEC_KEPT][side];
            for (int k = 0; k < ORL_SPEC_BANDS; k++) if (v[k] > out[side][k]) out[side][k] = v[k];
        }
    }
    return (int)count;
}

bool orl_parse_tuner(const uint8_t *m, size_t len, orl_tuner_t *out)
{
    if (len != 10 || m[4] != ORL_RX_TUNER) return false;
    *out = (orl_tuner_t){ .on = m[5], .locked = m[8], .note = m[6], .cents = (int8_t)(m[7] - 64) };
    return true;
}
