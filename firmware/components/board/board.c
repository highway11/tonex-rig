// Pins, timings and start-up order from TonexOneController (Apache-2.0, see NOTICE), rewritten.
#include "board.h"

#include "driver/gpio.h"
#include "esp_check.h"
#include "esp_heap_caps.h"
#include "esp_lcd_panel_io.h"
#include "esp_lcd_panel_ops.h"
#include "esp_lcd_panel_rgb.h"
#include "esp_lcd_touch_gt911.h"
#include "esp_log.h"
#include "esp_system.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "freertos/task.h"
#include "lvgl.h"
#include "soc/rtc_cntl_reg.h"

static const char *TAG = "board";

#define PIN_SCL       9
#define PIN_SDA       8
#define PIN_TOUCH_INT 4

// CH422G output expander: each register is its own I2C address.
#define CH422G_MODE   0x24       // 0x01 = IO pins are outputs
#define CH422G_OUT    0x38
#define EXIO_TOUCH_RST 0x02
#define EXIO_LIGHT     0x04
#define EXIO_ALL       0xFF      // backlight on, resets released, SD card not selected

#define DRAW_LINES    24

static i2c_master_bus_handle_t s_bus;
static i2c_master_dev_handle_t s_exio_mode, s_exio_out;
static esp_lcd_panel_handle_t s_panel;
static esp_lcd_touch_handle_t s_touch;
static SemaphoreHandle_t s_lvgl;

i2c_master_bus_handle_t board_i2c(void) { return s_bus; }
void board_lvgl_lock(void) { xSemaphoreTakeRecursive(s_lvgl, portMAX_DELAY); }
void board_lvgl_unlock(void) { xSemaphoreGiveRecursive(s_lvgl); }

static esp_err_t exio_write(uint8_t v) { return i2c_master_transmit(s_exio_out, &v, 1, 50); }

esp_err_t board_backlight(bool on) { return exio_write(on ? EXIO_ALL : EXIO_ALL & ~EXIO_LIGHT); }

static esp_err_t i2c_start(void)
{
    const i2c_master_bus_config_t bus = {
        .i2c_port = 0,
        .sda_io_num = PIN_SDA,
        .scl_io_num = PIN_SCL,
        .clk_source = I2C_CLK_SRC_DEFAULT,
        .glitch_ignore_cnt = 7,
        .flags.enable_internal_pullup = true,
    };
    ESP_RETURN_ON_ERROR(i2c_new_master_bus(&bus, &s_bus), TAG, "bus");
    i2c_device_config_t dev = { .dev_addr_length = I2C_ADDR_BIT_LEN_7, .scl_speed_hz = 400000 };
    dev.device_address = CH422G_MODE;
    ESP_RETURN_ON_ERROR(i2c_master_bus_add_device(s_bus, &dev, &s_exio_mode), TAG, "CH422G");
    dev.device_address = CH422G_OUT;
    ESP_RETURN_ON_ERROR(i2c_master_bus_add_device(s_bus, &dev, &s_exio_out), TAG, "CH422G");
    const uint8_t outputs = 0x01;
    ESP_RETURN_ON_ERROR(i2c_master_transmit(s_exio_mode, &outputs, 1, 50), TAG, "CH422G mode");
    return exio_write(EXIO_ALL);
}

#define PCLK_HZ  14000000        // some of these panels flicker above 14.5 MHz
#define SYNC      4              // pulse and porches, in pixels across and in lines down
#define PORCH     8
#define FRAME_US (1000000LL * (LCD_W + SYNC + 2 * PORCH) * (LCD_H + SYNC + 2 * PORCH) / PCLK_HZ)

// Starts every frame's data afresh. The driver does so by itself only when a frame came out a whole refill short.
// Data that is late by less than the DMA's own buffer (160 bytes = 80 pixels) still counts as complete, so the
// picture stayed shifted to the right, its edge wrapped to the left, until the next restart.
static bool on_vsync(esp_lcd_panel_handle_t panel, const esp_lcd_rgb_panel_event_data_t *e, void *ctx)
{
    static int64_t last;
    const int64_t now = esp_timer_get_time();
    // Not when this interrupt itself is late: the next frame may have begun, and would be shifted by it.
    if (now - last < FRAME_US + 300) esp_lcd_rgb_panel_restart(panel);      // done right after this callback
    last = now;
    return false;
}

static esp_err_t lcd_start(void)
{
    const esp_lcd_rgb_panel_config_t cfg = {
        .data_width = 16,
        .in_color_format = LCD_COLOR_FMT_RGB565,
        .dma_burst_size = 32,
        .num_fbs = 1,
        .bounce_buffer_size_px = 10 * LCD_W,       // keeps the picture steady while flash is busy
        .clk_src = LCD_CLK_SRC_DEFAULT,
        .disp_gpio_num = -1,
        .pclk_gpio_num = 7,
        .vsync_gpio_num = 3,
        .hsync_gpio_num = 46,
        .de_gpio_num = 5,
        .data_gpio_nums = { 14, 38, 18, 17, 10, 39, 0, 45, 48, 47, 21, 1, 2, 42, 41, 40 },
        .timings = {
            .pclk_hz = PCLK_HZ,
            .h_res = LCD_W,
            .v_res = LCD_H,
            .hsync_pulse_width = SYNC,
            .hsync_back_porch = PORCH,
            .hsync_front_porch = PORCH,
            .vsync_pulse_width = SYNC,
            .vsync_back_porch = PORCH,
            .vsync_front_porch = PORCH,
            .flags.pclk_active_neg = 1,
        },
        .flags.fb_in_psram = true,
    };
    ESP_RETURN_ON_ERROR(esp_lcd_new_rgb_panel(&cfg, &s_panel), TAG, "panel");
    const esp_lcd_rgb_panel_event_callbacks_t cbs = { .on_vsync = on_vsync };
    ESP_RETURN_ON_ERROR(esp_lcd_rgb_panel_register_event_callbacks(s_panel, &cbs, NULL), TAG, "panel vsync");
    ESP_RETURN_ON_ERROR(esp_lcd_panel_reset(s_panel), TAG, "panel reset");
    return esp_lcd_panel_init(s_panel);
}

