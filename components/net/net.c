#include "net.h"

#include <stdio.h>
#include <string.h>

#include "app_state.h"
#include "esp_check.h"
#include "esp_event.h"
#include "esp_log.h"
#include "esp_mac.h"
#include "esp_netif.h"
#include "esp_netif_sntp.h"
#include "esp_system.h"
#include "esp_timer.h"
#include "esp_wifi.h"
#include "freertos/FreeRTOS.h"
#include "freertos/queue.h"
#include "freertos/task.h"
#include "sdkconfig.h"
#include "sensors.h"
#include "storage.h"

#if CONFIG_RO_WIFI_SOFTAP
#include "network_provisioning/manager.h"
#include "network_provisioning/scheme_softap.h"
#else
_Static_assert(sizeof(CONFIG_RO_WIFI_SSID) > 1,
               "Bypass provisioning is selected but the Wi-Fi SSID is empty. "
               "Set it in menuconfig > Smart RO Configuration.");
#endif

static const char *TAG = "net";

#define SEC                1000000LL
#define BACKOFF_MAX_S      30
#define SNTP_WAIT_US       (15 * SEC)
#define PROV_END_WAIT_US   (35 * SEC)

typedef enum {
    MSG_STA_START, MSG_DISCONNECTED, MSG_GOT_IP, MSG_TIME_SYNCED,
    MSG_PHONE_JOINED, MSG_PHONE_LEFT, MSG_CRED_FAIL, MSG_CRED_SUCCESS, MSG_PROV_END,
    MSG_RESET,
} net_msg_t;

static QueueHandle_t s_queue;
static bool s_wifi_ready;

// Event handlers and the control task only post here. All work is done in net_task.
static void post(net_msg_t m)
{
    if (xQueueSend(s_queue, &m, 0) != pdTRUE) {
        ESP_LOGE(TAG, "queue full, lost message %d", m);
    }
}

static void on_app_event(app_event_t ev)
{
    if (ev == APP_EV_WIFI_RESET) {
        net_msg_t m = MSG_RESET;
        xQueueSendToFront(s_queue, &m, 0);     // called from control: no logging, no waiting
    }
}

static void on_wifi(void *arg, esp_event_base_t base, int32_t id, void *data)
{
    switch (id) {
    case WIFI_EVENT_STA_START:         post(MSG_STA_START); break;
    case WIFI_EVENT_STA_DISCONNECTED:
        ESP_LOGW(TAG, "WiFi disconnected, reason %d", ((wifi_event_sta_disconnected_t *)data)->reason);
        post(MSG_DISCONNECTED);
        break;
    case WIFI_EVENT_AP_STACONNECTED:   post(MSG_PHONE_JOINED); break;
    case WIFI_EVENT_AP_STADISCONNECTED: post(MSG_PHONE_LEFT); break;
    default: break;
    }
}

static void on_ip(void *arg, esp_event_base_t base, int32_t id, void *data) { post(MSG_GOT_IP); }

static void on_time_sync(struct timeval *tv) { post(MSG_TIME_SYNCED); }

#if CONFIG_RO_WIFI_SOFTAP
static void on_prov(void *arg, esp_event_base_t base, int32_t id, void *data)
{
    switch (id) {
    case NETWORK_PROV_WIFI_CRED_FAIL:    post(MSG_CRED_FAIL); break;
    case NETWORK_PROV_WIFI_CRED_SUCCESS: post(MSG_CRED_SUCCESS); break;
    case NETWORK_PROV_END:               post(MSG_PROV_END); break;
    default: break;
    }
}

