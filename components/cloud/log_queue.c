#include "log_queue.h"

#include <string.h>

static void remove_at(log_queue_t *q, int i)
{
    memmove(&q->items[i], &q->items[i + 1], (q->count - i - 1) * sizeof(q->items[0]));
    q->count--;
}

void log_queue_push(log_queue_t *q, const char *text, int64_t at_us, bool alert, int8_t flag)
{
    if (q->count == LOG_QUEUE_SIZE) {
        int victim = 0;
        for (int i = 0; i < q->count; i++) {
            if (!q->items[i].alert) {
                victim = i;
                break;
            }
        }
        remove_at(q, victim);
    }
    log_item_t *it = &q->items[q->count++];
    it->id = ++q->next_id;
    it->at_us = at_us;
    it->alert = alert;
    it->flag = flag;
    strncpy(it->text, text, LOG_TEXT_MAX - 1);
    it->text[LOG_TEXT_MAX - 1] = '\0';
}

bool log_queue_front(const log_queue_t *q, log_item_t *out)
{
    if (q->count == 0) {
        return false;
    }
    *out = q->items[0];
    return true;
}

void log_queue_remove(log_queue_t *q, uint32_t id)
{
    for (int i = 0; i < q->count; i++) {
        if (q->items[i].id == id) {
            remove_at(q, i);
            return;
        }
    }
}
