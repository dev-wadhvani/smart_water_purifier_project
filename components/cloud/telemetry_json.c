#include "telemetry_json.h"

#include <inttypes.h>
#include <stdio.h>

static const char *const NAMES[TELEMETRY_VARS] = {
    "tds", "flowrate", "waterconsumption", "pumpruntime", "filterhealth",
};

int telemetry_json(char *buf, size_t size, int req_id, const telemetry_sample_t *samples, int count)
{
    int len = snprintf(buf, size, "{\"reqId\":\"%d\",\"data\":[", req_id);
    for (int i = 0; i < count * TELEMETRY_VARS; i++) {
        if (len < 0 || (size_t)len >= size) {
            return -1;
        }
        const telemetry_sample_t *s = &samples[i / TELEMETRY_VARS];
        int var = i % TELEMETRY_VARS;
        len += snprintf(buf + len, size - len, "%s{\"variable\":\"%s\",\"value\":%.4f,\"timestamp\":%" PRIu64 "}",
                        i ? "," : "", NAMES[var], s->values[var], s->ts_ms);
    }
    if (len < 0 || (size_t)len >= size) {
        return -1;
    }
    len += snprintf(buf + len, size - len, "]}");
    return (size_t)len < size ? len : -1;
}
