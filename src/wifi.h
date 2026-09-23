#pragma once

#include "esp_err.h"
#include <stdbool.h>
#include <stddef.h>
#include "config/runtime_config.h"

esp_err_t wifi_start_sta(const app_runtime_config_t *config);
esp_err_t wifi_start_setup(char *ssid, size_t ssid_size, char *password, size_t password_size);
bool wifi_has_ip(void);
typedef struct { char ssid[33]; int8_t rssi; bool open; } wifi_network_t;
esp_err_t wifi_scan(wifi_network_t *networks, size_t capacity, size_t *count);
esp_err_t wifi_connect_credentials(const char *ssid, const char *password);
esp_err_t wifi_get_ip(char *output, size_t size);
