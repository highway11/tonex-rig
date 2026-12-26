// PC test: see firmware/README.md
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "orl_codec.h"

static int fails, checks;
#define CHECK(x) do { checks++; if (!(x)) { fails++; printf("FAIL line %d: %s\n", __LINE__, #x); } } while (0)

static bool ok(orl_level_t lv, uint16_t snd, uint8_t cmd, const uint8_t *p, size_t n)
{
    uint8_t m[ORL_MAX_TO_PEDAL];
    size_t len = orl_msg(m, cmd, p, n);
    return len && orl_allowed(m, len, lv, snd);
}
#define OK(lv, snd, cmd, ...) ok(lv, snd, cmd, (const uint8_t[]){ __VA_ARGS__ }, sizeof((uint8_t[]){ __VA_ARGS__ }))

static uint8_t got[ORL_MAX_FROM_PEDAL];
static size_t got_len;
static int got_n;
static void on_msg(const uint8_t *m, size_t len, void *arg)
{
    (void)arg;
    memcpy(got, m, len);
    got_len = len;
    got_n++;
}

int main(void)
{
    // pack7
    for (int n = 0; n < 300; n++) {
        uint8_t raw[300], p[360], back[360];
        for (int i = 0; i < n; i++) raw[i] = (uint8_t)rand();
        size_t k = orl_pack7(raw, n, p);
        for (size_t i = 0; i < k; i++) CHECK(p[i] < 0x80);
        CHECK(orl_unpack7(p, k, back) == (size_t)n && memcmp(raw, back, n) == 0);
    }

    // Safety gate: every command that is not on the list is refused at every level
    static const uint8_t known[] = { 0x01, 0x10, 0x11, 0x12, 0x13, 0x14, 0x15, 0x16, 0x17, 0x18, 0x19, 0x22,
                                     0x25, 0x26, 0x27, 0x28, 0x2A, 0x2C, 0x2D, 0x30, 0x31, 0x32, 0x33, 0x35, 0x36, 0x37, 0x38,
                                     0x3B, 0x3C, 0x3F, 0x4B, 0x4C, 0x4F, 0x55, 0x56, 0x6B };
    for (int cmd = 0; cmd < 128; cmd++) {
        if (memchr(known, cmd, sizeof(known))) continue;
        CHECK(!ok(ORL_SLOT, 1, (uint8_t)cmd, NULL, 0));
        for (int a = 0; a < 128; a++) CHECK(!OK(ORL_SLOT, 1, (uint8_t)cmd, (uint8_t)a, 1, 2));
    }
    for (int a = 0; a < 128; a++) {
        CHECK(OK(ORL_SLOT, 1, 0x36, (uint8_t)a, 100) == (a == 5));
        CHECK(OK(ORL_LIVE, 1, 0x26, (uint8_t)a, 64) == (a == 18 || a == 23 || a == 25 || a == 29 || a == 30 || a == 42 || a == 43));   // 25: Input Trim; 29: Trails, RAM only; 42, 43: the limiter
        CHECK(OK(ORL_SLOT, 1, 0x12, (uint8_t)a) == (a > 0x40 && a < 0x50));
        CHECK(OK(ORL_SLOT, 1, 0x3F, (uint8_t)a, 0, 127, 0, 127, 0) == (a > 0 && a < 16));
        uint8_t div[16] = { (uint8_t)a, 5 };
        CHECK(ok(ORL_SLOT, 1, 0x4F, div, 16) == (a == 3));
    }
    CHECK(!OK(ORL_SLOT, 1, 0x4F, 0, 9, 48));                      // set BPM
    CHECK(!OK(ORL_SLOT, 1, 0x4F, 1));                             // tap
    CHECK(OK(ORL_LIVE, 1, 0x4F, 4, 1, 8, 106) && OK(ORL_LIVE, 1, 0x4F, 4, 2) && !OK(ORL_READ, 1, 0x4F, 4, 1));   // beat one
    CHECK(!OK(ORL_LIVE, 1, 0x4F, 4) && !OK(ORL_LIVE, 1, 0x4F, 4, 3) && !OK(ORL_LIVE, 1, 0x4F, 4, 1, 8));
    CHECK(OK(ORL_LIVE, 1, 0x4F, 2, 0x7F, 11, 3) && !OK(ORL_LIVE, 1, 0x4F, 2, 1, 11, 3));                         // live only
    CHECK(!OK(ORL_LIVE, 1, 0x4F, 2, 0x7F, 14, 3) && !OK(ORL_LIVE, 1, 0x4F, 2, 0x7F, 11, 7) && !OK(ORL_LIVE, 1, 0x4F, 0, 9, 48));
    uint8_t hi[18] = { 0xF0, 0x7D, 0x4E, 0x32, 0x65, 1, 0, 1, 1, 4, 1, 16, 0, 14, 0x7F, 0, 0, 0xF7 };            // 1.4.1's
    CHECK(!orl_parse_beat(hi, 18));
    hi[15] = 1;
    CHECK(orl_parse_beat(hi, 18) && !orl_parse_beat(hi, 17));
    CHECK(!orl_parse_twin(hi, 18));
    hi[15] = 0x41;                                                // our 1.4.14 with the Twin Echo
    CHECK(orl_parse_twin(hi, 18) && orl_parse_beat(hi, 18) && !orl_parse_twin(hi, 17));
    static const struct { uint8_t fw[3]; bool says, has; } TWIN[] = {
        { { 1, 4, 14 }, false, false }, { { 1, 4, 14 }, true, true }, { { 1, 4, 16 }, false, true }, { { 1, 4, 17 }, false, true },
        { { 1, 4, 12 }, true, false }, { { 1, 3, 83 }, false, false }, { { 1, 5, 0 }, false, true }, { { 2, 0, 0 }, false, true } };
    for (size_t i = 0; i < sizeof(TWIN) / sizeof(TWIN[0]); i++) CHECK(orl_has_twin(TWIN[i].fw, TWIN[i].says) == TWIN[i].has);
    CHECK(!OK(ORL_SLOT, (1 << 4) | (1 << 5), 0x35, 5));           // both slots of a part change
    CHECK(!OK(ORL_SLOT, (1 << 4) | (1 << 5), 0x35, 4));
    CHECK(OK(ORL_SLOT, (1 << 4) | (1 << 5), 0x35, 6));
    CHECK(!OK(ORL_SLOT, 0, 0x35, 6));                             // playing slot unknown
    CHECK(!OK(ORL_LIVE, 1, 0x35, 6));
    CHECK(OK(ORL_LIVE, 0, 0x27, 3) && !OK(ORL_READ, 1, 0x27, 3));
    CHECK(OK(ORL_LIVE, 1, 0x38, 1, 0, 44, 96, 96, 0, 127, 0, 64) && !OK(ORL_READ, 1, 0x38, 1, 0, 44, 96, 96, 0, 127, 0, 64));
    CHECK(!OK(ORL_LIVE, 1, 0x38, 1, 0, 44));
    CHECK(OK(ORL_LIVE, 1, 0x38, 1, 0, 44, 96, 96, 0, 127, 0, 64, 0, 0, 0, 1, 2, 1, 3, 3, 3, 0, 0, 3, 1, 2));            // with the lanes
    CHECK(!OK(ORL_LIVE, 1, 0x38, 1, 0, 44, 96, 96, 0, 127, 0, 64, 0, 0, 0, 1, 2, 1, 3, 3, 3, 0, 0, 3, 1, 4));
    CHECK(!OK(ORL_LIVE, 1, 0x38, 1, 0, 44, 96, 96, 0, 127, 0, 64, 0, 0));
    CHECK(OK(ORL_LIVE, 1, 0x32, 0, 1, 2, 9, 10, 3, 4, 5, 12, 13, 6, 11, 7, 8) && !OK(ORL_READ, 1, 0x32, 0, 1, 2, 9, 10, 3, 4, 5, 12, 13, 6, 11, 7, 8));
    CHECK(!OK(ORL_LIVE, 1, 0x32, 0, 1, 2, 9, 10, 3, 4, 5, 12, 13, 6, 11, 7, 7) && !OK(ORL_LIVE, 1, 0x32, 0, 1, 2));     // each block once
    for (int b = 0; b < 128; b++) {                               // another effect: only in blocks that hold one
        CHECK(OK(ORL_LIVE, 1, 0x37, (uint8_t)b, 74) == (b < 12 && b != 3 && b != 4) && !OK(ORL_READ, 1, 0x37, (uint8_t)b, 74));
        CHECK(!OK(ORL_LIVE, 1, 0x37, (uint8_t)b) && !OK(ORL_LIVE, 1, 0x37, (uint8_t)b, 74, 1));
    }
    for (int a = 0; a < 128; a++) CHECK(OK(ORL_READ, 1, 0x53, (uint8_t)a) == (a < ORL_BLOCKS || a == 0x7F));   // live spectrum
    CHECK(!OK(ORL_SLOT, 1, 0x53, 5, 5) && !ok(ORL_SLOT, 1, 0x53, NULL, 0));

    // Live spectrum: the highest of each band since a number; a new block starts over
    {
        static orl_spectrum_t sp;
        uint8_t m[135] = { 0xF0, 0x7D, 0x4E, 0x32, 0x7A, 5 }, out[2][ORL_SPEC_BANDS];
        m[134] = 0xF7;
        for (int f = 0; f < 10; f++) {
            for (int k = 0; k < 128; k++) m[6 + k] = (uint8_t)(k == 3 ? 10 * f : k == 70 ? 90 - f : 1);
            CHECK(orl_parse_spectrum(m, sizeof(m), &sp));
        }
        CHECK(sp.n == 10 && orl_spectrum_since(&sp, 7, out) == 3 && out[0][3] == 90 && out[1][6] == 83 && out[0][0] == 1);
        CHECK(orl_spectrum_since(&sp, 0, out) == ORL_SPEC_KEPT && out[1][6] == 88);
        CHECK(orl_spectrum_since(&sp, 99, out) == 1 && out[0][3] == 90 && out[1][6] == 81);   // from before a restart
        CHECK(orl_spectrum_since(&sp, 10, out) == 0 && out[0][3] == 0);
        // Each frame's loudness too, oldest first; numbers from before a new block started over give all kept
        int16_t e[ORL_SPEC_KEPT][2];
        CHECK(orl_spectrum_loud(&sp, 8, e) == 2 && e[0][0] < e[1][0] && e[1][0] == sp.k[9 % ORL_SPEC_KEPT][0]);
        CHECK(orl_spectrum_loud(&sp, 10, e) == 0 && orl_spectrum_loud(&sp, 99, e) == ORL_SPEC_KEPT);
        uint8_t none[ORL_SPEC_BANDS] = { 0 }, top[ORL_SPEC_BANDS] = { 0 };
        top[36] = 127;                                            // a full-scale sine at 1 kHz: K adds 0.7 dB there
        CHECK(orl_spectrum_kdb(none) == ORL_SPEC_SILENT && orl_spectrum_kdb(top) >= 5 && orl_spectrum_kdb(top) <= 9);
        m[5] = 6;
        CHECK(orl_parse_spectrum(m, sizeof(m), &sp) && sp.n == 1 && sp.block == 6);
        CHECK(!orl_parse_spectrum(m, 100, &sp));                  // the USB host info reply
        m[5] = 14;
        CHECK(!orl_parse_spectrum(m, sizeof(m), &sp));
    }
    // 1.4.0's settings: only the four that stay in RAM; the footswitch's (5 and 6) go to flash at once
    for (int a = 0; a < 128; a++) {
        CHECK(OK(ORL_READ, 1, 0x6B, (uint8_t)a, 5) == (a == 7));
        CHECK(OK(ORL_READ, 1, 0x6B, 7, (uint8_t)a) == (a < ORL_SLOTS || a == 0x7F));
        for (size_t n = 3; n < 24; n++) {
            uint8_t p[24] = { (uint8_t)a, 1, 5, 0x7F };
            if (a == 3) p[3] = 2;
            const bool good = (a == 1 && n == 5) || (a == 2 && n == 4 + ORL_BLOCKS) || (a == 3 && n == 8) || (a == 4 && n == 4);
            CHECK(ok(ORL_SLOT, 1, 0x6B, p, n) == good && !ok(ORL_LIVE, 1, 0x6B, p, n) && !ok(ORL_SLOT, 1 << 5, 0x6B, p, n));
            p[2] = 0x7F;
            CHECK(ok(ORL_LIVE, 1, 0x6B, p, n) == good && !ok(ORL_READ, 1, 0x6B, p, n));
            p[1] = 0;
            CHECK(!ok(ORL_SLOT, 1, 0x6B, p, n));
        }
    }

    // The audio mode: asked for, or set with the 0 at the end that keeps it out of the flash; nothing else
    for (int a = 0; a < 128; a++) {
        CHECK(OK(ORL_READ, 1, 0x6B, 10, (uint8_t)a) == (a == 0));
        CHECK(OK(ORL_LIVE, 1, 0x6B, 10, 1, (uint8_t)a, 0) == (a < 2) && !OK(ORL_READ, 1, 0x6B, 10, 1, (uint8_t)a, 0));
        CHECK(OK(ORL_SLOT, 1, 0x6B, 10, 1, 1, (uint8_t)a) == (a == 0) && !OK(ORL_SLOT, 1, 0x6B, 10, 1, (uint8_t)a));
        CHECK(OK(ORL_SLOT, 1, 0x6B, 10, (uint8_t)a, 1, 0) == (a == 1) && !OK(ORL_SLOT, 1, 0x6B, 10, 1, 1, 0, (uint8_t)a));
    }
    {
        uint8_t m[] = { 0xF0, 0x7D, 0x4E, 0x32, 0x53, 10, 1, 48, 1, 16, 1, 3, 0x7F, 0xF7 };
        orl_mode_t o = { 0 };
        CHECK(orl_parse_mode(m, sizeof(m), &o) && o.high && o.block == 48);
        CHECK(!orl_parse_mode(m, sizeof(m) - 1, &o));
        m[11] = 1;
        CHECK(!orl_parse_mode(m, sizeof(m), &o));                 // built for one of the two only
        m[11] = 3, m[6] = 0, m[7] = 12;
        CHECK(orl_parse_mode(m, sizeof(m), &o) && !o.high && o.block == 12);
        m[5] = 7;
        CHECK(!orl_parse_mode(m, sizeof(m), &o));                 // a preset's settings
    }

    uint8_t bad[] = { 0xF0, 0x7D, 0x4E, 0x32, 0x27, 0x83, 0xF7 };
    CHECK(!orl_allowed(bad, sizeof(bad), ORL_SLOT, 1));

    // USB-MIDI packets: all lengths, split anywhere
    for (int n = 0; n <= 314; n++) {
        uint8_t m[ORL_MAX_TO_PEDAL], p[314], u[512];
        for (int i = 0; i < n; i++) p[i] = (uint8_t)(i & 0x7F);
        size_t len = orl_msg(m, 0x35, p, n), k = orl_usb_pack(m, len, u, sizeof(u));
        CHECK(len == (size_t)n + 6 && k == (len + 2) / 3 * 4);
        orl_rx_t rx = { 0 };
        got_n = 0;
        for (size_t i = 0; i < k; i += 64) orl_usb_unpack(&rx, u + i, k - i < 64 ? k - i : 64, on_msg, NULL);
        CHECK(got_n == 1 && got_len == len && memcmp(got, m, len) == 0);
    }
    uint8_t m[ORL_MAX_TO_PEDAL], u[8];
    CHECK(orl_usb_pack(m, orl_msg(m, 0x25, (uint8_t[]){ 1, 2, 3, 4 }, 4), u, sizeof(u)) == 0);

    // Ignored: zero padding, other MIDI, other makers' SysEx, a message cut off by a new one
    orl_rx_t rx = { 0 };
    got_n = 0;
    uint8_t noise[] = { 0, 0, 0, 0, 0x0B, 0xB0, 1, 2, 0x04, 0xF0, 0x41, 1, 0x05, 0xF7, 0, 0,
                        0x04, 0xF0, 0x7D, 0x4E, 0x04, 0xF0, 0x7D, 0x4E, 0x04, 0x32, 0x41, 1, 0x05, 0xF7, 0, 0 };
    orl_usb_unpack(&rx, noise, sizeof(noise), on_msg, NULL);
    CHECK(got_n == 1 && got_len == 7);

    // Real reply shape from the pedal: 1.3.60, slots 1-5 and 16 filled
    uint8_t ping[24] = { 0xF0, 0x7D, 0x4E, 0x32, 0x41, 1, 3, 16, 0, 81, 0x1F, 0, 2, 64, 64, 64, 64, 52, 0, 0, 0,
                         60, 0, 0xF7 };
    orl_ping_t g;
    CHECK(orl_parse_ping(ping, 24, &g) && g.fw[2] == 60 && g.cpu == 81 && g.filled == 0x801F && !g.installed && g.temp == 0);
    CHECK(!orl_parse_ping(ping, 23, &g));
    // 1.3.75 and 1.3.81 add the board, the chip's number and the temperature to the end
    uint8_t longer[44] = { 0 };
    memcpy(longer, ping, 23);
    longer[21] = 81, longer[42] = 45, longer[43] = 0xF7;
    CHECK(orl_parse_ping(longer, 44, &g) && orl_fw(g.fw) == ORL_FW_81 && g.cpu == 81 && g.filled == 0x801F && g.temp == 45);
    longer[42] = 127;                                        // it can't tell
    CHECK(orl_parse_ping(longer, 44, &g) && g.temp == 0);
    longer[21] = 75, longer[42] = 0xF7;
    CHECK(orl_parse_ping(longer, 43, &g) && orl_fw(g.fw) == ORL_FW_73 && g.temp == 0);

    // 1.4.0 adds the high bits of the preset playing (44 bytes before the end), above the 16 we use
    uint8_t newest[45] = { 0 };
    memcpy(newest, ping, 23);
    newest[6] = 4, newest[21] = 1, newest[8] = 20, newest[42] = 45, newest[44] = 0xF7;
    CHECK(orl_parse_ping(newest, 45, &g) && orl_fw(g.fw) == ORL_FW_141 && g.active == 20 && g.temp == 45);
    newest[43] = 1;
    CHECK(orl_parse_ping(newest, 45, &g) && g.active == 148);
    newest[43] = 2;
    CHECK(!orl_parse_ping(newest, 45, &g));
    newest[21] = 0;
    CHECK(orl_fw((uint8_t[]){ 1, 4, 0 }) == ORL_FW_UNKNOWN && orl_fw((uint8_t[]){ 1, 3, 83 }) == ORL_FW_81);
    CHECK(orl_fw((uint8_t[]){ 1, 4, 9 }) == ORL_FW_145 && orl_fw((uint8_t[]){ 1, 4, 7 }) == ORL_FW_145);
    CHECK(orl_fw((uint8_t[]){ 1, 4, 6 }) == ORL_FW_UNKNOWN && orl_fw((uint8_t[]){ 1, 4, 10 }) == ORL_FW_UNKNOWN);
    CHECK(orl_fw((uint8_t[]){ 1, 4, 11 }) == ORL_FW_145 && orl_fw((uint8_t[]){ 1, 4, 14 }) == ORL_FW_145 && orl_fw((uint8_t[]){ 1, 4, 13 }) == ORL_FW_UNKNOWN);
    CHECK(orl_fw((uint8_t[]){ 1, 4, 16 }) == ORL_FW_145 && orl_fw((uint8_t[]){ 1, 4, 17 }) == ORL_FW_145 && orl_fw((uint8_t[]){ 1, 4, 15 }) == ORL_FW_UNKNOWN);
    for (uint8_t v = 18; v <= 21; v++) CHECK(orl_fw((uint8_t[]){ 1, 4, v }) == (v <= 20 ? ORL_FW_1418 : ORL_FW_UNKNOWN));

    // 1.3.77: one EQ block's bands, live or to a silent slot; only an effect block's
    for (int a = 0; a < 128; a++) {
        uint8_t bands[37] = { 0x7F };
        bands[35] = (uint8_t)a;
        const bool block = a < 12 && a != 3 && a != 4;
        CHECK(ok(ORL_LIVE, 1, 0x3B, bands, 36) == block && !ok(ORL_READ, 1, 0x3B, bands, 36) && !ok(ORL_SLOT, 1, 0x3B, bands, 37));
        bands[0] = 5;
        CHECK(ok(ORL_SLOT, 1, 0x3B, bands, 36) == block && !ok(ORL_LIVE, 1, 0x3B, bands, 36) && !ok(ORL_SLOT, 1 << 5, 0x3B, bands, 36));
    }

    uint8_t pr[200] = { 0xF0, 0x7D, 0x4E, 0x32, 0x66, 2, 16 };
    size_t i = 7;
    for (int s = 0; s < 16; s++) {
        if (s == 3) {
            memcpy(pr + i, "\x01\x05Vox/M", 7);
            i += 7;
        } else {
            pr[i++] = 0;
            pr[i++] = 0;
        }
    }
    pr[i++] = 0xF7;
    orl_presets_t ps;
    CHECK(orl_parse_presets(pr, i, &ps) && ps.active == 2 && !strcmp(ps.name[3], "Vox/M") && !ps.name[4][0]);
    for (size_t cut = 1; cut < i; cut++) CHECK(!orl_parse_presets(pr, i - cut, &ps));

    {   // the pedal's settings: all of them (30 values before 1.3.71), and one that changed
        uint8_t m[64] = { 0xF0, 0x7D, 0x4E, 0x32, ORL_RX_PARAMS, 14, 30 };
        orl_params_t p = { 0 };
        m[7 + ORL_P_VOLUME - 14] = 80, m[7 + ORL_P_LIMITER - 14] = 127, m[7 + ORL_P_CEILING - 14] = 117, m[7 + ORL_P_TRIM - 14] = 70, m[37] = 0xF7;
        CHECK(orl_parse_params(m, 38, &p) && p.known && p.volume == 80 && !p.one_volume && p.has_limiter && p.limiter && p.ceiling == 117 && p.has_trim && p.trim == 70);
        const uint8_t one[8] = { 0xF0, 0x7D, 0x4E, 0x32, ORL_RX_PARAM, ORL_P_TRIM, 40, 0xF7 };
        CHECK(orl_parse_params(one, 8, &p) && p.trim == 40 && p.volume == 80);
        memset(&p, 0, sizeof(p));
        m[6] = 28, m[35] = 0xF7;                         // a pedal without them
        CHECK(orl_parse_params(m, 36, &p) && p.known && !p.has_limiter && !p.limiter);
    }

    printf("%s: %d checks, %d failed\n", fails ? "FAILED" : "ok", checks, fails);
    return fails != 0;
}
