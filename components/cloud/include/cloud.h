// Anedya Cloud. The only component that uses the Anedya SDK, and only from cloud_task,
// because the SDK is not thread-safe.
#pragma once

#include <stdbool.h>
#include <stdint.h>

#include "esp_err.h"

// Both strings must stay valid forever, the SDK keeps the pointer.
esp_err_t cloud_start(const char *connection_key, const char *device_id);

// Queues a cloud log. Any task, never blocks. Kept in RAM while offline.
void cloud_log(bool alert, const char *fmt, ...) __attribute__((format(printf, 2, 3)));

void cloud_pause_telemetry(bool pause);
bool cloud_heartbeat_confirmed(void);     // at least one since boot

typedef struct {
    bool available;
    uint8_t deployment_id[16];
    char version[32];
    const char *url;                      // valid until the next cloud_ota_next()
} cloud_deployment_t;

typedef enum { CLOUD_OTA_START, CLOUD_OTA_SUCCESS, CLOUD_OTA_FAILURE, CLOUD_OTA_SKIPPED } cloud_ota_status_t;

// For the ota task only. They wait for the reply, 25 s at most.
// ESP_ERR_INVALID_RESPONSE: the server said no. Any other error: no reply, try again later.
esp_err_t cloud_ota_next(cloud_deployment_t *out);
esp_err_t cloud_ota_report(const uint8_t deployment_id[16], cloud_ota_status_t status);
