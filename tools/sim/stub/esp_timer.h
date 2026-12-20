#pragma once
#include <stdint.h>
#include "esp_err.h"
int64_t esp_timer_get_time(void);
// One-shot timers, fired from the simulator's main loop (run)
typedef struct esp_timer *esp_timer_handle_t;
typedef struct { void (*callback)(void *arg); void *arg; const char *name; } esp_timer_create_args_t;
esp_err_t esp_timer_create(const esp_timer_create_args_t *a, esp_timer_handle_t *out);
esp_err_t esp_timer_start_once(esp_timer_handle_t t, uint64_t us);
esp_err_t esp_timer_stop(esp_timer_handle_t t);
