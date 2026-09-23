#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include "esp_err.h"

typedef struct {
    char wifi_ssid[33];
    char wifi_password[65];
    char proxmox_host[64];
    uint16_t proxmox_port;
    char proxmox_node[32];
    char proxmox_token_id[128];
    char proxmox_token_secret[128];
    uint32_t configured;
} app_runtime_config_t;

esp_err_t runtime_config_init(void);
void runtime_config_defaults(app_runtime_config_t *config);
bool runtime_config_validate(const app_runtime_config_t *config, char *error, size_t error_size);
esp_err_t runtime_config_load(app_runtime_config_t *config);
esp_err_t runtime_config_save(const app_runtime_config_t *config);
esp_err_t runtime_config_load_wifi(app_runtime_config_t *config);
esp_err_t runtime_config_save_wifi(const char *ssid, const char *password);
esp_err_t runtime_config_erase_proxmox(void);
esp_err_t runtime_config_erase(void);
