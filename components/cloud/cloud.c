#include "cloud.h"

#include <stdarg.h>
#include <stdatomic.h>
#include <stdio.h>
#include <string.h>
#include <sys/time.h>

#include "anedya.h"
#include "anedya_interface.h"
#include "anedya_operations.h"
#include "app_state.h"
#include "esp_app_desc.h"
#include "esp_heap_caps.h"
#include "esp_log.h"
#include "esp_system.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "freertos/task.h"
#include "link_watch.h"
#include "log_queue.h"
#include "mqtt_client.h"
#include "storage.h"
#include "telemetry_json.h"

static const char *TAG = "cloud";

#define SEC               1000000LL
#define PASS_MS           50
#define TXN_TIMEOUT_US    (10 * SEC)
#define TXN_COOLDOWN_US   (35 * SEC)     // the SDK holds a slot for 30 s
#define HEARTBEAT_US      (5 * SEC)
#define OTA_OP_WAIT_US    (12 * SEC)
#define BATCH_SAMPLES     2
#define STATS_US          (10 * SEC)
#define SMALL_POOL        12
#define RESERVED_ENTRIES  3              // kept free of telemetry
#define LOG_MAX_REJECTS   3
#define URL_MAX           1254           // what fits before the SDK overwrites its own fields

// ---------------------------------------------------------------- transactions

typedef enum { TXN_TELEMETRY, TXN_VALUE, TXN_LOG, TXN_HEARTBEAT, TXN_OTA_NEXT, TXN_OTA_STATUS } txn_kind_t;
#define TXN_KINDS (TXN_OTA_STATUS + 1)
typedef enum { ENTRY_FREE, ENTRY_BUSY, ENTRY_COOLING } entry_state_t;

typedef struct {
    anedya_txn_t txn;            // the SDK keeps a pointer to this, so it is never on a stack
    atomic_bool done;            // set by the callback in the MQTT task
    entry_state_t state;
    txn_kind_t kind;
    int index;                   // variable or value index
    int64_t started;
} entry_t;

// Allocated once and never freed. A request that gets no reply holds its entry for about 35 s, so
// the pool in PSRAM is big enough to keep sending through that. Without PSRAM a small one is used.
static entry_t *s_entries;
static int s_entry_count;
_Static_assert(ANEDYA_MAX_CONCURRENT_TXN <= 255, "the SDK keeps the slot number in 8 bits");
static anedya_config_t s_config;
static anedya_client_t s_client;
static TaskHandle_t s_task;

// Counted since boot and shown in the unlocked console, cloud_task only.
static struct {
    unsigned ok, refused, no_reply;
    int slowest_ms;              // since the last report
} s_stats[TXN_KINDS];
static telemetry_sample_t s_batch[BATCH_SAMPLES];
static int s_batch_count;
static unsigned s_dropped;       // telemetry values not sent because no entry was free

// ---------------------------------------------------------------- connection

static const char *s_key, *s_device_id;
static atomic_bool s_net_ready, s_connected, s_paused, s_heartbeat_ok;
static atomic_uint s_link_epoch;         // goes up on every connect and disconnect
static atomic_uint s_mqtt_received;      // messages from the server, whether understood or not
static link_watch_t s_watch;

// ---------------------------------------------------------------- ValueStore

enum { VALUE_TANK, VALUE_DEBUG, VALUE_COUNT };
typedef struct {
    const char *key;
    int confirmed;               // -1 = the cloud's copy is unknown
    int in_flight;               // -1 = nothing sent
    int64_t retry_at;
} value_t;
static value_t s_values[VALUE_COUNT] = {
    [VALUE_TANK] = {"Tank", -1, -1, 0},
    [VALUE_DEBUG] = {"Debug", -1, -1, 0},
};

// ---------------------------------------------------------------- logs

static portMUX_TYPE s_log_mux = portMUX_INITIALIZER_UNLOCKED;
static log_queue_t s_logs;
static log_item_t s_log_sending;
static bool s_log_in_flight;
static int s_log_rejects;
static int64_t s_log_retry_at;

// ---------------------------------------------------------------- OTA requests from the ota task

