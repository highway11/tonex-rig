#include "foot.h"

#include <string.h>

#include "esp_log.h"
#include "nvs.h"

static const char *TAG = "foot";
#define NO_PIN 0xFF

static const char *const NAME[SWITCHES] = {
    "TOP LEFT", "TOP MIDDLE", "TOP RIGHT", "BOTTOM LEFT", "BOTTOM MIDDLE", "BOTTOM RIGHT",
    "PREVIOUS SONG", "NEXT SONG", "EXTRA 1", "EXTRA 2",
};
static uint8_t s_pin[SWITCHES], s_new[SWITCHES];
static volatile uint8_t s_step = SWITCHES;      // SWITCHES = not learning
static uint8_t s_from;                          // where learning started

void foot_load(void)
{
    nvs_handle_t h;
    size_t n = FOOT_MIN, more = SWITCHES - FOOT_MIN;
    bool ok = false;
    memset(s_pin, NO_PIN, sizeof(s_pin));
    if (nvs_open("rig", NVS_READONLY, &h) == ESP_OK) {
        ok = nvs_get_blob(h, "pins", s_pin, &n) == ESP_OK && n == FOOT_MIN;
        // Apart, so that a controller before 3.38 still finds its eight
        if (nvs_get_blob(h, "pins2", s_pin + FOOT_MIN, &more) != ESP_OK) memset(s_pin + FOOT_MIN, NO_PIN, SWITCHES - FOOT_MIN);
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

static void keep(int n)          // the first n of s_new
{
    memset(s_new + n, NO_PIN, SWITCHES - n);
    memcpy(s_pin, s_new, sizeof(s_pin));
    nvs_handle_t h;
    if (nvs_open("rig", NVS_READWRITE, &h) == ESP_OK) {
        if (nvs_set_blob(h, "pins", s_pin, FOOT_MIN) != ESP_OK ||
            nvs_set_blob(h, "pins2", s_pin + FOOT_MIN, SWITCHES - FOOT_MIN) != ESP_OK || nvs_commit(h) != ESP_OK) {
            ESP_LOGE(TAG, "Could not save the footswitch layout");
        }
        nvs_close(h);
    }
}

bool foot_learn_done(void) { return s_step < SWITCHES && s_step >= FOOT_MIN && (s_from == 0 || s_step > s_from); }

void foot_learn(bool start)
{
    if (!start && foot_learn_done()) keep(s_step);
    s_from = 0;
    s_step = start ? 0 : SWITCHES;
}

void foot_learn_extra(void)
{
    if (memchr(s_pin, NO_PIN, FOOT_MIN)) {       // nothing learned yet
        foot_learn(true);
        return;
    }
    memcpy(s_new, s_pin, FOOT_MIN);
    s_from = FOOT_MIN;
    s_step = FOOT_MIN;
}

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
    if (s + 1 == SWITCHES) keep(SWITCHES);
    s_step = s + 1;
    return true;
}
