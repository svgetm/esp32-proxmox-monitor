#include "touch.h"

#include "driver/gpio.h"
#include "driver/i2c_master.h"
#include "esp_log.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

#define TOUCH_ADDR 0x63
#define TOUCH_DATA_REG 0x01
#define TOUCH_WIDTH 172
#define TOUCH_HEIGHT 320

static const char *TAG = "touch";
static i2c_master_dev_handle_t dev;
static bool pressed;
static bool gesture_reported;
static int64_t press_us;
static touch_point_t start_point;
static touch_point_t last_point;
static unsigned read_errors;
static unsigned invalid_frames;
static unsigned valid_count;
static unsigned release_count;
static int64_t last_tap_us;
static touch_point_t last_tap_point;

void touch_clear_tap_history(void)
{
    last_tap_us = 0;
}

static touch_gesture_t classify_swipe(int dx, int dy)
{
    int abs_dx = dx < 0 ? -dx : dx;
    int abs_dy = dy < 0 ? -dy : dy;
    if (abs_dx >= 45 && abs_dx * 2 >= abs_dy * 3)
        return dx < 0 ? TOUCH_SWIPE_LEFT : TOUCH_SWIPE_RIGHT;
    if (abs_dy >= 28 && abs_dy * 2 >= abs_dx * 3)
        return dy < 0 ? TOUCH_SWIPE_UP : TOUCH_SWIPE_DOWN;
    return TOUCH_GESTURE_NONE;
}

esp_err_t touch_init(void)
{
    gpio_config_t reset = {
        .pin_bit_mask = 1ULL << GPIO_NUM_20,
        .mode = GPIO_MODE_OUTPUT,
    };
    esp_err_t err = gpio_config(&reset);
    if (err != ESP_OK) return err;
    gpio_config_t interrupt = {
        .pin_bit_mask = 1ULL << GPIO_NUM_21,
        .mode = GPIO_MODE_INPUT,
        .pull_up_en = GPIO_PULLUP_ENABLE,
    };
    err = gpio_config(&interrupt);
    if (err != ESP_OK) return err;

    err = gpio_set_level(GPIO_NUM_20, 0);
    if (err != ESP_OK) return err;
    vTaskDelay(pdMS_TO_TICKS(20));
    err = gpio_set_level(GPIO_NUM_20, 1);
    if (err != ESP_OK) return err;
    vTaskDelay(pdMS_TO_TICKS(50));

    i2c_master_bus_config_t bus_config = {
        .i2c_port = I2C_NUM_0,
        .sda_io_num = GPIO_NUM_18,
        .scl_io_num = GPIO_NUM_19,
        .clk_source = I2C_CLK_SRC_DEFAULT,
        .glitch_ignore_cnt = 7,
        .flags.enable_internal_pullup = true,
    };
    i2c_master_bus_handle_t bus;
    err = i2c_new_master_bus(&bus_config, &bus);
    if (err != ESP_OK) return err;
    i2c_device_config_t device_config = {
        .dev_addr_length = I2C_ADDR_BIT_LEN_7,
        .device_address = TOUCH_ADDR,
        .scl_speed_hz = 400000,
    };
    err = i2c_master_bus_add_device(bus, &device_config, &dev);
    if (err != ESP_OK) return err;
    err = i2c_master_probe(bus, TOUCH_ADDR, 100);
    if (err == ESP_OK) ESP_LOGI(TAG, "AXS5106L ready at I2C 0x%02x", TOUCH_ADDR);
    else ESP_LOGE(TAG, "AXS5106L not responding: %s", esp_err_to_name(err));
    return err;
}