enum { OP_NONE, OP_WAITING, OP_SENT };
static struct {
    atomic_int state;
    SemaphoreHandle_t done;
    txn_kind_t kind;
    anedya_uuid_t id;
    const char *status;
    int64_t asked_at;
    esp_err_t result;
} s_op;

// The SDK copies the URL with strcpy into a 1000 byte field. The padding keeps a longer one
// inside our own memory, and such a URL is then refused.
static union {
    anedya_op_next_ota_resp_t resp;
    uint8_t padding[sizeof(anedya_op_next_ota_resp_t) + ANEDYA_RX_BUFFER_SIZE];
} s_ota_next;

static void wake(void)
{
    if (s_task != NULL) {
        xTaskNotifyGive(s_task);
    }
}

static void push_log(const char *text, bool alert, int8_t flag)
{
    int64_t now = esp_timer_get_time();
    portENTER_CRITICAL(&s_log_mux);
    log_queue_push(&s_logs, text, now, alert, flag);
    portEXIT_CRITICAL(&s_log_mux);
    wake();
}

void cloud_log(bool alert, const char *fmt, ...)
{
    char text[LOG_TEXT_MAX];
    va_list args;
    va_start(args, fmt);
    vsnprintf(text, sizeof(text), fmt, args);
    va_end(args);
    push_log(text, alert, -1);
}

static void on_event(app_event_t ev)
{
    switch (ev) {
    case APP_EV_TANK_FULL:      push_log("Tank full, RO pump off", false, -1); break;
    case APP_EV_TANK_EMPTY:     push_log("Tank empty, RO pump on", false, -1); break;
    case APP_EV_DEBUG_SNIFF:    push_log("SniffAlert: USB connected", true, -1); break;
    case APP_EV_DEBUG_ATTACK:   push_log("AttackAlert: 5 wrong debug passwords", true, -1); break;
    case APP_EV_DEBUG_UNLOCKED: push_log("Debug unlocked", true, -1); break;
    case APP_EV_DEBUG_LOCKED:   push_log("USB disconnected, debug locked", false, -1); break;
    case APP_EV_FILTER_WRAPPED: push_log("Filter life reached 0, restarted at 100", false, -1); break;
    case APP_EV_NET_READY:      atomic_store(&s_net_ready, true); wake(); break;
    default: break;
    }
}

// Runs in the MQTT task, before the SDK has released its slot. Only set a flag.
static void on_txn_done(anedya_txn_t *txn, anedya_context_t ctx)
{
    atomic_store(&((entry_t *)ctx)->done, true);
    wake();
}

static void on_connect(anedya_context_t ctx)
{
    atomic_store(&s_connected, true);
    atomic_fetch_add(&s_link_epoch, 1);
    wake();
}

static void on_disconnect(anedya_context_t ctx)      // also called for every failed attempt
{
    if (atomic_exchange(&s_connected, false)) {
        atomic_fetch_add(&s_link_epoch, 1);
        wake();
    }
}

static void on_mqtt_data(void *arg, esp_event_base_t base, int32_t id, void *data)    // in the MQTT task
{
    atomic_fetch_add(&s_mqtt_received, 1);
}

// Milliseconds since 1970 for a moment given as uptime. 0 = clock not set, the server fills it in.
static uint64_t epoch_ms(int64_t uptime_us)
{
    struct timeval tv;
    gettimeofday(&tv, NULL);
    if (tv.tv_sec < 1700000000) {
        return 0;
    }
    int64_t now_us = (int64_t)tv.tv_sec * 1000000 + tv.tv_usec;
    return (uint64_t)((now_us - (esp_timer_get_time() - uptime_us)) / 1000);
}

static bool sdk_released(const entry_t *e)
{
    int slot = e->txn.desc - 1;
    return slot < 0 || slot >= ANEDYA_MAX_CONCURRENT_TXN || s_client.txn_store.txns[slot] != &e->txn;
}

static entry_t *take_entry(txn_kind_t kind, int index, int reserve)
{
    entry_t *found = NULL;
    int free_count = 0;
    for (int i = 0; i < s_entry_count; i++) {
        if (s_entries[i].state == ENTRY_FREE) {
            free_count++;
            found = &s_entries[i];
        }
    }
    if (free_count <= reserve) {
        return NULL;
    }
    memset(&found->txn, 0, sizeof(found->txn));      // the SDK does not clear old results
    atomic_store(&found->done, false);
    found->kind = kind;
    found->index = index;
    anedya_txn_register_callback(&found->txn, on_txn_done, found);
    return found;
}

