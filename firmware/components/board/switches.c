#include "board.h"

#include "esp_check.h"
#include "esp_log.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

static const char *TAG = "switches";

#define SX1509_ADDR   0x71       // both address jumpers set
#define REG_PULLUP_B  0x06       // then PULLUP_A
#define REG_DIR_B     0x0E       // then DIR_A; 1 = input
#define REG_DATA_B    0x10       // then DATA_A

#define POLL_MS       5
#define LOCKOUT       5          // polls to ignore a pin after it changed (25 ms of contact bounce)

static i2c_master_dev_handle_t s_dev;
static board_switch_cb_t s_cb;
static volatile bool s_ok;

static esp_err_t setup(void)
{
    const uint8_t dir[] = { REG_DIR_B, 0xFF, 0xFF }, pull[] = { REG_PULLUP_B, 0xFF, 0xFF };
    ESP_RETURN_ON_ERROR(i2c_master_transmit(s_dev, dir, sizeof(dir), 20), TAG, "direction");
    return i2c_master_transmit(s_dev, pull, sizeof(pull), 20);
}

static void switch_task(void *arg)
{
    uint16_t down = 0;           // what we last reported
    uint8_t lock[16] = { 0 };
    int errors = 0;
    TickType_t t = xTaskGetTickCount();
    for (;;) {
        vTaskDelayUntil(&t, pdMS_TO_TICKS(POLL_MS));
        if (!s_ok) {             // missing or unplugged: keep trying
            vTaskDelay(pdMS_TO_TICKS(500));
            t = xTaskGetTickCount();
            if (setup() != ESP_OK) continue;
            s_ok = true;
            errors = 0;
            ESP_LOGI(TAG, "SX1509 found");
        }
        const uint8_t reg = REG_DATA_B;
        uint8_t v[2];
        if (i2c_master_transmit_receive(s_dev, &reg, 1, v, 2, 20) != ESP_OK) {
            if (++errors >= 10) {
                s_ok = false;
                ESP_LOGE(TAG, "SX1509 stopped answering");
            }
            continue;
        }
        errors = 0;
        uint16_t now = (uint16_t)~(v[1] | (v[0] << 8));     // closed = low
        for (uint8_t pin = 0; pin < 16; pin++) {
            if (lock[pin]) {
                lock[pin]--;
            } else if ((now ^ down) >> pin & 1) {           // act on the first edge, then ignore bounce
                down ^= (uint16_t)(1u << pin);
                lock[pin] = LOCKOUT;
                s_cb(pin, down >> pin & 1);
            }
        }
    }
}

bool board_switches_ok(void) { return s_ok; }

esp_err_t board_switches_start(board_switch_cb_t cb)
{
    s_cb = cb;
    const i2c_device_config_t dev = {
        .dev_addr_length = I2C_ADDR_BIT_LEN_7, .device_address = SX1509_ADDR, .scl_speed_hz = 400000,
    };
    ESP_RETURN_ON_ERROR(i2c_master_bus_add_device(board_i2c(), &dev, &s_dev), TAG, "SX1509");
    xTaskCreatePinnedToCore(switch_task, "switches", 6144, NULL, 16, NULL, 0);
    return ESP_OK;
}
