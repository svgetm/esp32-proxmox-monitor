#pragma once

#include "esp_err.h"
#include <stdbool.h>
#include <stddef.h>
#include "config/runtime_config.h"

esp_err_t wifi_start_sta(const app_runtime_config_t *config);
esp_err_t wifi_start_setup(char *ssid, size_t ssid_size, char *password, size_t password_size);
bool wifi_has_ip(void);
