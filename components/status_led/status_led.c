#include "status_led.h"

#include "esp_log.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "led_logic.h"
#include "led_strip.h"
#include "pins.h"

static const char *TAG = "led";

#define LEVEL 38   // about 15 percent of 255

static led_strip_handle_t s_strip;

static void show(led_color_t c, bool lit)
{
    static const uint8_t rgb[][3] = {
        [LED_RED] = {LEVEL, 0, 0},
        [LED_GREEN] = {0, LEVEL, 0},
        [LED_BLUE] = {0, 0, LEVEL},
        [LED_WHITE] = {LEVEL, LEVEL, LEVEL},
    };
    const uint8_t *p = rgb[c];
    esp_err_t err = led_strip_set_pixel(s_strip, 0, lit ? p[0] : 0, lit ? p[1] : 0, lit ? p[2] : 0);
    if (err == ESP_OK) {
        err = led_strip_refresh(s_strip);
    }
    if (err != ESP_OK) {
        ESP_LOGW(TAG, "refresh: %s", esp_err_to_name(err));
    }
}

static void led_task(void *arg)
{
    led_pattern_t pattern = {0};
    int64_t started = 0;
    int shown = -1;
    TickType_t wake = xTaskGetTickCount();

    while (true) {
        app_state_t s;
        app_state_get(&s);
        int64_t now = esp_timer_get_time();
        led_pattern_t want = led_pick(&s);
        if (shown < 0 || want.color != pattern.color || want.mode != pattern.mode) {
            pattern = want;
            started = now;
            shown = -1;
        }
        int lit = led_is_lit(pattern.mode, now - started);
        if (lit != shown) {
            show(pattern.color, lit);
            shown = lit;
        }
        vTaskDelayUntil(&wake, pdMS_TO_TICKS(50));
    }
}

esp_err_t status_led_start(void)
{
    const led_strip_config_t strip = {
        .strip_gpio_num = PIN_RGB_LED,
        .max_leds = 1,
        .led_model = LED_MODEL_WS2812,
        .color_component_format = LED_STRIP_COLOR_COMPONENT_FMT_GRB,
    };
    const led_strip_rmt_config_t rmt = {.resolution_hz = 10 * 1000 * 1000};
    esp_err_t err = led_strip_new_rmt_device(&strip, &rmt, &s_strip);
    if (err != ESP_OK) {
        return err;
    }
    return xTaskCreate(led_task, "status_led", 3072, NULL, 2, NULL) == pdPASS ? ESP_OK : ESP_ERR_NO_MEM;
}
