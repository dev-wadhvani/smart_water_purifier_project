// Notices a link that looks connected but on which the server has stopped answering.
// Plain logic, no hardware and no clock of its own.
#pragma once

#include <stdbool.h>
#include <stdint.h>

#define LINK_WATCH_TIMEOUTS   3                    // requests in a row without any reply
#define LINK_WATCH_GAP_US     (60 * 1000000LL)     // between two forced reconnects, doubles up to 8 times this

typedef struct {
    int timeouts;            // since the last reply
    int reconnects;          // since the last reply
    int64_t not_before;
} link_watch_t;

void link_watch_reply(link_watch_t *w);
void link_watch_timeout(link_watch_t *w);
void link_watch_new_link(link_watch_t *w);
bool link_watch_should_reconnect(link_watch_t *w, int64_t now);     // true once per stall
