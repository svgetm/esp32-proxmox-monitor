#include "app.h"

#include "display/display.h"
#include "touch/touch.h"
#include "ui/ui.h"
#include "wifi.h"
#include "model/server_model.h"
#include "proxmox/proxmox.h"
#include "config/app_config.h"
#include "esp_netif.h"
#include "esp_netif_sntp.h"
#include "esp_timer.h"
#include "esp_wifi.h"
#include "esp_log.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include <stdio.h>
#include <string.h>
#include <time.h>

static const char *TAG = "app";

static void network_task(void *arg)
{
    server_model_t model;
    server_model_get(&model);
    if (!PROXMOX_TLS_VERIFY)
        ESP_LOGW(TAG, "Proxmox TLS certificate verification is DISABLED (development mode)");
    if (!proxmox_configured()) {
        ESP_LOGW(TAG, "Set Proxmox host, node, token%s in src/config/app_config.h",
                 PROXMOX_TLS_VERIFY ? " and CA" : "");
        vTaskDelete(NULL);
    }
    snprintf(model.node, sizeof(model.node), "%s", PROXMOX_NODE);
    snprintf(model.host, sizeof(model.host), "%s", PROXMOX_HOST);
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

        err = proxmox_fetch(&model, poll_count % 6 == 0);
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

void app_run(void)
{
    ESP_LOGI(TAG, "GETLAB starting");
    server_model_init();
    display_init();
    esp_err_t touch_err = touch_init();
    if (touch_err != ESP_OK)
        ESP_LOGE(TAG, "Touch unavailable: %s", esp_err_to_name(touch_err));
    esp_err_t err = wifi_start_sta();
    if (err != ESP_OK) ESP_LOGE(TAG, "Wi-Fi start failed: %s", esp_err_to_name(err));
    if (xTaskCreate(network_task, "proxmox", 12288, NULL, 5, NULL) != pdPASS)
        ESP_LOGE(TAG, "Could not start Proxmox task");
    ui_page_t page = UI_DASHBOARD;
    bool screen_awake = true;
    uint32_t rendered_version = 0;
    while (1) {
        server_model_t model;
        server_model_get(&model);
        bool redraw = model.version != rendered_version;
        touch_point_t point;
        touch_gesture_t gesture = touch_err == ESP_OK ? touch_poll_gesture(&point) : TOUCH_GESTURE_NONE;
        if (!screen_awake) {
            if (gesture == TOUCH_TAP && display_set_awake(true) == ESP_OK) {
                screen_awake = true;
                touch_clear_tap_history();
                redraw = true;
            }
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
        if (redraw && screen_awake) {
            display_show_page(page, &model);
            rendered_version = model.version;
        }
        vTaskDelay(pdMS_TO_TICKS(20));
    }
}
