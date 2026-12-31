// Pumps, float switch, touch sensor, BOOT button and the OTA lock.
// Depends on nothing in net, cloud or ota: it raises events and others listen.
#pragma once

#include <stdbool.h>
#include <stdint.h>

#include "esp_err.h"

void control_pumps_off(void);                       // first call in app_main
esp_err_t control_start(uint64_t pump_seconds);     // saved lifetime total
bool control_is_alive(void);                        // the task ran within the last second

// Granted only when both pumps are off. While held, both pumps stay off.
bool control_try_ota_lock(void);
void control_release_ota_lock(void);
