#pragma once

#include "esp_err.h"

typedef void (*setup_saved_callback_t)(void);

esp_err_t setup_server_start(setup_saved_callback_t callback);
esp_err_t setup_server_start_wifi(setup_saved_callback_t callback);

