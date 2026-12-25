// ToneX rig controller: start-up, and the footswitches' way to the stage.
#include "board.h"
#include "crash.h"
#include "esp_app_desc.h"
#include "esp_log.h"
#include "esp_ota_ops.h"
#include "foot.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "net.h"
#include "nvs_flash.h"
#include "orl_session.h"
#include "pedalfw.h"
#include "stage.h"
#include "ui.h"
#include "web.h"

static const char *TAG = "main";

#define PC_LOG_MS 3000
#define PROVE_S   20                                 // a new version must run this long to stay
#define PROVE_MAX 180

static void on_switch(uint8_t pin, bool pressed)     // the switch task
{
    static uint32_t ignore;                          // pins whose release means nothing, as bits
    orl_status_t pedal;
    orl_get_status(&pedal);
    if (pressed && pedal.tuner.on && !foot_learning()) {     // any switch leaves the tuner
        ignore |= 1u << pin;
        orl_tuner(false);
        return;
    }
    if (!pressed && ignore >> pin & 1) {
        ignore &= ~(1u << pin);
        return;
    }
    if (foot_learning()) {
        if (pressed) foot_learn_press(pin);
        return;
    }
    int n = foot_number(pin);
    if (stage_swapping()) {
        if (pressed) stage_swap_press(n);
        return;
    }
    if (n == FOOT_PREV || n == FOOT_NEXT) ui_nav(n == FOOT_NEXT, pressed);
    else if (n >= 0) stage_button(n, pressed);
}

// After an update: keep the new version only if it runs, and over WiFi only if WiFi still works, so
// that the next update can get in. Switching off before that also brings the old one back.
static void prove(void)
{
    esp_ota_img_states_t st;
    if (esp_ota_get_state_partition(esp_ota_get_running_partition(), &st) != ESP_OK || st != ESP_OTA_IMG_PENDING_VERIFY) return;
    for (int s = 0; s < PROVE_MAX; s++) {
        vTaskDelay(pdMS_TO_TICKS(1000));
        net_info_t n;
        net_get(&n);
        if (s >= PROVE_S && (!net_wanted() || (web_running() && n.ip[0]))) {
            esp_ota_mark_app_valid_cancel_rollback();
            ESP_LOGI(TAG, "New version accepted");
            return;
        }
    }
    crash_restarting();
    esp_ota_mark_app_invalid_rollback_and_reboot();
}

void app_main(void)
{
    ESP_LOGI(TAG, "tonex rig %s", esp_app_get_description()->version);
    esp_err_t err = nvs_flash_init();
    if (err == ESP_ERR_NVS_NO_FREE_PAGES || err == ESP_ERR_NVS_NEW_VERSION_FOUND) {
        ESP_ERROR_CHECK(nvs_flash_erase());
        err = nvs_flash_init();
    }
    ESP_ERROR_CHECK(err);
    crash_start();
    foot_load();

    ESP_ERROR_CHECK(orl_session_init());
    ESP_ERROR_CHECK(store_start());
    ESP_ERROR_CHECK(stage_start());
    pedalfw_start();
    ESP_ERROR_CHECK(board_init());
    ESP_ERROR_CHECK(board_switches_start(on_switch));
    ESP_ERROR_CHECK(board_pedals_start(stage_pedals));
    board_lvgl_lock();
    ui_build();
    board_lvgl_unlock();
    net_start();

    // The board's only USB port also carries the log to a PC, until the pedal link takes it over.
    ESP_LOGI(TAG, "Screen up, footswitch board %s. USB switches to the pedal in %d s",
             board_switches_ok() ? "found" : "not found yet", PC_LOG_MS / 1000);
    vTaskDelay(pdMS_TO_TICKS(PC_LOG_MS));
    ESP_LOGI(TAG, "Starting the pedal link");
    ESP_ERROR_CHECK(orl_session_start());
    prove();
}
