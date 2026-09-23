#include "wifi.h"

#include <stdatomic.h>
#include <stdio.h>
#include <string.h>
#include "config/app_defaults.h"
#include "esp_event.h"
#include "esp_log.h"
#include "esp_mac.h"
#include "esp_netif.h"
#include "esp_wifi.h"

static const char *TAG = "wifi";
static atomic_bool has_ip;
static bool setup_mode;
static char station_ssid[33];
static bool initialized;
static bool started;

bool wifi_has_ip(void)
{
    return atomic_load(&has_ip);
}

static void wifi_event(void *arg, esp_event_base_t base, int32_t id, void *data)
{
    if (!setup_mode && base == WIFI_EVENT && id == WIFI_EVENT_STA_START) {
        if (!station_ssid[0]) return;
        ESP_LOGI(TAG, "Connecting to %s", station_ssid);
        esp_err_t err = esp_wifi_connect();
        if (err != ESP_OK) ESP_LOGE(TAG, "Connect failed: %s", esp_err_to_name(err));
    } else if (!setup_mode && base == WIFI_EVENT && id == WIFI_EVENT_STA_DISCONNECTED) {
        atomic_store(&has_ip, false);
        const wifi_event_sta_disconnected_t *event = data;
        ESP_LOGW(TAG, "Disconnected (reason %u); reconnecting", event->reason);
        esp_err_t err = esp_wifi_connect();
        if (err != ESP_OK) ESP_LOGE(TAG, "Reconnect failed: %s", esp_err_to_name(err));
    } else if (!setup_mode && base == IP_EVENT && id == IP_EVENT_STA_GOT_IP) {
        atomic_store(&has_ip, true);
        const ip_event_got_ip_t *event = data;
        ESP_LOGI(TAG, "Connected; IP: " IPSTR, IP2STR(&event->ip_info.ip));
    }
}

static esp_err_t wifi_initialize(bool ap)
{
    if (initialized) return ap == setup_mode ? ESP_OK : ESP_ERR_INVALID_STATE;
    setup_mode = ap;
    atomic_store(&has_ip, false);
    esp_err_t err = esp_netif_init();
    if (err != ESP_OK && err != ESP_ERR_INVALID_STATE) return err;
    err = esp_event_loop_create_default();
    if (err != ESP_OK && err != ESP_ERR_INVALID_STATE) return err;
    if (ap) {
        if (!esp_netif_create_default_wifi_ap()) return ESP_ERR_NO_MEM;
    } else if (!esp_netif_create_default_wifi_sta()) return ESP_ERR_NO_MEM;
    wifi_init_config_t init = WIFI_INIT_CONFIG_DEFAULT();
    err = esp_wifi_init(&init);
    if (err != ESP_OK) return err;
    err = esp_wifi_set_storage(WIFI_STORAGE_RAM);
    if (err != ESP_OK) return err;
    err = esp_event_handler_register(WIFI_EVENT, ESP_EVENT_ANY_ID, wifi_event, NULL);
    if (err != ESP_OK) return err;
    if (!ap) {
        err = esp_event_handler_register(IP_EVENT, IP_EVENT_STA_GOT_IP, wifi_event, NULL);
        if (err != ESP_OK) return err;
    }
    initialized = true;
    return ESP_OK;
}

esp_err_t wifi_connect_credentials(const char *ssid, const char *password)
{
    if (!ssid || !password || !ssid[0]) return ESP_ERR_INVALID_ARG;
    esp_err_t err = wifi_initialize(false);
    if (err != ESP_OK) return err;
    snprintf(station_ssid, sizeof(station_ssid), "%s", ssid);
    wifi_config_t config = {0};
    snprintf((char *)config.sta.ssid, sizeof(config.sta.ssid), "%s", ssid);
    snprintf((char *)config.sta.password, sizeof(config.sta.password), "%s", password);
    config.sta.threshold.authmode = WIFI_AUTH_OPEN;
    err = esp_wifi_set_mode(WIFI_MODE_STA);
    if (err == ESP_OK) err = esp_wifi_set_config(WIFI_IF_STA, &config);
    if (err == ESP_OK && !started) { err = esp_wifi_start(); if (err == ESP_OK) started = true; }
    else if (err == ESP_OK) err = esp_wifi_connect();
    return err;
}

