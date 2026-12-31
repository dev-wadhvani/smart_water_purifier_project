#include "debug_logic.h"

#include <string.h>

void debug_sm_restore(debug_sm_t *sm, bool attack, uint8_t wrong)
{
    sm->state = attack ? DEBUG_ATTACK : DEBUG_LOCKED;
    sm->wrong = wrong;
}

bool debug_sm_wants_password(const debug_sm_t *sm)
{
    return sm->state == DEBUG_SNIFF || sm->state == DEBUG_ATTACK;
}

bool debug_sm_step(debug_sm_t *sm, debug_input_t in)
{
    debug_state_t before = sm->state;
    switch (in) {
    case DBG_USB_ON:
        if (sm->state == DEBUG_LOCKED) {
            sm->state = DEBUG_SNIFF;
        }
        break;
    case DBG_USB_OFF:
        if (sm->state != DEBUG_ATTACK) {
            sm->state = DEBUG_LOCKED;
        }
        break;
    case DBG_PASSWORD_OK:
        if (debug_sm_wants_password(sm)) {
            sm->state = DEBUG_UNLOCKED;
            sm->wrong = 0;
        }
        break;
    case DBG_PASSWORD_WRONG:
        if (sm->state == DEBUG_SNIFF) {
            if (sm->wrong < DEBUG_MAX_WRONG) {
                sm->wrong++;
            }
            if (sm->wrong >= DEBUG_MAX_WRONG) {
                sm->state = DEBUG_ATTACK;
            }
        }
        break;
    }
    return sm->state != before;
}

line_result_t line_feed(line_t *l, char c)
{
    if (c == '\r' || c == '\n') {     // the LF of a CRLF arrives as an empty line and is ignored
        return l->len > 0 ? LINE_DONE : LINE_NONE;
    }
    if (c == '\b' || c == 0x7f) {
        if (l->len == 0) {
            return LINE_NONE;
        }
        l->text[--l->len] = '\0';
        l->too_long = false;
        return LINE_ERASE;
    }
    if ((unsigned char)c < 0x20) {
        return LINE_NONE;
    }
    if (l->len >= DEBUG_MAX_CHARS) {
        l->too_long = true;           // a longer entry can never match
        return LINE_NONE;
    }
    l->text[l->len++] = c;
    l->text[l->len] = '\0';
    return LINE_ECHO;
}

void line_reset(line_t *l) { memset(l, 0, sizeof(*l)); }

bool line_matches(const line_t *l, const char *password)
{
    return !l->too_long && strcmp(l->text, password) == 0;
}
