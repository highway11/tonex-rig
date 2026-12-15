#pragma once
#include <stdbool.h>
#include "esp_err.h"
typedef struct { const char *base_path, *partition_label; bool format_if_mount_failed; } esp_vfs_littlefs_conf_t;
esp_err_t esp_vfs_littlefs_register(const esp_vfs_littlefs_conf_t *c);
// Windows rename() refuses to replace a file; the controller relies on it.
#include <stdio.h>
int sim_rename(const char *from, const char *to);
#define rename sim_rename
