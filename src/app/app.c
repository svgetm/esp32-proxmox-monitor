#include "app.h"

#include "config/app_defaults.h"
#include "config/runtime_config.h"
#include "display/display.h"
#include "model/server_model.h"
#include "provisioning/setup_server.h"
#include "proxmox/proxmox.h"
#include "touch/touch.h"
#include "ui/ui.h"
#include "wifi.h"
#include "esp_log.h"
#include "esp_netif.h"
#include "esp_netif_sntp.h"
#include "esp_system.h"
#include "esp_timer.h"
#include "esp_wifi.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include <stdatomic.h>
#include <stdio.h>
#include <time.h>

static const char *TAG = "app";
static atomic_bool setup_complete;

static void network_task(void *arg)
{
    const app_runtime_config_t *config = arg;
    server_model_t model;
    server_model_get(&model);
    if (!PROXMOX_TLS_VERIFY)
        ESP_LOGW(TAG, "Proxmox TLS certificate verification is DISABLED (development mode)");
    snprintf(model.node, sizeof(model.node), "%s", config->proxmox_node);
    snprintf(model.host, sizeof(model.host), "%s", config->proxmox_host);
    snprintf(model.wifi_ssid, sizeof(model.wifi_ssid), "%s", config->wifi_ssid);
    esp_sntp_config_t ntp = ESP_NETIF_SNTP_DEFAULT_CONFIG(APP_NTP_SERVER);
    esp_err_t err = esp_netif_sntp_init(&ntp);
    if (err != ESP_OK) ESP_LOGW(TAG, "SNTP init: %s", esp_err_to_name(err));
    unsigned poll_count = 0;
    while (1) {
        if (!wifi_has_ip()) {
            if (model.state != SERVER_WIFI) {
                model.state = SERVER_WIFI;
                server_model_publish(&model);
            }
            vTaskDelay(pdMS_TO_TICKS(1000));
            continue;
        }
        time_t now = time(NULL);
        if (PROXMOX_TLS_VERIFY && now < 1700000000) {
            if (model.state != SERVER_TIME) {
                model.state = SERVER_TIME;
                server_model_publish(&model);
            }
            if (err == ESP_OK) esp_netif_sntp_sync_wait(pdMS_TO_TICKS(3000));
            vTaskDelay(pdMS_TO_TICKS(1000));
            continue;
        }
        if (!model.last_update_us) {
            model.state = SERVER_CONNECTING;
            server_model_publish(&model);
        }
        wifi_ap_record_t ap;
        if (esp_wifi_sta_get_ap_info(&ap) == ESP_OK) model.wifi_rssi = ap.rssi;
        esp_netif_t *sta = esp_netif_get_handle_from_ifkey("WIFI_STA_DEF");
        esp_netif_ip_info_t ip;
        if (sta && esp_netif_get_ip_info(sta, &ip) == ESP_OK)
            snprintf(model.ip, sizeof(model.ip), IPSTR, IP2STR(&ip.ip));
        err = proxmox_fetch(config, &model, poll_count % 6 == 0);
        if (err == ESP_OK) {
            model.state = SERVER_ONLINE;
            model.failures = 0;
            model.last_update_us = esp_timer_get_time();
            ESP_LOGI(TAG, "Proxmox update: CPU %.1f%%, VM %u/%u, CT %u/%u",
                     model.cpu_percent, model.vm_running, model.vm_total,
                     model.ct_running, model.ct_total);
        } else {
            ++model.failures;
            model.state = model.last_update_us && model.failures < 3 ?
                          SERVER_STALE : SERVER_OFFLINE;
            ESP_LOGW(TAG, "Proxmox request failed (%u): %s",
                     model.failures, esp_err_to_name(err));
        }
        server_model_publish(&model);
        ++poll_count;
        vTaskDelay(pdMS_TO_TICKS(PROXMOX_POLL_MS));
    }
}

static void setup_saved(void)
{
    atomic_store(&setup_complete, true);
}

