#include "sensors.h"

#include <stdatomic.h>
#include <string.h>

#include "app_state.h"
#include "driver/gpio.h"
#include "driver/pulse_cnt.h"
#include "esp_adc/adc_cali.h"
#include "esp_adc/adc_cali_scheme.h"
#include "esp_adc/adc_oneshot.h"
#include "esp_log.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "freertos/task.h"
#include "pins.h"
#include "sdkconfig.h"
#include "sensor_logic.h"

static const char *TAG = "sensors";

#define SAMPLE_MS     40
#define TDS_SAMPLES   30
#define TDS_SETTLE    10      // first usable slot after the check, the sensor has 1 uF on its output
#define USB_SAMPLES   20
#define USB_DIVIDER   5
#define SAVE_US       5000000LL
#define PCNT_HIGH     30000

typedef struct {
    adc_channel_t channel;
    adc_cali_handle_t cali;
    bool ready;
} adc_input_t;

static adc_oneshot_unit_handle_t s_adc;
static adc_input_t s_tds, s_usb;
static pcnt_unit_handle_t s_pcnt;

static double s_total_l, s_filter_l;
static atomic_bool s_adc_good, s_pcnt_good;

static SemaphoreHandle_t s_save_lock;
static ro_counters_t s_saved;

static esp_err_t adc_input_init(adc_input_t *in, int gpio, adc_atten_t atten)
{
    adc_unit_t unit;
    esp_err_t err = adc_oneshot_io_to_channel(gpio, &unit, &in->channel);
    if (err != ESP_OK) {
        return err;
    }
    if (unit != ADC_UNIT_1) {
        return ESP_ERR_INVALID_ARG;    // ADC2 does not work reliably with Wi-Fi on
    }
    const adc_oneshot_chan_cfg_t chan = {.atten = atten, .bitwidth = ADC_BITWIDTH_DEFAULT};
    err = adc_oneshot_config_channel(s_adc, in->channel, &chan);
    if (err != ESP_OK) {
        return err;
    }
    const adc_cali_curve_fitting_config_t cali = {
        .unit_id = ADC_UNIT_1,
        .chan = in->channel,
        .atten = atten,
        .bitwidth = ADC_BITWIDTH_DEFAULT,
    };
    err = adc_cali_create_scheme_curve_fitting(&cali, &in->cali);
    in->ready = (err == ESP_OK);
    return err;
}

static esp_err_t adc_init(void)
{
    const adc_oneshot_unit_init_cfg_t unit = {.unit_id = ADC_UNIT_1};
    esp_err_t err = adc_oneshot_new_unit(&unit, &s_adc);
    if (err != ESP_OK) {
        return err;
    }
    esp_err_t tds = adc_input_init(&s_tds, PIN_TDS_ADC, ADC_ATTEN_DB_12);
    esp_err_t usb = adc_input_init(&s_usb, PIN_USB_VSENSE_ADC, ADC_ATTEN_DB_6);
    return tds != ESP_OK ? tds : usb;
}

static esp_err_t flow_init(void)
{
    const pcnt_unit_config_t unit = {
        .low_limit = -1,
        .high_limit = PCNT_HIGH,
        .flags.accum_count = true,     // carried across the limit, no pulse is lost
    };
    esp_err_t err = pcnt_new_unit(&unit, &s_pcnt);
    if (err != ESP_OK) {
        return err;
    }
    const pcnt_glitch_filter_config_t filter = {.max_glitch_ns = 10000};
    const pcnt_chan_config_t chan = {.edge_gpio_num = PIN_FLOW, .level_gpio_num = -1};
    pcnt_channel_handle_t ch;
    if ((err = pcnt_unit_set_glitch_filter(s_pcnt, &filter)) != ESP_OK ||
        (err = pcnt_new_channel(s_pcnt, &chan, &ch)) != ESP_OK ||
        (err = pcnt_channel_set_edge_action(ch, PCNT_CHANNEL_EDGE_ACTION_INCREASE,
                                            PCNT_CHANNEL_EDGE_ACTION_HOLD)) != ESP_OK ||
        (err = pcnt_unit_add_watch_point(s_pcnt, PCNT_HIGH)) != ESP_OK ||
        (err = gpio_set_pull_mode(PIN_FLOW, GPIO_PULLUP_ONLY)) != ESP_OK ||   // open collector output
        (err = pcnt_unit_enable(s_pcnt)) != ESP_OK ||
        (err = pcnt_unit_clear_count(s_pcnt)) != ESP_OK) {
        return err;
    }
    return pcnt_unit_start(s_pcnt);
}

static bool read_mv(const adc_input_t *in, int samples, int *mv)
{
    if (!in->ready) {
        return false;
    }
    int sum = 0;
    for (int i = 0; i < samples; i++) {
        int one;
        if (adc_oneshot_get_calibrated_result(s_adc, in->cali, in->channel, &one) != ESP_OK) {
            return false;
        }
        sum += one;
    }
    *mv = sum / samples;
    return true;
}

esp_err_t sensors_save_counters(void)
{
    if (s_save_lock == NULL) {
        return ESP_ERR_INVALID_STATE;
    }
    xSemaphoreTake(s_save_lock, portMAX_DELAY);
    app_state_t s;
    app_state_get(&s);
    const ro_counters_t now = {
        .pump_seconds = s.pump_seconds,
        .total_litres = s.total_litres,
        .filter_used_l = s.filter_used_l,
    };
    esp_err_t err = ESP_OK;
    if (now.pump_seconds != s_saved.pump_seconds || now.total_litres != s_saved.total_litres ||
        now.filter_used_l != s_saved.filter_used_l) {
        err = storage_save_counters(&now);
        if (err == ESP_OK) {
            s_saved = now;
        }
    }
    xSemaphoreGive(s_save_lock);
    return err;
}

