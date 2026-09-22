#pragma once

#include <stdbool.h>
#include "esp_err.h"
#include "model/server_model.h"

bool proxmox_configured(void);
esp_err_t proxmox_fetch(server_model_t *result, bool include_network);
