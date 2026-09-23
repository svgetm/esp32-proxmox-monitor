#pragma once

#include <stdbool.h>
#include <stdint.h>
#include "esp_err.h"

typedef struct {
    uint16_t raw_x;
    uint16_t raw_y;
    uint16_t x;
    uint16_t y;
} touch_point_t;

typedef enum {
    TOUCH_GESTURE_NONE,
    TOUCH_SWIPE_LEFT,
    TOUCH_SWIPE_RIGHT,
    TOUCH_SWIPE_UP,
    TOUCH_SWIPE_DOWN,
    TOUCH_TAP,
    TOUCH_DOUBLE_TAP,
    TOUCH_LONG_PRESS,
} touch_gesture_t;

esp_err_t touch_init(void);
touch_gesture_t touch_poll_gesture(touch_point_t *point);
void touch_clear_tap_history(void);
