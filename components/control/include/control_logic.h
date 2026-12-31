// Decision logic with the time passed in, so it can be tested without hardware.
#pragma once

#include <stdbool.h>
#include <stdint.h>

// ---- Debounce: a level counts once it has been stable for hold_us ----
typedef struct {
    bool valid;        // a stable level is known
    bool level;        // last stable level
    bool started;
    bool raw;
    int64_t since;
} debounce_t;

// Returns true when the stable level becomes known or changes.
bool debounce_update(debounce_t *d, bool raw, int64_t now, int64_t hold_us);

// ---- Tap pump: 1 tap = 2 s, 2 or more taps = 4 s ----
#define TAP_GAP_US       1000000LL
#define TAP_RUN_ONE_US   2000000LL
#define TAP_RUN_MANY_US  4000000LL

typedef enum { TAP_IDLE, TAP_WAITING, TAP_RUNNING } tap_phase_t;
typedef struct {
    tap_phase_t phase;
    int64_t at;        // WAITING: first tap time. RUNNING: end time
} tap_t;

// Returns true while the pump should run. allowed = false cancels everything (OTA lock).
bool tap_update(tap_t *t, bool tapped, bool allowed, int64_t now);

// ---- BOOT button: warn at 5 s, delete at 10 s ----
#define BUTTON_WARN_US    5000000LL
#define BUTTON_DELETE_US  10000000LL

typedef enum { BUTTON_EV_NONE, BUTTON_EV_WARN, BUTTON_EV_CANCEL, BUTTON_EV_DELETE } button_event_t;
typedef struct {
    bool armed;        // seen released once since boot
    bool down;
    bool warned;
    bool fired;
    int64_t since;
} button_t;

button_event_t button_update(button_t *b, bool pressed, int64_t now);