static esp_err_t touch_start(void)
{
    // INT held low while reset is released selects I2C address 0x5D.
    gpio_config_t io = { .pin_bit_mask = 1ULL << PIN_TOUCH_INT, .mode = GPIO_MODE_OUTPUT };
    gpio_config(&io);
    gpio_set_level(PIN_TOUCH_INT, 0);
    ESP_RETURN_ON_ERROR(exio_write(EXIO_ALL & ~EXIO_TOUCH_RST), TAG, "touch reset");
    vTaskDelay(pdMS_TO_TICKS(100));
    ESP_RETURN_ON_ERROR(exio_write(EXIO_ALL), TAG, "touch reset");
    vTaskDelay(pdMS_TO_TICKS(200));
    io.mode = GPIO_MODE_INPUT;
    gpio_config(&io);

    esp_lcd_panel_io_handle_t tio;
    esp_lcd_panel_io_i2c_config_t tio_cfg = ESP_LCD_TOUCH_IO_I2C_GT911_CONFIG();
    tio_cfg.scl_speed_hz = 400000;
    ESP_RETURN_ON_ERROR(esp_lcd_new_panel_io_i2c(s_bus, &tio_cfg, &tio), TAG, "touch io");
    const esp_lcd_touch_config_t cfg = {
        .x_max = LCD_W, .y_max = LCD_H, .rst_gpio_num = -1, .int_gpio_num = -1,
    };
    return esp_lcd_touch_new_i2c_gt911(tio, &cfg, &s_touch);
}

static void flush(lv_disp_drv_t *drv, const lv_area_t *a, lv_color_t *px)
{
    esp_lcd_panel_draw_bitmap(s_panel, a->x1, a->y1, a->x2 + 1, a->y2 + 1, px);
    lv_disp_flush_ready(drv);
}

static void read_touch(lv_indev_drv_t *drv, lv_indev_data_t *data)
{
    esp_lcd_touch_point_data_t pt[1];
    uint8_t n = 0;
    data->state = LV_INDEV_STATE_REL;
    if (esp_lcd_touch_read_data(s_touch) == ESP_OK &&
        esp_lcd_touch_get_data(s_touch, pt, &n, 1) == ESP_OK && n > 0) {
        data->point.x = pt[0].x;
        data->point.y = pt[0].y;
        data->state = LV_INDEV_STATE_PR;
    }
}

void board_download_mode(void)
{
    // Give the port back to the chip's own USB, which the pedal link took over, and ask the boot ROM
    // to stay in download mode. Both survive the restart, not a power-off.
    CLEAR_PERI_REG_MASK(RTC_CNTL_USB_CONF_REG, RTC_CNTL_SW_HW_USB_PHY_SEL | RTC_CNTL_SW_USB_PHY_SEL);
    REG_SET_BIT(RTC_CNTL_OPTION1_REG, RTC_CNTL_FORCE_DOWNLOAD_BOOT);
    esp_restart();
}

static void lvgl_task(void *arg)
{
    TickType_t last = xTaskGetTickCount();
    for (;;) {
        board_lvgl_lock();
        TickType_t now = xTaskGetTickCount();
        lv_tick_inc(pdTICKS_TO_MS(now - last));
        last = now;
        uint32_t ms = lv_timer_handler();
        board_lvgl_unlock();
        vTaskDelay(pdMS_TO_TICKS(ms < 5 ? 5 : ms > 20 ? 20 : ms));
    }
}

esp_err_t board_init(void)
{
    ESP_RETURN_ON_ERROR(i2c_start(), TAG, "i2c");
    ESP_RETURN_ON_ERROR(lcd_start(), TAG, "screen");
    bool touch_ok = touch_start() == ESP_OK;
    if (!touch_ok) ESP_LOGE(TAG, "No touch controller: footswitches only");   // still usable on stage

    s_lvgl = xSemaphoreCreateRecursiveMutex();
    lv_init();
    static lv_disp_draw_buf_t buf;
    static lv_disp_drv_t disp;
    lv_color_t *px = heap_caps_malloc(LCD_W * DRAW_LINES * sizeof(lv_color_t), MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT);
    ESP_RETURN_ON_FALSE(s_lvgl && px, ESP_ERR_NO_MEM, TAG, "draw buffer");
    lv_disp_draw_buf_init(&buf, px, NULL, LCD_W * DRAW_LINES);
    lv_disp_drv_init(&disp);
    disp.hor_res = LCD_W;
    disp.ver_res = LCD_H;
    disp.flush_cb = flush;
    disp.draw_buf = &buf;
#if LCD_UPSIDE_DOWN
    disp.rotated = LV_DISP_ROT_180;                // LVGL turns the touch position to match
    disp.sw_rotate = 1;
#endif
    lv_disp_drv_register(&disp);
    if (touch_ok) {
        static lv_indev_drv_t indev;
        lv_indev_drv_init(&indev);
        indev.type = LV_INDEV_TYPE_POINTER;
        indev.read_cb = read_touch;
        lv_indev_drv_register(&indev);
    }
    xTaskCreatePinnedToCore(lvgl_task, "lvgl", 8192, NULL, 5, NULL, 1);
    return ESP_OK;
}
