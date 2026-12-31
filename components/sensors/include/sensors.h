// TDS, 5Vin voltage (USB detection), flow, water total, filter life and the 5 s NVS save.
#pragma once

#include <stdbool.h>

#include "esp_err.h"
#include "storage.h"

esp_err_t sensors_start(const ro_counters_t *saved);
bool sensors_ok(void);                   // ADC and pulse counter delivered data recently
esp_err_t sensors_save_counters(void);   // call before every planned restart
