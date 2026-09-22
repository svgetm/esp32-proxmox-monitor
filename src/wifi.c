#include <string.h>
#include <stdatomic.h>

#include "esp_event.h"
#include "esp_log.h"
#include "esp_netif.h"
#include "esp_wifi.h"
#include "nvs_flash.h"

#include "wifi.h"
#if __has_include("wifi_credentials.h")
#include "wifi_credentials.h"
#else
#define WIFI_SSID ""
#define WIFI_PASSWORD ""
#endif

static const char *TAG = "wifi";
static atomic_bool has_ip;

bool wifi_has_ip(void)
{
    return atomic_load(&has_ip);
}

static void wifi_event(void *arg, esp_event_base_t base, int32_t id, void *data)
{
    if (base == WIFI_EVENT && id == WIFI_EVENT_STA_START) {
        ESP_LOGI(TAG, "Connecting to %s", WIFI_SSID);
        esp_err_t err = esp_wifi_connect();
        if (err != ESP_OK) ESP_LOGE(TAG, "Connect failed: %s", esp_err_to_name(err));
    } else if (base == WIFI_EVENT && id == WIFI_EVENT_STA_DISCONNECTED) {
        atomic_store(&has_ip, false);
        const wifi_event_sta_disconnected_t *event = data;
        ESP_LOGW(TAG, "Disconnected (reason %u); reconnecting", event->reason);
        esp_err_t err = esp_wifi_connect();
        if (err != ESP_OK) ESP_LOGE(TAG, "Reconnect failed: %s", esp_err_to_name(err));
    } else if (base == IP_EVENT && id == IP_EVENT_STA_GOT_IP) {
        atomic_store(&has_ip, true);
        const ip_event_got_ip_t *event = data;
        ESP_LOGI(TAG, "Connected; IP: " IPSTR, IP2STR(&event->ip_info.ip));
    }
}

esp_err_t wifi_start_sta(void)
{
    size_t ssid_len = strlen(WIFI_SSID);
    size_t password_len = strlen(WIFI_PASSWORD);
    if (ssid_len == 0) {
        ESP_LOGW(TAG, "Set WIFI_SSID and WIFI_PASSWORD in src/wifi_credentials.h");
        return ESP_OK;
    }
    if (ssid_len > 32 || password_len > 64) {
        ESP_LOGE(TAG, "SSID or password is too long");
        return ESP_ERR_INVALID_ARG;
    }

    esp_err_t err = nvs_flash_init();
    if (err != ESP_OK) return err;
    err = esp_netif_init();
    if (err != ESP_OK) return err;
    err = esp_event_loop_create_default();
    if (err != ESP_OK) return err;
    if (!esp_netif_create_default_wifi_sta()) return ESP_ERR_NO_MEM;

    wifi_init_config_t init = WIFI_INIT_CONFIG_DEFAULT();
    err = esp_wifi_init(&init);
    if (err != ESP_OK) return err;
    err = esp_wifi_set_storage(WIFI_STORAGE_RAM);
    if (err != ESP_OK) return err;
    err = esp_event_handler_register(WIFI_EVENT, ESP_EVENT_ANY_ID, wifi_event, NULL);
    if (err != ESP_OK) return err;
    err = esp_event_handler_register(IP_EVENT, IP_EVENT_STA_GOT_IP, wifi_event, NULL);
    if (err != ESP_OK) return err;

    wifi_config_t config = {0};
    memcpy(config.sta.ssid, WIFI_SSID, ssid_len);
    memcpy(config.sta.password, WIFI_PASSWORD, password_len);
    err = esp_wifi_set_mode(WIFI_MODE_STA);
    if (err != ESP_OK) return err;
    err = esp_wifi_set_config(WIFI_IF_STA, &config);
    if (err != ESP_OK) return err;
    return esp_wifi_start();
}