static void run_setup_mode(void)
{
    char ssid[24];
    char password[24];
    esp_err_t err = wifi_start_setup(ssid, sizeof(ssid), password, sizeof(password));
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "Setup AP failed: %s", esp_err_to_name(err));
        display_show_setup("SETUP AP ERROR", "CHECK LOG");
    } else {
        display_show_setup(ssid, password);
        err = setup_server_start(setup_saved);
        if (err != ESP_OK) ESP_LOGE(TAG, "Setup server failed: %s", esp_err_to_name(err));
    }
    while (!atomic_load(&setup_complete)) vTaskDelay(pdMS_TO_TICKS(100));
    ESP_LOGI(TAG, "Setup saved; restarting");
    display_show_setup_complete();
    vTaskDelay(pdMS_TO_TICKS(1500));
    esp_restart();
}

void app_run(void)
{
    ESP_LOGI(TAG, "GETLAB starting");
    esp_err_t err = runtime_config_init();
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "Cannot continue without NVS");
        return;
    }
    static app_runtime_config_t config;
    bool configured = runtime_config_load(&config) == ESP_OK;
    server_model_init();
    display_init();
    esp_err_t touch_err = touch_init();
    if (touch_err != ESP_OK)
        ESP_LOGE(TAG, "Touch unavailable: %s", esp_err_to_name(touch_err));
    if (!configured) {
        ESP_LOGI(TAG, "No valid runtime configuration; entering setup mode");
        run_setup_mode();
        return;
    }
    err = wifi_start_sta(&config);
    if (err != ESP_OK) ESP_LOGE(TAG, "Wi-Fi start failed: %s", esp_err_to_name(err));
    if (xTaskCreate(network_task, "proxmox", 12288, &config, 5, NULL) != pdPASS)
        ESP_LOGE(TAG, "Could not start Proxmox task");
    ui_page_t page = UI_DASHBOARD;
    bool screen_awake = true;
    bool reset_confirmation = false;
    unsigned reset_taps = 0;
    uint32_t rendered_version = 0;
    while (1) {
        static server_model_t model;
        server_model_get(&model);
        bool redraw = model.version != rendered_version;
        touch_point_t point;
        touch_gesture_t gesture = touch_err == ESP_OK ? touch_poll_gesture(&point) : TOUCH_GESTURE_NONE;
        if (reset_confirmation) {
            if (gesture == TOUCH_TAP || gesture == TOUCH_DOUBLE_TAP) {
                if (point.x < 160) {
                    reset_confirmation = false;
                    reset_taps = 0;
                    redraw = true;
                } else {
                    ++reset_taps;
                    ESP_LOGI(TAG, "Configuration reset confirmation %u/5", reset_taps);
                    if (reset_taps >= 5) {
                        err = runtime_config_erase();
                        if (err == ESP_OK) {
                            ESP_LOGI(TAG, "Configuration reset confirmed; restarting");
                            vTaskDelay(pdMS_TO_TICKS(500));
                            esp_restart();
                        }
                        ESP_LOGE(TAG, "Configuration reset failed: %s", esp_err_to_name(err));
                        reset_taps = 0;
                    }
                    display_show_reset_confirmation(reset_taps);
                }
            }
        } else if (!screen_awake) {
            if (gesture == TOUCH_TAP && display_set_awake(true) == ESP_OK) {
                screen_awake = true;
                touch_clear_tap_history();
                redraw = true;
            }
        } else if (gesture == TOUCH_LONG_PRESS) {
            reset_confirmation = true;
            reset_taps = 0;
            display_show_reset_confirmation(reset_taps);
        } else if (gesture == TOUCH_DOUBLE_TAP) {
            if (display_set_awake(false) == ESP_OK) {
                screen_awake = false;
                touch_clear_tap_history();
            }
        } else if (gesture == TOUCH_SWIPE_LEFT || gesture == TOUCH_SWIPE_RIGHT) {
            page = gesture == TOUCH_SWIPE_LEFT ? ui_next_page(page) : ui_prev_page(page);
            ESP_LOGI(TAG, "Swipe %s at (%u,%u): page %s",
                     gesture == TOUCH_SWIPE_LEFT ? "left" : "right",
                     point.x, point.y, ui_page_name(page));
            redraw = true;
        } else if (gesture == TOUCH_SWIPE_UP || gesture == TOUCH_SWIPE_DOWN) {
            display_adjust_brightness(gesture == TOUCH_SWIPE_UP ? -10 : 10);
        }
        if (redraw && screen_awake && !reset_confirmation) {
            display_show_page(page, &model);
            rendered_version = model.version;
        }
        vTaskDelay(pdMS_TO_TICKS(20));
    }
}
