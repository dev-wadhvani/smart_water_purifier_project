#include "control.h"

#include <stdatomic.h>

#include "app_state.h"
#include "control_logic.h"
#include "driver/gpio.h"
#include "esp_task_wdt.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "pins.h"
#include "sdkconfig.h"

// No ESP_LOG in this file: when the console is unlocked a log line can wait on the UART.
// The debug console prints our events instead.

#define PERIOD_MS          10
#define TOUCH_DEBOUNCE_US  40000LL
#define BUTTON_DEBOUNCE_US 30000LL
#define FLOAT_DEBOUNCE_US  (CONFIG_RO_FLOAT_DEBOUNCE_MS * 1000LL)

enum { LOCK_FREE, LOCK_REQUESTED, LOCK_HELD };

static atomic_int s_lock = LOCK_FREE;
static atomic_uint s_last_tick_ms;
static uint64_t s_pump_seconds;

void control_pumps_off(void)
{
    const gpio_num_t pumps[] = {PIN_RO_PUMP, PIN_TAP_PUMP};
    for (int i = 0; i < 2; i++) {
        gpio_set_level(pumps[i], 0);       // latch LOW before the pin becomes an output
        gpio_set_direction(pumps[i], GPIO_MODE_OUTPUT);
        gpio_set_level(pumps[i], 0);
    }
}

static uint32_t now_ms(void) { return (uint32_t)(esp_timer_get_time() / 1000); }

static void handle_button(button_t *button, bool pressed, int64_t now)
{
#if !CONFIG_RO_WIFI_BYPASS     // in Bypass mode there are no credentials to delete
    switch (button_update(button, pressed, now)) {
    case BUTTON_EV_WARN:
        app_state_set_button(BUTTON_WARNING);
        break;
    case BUTTON_EV_CANCEL:
        app_state_set_button(BUTTON_IDLE);
        break;
    case BUTTON_EV_DELETE:
        app_state_set_button(BUTTON_DELETED);
        app_event_post(APP_EV_WIFI_RESET);
        break;
    default:
        break;
    }
#endif
}

static void control_task(void *arg)
{
    debounce_t float_sw = {0}, touch = {0}, boot = {0};
    tap_t tap = {0};
    button_t button = {0};
    bool ro_on = false, tap_on = false;
    int64_t last = esp_timer_get_time();
    int64_t run_us = 0;

    ESP_ERROR_CHECK(esp_task_wdt_add(NULL));
    TickType_t wake = xTaskGetTickCount();

    while (true) {
        int64_t now = esp_timer_get_time();

        // Run time first: the pump was in its old state since the last pass.
        if (ro_on) {
            run_us += now - last;
            s_pump_seconds += run_us / 1000000;
            run_us %= 1000000;
        }
        last = now;

        bool tank_changed = debounce_update(&float_sw, gpio_get_level(PIN_FLOAT), now, FLOAT_DEBOUNCE_US);
        bool tapped = debounce_update(&touch, gpio_get_level(PIN_TOUCH), now, TOUCH_DEBOUNCE_US)
                      && touch.level;
        debounce_update(&boot, gpio_get_level(PIN_BOOT_BUTTON) == 0, now, BUTTON_DEBOUNCE_US);
        if (boot.valid) {
            handle_button(&button, boot.level, now);
        }

        if (atomic_load(&s_lock) == LOCK_REQUESTED) {
            bool idle = !ro_on && !tap_on && tap.phase == TAP_IDLE;
            atomic_store(&s_lock, idle ? LOCK_HELD : LOCK_FREE);
        }
        bool allowed = atomic_load(&s_lock) != LOCK_HELD;

        // An unknown level (first second after boot) or a broken switch keeps the pump off.
        bool ro_want = allowed && float_sw.valid && !float_sw.level;
        bool tap_want = tap_update(&tap, tapped, allowed, now);

        gpio_set_level(PIN_RO_PUMP, ro_want);
        gpio_set_level(PIN_TAP_PUMP, tap_want);

        bool tap_changed = tap_want != tap_on;
        ro_on = ro_want;
        tap_on = tap_want;
        app_state_set_pumps(ro_on, tap_on, s_pump_seconds);

        if (tank_changed) {
            app_state_set_tank(float_sw.level ? TANK_FULL : TANK_EMPTY);
            app_event_post(float_sw.level ? APP_EV_TANK_FULL : APP_EV_TANK_EMPTY);
        }
        if (tap_changed) {
            app_event_post(tap_on ? APP_EV_TAP_PUMP_ON : APP_EV_TAP_PUMP_OFF);
        }

        atomic_store(&s_last_tick_ms, now_ms());
        esp_task_wdt_reset();
        vTaskDelayUntil(&wake, pdMS_TO_TICKS(PERIOD_MS));
    }
}

esp_err_t control_start(uint64_t pump_seconds)
{
    s_pump_seconds = pump_seconds;

    const gpio_config_t plain = {
        // The float switch has an external 10k pull-up. The TTP223 drives its line.
        .pin_bit_mask = BIT64(PIN_FLOAT) | BIT64(PIN_TOUCH),
        .mode = GPIO_MODE_INPUT,
    };
    const gpio_config_t button = {
        .pin_bit_mask = BIT64(PIN_BOOT_BUTTON),
        .mode = GPIO_MODE_INPUT,
        .pull_up_en = GPIO_PULLUP_ENABLE,
    };
    esp_err_t err = gpio_config(&plain);
    if (err == ESP_OK) {
        err = gpio_config(&button);
    }
    if (err != ESP_OK) {
        return err;
    }
    BaseType_t ok = xTaskCreatePinnedToCore(control_task, "control", 4096, NULL, 10, NULL, 1);
    return ok == pdPASS ? ESP_OK : ESP_ERR_NO_MEM;
}

bool control_is_alive(void)
{
    unsigned last = atomic_load(&s_last_tick_ms);
    return last != 0 && (uint32_t)(now_ms() - last) < 1000;
}

bool control_try_ota_lock(void)
{
    int expected = LOCK_FREE;
    if (!atomic_compare_exchange_strong(&s_lock, &expected, LOCK_REQUESTED)) {
        return expected == LOCK_HELD;
    }
    for (int i = 0; i < 50 && atomic_load(&s_lock) == LOCK_REQUESTED; i++) {
        vTaskDelay(pdMS_TO_TICKS(10));
    }
    // If control never answered, withdraw the request so it can't be granted later.
    expected = LOCK_REQUESTED;
    atomic_compare_exchange_strong(&s_lock, &expected, LOCK_FREE);
    return atomic_load(&s_lock) == LOCK_HELD;
}

void control_release_ota_lock(void) { atomic_store(&s_lock, LOCK_FREE); }
