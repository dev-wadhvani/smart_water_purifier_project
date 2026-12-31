#include "control_logic.h"

bool debounce_update(debounce_t *d, bool raw, int64_t now, int64_t hold_us)
{
    if (!d->started || raw != d->raw) {
        d->started = true;
        d->raw = raw;
        d->since = now;
    }
    if (d->valid && raw == d->level) {
        return false;
    }
    if (now - d->since < hold_us) {
        return false;
    }
    d->valid = true;
    d->level = raw;
    return true;
}

bool tap_update(tap_t *t, bool tapped, bool allowed, int64_t now)
{
    if (!allowed) {
        t->phase = TAP_IDLE;
        return false;
    }
    switch (t->phase) {
    case TAP_IDLE:
        if (tapped) {
            t->phase = TAP_WAITING;
            t->at = now;
        }
        break;
    case TAP_WAITING:
        if (tapped && now - t->at <= TAP_GAP_US) {
            t->phase = TAP_RUNNING;
            t->at = now + TAP_RUN_MANY_US;
        } else if (now - t->at > TAP_GAP_US) {
            t->phase = TAP_RUNNING;
            t->at = now + TAP_RUN_ONE_US;
        }
        break;
    case TAP_RUNNING:          // taps are ignored here
        if (now >= t->at) {
            t->phase = TAP_IDLE;
        }
        break;
    }
    return t->phase == TAP_RUNNING;
}

button_event_t button_update(button_t *b, bool pressed, int64_t now)
{
    if (!pressed) {
        bool cancel = b->warned && !b->fired;
        b->armed = true;
        b->down = b->warned = b->fired = false;
        return cancel ? BUTTON_EV_CANCEL : BUTTON_EV_NONE;
    }
    if (!b->armed) {
        return BUTTON_EV_NONE;
    }
    if (!b->down) {
        b->down = true;
        b->since = now;
    }
    int64_t held = now - b->since;
    if (held >= BUTTON_DELETE_US && !b->fired) {
        b->fired = true;
        return BUTTON_EV_DELETE;
    }
    if (held >= BUTTON_WARN_US && !b->warned) {
        b->warned = true;
        return BUTTON_EV_WARN;
    }
    return BUTTON_EV_NONE;
}
