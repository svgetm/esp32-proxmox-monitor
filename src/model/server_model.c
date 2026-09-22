#include "server_model.h"

#include <string.h>
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"

static server_model_t current = {.state = SERVER_CONFIG};
static SemaphoreHandle_t lock;

void server_model_init(void)
{
    lock = xSemaphoreCreateMutex();
}

void server_model_get(server_model_t *out)
{
    if (!out || !lock) return;
    xSemaphoreTake(lock, portMAX_DELAY);
    *out = current;
    xSemaphoreGive(lock);
}

void server_model_publish(const server_model_t *value)
{
    if (!value || !lock) return;
    xSemaphoreTake(lock, portMAX_DELAY);
    uint32_t next_version = current.version + 1;
    current = *value;
    current.version = next_version;
    xSemaphoreGive(lock);
}
