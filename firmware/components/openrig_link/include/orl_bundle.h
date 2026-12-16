// A pedal firmware to start in RAM (tools/pedal_bundle.py makes it). Plain C, tested on the PC.
//
//   "ORRB", u16 version 1, u16 sections, u32 jump address, char label[48], u32 file length
//   sections x { u32 address, u32 length, data, zeros to a multiple of 4 }
//   u32 CRC-32 of everything before it                                          (all little-endian)
//
// The pedal's boot ROM loader writes each section to RAM in order, then starts the image at the jump
// address. It has no command that writes flash; the checks here also keep every section inside the
// pedal's on-chip RAM, where the loaded firmware lives.
#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#define ORL_BUNDLE_MAX       (512 * 1024)
#define ORL_BUNDLE_SECTIONS  8
#define ORL_BUNDLE_LABEL     48
#define ORL_BUNDLE_RAM_FIRST 0x20200000u     // i.MX RT OCRAM
#define ORL_BUNDLE_RAM_END   0x20280000u

typedef struct {
    uint32_t addr, len;
    const uint8_t *data;
} orl_section_t;

typedef struct {
    char          label[ORL_BUNDLE_LABEL];   // NUL-terminated
    uint32_t      jump;
    int           count;
    orl_section_t sec[ORL_BUNDLE_SECTIONS];
} orl_bundle_t;

// NULL = fine, else why not (for people). `out` points into `d`.
const char *orl_bundle_check(const uint8_t *d, size_t n, orl_bundle_t *out);
