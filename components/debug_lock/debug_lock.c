#include "debug_lock.h"

#include <stdarg.h>
#include <stdatomic.h>
#include <stdio.h>
#include <string.h>
#include <time.h>

#include "app_state.h"
#include "debug_logic.h"
#include "driver/uart.h"
#include "esp_app_desc.h"
#include "esp_log.h"
#include "esp_system.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/queue.h"
#include "freertos/task.h"
#include "pins.h"
#include "storage.h"

static const char *TAG = "console";

#define CONSOLE UART_NUM_0

static atomic_bool s_gate_open;
static const char *s_password;
static QueueHandle_t s_events;

static int gated_vprintf(const char *fmt, va_list args)
{
    return atomic_load(&s_gate_open) ? vprintf(fmt, args) : 0;
}

void debug_lock_gate_init(void)
{
    atomic_store(&s_gate_open, false);
    esp_log_set_vprintf(gated_vprintf);
    // sdkconfig starts at level "error", so startup shows only real faults. From here on the
    // gate decides what is shown.
    esp_log_level_set("*", ESP_LOG_INFO);
}

// Prompt text goes straight to the UART driver, around the gate.
static void say(const char *text) { uart_write_bytes(CONSOLE, text, strlen(text)); }

static void prompt(void) { say("\r\nSmart RO debug console is locked.\r\nPassword: "); }

static void on_event(app_event_t ev) { xQueueSend(s_events, &ev, 0); }

static const char *event_text(app_event_t ev)
{
    switch (ev) {
    case APP_EV_TANK_EMPTY:     return "tank empty, RO pump on";
    case APP_EV_TANK_FULL:      return "tank full, RO pump off";
    case APP_EV_TAP_PUMP_ON:    return "tap pump on";
    case APP_EV_TAP_PUMP_OFF:   return "tap pump off";
    case APP_EV_FILTER_WRAPPED: return "filter life reached 0, restarted at 100";
    case APP_EV_WIFI_RESET:     return "BOOT button held 10 s, deleting WiFi credentials";
    case APP_EV_NET_READY:      return "network ready";
    default:                    return NULL;     // the debug lock logs its own changes
    }
}

static void apply(debug_sm_t *sm, debug_input_t in)
{
    uint8_t wrong_before = sm->wrong;
    bool changed = debug_sm_step(sm, in);

    // Save first, so a quick reset can't undo a wrong attempt.
    if (sm->state == DEBUG_ATTACK && changed) {
        storage_set_flag(STORAGE_FLAG_ATTACK, 1);
    }
    if (sm->wrong != wrong_before) {
        storage_set_flag(STORAGE_FLAG_WRONG_CNT, sm->wrong);
    }
    if (sm->state == DEBUG_UNLOCKED && changed) {
        storage_set_flag(STORAGE_FLAG_ATTACK, 0);
    }
    if (!changed) {
        return;
    }
    atomic_store(&s_gate_open, sm->state == DEBUG_UNLOCKED);
    app_state_set_debug(sm->state);
    switch (sm->state) {
    case DEBUG_LOCKED:   app_event_post(APP_EV_DEBUG_LOCKED); break;
    case DEBUG_SNIFF:    app_event_post(APP_EV_DEBUG_SNIFF); break;
    case DEBUG_UNLOCKED: app_event_post(APP_EV_DEBUG_UNLOCKED); break;
    case DEBUG_ATTACK:   app_event_post(APP_EV_DEBUG_ATTACK); break;
    }
}

static void handle_char(debug_sm_t *sm, line_t *line, char c)
{
    if (!debug_sm_wants_password(sm)) {
        return;
    }
    switch (line_feed(line, c)) {
    case LINE_ECHO:
        say("*");
        break;
    case LINE_ERASE:
        say("\b \b");
        break;
    case LINE_DONE: {
        bool ok = line_matches(line, s_password);
        line_reset(line);
        apply(sm, ok ? DBG_PASSWORD_OK : DBG_PASSWORD_WRONG);
        if (ok) {
            say("\r\nUnlocked.\r\n");
            ESP_LOGI(TAG, "debug unlocked");
        } else {
            say("\r\nWrong password.\r\nPassword: ");
        }
        break;
    }
    default:
        break;
    }
}

static const char *net_name(net_state_t n)
{
    switch (n) {
    case NET_UNPROVISIONED: return "not provisioned";
    case NET_PROVISIONING:  return "provisioning";
    case NET_PROV_SUCCESS:  return "provisioned";
    case NET_CONNECTED:     return "connected";
    default:                return "connecting";
    }
}

