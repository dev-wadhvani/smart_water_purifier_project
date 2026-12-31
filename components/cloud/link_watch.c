#include "link_watch.h"

void link_watch_reply(link_watch_t *w)
{
    w->timeouts = 0;
    w->reconnects = 0;
}

void link_watch_timeout(link_watch_t *w) { w->timeouts++; }

void link_watch_new_link(link_watch_t *w) { w->timeouts = 0; }

bool link_watch_should_reconnect(link_watch_t *w, int64_t now)
{
    if (w->timeouts < LINK_WATCH_TIMEOUTS || now < w->not_before) {
        return false;
    }
    w->timeouts = 0;
    w->not_before = now + (LINK_WATCH_GAP_US << (w->reconnects < 3 ? w->reconnects : 3));
    w->reconnects++;
    return true;
}
