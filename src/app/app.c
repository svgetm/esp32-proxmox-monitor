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

static void restart_device(void)
{
    display_prepare_restart();
    esp_restart();
}

static bool choose_device_setup(void)
{
    display_show_setup_method();
    touch_clear_tap_history();
    while (1) {
        touch_point_t point;
        touch_gesture_t gesture = touch_poll_gesture(&point);
        if ((gesture == TOUCH_TAP || gesture == TOUCH_DOUBLE_TAP) && point.y >= 38 && point.y < 151) {
            ESP_LOGI(TAG, "Setup method selected: %s", point.x < 160 ? "device" : "access point");
            return point.x < 160;
        }
        vTaskDelay(pdMS_TO_TICKS(20));
    }
}

static void run_access_point_setup(void)
{
    char ssid[24];
    char password[24];
    esp_err_t err = wifi_start_setup(ssid, sizeof(ssid), password, sizeof(password));
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "Setup AP failed: %s", esp_err_to_name(err));
        display_show_setup("SETUP AP ERROR", "CHECK LOG");
        return;
    }
    display_show_setup(ssid, password);
    err = setup_server_start_wifi(setup_saved);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "Wi-Fi setup server failed: %s", esp_err_to_name(err));
        return;
    }
    while (!atomic_load(&setup_complete)) vTaskDelay(pdMS_TO_TICKS(100));
    display_show_setup_complete();
    vTaskDelay(pdMS_TO_TICKS(1500));
    restart_device();
}

static bool enter_wifi_credentials(app_runtime_config_t *config)
{
    static wifi_network_t networks[4];
    static char names[4][33];
    static int8_t levels[4];
    while (1) {
        size_t count = 0;
        esp_err_t err = wifi_scan(networks, 4, &count);
        if (err != ESP_OK || !count) {
            ESP_LOGE(TAG, "Wi-Fi scan failed: %s", esp_err_to_name(err));
            display_show_setup("NO WIFI FOUND", "SWIPE DOWN");
        } else {
            for (size_t i = 0; i < count; ++i) {
                snprintf(names[i], sizeof(names[i]), "%s", networks[i].ssid);
                levels[i] = networks[i].rssi;
            }
            display_show_wifi_list(names, levels, count);
        }
        size_t selected = count;
        while (selected == count) {
            touch_point_t point;
            touch_gesture_t gesture = touch_poll_gesture(&point);
            if ((gesture == TOUCH_TAP || gesture == TOUCH_DOUBLE_TAP) &&
                point.y >= 36 && point.y < 156) {
                size_t index = (point.y - 36) / 30;
                if (index < count) selected = index;
            } else if (gesture == TOUCH_SWIPE_DOWN) break;
            vTaskDelay(pdMS_TO_TICKS(20));
        }
        if (selected == count) continue;
        snprintf(config->wifi_ssid, sizeof(config->wifi_ssid), "%s", networks[selected].ssid);
        config->wifi_password[0] = 0;
        unsigned layout = 0;
        int pending_key = -1;
        unsigned pending_index = 0;
        int64_t pending_us = 0;
        bool cancelled = false;
        display_show_wifi_keyboard(config->wifi_ssid, config->wifi_password, layout);
        while (1) {
            touch_point_t point;
            touch_gesture_t gesture = touch_poll_gesture(&point);
            if (gesture != TOUCH_TAP && gesture != TOUCH_DOUBLE_TAP) {
                vTaskDelay(pdMS_TO_TICKS(20));
                continue;
            }
            size_t length = strlen(config->wifi_password);
            if (point.y < 35) {
                pending_key = -1;
                if (point.x < 64) { cancelled = true; break; }
                if (point.x >= 256 && (networks[selected].open || length >= 8)) return true;
            } else {
                int row = (point.y - 35) / 34;
                int column = point.x * 3 / 320;
                if (row > 3) row = 3;
                if (column > 2) column = 2;
                if (row == 3 && column == 0) {
                    layout = (layout + 1) % 4;
                    pending_key = -1;
                    ESP_LOGI(TAG, "Keyboard MODE at (%u,%u): layout=%u", point.x, point.y, layout);
                } else if (row == 3 && column == 2) {
                    if (length) config->wifi_password[length - 1] = 0;
                    pending_key = -1;
                    ESP_LOGI(TAG, "Keyboard DEL at (%u,%u)", point.x, point.y);
                } else {
                    int key = row == 3 ? 0 : row * 3 + column + 1;
                    const char *group = ui_keyboard_group(layout, key);
                    size_t group_length = strlen(group);
                    int64_t now = esp_timer_get_time();
                    if (group_length && pending_key == key && length && now - pending_us < 1000000) {
                        pending_index = (pending_index + 1) % group_length;
                        config->wifi_password[length - 1] = group[pending_index];
                    } else if (group_length && length < 64) {
                        pending_key = key;
                        pending_index = 0;
                        config->wifi_password[length] = group[0];
                        config->wifi_password[length + 1] = 0;
                    }
                    pending_us = now;
                    ESP_LOGI(TAG, "Keyboard key %d at (%u,%u): '%c'", key, point.x, point.y,
                             strlen(config->wifi_password) ? config->wifi_password[strlen(config->wifi_password) - 1] : ' ');
                }
            }
            display_show_wifi_keyboard(config->wifi_ssid, config->wifi_password, layout);
        }
        if (!cancelled) return true;
    }
}