static const char *value_text(int index, int value)
{
    return index == VALUE_TANK ? app_tank_name(value) : app_debug_name(value);
}

static char s_body[1200];

// For the two messages built here: telemetry, because the SDK sends one variable per message, and
// the OTA status, because the SDK leaves out the log text and the server refused it (code 4000).
static anedya_err_t open_txn(entry_t *e)
{
    if (s_client.is_connected == 0) {
        return ANEDYA_ERR_NOT_CONNECTED;
    }
    e->txn._op = ANEDYA_OP_SUBMIT_DATA;        // plain success or error reply
    return _anedya_txn_register(&s_client, &e->txn);
}

static anedya_err_t publish_body(const char *endpoint, int len)
{
    static char topic[100];
    if (len < 0 || len >= sizeof(s_body)) {
        return ANEDYA_ERR;
    }
    int topic_len = snprintf(topic, sizeof(topic), "$anedya/device/%s/%s/json", s_config._device_id_str, endpoint);
    return anedya_interface_mqtt_publish(s_client.mqtt_client, topic, topic_len, s_body, len, 0, 0);
}

static anedya_err_t send_batch(entry_t *e)
{
    anedya_err_t err = open_txn(e);
    if (err != ANEDYA_OK) {
        return err;
    }
    return publish_body("submitdata", telemetry_json(s_body, sizeof(s_body), e->txn.desc, s_batch, s_batch_count));
}

static anedya_err_t send_ota_status(entry_t *e)
{
    anedya_err_t err = open_txn(e);
    if (err != ANEDYA_OK) {
        return err;
    }
    char id[37];
    _anedya_uuid_marshal(s_op.id, id);
    return publish_body("ota/updateStatus", snprintf(s_body, sizeof(s_body),
        "{\"reqId\":\"%d\",\"deploymentId\":\"%s\",\"status\":\"%s\",\"log\":\"running fw %s\"}",
        e->txn.desc, id, s_op.status, esp_app_get_description()->version));
}

static anedya_err_t sdk_send(entry_t *e, uint64_t ts)
{
    switch (e->kind) {
    case TXN_TELEMETRY:
        return send_batch(e);
    case TXN_VALUE: {
        const char *text = value_text(e->index, s_values[e->index].in_flight);
        return anedya_op_valuestore_set_string(&s_client, &e->txn, s_values[e->index].key, text, strlen(text));
    }
    case TXN_LOG:
        return anedya_op_submit_log(&s_client, &e->txn, s_log_sending.text, strlen(s_log_sending.text), ts);
    case TXN_HEARTBEAT:
        return anedya_device_send_heartbeat(&s_client, &e->txn);
    case TXN_OTA_NEXT:
        memset(&s_ota_next, 0, sizeof(s_ota_next));
        e->txn.response = &s_ota_next.resp;
        return anedya_op_ota_next_req(&s_client, &e->txn);
    case TXN_OTA_STATUS:
        return send_ota_status(e);
    }
    return ANEDYA_ERR;
}

static bool submit(entry_t *e, uint64_t ts)
{
    anedya_err_t err;
    for (int tries = 0;; tries++) {
        err = sdk_send(e, ts);
        if (err != ANEDYA_ERR_LOCK_FAILED || tries >= 3) {
            break;
        }
        vTaskDelay(pdMS_TO_TICKS(10));
    }
    e->started = esp_timer_get_time();
    switch (err) {
    case ANEDYA_OK:
        e->state = ENTRY_BUSY;
        return true;
    case ANEDYA_ERR_LOCK_FAILED:
    case ANEDYA_ERR_NOT_CONNECTED:
    case ANEDYA_ERR_MAX_TXN_EXCEEDED:
    case ANEDYA_ERR_VALUE_MISMATCH_LEN:
    case ANEDYA_ERR_VALUE_TOO_LONG:
        e->state = ENTRY_FREE;          // the SDK never registered it
        break;
    default:
        e->state = ENTRY_COOLING;       // publish failed, but the SDK still holds the slot
        break;
    }
    ESP_LOGW(TAG, "send failed, kind %d: %s", e->kind, anedya_err_to_name(err));
    return false;
}

