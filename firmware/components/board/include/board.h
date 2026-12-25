// Waveshare ESP32-S3-Touch-LCD-4.3B, plus an SX1509 board with the footswitches.
#pragma once

#include <stdbool.h>
#include <stdint.h>

#include "driver/i2c_master.h"
#include "esp_err.h"

#define LCD_W 800
#define LCD_H 480
#define LCD_UPSIDE_DOWN 0      // 1 if mounted upside down: turns picture and touch by 180 degrees

// I2C, screen, touch and LVGL. After this, touch LVGL only between board_lvgl_lock/unlock.
esp_err_t board_init(void);
void board_lvgl_lock(void);
void board_lvgl_unlock(void);
esp_err_t board_backlight(bool on);      // the picture and touch carry on without it

i2c_master_bus_handle_t board_i2c(void);

// Restarts into the chip's download mode, like holding BOOT while plugging in. The USB port then
// belongs to the PC until the next power-off. Doesn't return.
void board_download_mode(void);

// Footswitches. `cb` runs in the switch task the moment a contact closes or opens
// (at most ~5 ms later). pin = SX1509 input, 0-15.
typedef void (*board_switch_cb_t)(uint8_t pin, bool pressed);
esp_err_t board_switches_start(board_switch_cb_t cb);
bool board_switches_ok(void);

// Expression pedals, on an ADS1115. Read only while someone watches: the test page, or the stage when a sound uses one.
#define BOARD_PEDALS 2
typedef enum { PEDALS_PAGE = 1, PEDALS_STAGE = 2 } board_pedals_who_t;
void board_pedals_watch(board_pedals_who_t who, bool on);       // also before the start
// `cb` runs in the pedals' task with the readings every 10 ms, and with NULL when the ADS1115 doesn't answer or nobody watches.
typedef void (*board_pedals_cb_t)(const uint16_t *mv);
esp_err_t board_pedals_start(board_pedals_cb_t cb);
bool board_pedals(uint16_t mv[BOARD_PEDALS]);      // the last readings; false = the ADS1115 doesn't answer
