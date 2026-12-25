// Expression pedals: an ADS1115 beside the SX1509, one pedal's wiper on A0 and one on A1.
#include "board.h"

#include "esp_check.h"
#include "esp_log.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

static const char *TAG = "pedals";

#define ADS1115_ADDR 0x48        // ADDR to GND
#define REG_RESULT   0
#define REG_CONFIG   1
#define START        0xC3E3      // measure A0 against ground once: +-4.096 V, 860 a second, no alert
#define START_NEXT   0x1000      // added for the next input
#define ERRORS       10          // this many in a row: it is gone
#define TURN_MS      5           // one input per turn, so each is read every 10 ms

static i2c_master_dev_handle_t s_dev;
static TaskHandle_t s_task;
static board_pedals_cb_t s_cb;
static portMUX_TYPE s_lock = portMUX_INITIALIZER_UNLOCKED;
static volatile unsigned s_watch;            // who wants them, as bits
static volatile bool s_ok;
static volatile uint16_t s_mv[BOARD_PEDALS];

static esp_err_t start(int input)
{
    const uint16_t c = START + input * START_NEXT;
    const uint8_t b[] = { REG_CONFIG, c >> 8, c & 0xFF };
    return i2c_master_transmit(s_dev, b, sizeof(b), 20);
}

static void pedal_task(void *arg)
{
    for (;;) {
        s_ok = false;
        if (!s_watch) ulTaskNotifyTake(pdTRUE, portMAX_DELAY);
        int input = 0, errors = 0;
        while (s_watch && errors < ERRORS) {
            const bool started = start(input) == ESP_OK;
            vTaskDelay(pdMS_TO_TICKS(TURN_MS));
            const uint8_t reg = REG_RESULT;
            uint8_t v[2];
            if (!started || i2c_master_transmit_receive(s_dev, &reg, 1, v, 2, 20) != ESP_OK) {
                errors++;
                continue;
            }
            errors = 0;
            const int16_t raw = (int16_t)(v[0] << 8 | v[1]);
            s_mv[input] = raw < 0 ? 0 : raw / 8;           // 0.125 mV a step
            input = (input + 1) % BOARD_PEDALS;
            if (input) continue;
            uint16_t mv[BOARD_PEDALS];                     // each has been read
            s_ok = true;
            board_pedals(mv);
            s_cb(mv);
        }
        s_ok = false;
        s_cb(NULL);
        if (s_watch) vTaskDelay(pdMS_TO_TICKS(500));       // missing or unplugged: keep trying
    }
}

void board_pedals_watch(board_pedals_who_t who, bool on)
{
    portENTER_CRITICAL(&s_lock);
    const unsigned was = s_watch;
    s_watch = on ? was | who : was & ~(unsigned)who;
    portEXIT_CRITICAL(&s_lock);
    if (on && s_task) xTaskNotifyGive(s_task);
}

esp_err_t board_pedals_start(board_pedals_cb_t cb)
{
    s_cb = cb;
    const i2c_device_config_t dev = {
        .dev_addr_length = I2C_ADDR_BIT_LEN_7, .device_address = ADS1115_ADDR, .scl_speed_hz = 400000,
    };
    ESP_RETURN_ON_ERROR(i2c_master_bus_add_device(board_i2c(), &dev, &s_dev), TAG, "ADS1115");
    return xTaskCreatePinnedToCore(pedal_task, "pedals", 6144, NULL, 4, &s_task, 0) == pdPASS ? ESP_OK : ESP_ERR_NO_MEM;
}

bool board_pedals(uint16_t mv[BOARD_PEDALS])
{
    for (int i = 0; i < BOARD_PEDALS; i++) mv[i] = s_mv[i];
    return s_ok;
}