static void op_finish(esp_err_t result)
{
    s_op.result = result;
    atomic_store(&s_op.state, OP_NONE);
    xSemaphoreGive(s_op.done);
}

typedef enum { RESULT_OK, RESULT_REJECTED, RESULT_NO_REPLY } result_t;

static void finish(entry_t *e, result_t result)
{
    int64_t now = esp_timer_get_time();
    if (result == RESULT_NO_REPLY) {
        s_stats[e->kind].no_reply++;
    } else {
        int ms = (int)((now - e->started) / 1000);
        if (ms > s_stats[e->kind].slowest_ms) {
            s_stats[e->kind].slowest_ms = ms;
        }
        if (result == RESULT_OK) {
            s_stats[e->kind].ok++;
        } else {
            s_stats[e->kind].refused++;
        }
    }
    if (result == RESULT_REJECTED) {
        ESP_LOGW(TAG, "server refused kind %d, code %d: %.200s", e->kind, e->txn._op_err, e->txn._rxbody);
    }
    switch (e->kind) {
    case TXN_TELEMETRY:
        break;
    case TXN_HEARTBEAT:
        if (result == RESULT_OK) {
            atomic_store(&s_heartbeat_ok, true);
        }
        break;
    case TXN_VALUE: {
        value_t *v = &s_values[e->index];
        if (result == RESULT_OK) {
            v->confirmed = v->in_flight;
        } else {
            v->retry_at = now + (result == RESULT_REJECTED ? 5 * SEC : SEC);
        }
        v->in_flight = -1;
        break;
    }
    case TXN_LOG:
        s_log_in_flight = false;
        if (result == RESULT_REJECTED) {
            s_log_rejects++;
        }
        // A log the server keeps refusing must not hold up the ones behind it.
        if (result == RESULT_OK || s_log_rejects >= LOG_MAX_REJECTS) {
            portENTER_CRITICAL(&s_log_mux);
            log_queue_remove(&s_logs, s_log_sending.id);
            portEXIT_CRITICAL(&s_log_mux);
            s_log_rejects = 0;
            if (s_log_sending.flag >= 0) {
                storage_set_flag((storage_flag_t)s_log_sending.flag, 0);
            }
        } else {
            s_log_retry_at = now + SEC;
        }
        break;
    case TXN_OTA_NEXT:
    case TXN_OTA_STATUS:
        op_finish(result == RESULT_OK ? ESP_OK
                  : result == RESULT_REJECTED ? ESP_ERR_INVALID_RESPONSE : ESP_ERR_TIMEOUT);
        break;
    }
}

static void reap(bool link_changed)
{
    int64_t now = esp_timer_get_time();
    for (int i = 0; i < s_entry_count; i++) {
        entry_t *e = &s_entries[i];
        if (e->state == ENTRY_BUSY) {
            if (atomic_load(&e->done)) {
                e->state = ENTRY_COOLING;
                link_watch_reply(&s_watch);
                finish(e, e->txn.is_success ? RESULT_OK : RESULT_REJECTED);
            } else if (link_changed || now - e->started > TXN_TIMEOUT_US) {
                e->state = ENTRY_COOLING;
                if (!link_changed) {
                    link_watch_timeout(&s_watch);
                }
                finish(e, RESULT_NO_REPLY);
            }
        } else if (e->state == ENTRY_COOLING) {
            // The callback runs before the SDK lets go of the slot, so ask the SDK's own table.
            if (sdk_released(e) || now - e->started > TXN_COOLDOWN_US) {
                e->state = ENTRY_FREE;
            }
        }
    }
}

