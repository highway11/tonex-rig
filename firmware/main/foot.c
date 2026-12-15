#include "foot.h"

#include <string.h>

#include "esp_log.h"
#include "nvs.h"

static const char *TAG = "foot";
#define NO_PIN 0xFF

static const char *const NAME[SWITCHES] = {
    "TOP LEFT", "TOP MIDDLE", "TOP RIGHT", "BOTTOM LEFT", "BOTTOM MIDDLE", "BOTTOM RIGHT",
    "LEFT, under the screen", "RIGHT, under the screen",
};
static uint8_t s_pin[SWITCHES], s_new[SWITCHES];
static volatile uint8_t s_step = SWITCHES;      // SWITCHES = not learning

void foot_load(void)
{
    nvs_handle_t h;
    size_t n = sizeof(s_pin);
    bool ok = false;
    if (nvs_open("rig", NVS_READONLY, &h) == ESP_OK) {
        ok = nvs_get_blob(h, "pins", s_pin, &n) == ESP_OK && n == sizeof(s_pin);
        nvs_close(h);
    }
    if (!ok) {
        memset(s_pin, NO_PIN, sizeof(s_pin));
        foot_learn(true);
    }
}

int foot_number(uint8_t pin)
{
    const uint8_t *p = memchr(s_pin, pin, SWITCHES);
    return p ? (int)(p - s_pin) : -1;
}

void foot_learn(bool start) { s_step = start ? 0 : SWITCHES; }

const char *foot_learning(void)
{
    uint8_t s = s_step;
    return s < SWITCHES ? NAME[s] : NULL;
}

bool foot_learn_press(uint8_t pin)
{
    uint8_t s = s_step;
    if (s >= SWITCHES) return false;
    if (s > 0 && memchr(s_new, pin, s)) return true;       // already used
    s_new[s] = pin;
    if (s + 1 == SWITCHES) {
        memcpy(s_pin, s_new, sizeof(s_pin));
        nvs_handle_t h;
        if (nvs_open("rig", NVS_READWRITE, &h) == ESP_OK) {
            if (nvs_set_blob(h, "pins", s_pin, sizeof(s_pin)) != ESP_OK || nvs_commit(h) != ESP_OK)
                ESP_LOGE(TAG, "Could not save the footswitch layout");
            nvs_close(h);
        }
    }
    s_step = s + 1;
    return true;
}
