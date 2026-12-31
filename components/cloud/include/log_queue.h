// Cloud logs waiting to be sent. Not thread-safe by itself, cloud.c adds the lock.
#pragma once

#include <stdbool.h>
#include <stdint.h>

#define LOG_QUEUE_SIZE 20
#define LOG_TEXT_MAX   200       // including the terminator

typedef struct {
    uint32_t id;
    int64_t at_us;               // uptime when it happened
    int8_t flag;                 // storage flag to clear once delivered, or -1
    bool alert;
    char text[LOG_TEXT_MAX];
} log_item_t;

typedef struct {
    log_item_t items[LOG_QUEUE_SIZE];   // oldest first
    int count;
    uint32_t next_id;
} log_queue_t;

// When full, the oldest non-alert goes first. Alerts are dropped only if all are alerts.
void log_queue_push(log_queue_t *q, const char *text, int64_t at_us, bool alert, int8_t flag);
bool log_queue_front(const log_queue_t *q, log_item_t *out);
void log_queue_remove(log_queue_t *q, uint32_t id);       // no effect if it is gone already