static void report_stats(void)
{
    static const char *const names[TXN_KINDS] = {
        "telemetry", "valuestore", "log", "heartbeat", "ota check", "ota status",
    };
    int count[3] = {0};
    for (int i = 0; i < s_entry_count; i++) {
        count[s_entries[i].state]++;
    }
    ESP_LOGI(TAG, "entries: %d free, %d waiting, %d held | %u values dropped | %u messages received",
             count[ENTRY_FREE], count[ENTRY_BUSY], count[ENTRY_COOLING], s_dropped, atomic_load(&s_mqtt_received));
    for (int k = 0; k < TXN_KINDS; k++) {
        if (s_stats[k].ok + s_stats[k].refused + s_stats[k].no_reply > 0) {
            ESP_LOGI(TAG, "  %s: %u ok, %u refused, %u no reply, slowest %d ms", names[k],
                     s_stats[k].ok, s_stats[k].refused, s_stats[k].no_reply, s_stats[k].slowest_ms);
            s_stats[k].slowest_ms = 0;
        }
    }
}

// ---------------------------------------------------------------- senders

// The server answers only about one message a second for long, although its documentation allows
// far more. So one message carries every variable for BATCH_SAMPLES seconds.
static void send_telemetry(const app_state_t *s, int64_t now)
{
    s_batch[s_batch_count++] = (telemetry_sample_t){
        .ts_ms = epoch_ms(now),
        .values = {s->tds_ppm, s->flow_lpm, s->total_litres, (double)s->pump_seconds, s->filter_pct},
    };
    if (s_batch_count < BATCH_SAMPLES) {
        return;
    }
    entry_t *e = take_entry(TXN_TELEMETRY, 0, RESERVED_ENTRIES);
    if (e == NULL || !submit(e, 0)) {
        s_dropped += s_batch_count * TELEMETRY_VARS;
    }
    s_batch_count = 0;
}

static void send_values(const app_state_t *s, int64_t now)
{
    const int wanted[VALUE_COUNT] = {
        [VALUE_TANK] = s->tank == TANK_UNKNOWN ? -1 : (int)s->tank,
        [VALUE_DEBUG] = (int)s->debug,
    };
    for (int i = 0; i < VALUE_COUNT; i++) {
        value_t *v = &s_values[i];
        if (wanted[i] < 0 || wanted[i] == v->confirmed || v->in_flight >= 0 || now < v->retry_at) {
            continue;
        }
        entry_t *e = take_entry(TXN_VALUE, i, 0);
        if (e == NULL) {
            return;
        }
        v->in_flight = wanted[i];
        if (!submit(e, 0)) {
            v->in_flight = -1;
            v->retry_at = now + SEC;
        }
    }
}

static void send_log(int64_t now)
{
    if (s_log_in_flight || now < s_log_retry_at) {
        return;
    }
    uint32_t last_id = s_log_sending.id;
    portENTER_CRITICAL(&s_log_mux);
    bool any = log_queue_front(&s_logs, &s_log_sending);
    portEXIT_CRITICAL(&s_log_mux);
    if (!any) {
        return;
    }
    if (s_log_sending.id != last_id) {
        s_log_rejects = 0;
    }
    entry_t *e = take_entry(TXN_LOG, 0, 0);
    if (e == NULL) {
        return;
    }
    s_log_in_flight = submit(e, epoch_ms(s_log_sending.at_us));
    if (!s_log_in_flight) {
        s_log_retry_at = now + SEC;
    }
}

static void send_heartbeat(void)
{
    entry_t *e = take_entry(TXN_HEARTBEAT, 0, 0);
    if (e != NULL) {
        submit(e, 0);
    }
}

static bool ota_next_in_use(void)
{
    for (int i = 0; i < s_entry_count; i++) {
        if (s_entries[i].state != ENTRY_FREE && s_entries[i].kind == TXN_OTA_NEXT) {
            return true;
        }
    }
    return false;
}

static void serve_ota_request(bool online, int64_t now)
{
    if (atomic_load(&s_op.state) != OP_WAITING) {
        return;
    }
    if (!online || now - s_op.asked_at > OTA_OP_WAIT_US) {
        op_finish(ESP_ERR_TIMEOUT);
        return;
    }
    if (s_op.kind == TXN_OTA_NEXT && ota_next_in_use()) {
        return;           // a late reply could still write into the response buffer
    }
    entry_t *e = take_entry(s_op.kind, 0, 0);
    if (e != NULL && submit(e, 0)) {
        atomic_store(&s_op.state, OP_SENT);
    }
}

// ---------------------------------------------------------------- task

