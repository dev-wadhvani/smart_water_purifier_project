// Everything the device keeps in NVS (namespace "ro"). Calls block on flash: never use from control.
#pragma once

#include <stdbool.h>
#include <stdint.h>

#include "esp_err.h"

typedef struct {
    uint64_t pump_seconds;
    double total_litres;
    double filter_used_l;
} ro_counters_t;

typedef enum {
    STORAGE_FLAG_ATTACK,      // "atk"
    STORAGE_FLAG_WRONG_CNT,   // "wrong_cnt"
    STORAGE_FLAG_PROV_LOG,    // "prov_log"
    STORAGE_FLAG_DEL_LOG,     // "del_log"
} storage_flag_t;

typedef struct {
    uint8_t deployment_id[16];
    char version[32];         // version inside the image, or of the asset while downloading
    uint8_t installed;        // 0 = downloading, else the partition subtype the image was written to
                              // (1 = written by firmware up to 1.0.0, which only knew the version)
} storage_ota_rec_t;

esp_err_t storage_init(void);

esp_err_t storage_load_counters(ro_counters_t *out);      // zeros when nothing is saved
esp_err_t storage_save_counters(const ro_counters_t *in);

uint8_t storage_get_flag(storage_flag_t flag);            // 0 when not set
esp_err_t storage_set_flag(storage_flag_t flag, uint8_t value);

bool storage_get_ota_rec(storage_ota_rec_t *out);
esp_err_t storage_set_ota_rec(const storage_ota_rec_t *rec);
esp_err_t storage_clear_ota_rec(void);

// The last deployment that was started, kept so that the same one is never installed twice.
bool storage_is_last_deployment(const uint8_t id[16]);
esp_err_t storage_set_last_deployment(const uint8_t id[16]);
