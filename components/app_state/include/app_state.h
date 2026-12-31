// Shared state snapshot and events. Every function is short, non-blocking and safe from any task.
#pragma once

#include <stdbool.h>
#include <stdint.h>

typedef enum { TANK_UNKNOWN, TANK_EMPTY, TANK_FULL } tank_state_t;
typedef enum { DEBUG_LOCKED, DEBUG_SNIFF, DEBUG_UNLOCKED, DEBUG_ATTACK } debug_state_t;
typedef enum { BUTTON_IDLE, BUTTON_WARNING, BUTTON_DELETED } button_state_t;
typedef enum {
    NET_CONNECTING,       // station mode, no IP yet
    NET_UNPROVISIONED,    // hotspot open, nobody joined
    NET_PROVISIONING,     // phone joined the hotspot
    NET_PROV_SUCCESS,     // done, about to restart
    NET_CONNECTED,        // station has an IP
} net_state_t;

typedef struct {
    float tds_ppm;        // 0 when no sensor is connected
    int tds_mv;           // real pin voltage, also when no sensor is seen
    int tds_up_mv;        // pin voltage with the pull-up on, then with the pull-down on
    int tds_down_mv;
    bool tds_connected;
    float flow_lpm;
    float usb_volts;
    float filter_pct;
    double total_litres;
    double filter_used_l;
    uint64_t pump_seconds;
    tank_state_t tank;
    debug_state_t debug;
    button_state_t button;
    net_state_t net;
    bool ro_pump_on;
    bool tap_pump_on;
    bool usb_present;
    bool online;          // connected to Anedya over MQTT
    char ota[80];         // what the updater is doing, or how the last update ended
} app_state_t;

typedef enum {
    APP_EV_TANK_EMPTY,
    APP_EV_TANK_FULL,
    APP_EV_USB_ON,
    APP_EV_USB_OFF,
    APP_EV_DEBUG_SNIFF,
    APP_EV_DEBUG_ATTACK,
    APP_EV_DEBUG_UNLOCKED,
    APP_EV_DEBUG_LOCKED,
    APP_EV_FILTER_WRAPPED,
    APP_EV_TAP_PUMP_ON,
    APP_EV_TAP_PUMP_OFF,
    APP_EV_WIFI_RESET,    // BOOT button held for 10 s
    APP_EV_NET_READY,     // IP address, and time synced or given up on
} app_event_t;

void app_state_get(app_state_t *out);

void app_state_set_tank(tank_state_t tank);
void app_state_set_pumps(bool ro_on, bool tap_on, uint64_t pump_seconds);
void app_state_set_button(button_state_t button);
void app_state_set_water(float flow_lpm, double total_litres, double filter_used_l, float filter_pct);
void app_state_set_tds(float ppm, int mv, int up_mv, int down_mv, bool connected);
void app_state_set_usb(float volts, bool present);
void app_state_set_debug(debug_state_t debug);
void app_state_set_net(net_state_t net);
void app_state_set_online(bool online);
void app_state_set_ota(const char *text);

// Listeners run in the task that posts the event, sometimes the control task, so they must
// never block, log, or touch NVS. Register before the first event is posted.
typedef void (*app_event_cb_t)(app_event_t ev);
void app_event_listen(app_event_cb_t cb);
void app_event_post(app_event_t ev);

const char *app_tank_name(tank_state_t t);     // exact cloud strings
const char *app_debug_name(debug_state_t d);   // exact cloud strings
