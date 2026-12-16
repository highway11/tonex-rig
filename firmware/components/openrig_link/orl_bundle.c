#include "orl_bundle.h"

#include <string.h>

#include "orl_preset.h"     // orl_crc32

static uint32_t u32(const uint8_t *p) { return p[0] | p[1] << 8 | p[2] << 16 | (uint32_t)p[3] << 24; }

const char *orl_bundle_check(const uint8_t *d, size_t n, orl_bundle_t *out)
{
    memset(out, 0, sizeof(*out));
    if (n < 68 || memcmp(d, "ORRB", 4) != 0) return "This isn't a pedal firmware file (.orb)";
    if ((d[4] | d[5] << 8) != 1) return "This pedal firmware file is from a newer tool";
    if (n > ORL_BUNDLE_MAX || u32(d + 60) != n) return "The file is cut off or too big";
    if (orl_crc32(d, n - 4) != u32(d + n - 4)) return "The file is damaged";

    out->count = d[6] | d[7] << 8;
    out->jump = u32(d + 8);
    memcpy(out->label, d + 12, ORL_BUNDLE_LABEL);
    out->label[ORL_BUNDLE_LABEL - 1] = 0;
    if (out->count < 1 || out->count > ORL_BUNDLE_SECTIONS) return "The file has no firmware in it";

    size_t at = 64;
    bool jump_ok = false;
    for (int i = 0; i < out->count; i++) {
        if (n - 4 - at < 8) return "The file is cut off";
        orl_section_t *s = &out->sec[i];
        s->addr = u32(d + at);
        s->len = u32(d + at + 4);
        at += 8;
        if (s->len == 0 || s->len > n - 4 - at) return "The file is cut off";
        if (s->addr < ORL_BUNDLE_RAM_FIRST || s->addr >= ORL_BUNDLE_RAM_END || s->len > ORL_BUNDLE_RAM_END - s->addr) {
            return "The file writes outside the pedal's RAM";
        }
        for (int k = 0; k < i; k++) {
            const orl_section_t *o = &out->sec[k];
            if (s->addr < o->addr + o->len && o->addr < s->addr + s->len) return "The file's parts overlap";
        }
        if (out->jump >= s->addr && out->jump - s->addr < s->len) jump_ok = true;
        s->data = d + at;
        at += (s->len + 3) & ~3u;
        if (at > n - 4) return "The file is cut off";
    }
    if (at != n - 4) return "The file is cut off";
    if (!jump_ok) return "The file doesn't say where the firmware starts";
    return NULL;
}