static bool client_start(void)
{
    anedya_device_id_t id;
    anedya_err_t err = anedya_parse_device_id(s_device_id, id);
    if (err == ANEDYA_OK) {
        err = anedya_config_init(&s_config, id, s_key, strlen(s_key));
    }
    if (err == ANEDYA_OK) {
        err = anedya_config_set_region(&s_config, ANEDYA_REGION_AP_IN_1);
    }
    if (err == ANEDYA_OK) {
        anedya_config_set_timeout(&s_config, 30);
        anedya_config_set_connect_cb(&s_config, on_connect, NULL);
        anedya_config_set_disconnect_cb(&s_config, on_disconnect, NULL);
        err = anedya_client_init(&s_config, &s_client);
    }
    if (err == ANEDYA_OK) {
        esp_mqtt_client_register_event(*(esp_mqtt_client_handle_t *)s_client.mqtt_client, MQTT_EVENT_DATA,
                                       on_mqtt_data, NULL);
        err = anedya_client_connect(&s_client);     // esp-mqtt reconnects by itself afterwards
    }
    if (err != ANEDYA_OK) {
        ESP_LOGE(TAG, "Anedya client did not start: %s", anedya_err_to_name(err));
    }
    return err == ANEDYA_OK;
}

// The server can stop answering while the connection stays open, and even MQTT pings still work.
// Nothing but a new connection helps, and esp-mqtt makes one by itself about 10 s after this.
static void drop_dead_link(int64_t now)
{
    if (link_watch_should_reconnect(&s_watch, now)) {
        ESP_LOGW(TAG, "server stopped answering, %u messages received so far, reconnecting",
                 atomic_load(&s_mqtt_received));
        esp_mqtt_client_disconnect(*(esp_mqtt_client_handle_t *)s_client.mqtt_client);
    }
}

static void cloud_task(void *arg)
{
    bool started = false, online = false;
    unsigned epoch = 0;
    int64_t offline_since = 0, next_telemetry = 0, next_heartbeat = 0, next_stats = 0;

    while (true) {
        ulTaskNotifyTake(pdTRUE, pdMS_TO_TICKS(PASS_MS));
        int64_t now = esp_timer_get_time();

        if (!started && atomic_load(&s_net_ready)) {
            atomic_store(&s_net_ready, false);
            started = client_start();
        }

        unsigned e = atomic_load(&s_link_epoch);
        bool link_changed = e != epoch;
        epoch = e;
        reap(link_changed);

        if (link_changed) {
            link_watch_new_link(&s_watch);
            bool was_online = online;
            online = atomic_load(&s_connected);
            s_batch_count = 0;
            app_state_set_online(online);
            if (was_online) {
                offline_since = now;
                ESP_LOGW(TAG, "offline");
            }
            if (online) {
                ESP_LOGI(TAG, "online");
                for (int i = 0; i < VALUE_COUNT; i++) {     // refresh the cloud's copy
                    s_values[i].confirmed = -1;
                    s_values[i].retry_at = 0;
                }
                next_telemetry = next_heartbeat = now;
                if (offline_since != 0) {
                    cloud_log(false, "Back online after %d s", (int)((now - offline_since) / SEC));
                    offline_since = 0;
                }
            }
        }

        if (started && now >= next_stats) {
            next_stats = now + STATS_US;
            report_stats();
        }
        serve_ota_request(online, now);
        if (!online) {
            continue;
        }
        drop_dead_link(now);
        app_state_t s;
        app_state_get(&s);
        send_values(&s, now);
        if (now >= next_heartbeat) {
            next_heartbeat = now + HEARTBEAT_US;
            send_heartbeat();
        }
        send_log(now);
        if (now >= next_telemetry) {
            next_telemetry += SEC;
            if (next_telemetry <= now) {
                next_telemetry = now + SEC;       // fell behind, don't send a burst
            }
            if (!atomic_load(&s_paused)) {
                send_telemetry(&s, now);
            }
        }
    }
}

static const char *reset_reason(void)
{
    switch (esp_reset_reason()) {
    case ESP_RST_POWERON:   return "power-on";
    case ESP_RST_EXT:       return "reset pin";
    case ESP_RST_SW:        return "software";
    case ESP_RST_PANIC:     return "crash";
    case ESP_RST_INT_WDT:
    case ESP_RST_TASK_WDT:
    case ESP_RST_WDT:       return "watchdog";
    case ESP_RST_BROWNOUT:  return "brownout";
    default:                return "other";
    }
}

