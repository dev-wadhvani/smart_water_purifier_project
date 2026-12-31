#include "app_state.h"

#include <assert.h>
#include <stdatomic.h>
#include <string.h>

#include "freertos/FreeRTOS.h"

#define MAX_LISTENERS 6

static portMUX_TYPE s_mux = portMUX_INITIALIZER_UNLOCKED;
static app_state_t s_state = {.filter_pct = 100.0f, .ota = "not checked yet"};
static app_event_cb_t s_listeners[MAX_LISTENERS];
static atomic_int s_listener_count;

#define SET(code)                    \
    do {                             \
        portENTER_CRITICAL(&s_mux);  \
        code;                        \
        portEXIT_CRITICAL(&s_mux);   \
    } while (0)

void app_state_get(app_state_t *out) { SET(*out = s_state); }

void app_state_set_tank(tank_state_t tank) { SET(s_state.tank = tank); }

void app_state_set_pumps(bool ro_on, bool tap_on, uint64_t pump_seconds)
{
    SET(s_state.ro_pump_on = ro_on; s_state.tap_pump_on = tap_on; s_state.pump_seconds = pump_seconds);
}

void app_state_set_button(button_state_t button) { SET(s_state.button = button); }

void app_state_set_water(float flow_lpm, double total_litres, double filter_used_l, float filter_pct)
{
    SET(s_state.flow_lpm = flow_lpm; s_state.total_litres = total_litres;
        s_state.filter_used_l = filter_used_l; s_state.filter_pct = filter_pct);
}

void app_state_set_tds(float ppm, int mv, int up_mv, int down_mv, bool connected)
{
    SET(s_state.tds_ppm = ppm; s_state.tds_mv = mv; s_state.tds_up_mv = up_mv;
        s_state.tds_down_mv = down_mv; s_state.tds_connected = connected);
}

void app_state_set_usb(float volts, bool present)
{
    SET(s_state.usb_volts = volts; s_state.usb_present = present);
}

void app_state_set_debug(debug_state_t debug) { SET(s_state.debug = debug); }
void app_state_set_net(net_state_t net) { SET(s_state.net = net); }
void app_state_set_online(bool online) { SET(s_state.online = online); }

void app_state_set_ota(const char *text)
{
    char copy[sizeof(s_state.ota)] = {0};
    strncpy(copy, text, sizeof(copy) - 1);
    SET(memcpy(s_state.ota, copy, sizeof(copy)));
}

void app_event_listen(app_event_cb_t cb)
{
    int i = atomic_load(&s_listener_count);   // only called from app_main, one at a time
    assert(i < MAX_LISTENERS);
    s_listeners[i] = cb;
    atomic_store(&s_listener_count, i + 1);
}

void app_event_post(app_event_t ev)
{
    int n = atomic_load(&s_listener_count);
    for (int i = 0; i < n; i++) {
        s_listeners[i](ev);
    }
}

const char *app_tank_name(tank_state_t t)
{
    return t == TANK_EMPTY ? "Empty" : t == TANK_FULL ? "Full" : "Unknown";
}

const char *app_debug_name(debug_state_t d)
{
    switch (d) {
    case DEBUG_SNIFF:    return "SniffAlert!!";
    case DEBUG_UNLOCKED: return "UnLocked";
    case DEBUG_ATTACK:   return "AttackAlert!!";
    default:             return "Locked";
    }
}