esp_err_t wifi_scan(wifi_network_t *networks, size_t capacity, size_t *count)
{
    if (!networks || !capacity || !count) return ESP_ERR_INVALID_ARG;
    esp_err_t err = wifi_initialize(false);
    if (err != ESP_OK) return err;
    err = esp_wifi_set_mode(WIFI_MODE_STA);
    if (err == ESP_OK && !started) { err = esp_wifi_start(); if (err == ESP_OK) started = true; }
    if (err != ESP_OK) return err;
    wifi_scan_config_t scan = {0};
    err = esp_wifi_scan_start(&scan, true);
    if (err != ESP_OK) return err;
    uint16_t found = 0;
    esp_wifi_scan_get_ap_num(&found);
    if (found > 20) found = 20;
    static wifi_ap_record_t records[20];
    err = esp_wifi_scan_get_ap_records(&found, records);
    if (err != ESP_OK) return err;
    size_t used = 0;
    for (uint16_t i = 0; i < found && used < capacity; ++i) {
        if (!records[i].ssid[0]) continue;
        bool duplicate = false;
        for (size_t j = 0; j < used; ++j) if (!strcmp(networks[j].ssid, (char *)records[i].ssid)) duplicate = true;
        if (duplicate) continue;
        snprintf(networks[used].ssid, sizeof(networks[used].ssid), "%s", records[i].ssid);
        networks[used].rssi = records[i].rssi;
        networks[used].open = records[i].authmode == WIFI_AUTH_OPEN;
        ++used;
    }
    *count = used;
    return ESP_OK;
}

esp_err_t wifi_get_ip(char *output, size_t size)
{
    esp_netif_t *sta = esp_netif_get_handle_from_ifkey("WIFI_STA_DEF");
    esp_netif_ip_info_t info;
    if (!output || !size || !sta || esp_netif_get_ip_info(sta, &info) != ESP_OK) return ESP_FAIL;
    snprintf(output, size, IPSTR, IP2STR(&info.ip));
    return ESP_OK;
}

esp_err_t wifi_start_sta(const app_runtime_config_t *config)
{
    if (!config || !runtime_config_validate(config, NULL, 0)) return ESP_ERR_INVALID_ARG;
    return wifi_connect_credentials(config->wifi_ssid, config->wifi_password);
}

esp_err_t wifi_start_setup(char *ssid, size_t ssid_size, char *password, size_t password_size)
{
    if (!ssid || !password || ssid_size < 12 || password_size < 12) return ESP_ERR_INVALID_ARG;
    uint8_t mac[6];
    esp_err_t err = esp_read_mac(mac, ESP_MAC_WIFI_SOFTAP);
    if (err != ESP_OK) return err;
    snprintf(ssid, ssid_size, "%s-%02X%02X", SETUP_AP_PREFIX, mac[4], mac[5]);
    snprintf(password, password_size, "getlab%02x%02x", mac[4], mac[5]);
    err = wifi_initialize(true);
    if (err != ESP_OK) return err;
    wifi_config_t wifi_config = {0};
    snprintf((char *)wifi_config.ap.ssid, sizeof(wifi_config.ap.ssid), "%s", ssid);
    snprintf((char *)wifi_config.ap.password, sizeof(wifi_config.ap.password), "%s", password);
    wifi_config.ap.ssid_len = strlen(ssid);
    wifi_config.ap.channel = 1;
    wifi_config.ap.max_connection = 4;
    wifi_config.ap.authmode = WIFI_AUTH_WPA2_PSK;
    err = esp_wifi_set_mode(WIFI_MODE_AP);
    if (err == ESP_OK) err = esp_wifi_set_config(WIFI_IF_AP, &wifi_config);
    if (err == ESP_OK) err = esp_wifi_start();
    if (err == ESP_OK) started = true;
    if (err == ESP_OK) ESP_LOGI(TAG, "Setup AP started: %s", ssid);
    return err;
}
