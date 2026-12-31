#include "storage.h"

#include <math.h>
#include <string.h>

#include "esp_log.h"
#include "nvs.h"
#include "nvs_flash.h"

static const char *TAG = "storage";

#define NS           "ro"
#define KEY_COUNTERS "counters"
#define KEY_OTA      "ota_rec"
#define KEY_OTA_LAST "ota_last"

// Only ever append fields here and raise the version. A rollback can make old firmware read a
// newer blob and the other way round, so both sides just use the part they know.
typedef struct {
    uint32_t version;
    uint32_t reserved;
    uint64_t pump_seconds;
    double total_litres;
    double filter_used_l;
} counters_blob_t;

#define COUNTERS_VERSION   1
#define COUNTERS_V1_SIZE   32
#define COUNTERS_MAX_SIZE  256
_Static_assert(sizeof(counters_blob_t) == COUNTERS_V1_SIZE, "v1 layout must not change");

static const char *const FLAG_KEYS[] = {
    [STORAGE_FLAG_ATTACK] = "atk",
    [STORAGE_FLAG_WRONG_CNT] = "wrong_cnt",
    [STORAGE_FLAG_PROV_LOG] = "prov_log",
    [STORAGE_FLAG_DEL_LOG] = "del_log",
};

static nvs_handle_t s_nvs;
static bool s_ready;

esp_err_t storage_init(void)
{
    esp_err_t err = nvs_flash_init();
    if (err == ESP_ERR_NVS_NO_FREE_PAGES || err == ESP_ERR_NVS_NEW_VERSION_FOUND) {
        // The only full erase allowed anywhere in this firmware.
        err = nvs_flash_erase();
        if (err == ESP_OK) {
            err = nvs_flash_init();
        }
    }
    if (err == ESP_OK) {
        err = nvs_open(NS, NVS_READWRITE, &s_nvs);
    }
    s_ready = (err == ESP_OK);
    return err;
}

static double sane(double v) { return (isfinite(v) && v >= 0) ? v : 0; }

esp_err_t storage_load_counters(ro_counters_t *out)
{
    static union {
        uint8_t raw[COUNTERS_MAX_SIZE];
        counters_blob_t blob;
    } buf;

    memset(out, 0, sizeof(*out));
    if (!s_ready) {
        return ESP_ERR_INVALID_STATE;
    }
    size_t len = sizeof(buf);
    esp_err_t err = nvs_get_blob(s_nvs, KEY_COUNTERS, &buf, &len);
    if (err == ESP_ERR_NVS_NOT_FOUND) {
        return ESP_OK;
    }
    if (err != ESP_OK) {
        return err;
    }
    if (len < COUNTERS_V1_SIZE) {
        return ESP_ERR_INVALID_SIZE;
    }
    out->pump_seconds = buf.blob.pump_seconds;
    out->total_litres = sane(buf.blob.total_litres);
    out->filter_used_l = sane(buf.blob.filter_used_l);
    return ESP_OK;
}

static esp_err_t commit(esp_err_t err, const char *key)
{
    if (err == ESP_OK) {
        err = nvs_commit(s_nvs);
    }
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "saving %s failed: %s", key, esp_err_to_name(err));
    }
    return err;
}

esp_err_t storage_save_counters(const ro_counters_t *in)
{
    if (!s_ready) {
        return ESP_ERR_INVALID_STATE;
    }
    const counters_blob_t blob = {
        .version = COUNTERS_VERSION,
        .pump_seconds = in->pump_seconds,
        .total_litres = in->total_litres,
        .filter_used_l = in->filter_used_l,
    };
    return commit(nvs_set_blob(s_nvs, KEY_COUNTERS, &blob, sizeof(blob)), KEY_COUNTERS);
}

uint8_t storage_get_flag(storage_flag_t flag)
{
    uint8_t v = 0;
    if (!s_ready || nvs_get_u8(s_nvs, FLAG_KEYS[flag], &v) != ESP_OK) {
        return 0;
    }
    return v;
}

esp_err_t storage_set_flag(storage_flag_t flag, uint8_t value)
{
    if (!s_ready) {
        return ESP_ERR_INVALID_STATE;
    }
    return commit(nvs_set_u8(s_nvs, FLAG_KEYS[flag], value), FLAG_KEYS[flag]);
}

bool storage_get_ota_rec(storage_ota_rec_t *out)
{
    size_t len = sizeof(*out);
    if (!s_ready || nvs_get_blob(s_nvs, KEY_OTA, out, &len) != ESP_OK || len != sizeof(*out)) {
        return false;
    }
    out->version[sizeof(out->version) - 1] = '\0';
    return true;
}

esp_err_t storage_set_ota_rec(const storage_ota_rec_t *rec)
{
    if (!s_ready) {
        return ESP_ERR_INVALID_STATE;
    }
    return commit(nvs_set_blob(s_nvs, KEY_OTA, rec, sizeof(*rec)), KEY_OTA);
}

esp_err_t storage_clear_ota_rec(void)
{
    if (!s_ready) {
        return ESP_ERR_INVALID_STATE;
    }
    esp_err_t err = nvs_erase_key(s_nvs, KEY_OTA);
    return err == ESP_ERR_NVS_NOT_FOUND ? ESP_OK : commit(err, KEY_OTA);
}

bool storage_is_last_deployment(const uint8_t id[16])
{
    uint8_t last[16];
    size_t len = sizeof(last);
    return s_ready && nvs_get_blob(s_nvs, KEY_OTA_LAST, last, &len) == ESP_OK && len == sizeof(last) &&
           memcmp(last, id, sizeof(last)) == 0;
}

esp_err_t storage_set_last_deployment(const uint8_t id[16])
{
    if (!s_ready) {
        return ESP_ERR_INVALID_STATE;
    }
    return commit(nvs_set_blob(s_nvs, KEY_OTA_LAST, id, 16), KEY_OTA_LAST);
}