esp_err_t cloud_start(const char *connection_key, const char *device_id)
{
    s_key = connection_key;
    s_device_id = device_id;
    s_op.done = xSemaphoreCreateBinary();
    if (s_op.done == NULL) {
        return ESP_ERR_NO_MEM;
    }
    s_entry_count = ANEDYA_MAX_CONCURRENT_TXN;
    s_entries = heap_caps_calloc(s_entry_count, sizeof(entry_t), MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    if (s_entries == NULL) {
        s_entry_count = SMALL_POOL < ANEDYA_MAX_CONCURRENT_TXN ? SMALL_POOL : ANEDYA_MAX_CONCURRENT_TXN;
        s_entries = heap_caps_calloc(s_entry_count, sizeof(entry_t), MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT);
    }
    if (s_entries == NULL) {
        return ESP_ERR_NO_MEM;
    }
    // These two happened just before the last restart. The flag is cleared once delivered.
    if (storage_get_flag(STORAGE_FLAG_DEL_LOG)) {
        push_log("WiFi credentials deleted by button", true, STORAGE_FLAG_DEL_LOG);
    }
    if (storage_get_flag(STORAGE_FLAG_PROV_LOG)) {
        push_log("Provisioning successful", true, STORAGE_FLAG_PROV_LOG);
    }
    cloud_log(false, "Device restarted, reason: %s, fw %s", reset_reason(), esp_app_get_description()->version);

    app_event_listen(on_event);
    return xTaskCreate(cloud_task, "cloud", 8192, NULL, 5, &s_task) == pdPASS ? ESP_OK : ESP_ERR_NO_MEM;
}

void cloud_pause_telemetry(bool pause) { atomic_store(&s_paused, pause); }

bool cloud_heartbeat_confirmed(void) { return atomic_load(&s_heartbeat_ok); }

static esp_err_t run_op(txn_kind_t kind)
{
    s_op.kind = kind;
    s_op.asked_at = esp_timer_get_time();
    atomic_store(&s_op.state, OP_WAITING);
    wake();
    xSemaphoreTake(s_op.done, portMAX_DELAY);     // cloud_task always answers, by timeout at the latest
    return s_op.result;
}

esp_err_t cloud_ota_next(cloud_deployment_t *out)
{
    memset(out, 0, sizeof(*out));
    esp_err_t err = run_op(TXN_OTA_NEXT);
    if (err != ESP_OK || !s_ota_next.resp.deployment_available) {
        return err;
    }
    // The SDK ignores its own parse errors, so check the result.
    static const anedya_uuid_t no_id = {0};
    const anedya_op_next_ota_resp_t *r = &s_ota_next.resp;
    const char *url = r->asset.asset_url;
    size_t version_len = strnlen(r->asset.asset_version, sizeof(r->asset.asset_version));
    size_t url_len = strlen(url);
    if (memcmp(r->deployment_id, no_id, sizeof(no_id)) == 0 || version_len == 0 ||
        version_len >= sizeof(out->version) || url_len == 0 || url_len > URL_MAX) {
        ESP_LOGE(TAG, "unusable OTA reply, version length %u, URL length %u",
                 (unsigned)version_len, (unsigned)url_len);
        return ESP_ERR_INVALID_SIZE;
    }
    memcpy(out->deployment_id, r->deployment_id, sizeof(out->deployment_id));
    memcpy(out->version, r->asset.asset_version, version_len);
    out->url = url;
    out->available = true;
    return ESP_OK;
}

esp_err_t cloud_ota_report(const uint8_t deployment_id[16], cloud_ota_status_t status)
{
    static const char *const names[] = {
        [CLOUD_OTA_START] = ANEDYA_OTA_STATUS_START,
        [CLOUD_OTA_SUCCESS] = ANEDYA_OTA_STATUS_SUCCESS,
        [CLOUD_OTA_FAILURE] = ANEDYA_OTA_STATUS_FAILURE,
    };
    memcpy(s_op.id, deployment_id, sizeof(s_op.id));
    s_op.status = names[status];
    return run_op(TXN_OTA_STATUS);
}
