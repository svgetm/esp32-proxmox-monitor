#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include "esp_err.h"
#include "ui/ui.h"
#include "model/server_model.h"

void display_init(void);
void display_show_page(ui_page_t page, const server_model_t *model);
int display_adjust_brightness(int delta_percent);
esp_err_t display_set_awake(bool awake);
void display_prepare_restart(void);
void display_show_setup(const char *ssid, const char *password);
void display_show_setup_method(void);
void display_show_setup_complete(void);
void display_show_reset_confirmation(unsigned proxmox_taps, unsigned factory_taps);
void display_show_wifi_list(const char names[][33], const int8_t *rssi, size_t count);
void display_show_wifi_keyboard(const char *ssid, const char *password, unsigned layout);
void display_show_web_setup(const char *ip);