static esp_err_t start_wifi(bool *provisioning)
{
    esp_netif_create_default_wifi_ap();
    ESP_RETURN_ON_ERROR(esp_event_handler_register(NETWORK_PROV_EVENT, ESP_EVENT_ANY_ID, on_prov, NULL),
                        TAG, "prov events");
    const network_prov_mgr_config_t cfg = {
        .scheme = network_prov_scheme_softap,
        .scheme_event_handler = NETWORK_PROV_EVENT_HANDLER_NONE,
        .app_event_handler = NETWORK_PROV_EVENT_HANDLER_NONE,
    };
    ESP_RETURN_ON_ERROR(network_prov_mgr_init(cfg), TAG, "prov manager");
    bool provisioned = false;
    ESP_RETURN_ON_ERROR(network_prov_mgr_is_wifi_provisioned(&provisioned), TAG, "prov state");

    if (provisioned) {
        network_prov_mgr_deinit();
        ESP_RETURN_ON_ERROR(esp_wifi_set_mode(WIFI_MODE_STA), TAG, "mode");
        return esp_wifi_start();
    }
    uint8_t mac[6];
    ESP_RETURN_ON_ERROR(esp_read_mac(mac, ESP_MAC_WIFI_STA), TAG, "mac");
    char name[16];
    snprintf(name, sizeof(name), "PROV_%02X%02X%02X", mac[3], mac[4], mac[5]);
    const network_prov_security1_params_t *pop = CONFIG_RO_PROV_POP;
    *provisioning = true;
    app_state_set_net(NET_UNPROVISIONED);
    return network_prov_mgr_start_provisioning(NETWORK_PROV_SECURITY_1, pop, name, NULL);
}
#else
static esp_err_t start_wifi(bool *provisioning)
{
    ESP_RETURN_ON_ERROR(esp_wifi_set_storage(WIFI_STORAGE_RAM), TAG, "storage");
    ESP_RETURN_ON_ERROR(esp_wifi_set_mode(WIFI_MODE_STA), TAG, "mode");
    wifi_config_t cfg = {0};
    strncpy((char *)cfg.sta.ssid, CONFIG_RO_WIFI_SSID, sizeof(cfg.sta.ssid));
    strncpy((char *)cfg.sta.password, CONFIG_RO_WIFI_PASSWORD, sizeof(cfg.sta.password));
    ESP_RETURN_ON_ERROR(esp_wifi_set_config(WIFI_IF_STA, &cfg), TAG, "config");
    return esp_wifi_start();
}
#endif

static esp_err_t net_init(bool *provisioning)
{
    ESP_RETURN_ON_ERROR(esp_netif_init(), TAG, "netif");
    ESP_RETURN_ON_ERROR(esp_event_loop_create_default(), TAG, "event loop");
    ESP_RETURN_ON_FALSE(esp_netif_create_default_wifi_sta(), ESP_FAIL, TAG, "sta netif");
    const wifi_init_config_t cfg = WIFI_INIT_CONFIG_DEFAULT();
    ESP_RETURN_ON_ERROR(esp_wifi_init(&cfg), TAG, "wifi init");
    s_wifi_ready = true;
    ESP_RETURN_ON_ERROR(esp_event_handler_register(WIFI_EVENT, ESP_EVENT_ANY_ID, on_wifi, NULL),
                        TAG, "wifi events");
    ESP_RETURN_ON_ERROR(esp_event_handler_register(IP_EVENT, IP_EVENT_STA_GOT_IP, on_ip, NULL),
                        TAG, "ip events");
    return start_wifi(provisioning);
}

static void restart_after(int ms)
{
    sensors_save_counters();
    vTaskDelay(pdMS_TO_TICKS(ms));
    sensors_save_counters();
    esp_restart();
}

static void delete_credentials(bool provisioning)
{
    esp_err_t err = s_wifi_ready ? esp_wifi_restore() : ESP_ERR_INVALID_STATE;
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "deleting WiFi credentials failed: %s", esp_err_to_name(err));
        app_state_set_button(BUTTON_IDLE);
        return;
    }
    if (!provisioning) {       // nothing was saved if the hotspot was still open
        storage_set_flag(STORAGE_FLAG_DEL_LOG, 1);
    }
    restart_after(1500);       // LED shows solid red meanwhile
}

static void finish_provisioning(void)
{
    app_state_set_net(NET_PROV_SUCCESS);
    restart_after(2000);
}

