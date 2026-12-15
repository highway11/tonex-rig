#pragma once
#include <stdio.h>
extern int sim_errors;
#define ESP_LOGI(t, f, ...) printf("  I %s: " f "\n", t, ##__VA_ARGS__)
#define ESP_LOGW(t, f, ...) printf("  W %s: " f "\n", t, ##__VA_ARGS__)
#define ESP_LOGE(t, f, ...) (sim_errors++, printf("  E %s: " f "\n", t, ##__VA_ARGS__))