static void run_setup_mode(app_runtime_config_t *config)
{
    if (!config->wifi_ssid[0]) {
        if (!choose_device_setup()) {
            run_access_point_setup();
            return;
        }
        if (!enter_wifi_credentials(config)) return;
    }
    esp_err_t err = wifi_connect_credentials(config->wifi_ssid, config->wifi_password);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "Wi-Fi start failed: %s", esp_err_to_name(err));
        return;
    }
    for (unsigned i = 0; i < 300 && !wifi_has_ip(); ++i) vTaskDelay(pdMS_TO_TICKS(100));
    if (!wifi_has_ip()) {
        ESP_LOGE(TAG, "Wi-Fi connection timed out");
        display_show_setup("WIFI FAILED", "TRY AGAIN");
        runtime_config_erase();
        vTaskDelay(pdMS_TO_TICKS(2000));
        restart_device();
        return;
    }
    err = runtime_config_save_wifi(config->wifi_ssid, config->wifi_password);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "Wi-Fi profile save failed: %s", esp_err_to_name(err));
        return;
    }
    char ip[16];
    if (wifi_get_ip(ip, sizeof(ip)) != ESP_OK) snprintf(ip, sizeof(ip), "DEVICE IP");
    display_show_web_setup(ip);
    err = setup_server_start(setup_saved);
    if (err != ESP_OK) ESP_LOGE(TAG, "Setup server failed: %s", esp_err_to_name(err));
    while (!atomic_load(&setup_complete)) vTaskDelay(pdMS_TO_TICKS(100));
    ESP_LOGI(TAG, "Setup saved; restarting");
    display_show_setup_complete();
    vTaskDelay(pdMS_TO_TICKS(1500));
    restart_device();
}

static void setup_task(void *arg)
{
    run_setup_mode(arg);
    vTaskDelete(NULL);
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
        if (runtime_config_load_wifi(&config) != ESP_OK) runtime_config_defaults(&config);
        if (xTaskCreate(setup_task, "setup", 12288, &config, 5, NULL) != pdPASS) {
            ESP_LOGE(TAG, "Could not start setup task");
            return;
        }
        while (1) vTaskDelay(pdMS_TO_TICKS(1000));
    }
    err = wifi_start_sta(&config);
    if (err != ESP_OK) ESP_LOGE(TAG, "Wi-Fi start failed: %s", esp_err_to_name(err));
    if (xTaskCreate(network_task, "proxmox", 12288, &config, 5, NULL) != pdPASS)
        ESP_LOGE(TAG, "Could not start Proxmox task");
    ui_page_t page = UI_DASHBOARD;
    bool screen_awake = true;
    bool reset_confirmation = false;
    unsigned proxmox_reset_taps = 0;
    unsigned factory_reset_taps = 0;
    uint32_t rendered_version = 0;
    while (1) {
        static server_model_t model;
        server_model_get(&model);
        bool redraw = model.version != rendered_version;
        touch_point_t point;
        touch_gesture_t gesture = touch_err == ESP_OK ? touch_poll_gesture(&point) : TOUCH_GESTURE_NONE;
        if (reset_confirmation) {
            if (gesture == TOUCH_TAP || gesture == TOUCH_DOUBLE_TAP) {
                if (point.x < 107) {
                    reset_confirmation = false;
                    proxmox_reset_taps = 0;
                    factory_reset_taps = 0;
                    redraw = true;
                } else if (point.x < 214) {
                    ++proxmox_reset_taps;
                    ESP_LOGI(TAG, "Proxmox reset confirmation %u/5", proxmox_reset_taps);
                    if (proxmox_reset_taps >= 5) {
                        err = runtime_config_erase_proxmox();
                        if (err == ESP_OK) {
                            ESP_LOGI(TAG, "Proxmox configuration reset confirmed; restarting");
                            vTaskDelay(pdMS_TO_TICKS(500));
                            restart_device();
                        }
                        ESP_LOGE(TAG, "Proxmox configuration reset failed: %s", esp_err_to_name(err));
                        proxmox_reset_taps = 0;
                    }
                    display_show_reset_confirmation(proxmox_reset_taps, factory_reset_taps);
                } else {
                    ++factory_reset_taps;
                    ESP_LOGI(TAG, "Factory reset confirmation %u/5", factory_reset_taps);
                    if (factory_reset_taps >= 5) {
                        err = runtime_config_erase();
                        if (err == ESP_OK) {
                            ESP_LOGI(TAG, "Factory reset confirmed; restarting");
                            vTaskDelay(pdMS_TO_TICKS(500));
                            restart_device();
                        }
                        ESP_LOGE(TAG, "Factory reset failed: %s", esp_err_to_name(err));
                        factory_reset_taps = 0;
                    }
                    display_show_reset_confirmation(proxmox_reset_taps, factory_reset_taps);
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
            proxmox_reset_taps = 0;
            factory_reset_taps = 0;
            display_show_reset_confirmation(0, 0);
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
            display_adjust_brightness(gesture == TOUCH_SWIPE_UP ? 10 : -10);
        }
        if (redraw && screen_awake && !reset_confirmation) {
            display_show_page(page, &model);
            rendered_version = model.version;
        }
        vTaskDelay(pdMS_TO_TICKS(20));
    }
}
