#pragma once

#include "esp_err.h"
#include <stdbool.h>

esp_err_t wifi_start_sta(void);
bool wifi_has_ip(void);
