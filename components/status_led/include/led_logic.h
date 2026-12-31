#pragma once

#include <stdbool.h>
#include <stdint.h>

#include "app_state.h"

typedef enum { LED_RED, LED_GREEN, LED_BLUE, LED_WHITE } led_color_t;
typedef enum { LED_SOLID, LED_BLINK, LED_FAST_BLINK } led_mode_t;
typedef struct {
    led_color_t color;
    led_mode_t mode;
} led_pattern_t;

led_pattern_t led_pick(const app_state_t *s);          // priority table, CLAUDE.md 4.8
bool led_is_lit(led_mode_t mode, int64_t elapsed_us);  // time since the pattern started
