#pragma once

#include <stdbool.h>
#include "esp_err.h"
#include "model/server_model.h"
#include "config/runtime_config.h"

bool proxmox_configured(const app_runtime_config_t *config);
esp_err_t proxmox_fetch(const app_runtime_config_t *config, server_model_t *result,
                        bool include_network);
