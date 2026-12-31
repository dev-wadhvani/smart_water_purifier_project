// Sensor maths with no hardware access, so it can be tested on its own.
#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

// ---- TDS ----
int median_int(const int *samples, size_t n);      // n up to 32
float tds_from_mv(int median_mv, int k_x1000);     // ppm at 25 C, never negative
// Voltages read with the pin's pull-up and then its pull-down switched on. A sensor
// resists both to some extent. An unconnected pin follows them all the way.
bool tds_connected(int pulled_up_mv, int pulled_down_mv);

// ---- USB detection on 5Vin: on above 4.0 V, off below 3.5 V, stable for 300 ms ----
typedef struct {
    bool present;
    bool pending;          // the other state has been seen since `since`
    int64_t since;
} usb_detect_t;

bool usb_detect_update(usb_detect_t *u, float volts, int64_t now);   // true when it changes

// ---- Flow over a sliding 5 s window ----
#define FLOW_WINDOW 5
typedef struct {
    uint32_t pulses[FLOW_WINDOW];
    int64_t span_us[FLOW_WINDOW];
    int next;
} flow_window_t;

float flow_window_add(flow_window_t *w, uint32_t pulses, int64_t span_us, int pulses_per_litre);

// ---- Filter life ----
// Adds water, wraps at the capacity and keeps the remainder. Returns true when it wrapped.
bool filter_add(double *used_l, double add_l, double capacity_l);
float filter_percent(double used_l, double capacity_l);