static void publish_water(float lpm)
{
    app_state_set_water(lpm, s_total_l, s_filter_l,
                        filter_percent(s_filter_l, CONFIG_RO_FILTER_CAPACITY_L));
}

static void update_flow(flow_window_t *window, uint32_t *last_count, int64_t span_us)
{
    int count = 0;
    bool ok = s_pcnt != NULL && pcnt_unit_get_count(s_pcnt, &count) == ESP_OK;
    atomic_store(&s_pcnt_good, ok);
    if (!ok) {
        return;
    }
    uint32_t pulses = (uint32_t)count - *last_count;     // also right if the counter wraps
    *last_count = (uint32_t)count;

    // Totals use the exact pulse count, only the shown rate is smoothed.
    double litres = (double)pulses / CONFIG_RO_FLOW_PULSES_PER_LITRE;
    s_total_l += litres;
    bool wrapped = filter_add(&s_filter_l, litres, CONFIG_RO_FILTER_CAPACITY_L);
    publish_water(flow_window_add(window, pulses, span_us, CONFIG_RO_FLOW_PULSES_PER_LITRE));
    if (wrapped) {
        app_event_post(APP_EV_FILTER_WRAPPED);
    }
}

// Median filter plus a check, once a second, that a sensor is really on the pin. The check uses
// two of the 25 sample slots, so each pull has a whole slot to settle.
typedef struct {
    int mv[TDS_SAMPLES];
    size_t count, next;
    int slot;
    int up_mv, down_mv;
    bool connected;
} tds_t;

static bool tds_sample(tds_t *t)
{
    int mv;
    if (!read_mv(&s_tds, 1, &mv)) {
        gpio_set_pull_mode(PIN_TDS_ADC, GPIO_FLOATING);
        t->slot = 0;
        return false;
    }
    switch (t->slot) {
    case 1:                                    // pull-up is on
        t->up_mv = mv;
        gpio_set_pull_mode(PIN_TDS_ADC, GPIO_PULLDOWN_ONLY);
        break;
    case 2: {                                  // pull-down is on
        gpio_set_pull_mode(PIN_TDS_ADC, GPIO_FLOATING);
        t->down_mv = mv;
        bool connected = tds_connected(t->up_mv, mv);
        if (connected && !t->connected) {
            t->count = t->next = 0;            // forget the noise from before
        }
        t->connected = connected;
        break;
    }
    default:
        if (t->slot != 0 && t->slot < TDS_SETTLE) {
            break;
        }
        t->mv[t->next] = mv;
        t->next = (t->next + 1) % TDS_SAMPLES;
        if (t->count < TDS_SAMPLES) {
            t->count++;
        }
        if (t->slot == 0) {
            gpio_set_pull_mode(PIN_TDS_ADC, GPIO_PULLUP_ONLY);
        }
        break;
    }
    t->slot = (t->slot + 1) % (1000 / SAMPLE_MS);
    return true;
}

static void sensors_task(void *arg)
{
    tds_t tds = {0};
    usb_detect_t usb = {0};
    flow_window_t window = {0};
    uint32_t last_count = 0;
    int64_t last_second = esp_timer_get_time();
    int64_t last_save = last_second;
    TickType_t wake = xTaskGetTickCount();

    while (true) {
        vTaskDelayUntil(&wake, pdMS_TO_TICKS(SAMPLE_MS));
        int64_t now = esp_timer_get_time();

        bool tds_ok = tds_sample(&tds);
        int mv;
        bool usb_ok = read_mv(&s_usb, USB_SAMPLES, &mv);
        if (usb_ok) {
            float volts = mv * USB_DIVIDER / 1000.0f;
            bool changed = usb_detect_update(&usb, volts, now);
            app_state_set_usb(volts, usb.present);
            if (changed) {
                app_event_post(usb.present ? APP_EV_USB_ON : APP_EV_USB_OFF);
            }
        }
        atomic_store(&s_adc_good, tds_ok && usb_ok);

        if (now - last_second >= 1000000) {
            int tds_mv = median_int(tds.mv, tds.count);
            float ppm = tds.connected ? tds_from_mv(tds_mv, CONFIG_RO_TDS_K_X1000) : 0;
            app_state_set_tds(ppm, tds_mv, tds.up_mv, tds.down_mv, tds.connected);
            update_flow(&window, &last_count, now - last_second);
            last_second = now;
        }
        if (now - last_save >= SAVE_US) {
            last_save = now;
            sensors_save_counters();       // writes only if something changed, logs its own errors
        }
    }
}

bool sensors_ok(void) { return atomic_load(&s_adc_good) && atomic_load(&s_pcnt_good); }

esp_err_t sensors_start(const ro_counters_t *saved)
{
    s_saved = *saved;
    s_total_l = saved->total_litres;
    s_filter_l = saved->filter_used_l;
    // Handles a filter capacity that was lowered in menuconfig.
    filter_add(&s_filter_l, 0, CONFIG_RO_FILTER_CAPACITY_L);
    publish_water(0);

    s_save_lock = xSemaphoreCreateMutex();
    if (s_save_lock == NULL) {
        return ESP_ERR_NO_MEM;
    }
    // A dead sensor must not stop the rest of the device.
    esp_err_t err = adc_init();
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "ADC init failed: %s", esp_err_to_name(err));
    }
    err = flow_init();
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "flow counter init failed: %s", esp_err_to_name(err));
    }
    return xTaskCreate(sensors_task, "sensors", 4096, NULL, 6, NULL) == pdPASS ? ESP_OK : ESP_ERR_NO_MEM;
}
