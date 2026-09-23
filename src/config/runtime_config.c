#include "runtime_config.h"

#include <stdio.h>
#include <string.h>
#include "app_defaults.h"
#include "esp_log.h"
#include "nvs.h"
#include "nvs_flash.h"

#define CONFIGURED_MARKER 0x474C4346

static const char *TAG = "runtime_config";
static const char *NAMESPACE = "getlab";
static const char *KEY = "config_v1";

static bool terminated(const char *value, size_t size)
{
    return memchr(value, 0, size) != NULL;
}

esp_err_t runtime_config_init(void)
{
    esp_err_t err = nvs_flash_init();
    if (err == ESP_ERR_NVS_NO_FREE_PAGES || err == ESP_ERR_NVS_NEW_VERSION_FOUND) {
        ESP_LOGW(TAG, "NVS requires reinitialization");
        err = nvs_flash_erase();
        if (err == ESP_OK) err = nvs_flash_init();
    }
    if (err == ESP_OK) ESP_LOGI(TAG, "NVS ready");
    else ESP_LOGE(TAG, "NVS initialization failed: %s", esp_err_to_name(err));
    return err;
}

void runtime_config_defaults(app_runtime_config_t *config)
{
    if (!config) return;
    memset(config, 0, sizeof(*config));
    config->proxmox_port = PROXMOX_DEFAULT_PORT;
    snprintf(config->proxmox_node, sizeof(config->proxmox_node), "%s", PROXMOX_DEFAULT_NODE);
}

bool runtime_config_validate(const app_runtime_config_t *config, char *error, size_t error_size)
{
    const char *message = NULL;
    if (!config || !terminated(config->wifi_ssid, sizeof(config->wifi_ssid)) ||
        !terminated(config->wifi_password, sizeof(config->wifi_password)) ||
        !terminated(config->proxmox_host, sizeof(config->proxmox_host)) ||
        !terminated(config->proxmox_node, sizeof(config->proxmox_node)) ||
        !terminated(config->proxmox_token_id, sizeof(config->proxmox_token_id)) ||
        !terminated(config->proxmox_token_secret, sizeof(config->proxmox_token_secret))) message = "Invalid field length";
    else if (!config->wifi_ssid[0]) message = "Wi-Fi SSID is required";
    else if (config->wifi_password[0] && strlen(config->wifi_password) < 8)
        message = "Wi-Fi password must be empty or 8..64 characters";
    else if (!config->proxmox_host[0]) message = "Proxmox host is required";
    else if (strstr(config->proxmox_host, "://") ||
             strpbrk(config->proxmox_host, " /?#")) message = "Enter host without protocol or path";
    else if (!config->proxmox_port) message = "Proxmox port must be 1..65535";
    else if (!config->proxmox_node[0]) message = "Proxmox node is required";
    else if (strpbrk(config->proxmox_node, " /?#")) message = "Invalid Proxmox node";
    else if (!config->proxmox_token_id[0]) message = "API token ID is required";
    else if (!config->proxmox_token_secret[0]) message = "API token secret is required";
    if (error && error_size) snprintf(error, error_size, "%s", message ? message : "");
    return message == NULL;
}

esp_err_t runtime_config_load(app_runtime_config_t *config)
{
    if (!config) return ESP_ERR_INVALID_ARG;
    runtime_config_defaults(config);
    nvs_handle_t handle;
    esp_err_t err = nvs_open(NAMESPACE, NVS_READONLY, &handle);
    if (err != ESP_OK) return err;
    size_t size = sizeof(*config);
    err = nvs_get_blob(handle, KEY, config, &size);
    nvs_close(handle);
    if (err != ESP_OK) return err;
    if (size != sizeof(*config) || config->configured != CONFIGURED_MARKER ||
        !runtime_config_validate(config, NULL, 0)) {
        runtime_config_defaults(config);
        return ESP_ERR_INVALID_STATE;
    }
    ESP_LOGI(TAG, "Configuration loaded: SSID=%s, Proxmox=%s:%u, node=%s",
             config->wifi_ssid, config->proxmox_host, config->proxmox_port,
             config->proxmox_node);
    return ESP_OK;
}

esp_err_t runtime_config_save(const app_runtime_config_t *config)
{
    if (!runtime_config_validate(config, NULL, 0)) return ESP_ERR_INVALID_ARG;
    app_runtime_config_t stored = *config;
    stored.configured = CONFIGURED_MARKER;
    nvs_handle_t handle;
    esp_err_t err = nvs_open(NAMESPACE, NVS_READWRITE, &handle);
    if (err != ESP_OK) return err;
    err = nvs_set_blob(handle, KEY, &stored, sizeof(stored));
    if (err == ESP_OK) err = nvs_commit(handle);
    nvs_close(handle);
    if (err == ESP_OK) ESP_LOGI(TAG, "Runtime configuration saved");
    return err;
}

esp_err_t runtime_config_erase(void)
{
    nvs_handle_t handle;
    esp_err_t err = nvs_open(NAMESPACE, NVS_READWRITE, &handle);
    if (err != ESP_OK) return err;
    err = nvs_erase_key(handle, KEY);
    if (err == ESP_ERR_NVS_NOT_FOUND) err = ESP_OK;
    if (err == ESP_OK) err = nvs_commit(handle);
    nvs_close(handle);
    if (err == ESP_OK) ESP_LOGI(TAG, "Runtime configuration erased");
    return err;
}
