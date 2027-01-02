idf_component_register(SRCS "board.c" "switches.c" "pedals.c"
                       INCLUDE_DIRS "include"
                       REQUIRES esp_driver_i2c lvgl__lvgl
                       PRIV_REQUIRES esp_driver_gpio esp_lcd esp_timer)
