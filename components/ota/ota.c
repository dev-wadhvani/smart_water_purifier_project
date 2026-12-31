#include "ota.h"

#include <stdio.h>
#include <string.h>

#include "app_state.h"
#include "cloud.h"
#include "control.h"
#include "esp_app_desc.h"
#include "esp_crt_bundle.h"
#include "esp_http_client.h"
#include "esp_https_ota.h"
#include "esp_log.h"
#include "esp_ota_ops.h"
#include "esp_system.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "sdkconfig.h"
#include "sensors.h"
#include "storage.h"

static const char *TAG = "ota";

#define SEC                 1000000LL
#define VERIFY_LIMIT_US     (5 * 60 * SEC)
#define DOWNLOAD_LIMIT_US   (10 * 60 * SEC)
#define LINK_LIFETIME_US    (50 * 60 * SEC)     // the download link lasts an hour
#define CHECK_INTERVAL_US   (CONFIG_RO_OTA_CHECK_MINUTES * 60 * SEC)
#define RETRY_INTERVAL_US   (60 * SEC)
#define MAX_REJECTS         5

static void sleep_s(int s) { vTaskDelay(pdMS_TO_TICKS(s * 1000)); }

static bool is_online(void)
{
    app_state_t s;
    app_state_get(&s);
    return s.online;
}

static bool pumps_off(void)
{
    app_state_t s;
    app_state_get(&s);
    return !s.ro_pump_on && !s.tap_pump_on;
}

static const char *running_version(void) { return esp_app_get_description()->version; }

// Keeps trying until the server has answered. Gives up only if it refuses again and again,
// for example because the deployment was deleted.
static void report_until_confirmed(const uint8_t id[16], cloud_ota_status_t status)
{
    int rejects = 0;
    while (rejects < MAX_REJECTS) {
        if (is_online()) {
            esp_err_t err = cloud_ota_report(id, status);
            if (err == ESP_OK) {
                return;
            }
            if (err == ESP_ERR_INVALID_RESPONSE) {
                rejects++;
            }
        }
        sleep_s(5);
    }
    ESP_LOGE(TAG, "server keeps refusing OTA status %d", status);
}

// ---------------------------------------------------------------- after a restart

static void verify_running_image(void)
{
    esp_ota_img_states_t state;
    if (esp_ota_get_state_partition(esp_ota_get_running_partition(), &state) != ESP_OK ||
        state != ESP_OTA_IMG_PENDING_VERIFY) {
        return;
    }
    ESP_LOGW(TAG, "new firmware %s, checking it", running_version());
    while (esp_timer_get_time() < VERIFY_LIMIT_US) {
        if (control_is_alive() && sensors_ok() && is_online() && cloud_heartbeat_confirmed()) {
            esp_err_t err = esp_ota_mark_app_valid_cancel_rollback();
            if (err == ESP_OK) {
                ESP_LOGI(TAG, "firmware %s is good", running_version());
                return;
            }
            ESP_LOGE(TAG, "mark valid: %s", esp_err_to_name(err));
        }
        sleep_s(1);
    }
    ESP_LOGE(TAG, "not good within 5 minutes, rolling back");
    sensors_save_counters();
    esp_err_t err = esp_ota_mark_app_invalid_rollback_and_reboot();     // returns only on failure
    ESP_LOGE(TAG, "rollback failed: %s", esp_err_to_name(err));
}

static void report_previous_install(void)
{
    storage_ota_rec_t rec;
    if (!storage_get_ota_rec(&rec)) {
        return;
    }
    if (strcmp(rec.version, running_version()) == 0) {
        report_until_confirmed(rec.deployment_id, CLOUD_OTA_SUCCESS);
        cloud_log(false, "OTA success %s", rec.version);
    } else {
        report_until_confirmed(rec.deployment_id, CLOUD_OTA_FAILURE);
        if (rec.installed) {
            cloud_log(true, "OTA rolled back to %s", running_version());
        } else {
            cloud_log(true, "OTA failed: interrupted while downloading %s", rec.version);
        }
    }
    storage_clear_ota_rec();
}

// ---------------------------------------------------------------- install

