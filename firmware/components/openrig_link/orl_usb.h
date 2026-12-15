// USB host side: finds the pedal, claims its MIDI interface, moves bytes. Internal.
#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "esp_err.h"

typedef struct {
    void (*opened)(void);                           // MIDI is ready
    void (*closed)(void);                           // unplugged
    void (*data)(const uint8_t *data, size_t n);    // USB-MIDI packets, from the USB task
} orl_usb_cb_t;

esp_err_t orl_usb_start(const orl_usb_cb_t *cb);

// Queues USB-MIDI packets (up to ORL_USB_TX_MAX). Waits at most timeout_ms for the last ones to go.
#define ORL_USB_TX_MAX 448
esp_err_t orl_usb_send(const uint8_t *packets, size_t n, uint32_t timeout_ms);
