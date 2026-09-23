#pragma once

#include <stdbool.h>
#include "esp_err.h"
#include "ui/ui.h"
#include "model/server_model.h"

void display_init(void);
void display_show_page(ui_page_t page, const server_model_t *model);
int display_adjust_brightness(int delta_percent);
esp_err_t display_set_awake(bool awake);
void display_show_setup(const char *ssid, const char *password);
void display_show_setup_complete(void);
void display_show_reset_confirmation(unsigned taps);