static void print_status(void)
{
    app_state_t s;
    app_state_get(&s);
    ESP_LOGI(TAG, "---- fw %s, up %lu s, heap %lu ----", esp_app_get_description()->version,
             (unsigned long)(esp_timer_get_time() / 1000000), (unsigned long)esp_get_free_heap_size());
    ESP_LOGI(TAG, "TDS %.1f ppm | GPIO%d %d mV, pulled up %d mV, pulled down %d mV%s",
             s.tds_ppm, PIN_TDS_ADC, s.tds_mv, s.tds_up_mv, s.tds_down_mv,
             s.tds_connected ? "" : " -> no sensor seen");
    ESP_LOGI(TAG, "flow %.3f L/min | total %.3f L | filter %.2f %%",
             s.flow_lpm, s.total_litres, s.filter_pct);
    ESP_LOGI(TAG, "tank %s | RO pump %s, ran %lu s | tap pump %s | 5Vin %.2f V",
             app_tank_name(s.tank), s.ro_pump_on ? "ON" : "off", (unsigned long)s.pump_seconds,
             s.tap_pump_on ? "ON" : "off", s.usb_volts);
    char clock[32] = "not set";
    time_t t = time(NULL);
    struct tm utc;
    if (t > 1700000000 && gmtime_r(&t, &utc) != NULL) {
        strftime(clock, sizeof(clock), "%Y-%m-%d %H:%M:%S UTC", &utc);
    }
    ESP_LOGI(TAG, "WiFi %s | MQTT %s | clock %s", net_name(s.net), s.online ? "online" : "offline", clock);
    ESP_LOGI(TAG, "OTA: %s", s.ota);
}

static void console_task(void *arg)
{
    debug_sm_t sm;
    line_t line = {0};
    int64_t last_status = 0;

    debug_sm_restore(&sm, storage_get_flag(STORAGE_FLAG_ATTACK), storage_get_flag(STORAGE_FLAG_WRONG_CNT));
    app_state_set_debug(sm.state);

    while (true) {
        char buf[32];
        int n = uart_read_bytes(CONSOLE, buf, sizeof(buf), pdMS_TO_TICKS(50));
        for (int i = 0; i < n; i++) {
            handle_char(&sm, &line, buf[i]);
        }
        memset(buf, 0, sizeof(buf));

        app_event_t ev;
        while (xQueueReceive(s_events, &ev, 0) == pdTRUE) {
            if (ev == APP_EV_USB_ON) {
                line_reset(&line);
                apply(&sm, DBG_USB_ON);
                prompt();
            } else if (ev == APP_EV_USB_OFF) {
                line_reset(&line);
                apply(&sm, DBG_USB_OFF);
            } else if (event_text(ev) != NULL) {
                ESP_LOGI(TAG, "%s", event_text(ev));
            }
        }

        int64_t now = esp_timer_get_time();
        if (sm.state == DEBUG_UNLOCKED && now - last_status >= 1000000) {
            last_status = now;
            print_status();
        }
    }
}

esp_err_t debug_lock_start(const char *password)
{
    s_password = password;
    s_events = xQueueCreate(32, sizeof(app_event_t));
    if (s_events == NULL) {
        return ESP_ERR_NO_MEM;
    }
    const uart_config_t cfg = {
        .baud_rate = 115200,
        .data_bits = UART_DATA_8_BITS,
        .parity = UART_PARITY_DISABLE,
        .stop_bits = UART_STOP_BITS_1,
        .flow_ctrl = UART_HW_FLOWCTRL_DISABLE,
        .source_clk = UART_SCLK_DEFAULT,
    };
    esp_err_t err;
    if ((err = uart_driver_install(CONSOLE, 256, 1024, 0, NULL, 0)) != ESP_OK ||
        (err = uart_param_config(CONSOLE, &cfg)) != ESP_OK ||
        (err = uart_set_pin(CONSOLE, PIN_CONSOLE_TX, PIN_CONSOLE_RX, UART_PIN_NO_CHANGE,
                            UART_PIN_NO_CHANGE)) != ESP_OK) {
        return err;
    }
    app_event_listen(on_event);
    return xTaskCreate(console_task, "debug_console", 5120, NULL, 4, NULL) == pdPASS ? ESP_OK : ESP_ERR_NO_MEM;
}