static esp_err_t download(const cloud_deployment_t *dep, char *reason, size_t reason_size)
{
    const esp_http_client_config_t http = {
        .url = dep->url,
        .crt_bundle_attach = esp_crt_bundle_attach,
        .buffer_size = 4096,
        .buffer_size_tx = 2048,        // the signed URL is long
        .timeout_ms = 15000,
        .keep_alive_enable = true,
    };
    const esp_https_ota_config_t cfg = {.http_config = &http};
    int64_t deadline = esp_timer_get_time() + DOWNLOAD_LIMIT_US;

    esp_https_ota_handle_t handle = NULL;
    esp_err_t err = esp_https_ota_begin(&cfg, &handle);
    if (err != ESP_OK) {
        snprintf(reason, reason_size, "connect, %s", esp_err_to_name(err));
        return err;
    }
    esp_app_desc_t desc;
    err = esp_https_ota_get_img_desc(handle, &desc);
    if (err != ESP_OK) {
        snprintf(reason, reason_size, "not a firmware image, %s", esp_err_to_name(err));
        goto abort;
    }
    // After the restart the version decides between success and rollback, so it has to match.
    if (strncmp(desc.version, dep->version, sizeof(desc.version)) != 0) {
        snprintf(reason, reason_size, "image is %.31s but the asset says %s", desc.version, dep->version);
        err = ESP_ERR_INVALID_VERSION;
        goto abort;
    }
    if (strncmp(desc.project_name, esp_app_get_description()->project_name, sizeof(desc.project_name)) != 0) {
        snprintf(reason, reason_size, "image is for another project");
        err = ESP_ERR_INVALID_ARG;
        goto abort;
    }
    while ((err = esp_https_ota_perform(handle)) == ESP_ERR_HTTPS_OTA_IN_PROGRESS) {
        if (esp_timer_get_time() > deadline) {
            snprintf(reason, reason_size, "download took over 10 minutes");
            err = ESP_ERR_TIMEOUT;
            goto abort;
        }
    }
    if (err == ESP_OK && !esp_https_ota_is_complete_data_received(handle)) {
        err = ESP_ERR_INVALID_SIZE;
    }
    if (err != ESP_OK) {
        snprintf(reason, reason_size, "download, %s", esp_err_to_name(err));
        goto abort;
    }
    err = esp_https_ota_finish(handle);       // checks the image and selects it for the next boot
    if (err != ESP_OK) {
        snprintf(reason, reason_size, "image check, %s", esp_err_to_name(err));
    }
    return err;

abort:
    esp_https_ota_abort(handle);
    return err;
}

static bool report_start(const uint8_t id[16])
{
    for (int i = 0; i < 5; i++) {
        if (cloud_ota_report(id, CLOUD_OTA_START) == ESP_OK) {
            return true;
        }
        sleep_s(2);
    }
    return false;
}

// Called with the OTA lock held. Restarts the device on success.
static void install(const cloud_deployment_t *dep)
{
    char reason[96] = "start was not confirmed by the server";
    storage_ota_rec_t rec = {0};
    memcpy(rec.deployment_id, dep->deployment_id, sizeof(rec.deployment_id));
    strncpy(rec.version, dep->version, sizeof(rec.version) - 1);

    if (storage_set_ota_rec(&rec) != ESP_OK) {
        control_release_ota_lock();           // nothing reported yet, so it is offered again
        return;
    }
    if (report_start(dep->deployment_id)) {
        cloud_log(false, "OTA started %s", dep->version);
        cloud_pause_telemetry(true);
        if (download(dep, reason, sizeof(reason)) == ESP_OK) {
            rec.installed = 1;
            storage_set_ota_rec(&rec);
            sensors_save_counters();
            ESP_LOGW(TAG, "installed %s, restarting", dep->version);
            sleep_s(1);
            esp_restart();
        }
    }
    // Pumps first, the report can take a while when offline.
    cloud_pause_telemetry(false);
    control_release_ota_lock();
    ESP_LOGE(TAG, "failed: %s", reason);
    cloud_log(true, "OTA failed: %s", reason);
    report_until_confirmed(dep->deployment_id, CLOUD_OTA_FAILURE);
    storage_clear_ota_rec();
}

// Returns false when the check itself failed and should be repeated soon.
static bool check(void)
{
    cloud_deployment_t dep;
    while (true) {
        if (cloud_ota_next(&dep) != ESP_OK) {
            return false;
        }
        if (!dep.available) {
            return true;
        }
        if (strcmp(dep.version, running_version()) == 0) {
            ESP_LOGI(TAG, "%s is already running, skipped", dep.version);
            report_until_confirmed(dep.deployment_id, CLOUD_OTA_SKIPPED);
            return true;
        }
        // Wait for both pumps without reporting anything. Anedya keeps offering the deployment.
        ESP_LOGI(TAG, "%s is available, waiting for both pumps to be off", dep.version);
        int64_t asked = esp_timer_get_time();
        while (esp_timer_get_time() - asked < LINK_LIFETIME_US) {
            if (is_online() && pumps_off() && control_try_ota_lock()) {
                install(&dep);
                return true;
            }
            sleep_s(1);
        }
        // The link is about to expire: ask again for a fresh one.
    }
}

static void ota_task(void *arg)
{
    verify_running_image();
    report_previous_install();
    while (true) {
        while (!is_online()) {
            sleep_s(1);
        }
        bool done = check();
        vTaskDelay(pdMS_TO_TICKS((done ? CHECK_INTERVAL_US : RETRY_INTERVAL_US) / 1000));
    }
}

esp_err_t ota_start(void)
{
    return xTaskCreate(ota_task, "ota", 8192, NULL, 3, NULL) == pdPASS ? ESP_OK : ESP_ERR_NO_MEM;
}
