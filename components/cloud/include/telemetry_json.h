// Builds one submitdata message holding several samples. No SDK or hardware use, so it can be tested.
#pragma once

#include <stddef.h>
#include <stdint.h>

#define TELEMETRY_VARS 5

typedef struct {
    uint64_t ts_ms;                      // 0 = the server uses its own time
    double values[TELEMETRY_VARS];       // tds, flowrate, waterconsumption, pumpruntime, filterhealth
} telemetry_sample_t;

// Returns the length, or -1 if it did not fit.
int telemetry_json(char *buf, size_t size, int req_id, const telemetry_sample_t *samples, int count);
