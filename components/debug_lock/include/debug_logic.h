// Debug lock state machine and password line editor, without hardware.
#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "app_state.h"

#define DEBUG_MAX_WRONG 5
#define DEBUG_MAX_CHARS 32

typedef enum { DBG_USB_ON, DBG_USB_OFF, DBG_PASSWORD_OK, DBG_PASSWORD_WRONG } debug_input_t;

typedef struct {
    debug_state_t state;
    uint8_t wrong;
} debug_sm_t;

// After a restart: AttackAlert and the wrong count survive, UnLocked does not.
void debug_sm_restore(debug_sm_t *sm, bool attack, uint8_t wrong);
bool debug_sm_step(debug_sm_t *sm, debug_input_t in);      // true when the state changed
bool debug_sm_wants_password(const debug_sm_t *sm);

typedef enum { LINE_NONE, LINE_ECHO, LINE_ERASE, LINE_DONE } line_result_t;
typedef struct {
    char text[DEBUG_MAX_CHARS + 1];
    size_t len;
    bool too_long;
} line_t;

// LINE_DONE means a non-empty line is ready. Call line_reset() after using it.
line_result_t line_feed(line_t *l, char c);
void line_reset(line_t *l);
bool line_matches(const line_t *l, const char *password);