touch_gesture_t touch_poll_gesture(touch_point_t *point)
{
    if (!dev || !point) return TOUCH_GESTURE_NONE;
    bool valid = false;
    touch_point_t sample = {0};
    {
        uint8_t reg = TOUCH_DATA_REG;
        uint8_t frame[6] = {0};
        esp_err_t err = i2c_master_transmit(dev, &reg, 1, 50);
        if (err == ESP_OK) err = i2c_master_receive(dev, frame, sizeof(frame), 50);
        if (err != ESP_OK) {
            if (++read_errors == 1 || read_errors % 100 == 0)
                ESP_LOGW(TAG, "I2C read failed: %s", esp_err_to_name(err));
            return TOUCH_GESTURE_NONE;
        }
        read_errors = 0;
        sample.raw_x = ((uint16_t)(frame[2] & 0x0F) << 8) | frame[3];
        sample.raw_y = ((uint16_t)(frame[4] & 0x0F) << 8) | frame[5];
        valid = (frame[1] & 0x0F) == 1 &&
                sample.raw_x < TOUCH_WIDTH && sample.raw_y < TOUCH_HEIGHT;
        if ((frame[1] & 0x0F) && !valid && (++invalid_frames == 1 || invalid_frames % 50 == 0))
            ESP_LOGW(TAG, "Unmapped frame: count=%u raw=(%u,%u) INT=%d",
                     frame[1], sample.raw_x, sample.raw_y, gpio_get_level(GPIO_NUM_21));
        sample.x = TOUCH_HEIGHT - 1 - sample.raw_y;
        sample.y = TOUCH_WIDTH - 1 - sample.raw_x;
    }

    int64_t now = esp_timer_get_time();
    if (valid) {
        release_count = 0;
        if (valid_count == 0 && !pressed) start_point = sample;
        if (valid_count < 2) ++valid_count;
        last_point = sample;
        if (valid_count < 2) return TOUCH_GESTURE_NONE;
        if (!pressed) {
            pressed = true;
            gesture_reported = false;
            press_us = now;
            ESP_LOGI(TAG, "down raw=(%u,%u) screen=(%u,%u)",
                     sample.raw_x, sample.raw_y, sample.x, sample.y);
        }
        if (!gesture_reported && now - press_us >= 30000 &&
            now - press_us <= 1500000) {
            int dx = (int)sample.x - (int)start_point.x;
            int dy = (int)sample.y - (int)start_point.y;
            touch_gesture_t gesture = classify_swipe(dx, dy);
            if (gesture != TOUCH_GESTURE_NONE) {
                gesture_reported = true;
                touch_clear_tap_history();
                *point = sample;
                ESP_LOGI(TAG, "swipe dx=%d dy=%d", dx, dy);
                return gesture;
            }
        }
        if (!gesture_reported && now - press_us >= 5000000) {
            int dx = (int)sample.x - (int)start_point.x;
            int dy = (int)sample.y - (int)start_point.y;
            if (dx >= -24 && dx <= 24 && dy >= -24 && dy <= 24) {
                gesture_reported = true;
                touch_clear_tap_history();
                *point = sample;
                ESP_LOGI(TAG, "long press at (%u,%u)", point->x, point->y);
                return TOUCH_LONG_PRESS;
            }
        }
        return TOUCH_GESTURE_NONE;
    }
    valid_count = 0;
    if (!pressed) return TOUCH_GESTURE_NONE;
    if (++release_count < 2) return TOUCH_GESTURE_NONE;
    release_count = 0;
    pressed = false;
    ESP_LOGI(TAG, "up raw=(%u,%u) screen=(%u,%u)",
             last_point.raw_x, last_point.raw_y, last_point.x, last_point.y);
    if (gesture_reported) return TOUCH_GESTURE_NONE;
    if (now - press_us < 30000 || now - press_us > 1500000) {
        touch_clear_tap_history();
        return TOUCH_GESTURE_NONE;
    }
    int dx = (int)last_point.x - (int)start_point.x;
    int dy = (int)last_point.y - (int)start_point.y;
    touch_gesture_t gesture = classify_swipe(dx, dy);
    if (gesture != TOUCH_GESTURE_NONE) {
        touch_clear_tap_history();
        *point = last_point;
        ESP_LOGI(TAG, "swipe dx=%d dy=%d", dx, dy);
    } else if (now - press_us <= 500000 &&
               dx >= -12 && dx <= 12 && dy >= -12 && dy <= 12) {
        int tap_dx = (int)last_point.x - (int)last_tap_point.x;
        int tap_dy = (int)last_point.y - (int)last_tap_point.y;
        int64_t gap = now - last_tap_us;
        *point = last_point;
        if (last_tap_us && gap >= 80000 && gap <= 400000 &&
            tap_dx >= -35 && tap_dx <= 35 && tap_dy >= -35 && tap_dy <= 35) {
            touch_clear_tap_history();
            ESP_LOGI(TAG, "double tap at (%u,%u)", point->x, point->y);
            return TOUCH_DOUBLE_TAP;
        }
        last_tap_us = now;
        last_tap_point = last_point;
        ESP_LOGI(TAG, "tap at (%u,%u)", point->x, point->y);
        return TOUCH_TAP;
    } else if ((dx < -15 || dx > 15) || (dy < -15 || dy > 15)) {
        touch_clear_tap_history();
        ESP_LOGI(TAG, "movement ignored dx=%d dy=%d", dx, dy);
    } else {
        touch_clear_tap_history();
    }
    return gesture;
}