static void start_sntp(void)
{
    static bool started;
    if (started) {
        return;                // it keeps itself in sync from now on
    }
    esp_sntp_config_t cfg = ESP_NETIF_SNTP_DEFAULT_CONFIG("time.anedya.io");
    cfg.sync_cb = on_time_sync;
    esp_err_t err = esp_netif_sntp_init(&cfg);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "SNTP init: %s", esp_err_to_name(err));
        return;
    }
    started = true;
}

static void net_task(void *arg)
{
    bool provisioning = false, prov_done = false, ready_sent = false;
    int backoff_s = 1;
    int64_t reconnect_at = 0, sntp_deadline = 0, prov_deadline = 0;    // 0 = not waiting

    esp_err_t err = net_init(&provisioning);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "network start failed: %s. Pumps keep working.", esp_err_to_name(err));
    }

    while (true) {
        net_msg_t msg;
        bool got = xQueueReceive(s_queue, &msg, pdMS_TO_TICKS(100)) == pdTRUE;
        int64_t now = esp_timer_get_time();

        if (got) {
            switch (msg) {
            case MSG_RESET:
                delete_credentials(provisioning);
                break;
            case MSG_STA_START:
                if (!provisioning) {
                    esp_wifi_connect();
                }
                break;
            case MSG_DISCONNECTED:
                if (!provisioning) {      // the provisioning manager handles its own attempts
                    app_state_set_net(NET_CONNECTING);
                    reconnect_at = now + backoff_s * SEC;
                    backoff_s = backoff_s * 2 > BACKOFF_MAX_S ? BACKOFF_MAX_S : backoff_s * 2;
                }
                break;
            case MSG_GOT_IP:
                if (!provisioning) {
                    backoff_s = 1;
                    reconnect_at = 0;
                    app_state_set_net(NET_CONNECTED);
                    start_sntp();
                    if (!ready_sent && sntp_deadline == 0) {
                        sntp_deadline = now + SNTP_WAIT_US;
                    }
                }
                break;
            case MSG_TIME_SYNCED:
                if (sntp_deadline != 0) {
                    sntp_deadline = now;
                }
                break;
            case MSG_PHONE_JOINED:
                if (provisioning && !prov_done) {
                    app_state_set_net(NET_PROVISIONING);
                }
                break;
            case MSG_PHONE_LEFT:
                if (provisioning && !prov_done) {
                    app_state_set_net(NET_UNPROVISIONED);
                }
                break;
            case MSG_CRED_FAIL:
#if CONFIG_RO_WIFI_SOFTAP
                ESP_LOGW(TAG, "wrong WiFi password or network not found, the user can retry");
                err = network_prov_mgr_reset_wifi_sm_state_on_failure();
                if (err != ESP_OK) {
                    ESP_LOGE(TAG, "prov reset: %s", esp_err_to_name(err));
                }
#endif
                break;
            case MSG_CRED_SUCCESS:
                // Keep the hotspot up until END so the phone app can fetch the result.
                prov_done = true;
                prov_deadline = now + PROV_END_WAIT_US;
                storage_set_flag(STORAGE_FLAG_PROV_LOG, 1);
                break;
            case MSG_PROV_END:
                if (prov_done) {
                    finish_provisioning();
                }
                break;
            }
        }

        if (prov_deadline != 0 && now >= prov_deadline) {
            finish_provisioning();
        }
        if (reconnect_at != 0 && now >= reconnect_at) {
            reconnect_at = 0;
            err = esp_wifi_connect();
            if (err != ESP_OK) {
                ESP_LOGW(TAG, "connect: %s", esp_err_to_name(err));
                reconnect_at = now + BACKOFF_MAX_S * SEC;
            }
        }
        if (sntp_deadline != 0 && now >= sntp_deadline) {
            sntp_deadline = 0;
            ready_sent = true;
            app_event_post(APP_EV_NET_READY);
        }
    }
}

esp_err_t net_start(void)
{
    s_queue = xQueueCreate(24, sizeof(net_msg_t));
    if (s_queue == NULL) {
        return ESP_ERR_NO_MEM;
    }
    app_event_listen(on_app_event);
    return xTaskCreate(net_task, "net", 5120, NULL, 5, NULL) == pdPASS ? ESP_OK : ESP_ERR_NO_MEM;
}
