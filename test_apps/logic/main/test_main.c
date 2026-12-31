#include <math.h>
#include <stdio.h>
#include <string.h>

#include "app_state.h"
#include "control_logic.h"
#include "debug_logic.h"
#include "led_logic.h"
#include "link_watch.h"
#include "log_queue.h"
#include "nvs.h"
#include "sensor_logic.h"
#include "storage.h"
#include "telemetry_json.h"

static int s_checks, s_failed;
#define CHECK(x)                                               \
    do {                                                       \
        s_checks++;                                            \
        if (!(x)) {                                            \
            s_failed++;                                        \
            printf("FAIL line %d: %s\n", __LINE__, #x);        \
        }                                                      \
    } while (0)
#define NEAR(a, b, tol) (fabs((double)(a) - (double)(b)) <= (tol))
#define MS 1000LL

static void test_debounce(void)
{
    debounce_t d = {0};
    CHECK(!debounce_update(&d, false, 0, 1000 * MS));
    CHECK(!d.valid);
    CHECK(!debounce_update(&d, false, 990 * MS, 1000 * MS));
    CHECK(debounce_update(&d, false, 1000 * MS, 1000 * MS));      // known after 1 s
    CHECK(d.valid && !d.level);
    bool chatter = false;
    for (int t = 1010; t < 9000; t += 10) {                      // ripples: 500 ms each way
        chatter |= debounce_update(&d, (t / 500) % 2, t * MS, 1000 * MS);
    }
    CHECK(!chatter && !d.level);
    debounce_update(&d, false, 9000 * MS, 1000 * MS);
    debounce_update(&d, true, 9010 * MS, 1000 * MS);
    CHECK(!debounce_update(&d, true, 10000 * MS, 1000 * MS));
    CHECK(debounce_update(&d, true, 10010 * MS, 1000 * MS) && d.level);
}

// Runs the tap logic at 10 ms steps. Returns pump-on time, start time in *start_ms.
static int run_taps(const int *taps, int n, int until_ms, int *start_ms, int *starts)
{
    tap_t t = {0};
    int on = 0;
    bool prev = false;
    *start_ms = -1;
    *starts = 0;
    for (int ms = 0; ms < until_ms; ms += 10) {
        bool tapped = false;
        for (int i = 0; i < n; i++) {
            tapped |= taps[i] == ms;
        }
        bool run = tap_update(&t, tapped, true, ms * MS);
        if (run && !prev) {
            if (*starts == 0) {
                *start_ms = ms;
            }
            (*starts)++;
        }
        on += run ? 10 : 0;
        prev = run;
    }
    return on;
}

static void test_taps(void)
{
    int start, starts;
    CHECK(run_taps((int[]){100}, 1, 9000, &start, &starts) == 2000);
    CHECK(start == 1110 && starts == 1);                          // waits 1 s for a second tap
    CHECK(run_taps((int[]){100, 400}, 2, 9000, &start, &starts) == 4000);
    CHECK(start == 400 && starts == 1);                           // starts at once
    CHECK(run_taps((int[]){100, 400, 700}, 3, 9000, &start, &starts) == 4000 && starts == 1);
    CHECK(run_taps((int[]){100, 1100}, 2, 9000, &start, &starts) == 4000);     // gap of exactly 1 s
    CHECK(run_taps((int[]){100, 1500, 2500}, 3, 9000, &start, &starts) == 2000 && starts == 1);
    CHECK(run_taps((int[]){100, 5000}, 2, 9000, &start, &starts) == 4000 && starts == 2);
    CHECK(run_taps(NULL, 0, 5000, &start, &starts) == 0);

    tap_t t = {0};                                                // OTA lock cancels everything
    tap_update(&t, true, true, 0);
    CHECK(!tap_update(&t, false, false, 500 * MS) && t.phase == TAP_IDLE);
    CHECK(!tap_update(&t, false, true, 3000 * MS));
}

static int s_ev[4];
static void hold(button_t *b, int from_ms, int to_ms, bool pressed)
{
    for (int ms = from_ms; ms < to_ms; ms += 10) {
        s_ev[button_update(b, pressed, ms * MS)]++;
    }
}

static void test_button(void)
{
    button_t b = {0};
    memset(s_ev, 0, sizeof(s_ev));
    hold(&b, 0, 20000, true);                                     // held low since boot: not armed
    CHECK(s_ev[BUTTON_EV_WARN] == 0 && s_ev[BUTTON_EV_DELETE] == 0);
    hold(&b, 20000, 21000, false);
    hold(&b, 21000, 25900, true);                                 // under 5 s
    hold(&b, 25900, 26000, false);
    CHECK(s_ev[BUTTON_EV_WARN] == 0 && s_ev[BUTTON_EV_CANCEL] == 0);
    hold(&b, 30000, 37000, true);                                 // 7 s
    hold(&b, 37000, 37100, false);
    CHECK(s_ev[BUTTON_EV_WARN] == 1 && s_ev[BUTTON_EV_CANCEL] == 1 && s_ev[BUTTON_EV_DELETE] == 0);
    hold(&b, 40000, 55000, true);                                 // over 10 s, fires once
    hold(&b, 55000, 55100, false);
    CHECK(s_ev[BUTTON_EV_WARN] == 2 && s_ev[BUTTON_EV_CANCEL] == 1 && s_ev[BUTTON_EV_DELETE] == 1);
}

static void test_debug_sm(void)
{
    debug_sm_t s;
    debug_sm_restore(&s, false, 0);
    CHECK(s.state == DEBUG_LOCKED && !debug_sm_wants_password(&s));
    CHECK(!debug_sm_step(&s, DBG_PASSWORD_OK) && s.state == DEBUG_LOCKED);     // no USB, no entry
    CHECK(debug_sm_step(&s, DBG_USB_ON) && s.state == DEBUG_SNIFF);
    CHECK(debug_sm_step(&s, DBG_PASSWORD_OK) && s.state == DEBUG_UNLOCKED);
    CHECK(debug_sm_step(&s, DBG_USB_OFF) && s.state == DEBUG_LOCKED);

    debug_sm_step(&s, DBG_USB_ON);
    for (int i = 0; i < 3; i++) {
        CHECK(!debug_sm_step(&s, DBG_PASSWORD_WRONG));
    }
    debug_sm_step(&s, DBG_USB_OFF);                               // unplugging does not clear it
    CHECK(s.state == DEBUG_LOCKED && s.wrong == 3);
    debug_sm_restore(&s, false, s.wrong);                         // neither does a restart
    debug_sm_step(&s, DBG_USB_ON);
    CHECK(!debug_sm_step(&s, DBG_PASSWORD_WRONG));
    CHECK(debug_sm_step(&s, DBG_PASSWORD_WRONG) && s.state == DEBUG_ATTACK);
    CHECK(!debug_sm_step(&s, DBG_PASSWORD_WRONG) && s.state == DEBUG_ATTACK);
    CHECK(!debug_sm_step(&s, DBG_USB_OFF) && s.state == DEBUG_ATTACK);
    debug_sm_restore(&s, true, s.wrong);
    CHECK(!debug_sm_step(&s, DBG_USB_ON) && s.state == DEBUG_ATTACK && debug_sm_wants_password(&s));
    CHECK(debug_sm_step(&s, DBG_PASSWORD_OK) && s.state == DEBUG_UNLOCKED && s.wrong == 0);

    CHECK(!strcmp(app_debug_name(DEBUG_LOCKED), "Locked"));
    CHECK(!strcmp(app_debug_name(DEBUG_SNIFF), "SniffAlert!!"));
    CHECK(!strcmp(app_debug_name(DEBUG_UNLOCKED), "UnLocked"));
    CHECK(!strcmp(app_debug_name(DEBUG_ATTACK), "AttackAlert!!"));
    CHECK(!strcmp(app_tank_name(TANK_EMPTY), "Empty") && !strcmp(app_tank_name(TANK_FULL), "Full"));
}

// Types the text, returns the number of lines, *matched counts lines equal to "secret".
static int type(line_t *l, const char *text, int *matched)
{
    int lines = 0;
    for (; *text; text++) {
        if (line_feed(l, *text) == LINE_DONE) {
            lines++;
            *matched += line_matches(l, "secret");
            line_reset(l);
        }
    }
    return lines;
}

static void test_line(void)
{
    line_t l = {0};
    int ok = 0;
    CHECK(type(&l, "secret\r", &ok) == 1 && ok == 1);
    CHECK(type(&l, "secret\n", &ok) == 1 && ok == 2);
    CHECK(type(&l, "secret\r\n", &ok) == 1 && ok == 3);           // CRLF is one line
    CHECK(type(&l, "\r\n\r\n\n", &ok) == 0);                      // empty lines are ignored
    CHECK(type(&l, "secreX\bt\r", &ok) == 1 && ok == 4);
    CHECK(type(&l, "\b\b\x7fsecret\r", &ok) == 1 && ok == 5);
    CHECK(type(&l, "secret2\rSecret\rsecre\r", &ok) == 3 && ok == 5);
    char big[200];
    memset(big, 'a', sizeof(big));
    big[198] = '\r';
    big[199] = 0;
    CHECK(type(&l, big, &ok) == 1 && ok == 5);
    CHECK(type(&l, "secret\r", &ok) == 1 && ok == 6);             // works again afterwards
}

static bool is(led_pattern_t p, led_color_t c, led_mode_t m) { return p.color == c && p.mode == m; }

static void test_led(void)
{
    app_state_t s = {.net = NET_CONNECTED, .online = true, .tank = TANK_EMPTY};
    CHECK(is(led_pick(&s), LED_GREEN, LED_BLINK));
    s.tank = TANK_FULL;
    CHECK(is(led_pick(&s), LED_GREEN, LED_SOLID));
    s.online = false;                                             // WiFi up, MQTT down is offline
    CHECK(is(led_pick(&s), LED_WHITE, LED_SOLID));
    s.tank = TANK_EMPTY;
    CHECK(is(led_pick(&s), LED_WHITE, LED_BLINK));
    s.net = NET_UNPROVISIONED;
    CHECK(is(led_pick(&s), LED_RED, LED_SOLID));
    s.net = NET_PROVISIONING;
    CHECK(is(led_pick(&s), LED_BLUE, LED_FAST_BLINK));
    s.net = NET_PROV_SUCCESS;
    CHECK(is(led_pick(&s), LED_BLUE, LED_SOLID));
    s.button = BUTTON_DELETED;
    CHECK(is(led_pick(&s), LED_RED, LED_SOLID));
    s.button = BUTTON_WARNING;
    CHECK(is(led_pick(&s), LED_RED, LED_FAST_BLINK));
    CHECK(led_is_lit(LED_BLINK, 499 * MS) && !led_is_lit(LED_BLINK, 500 * MS) && led_is_lit(LED_BLINK, 1000 * MS));
    CHECK(led_is_lit(LED_FAST_BLINK, 99 * MS) && !led_is_lit(LED_FAST_BLINK, 100 * MS));
    CHECK(led_is_lit(LED_SOLID, 12345678));
}

static void test_sensors(void)
{
    CHECK(median_int((int[]){5, 1, 9}, 3) == 5);
    CHECK(median_int((int[]){10, 1000, 20, 30}, 4) == 25);        // one spike is ignored
    CHECK(median_int(NULL, 0) == 0);
    CHECK(tds_from_mv(0, 1000) == 0);
    CHECK(NEAR(tds_from_mv(1000, 1000), 367.475, 0.01));          // (133.42-255.86+857.39)*0.5
    CHECK(NEAR(tds_from_mv(1000, 1100), 404.2225, 0.01));

    CHECK(tds_connected(500, 495) && tds_connected(0, 0) && tds_connected(2300, 2290));
    CHECK(!tds_connected(3100, 0) && !tds_connected(2500, 20));
    CHECK(tds_connected(1610, 300) && NEAR(tds_from_mv(562, 1000), 212.36, 0.01));   // from the real board

    char json[1200];
    const telemetry_sample_t t[2] = {{1767140000123ULL, {212.36, 0.001, 0.304, 330, 99.9848}},
                                     {1767140001123ULL, {99999, 99999, 9999999.1234, 999999999, 100}}};
    int len = telemetry_json(json, sizeof(json), 255, t, 2);
    CHECK(len > 0 && len == (int)strlen(json) && json[len - 1] == '}');
    CHECK(strncmp(json, "{\"reqId\":\"255\",\"data\":[{\"variable\":\"tds\",\"value\":212.3600,\"timestamp\":1767140000123},{", 85) == 0);
    CHECK(strstr(json, "{\"variable\":\"filterhealth\",\"value\":100.0000,\"timestamp\":1767140001123}]}") != NULL);
    CHECK(telemetry_json(json, len, 255, t, 2) == -1 && telemetry_json(json, 30, 255, t, 2) == -1);
    CHECK(telemetry_json(json, len + 1, 255, t, 2) == len);
    printf("%s\n", json);

    usb_detect_t u = {0};
    CHECK(!usb_detect_update(&u, 3.9f, 0) && !usb_detect_update(&u, 3.9f, 900 * MS));
    CHECK(!usb_detect_update(&u, 5.0f, 1000 * MS) && !usb_detect_update(&u, 5.0f, 1290 * MS));
    CHECK(usb_detect_update(&u, 5.0f, 1300 * MS) && u.present);
    CHECK(!usb_detect_update(&u, 3.6f, 2000 * MS) && !usb_detect_update(&u, 3.6f, 3000 * MS));
    CHECK(!usb_detect_update(&u, 0.1f, 3100 * MS) && !usb_detect_update(&u, 5.0f, 3200 * MS));   // short dip
    CHECK(!usb_detect_update(&u, 0.1f, 3300 * MS) && usb_detect_update(&u, 0.1f, 3600 * MS) && !u.present);

    // Dev's reference: flow = pulses_in_1s * 2 / 286 L/min, volume = flow / 60 litres.
    flow_window_t w = {0};
    float lpm = 0;
    for (int i = 0; i < 5; i++) {
        lpm = flow_window_add(&w, 143, 1000 * MS, 8580);
    }
    CHECK(NEAR(lpm, 143 * 2 / 286.0, 1e-4));
    CHECK(NEAR(143 / 8580.0, 143 * 2 / 286.0 / 60.0, 1e-9));
    for (int i = 0; i < 5; i++) {
        lpm = flow_window_add(&w, 0, 1000 * MS, 8580);
    }
    CHECK(lpm == 0);

    double used = 1999.9;
    CHECK(filter_add(&used, 0.3, 2000) && NEAR(used, 0.2, 1e-6));  // remainder is kept
    CHECK(!filter_add(&used, 1, 2000) && NEAR(used, 1.2, 1e-6));
    CHECK(filter_percent(0, 2000) == 100 && NEAR(filter_percent(500, 2000), 75, 1e-4));
}

static void test_link_watch(void)
{
    const int64_t s = 1000 * MS;
    link_watch_t w = {0};
    for (int i = 0; i < 10; i++) {                               // slow server, but it answers
        link_watch_timeout(&w);
        link_watch_timeout(&w);
        CHECK(!link_watch_should_reconnect(&w, i * 10 * s));
        link_watch_reply(&w);
    }
    int64_t t = 100 * s, last = 0;
    const int gaps[] = {60, 120, 240, 480, 480};                 // silent for good: back off
    for (int i = 0; i < 6; i++) {
        for (int k = 0; k < 3; k++) {
            CHECK(!link_watch_should_reconnect(&w, t));
            link_watch_timeout(&w);
        }
        while (!link_watch_should_reconnect(&w, t)) {
            t += s;
        }
        CHECK(i == 0 ? t == 100 * s : t - last == gaps[i - 1] * s);
        CHECK(!link_watch_should_reconnect(&w, t));              // once per stall
        last = t;
    }
    link_watch_timeout(&w);
    link_watch_timeout(&w);
    link_watch_new_link(&w);                                     // old timeouts don't count
    link_watch_timeout(&w);
    CHECK(!link_watch_should_reconnect(&w, t + 10000 * s));
}

static void test_log_queue(void)
{
    static log_queue_t q;
    static log_item_t it;
    char text[32];
    CHECK(!log_queue_front(&q, &it));
    log_queue_push(&q, "alert", 1, true, -1);
    for (int i = 0; i < 25; i++) {
        snprintf(text, sizeof(text), "n%d", i);
        log_queue_push(&q, text, i, false, -1);
    }
    CHECK(q.count == LOG_QUEUE_SIZE);
    CHECK(log_queue_front(&q, &it) && !strcmp(it.text, "alert"));  // the alert survived
    CHECK(!strcmp(q.items[1].text, "n6") && !strcmp(q.items[19].text, "n24"));
    log_queue_remove(&q, it.id);
    log_queue_remove(&q, it.id);                                   // second time does nothing
    CHECK(q.count == 19 && log_queue_front(&q, &it) && !strcmp(it.text, "n6"));
    char big[400];
    memset(big, 'x', sizeof(big) - 1);
    big[399] = 0;
    log_queue_push(&q, big, 0, false, -1);
    CHECK(strlen(q.items[19].text) == LOG_TEXT_MAX - 1);
}

static void test_storage(void)
{
    ro_counters_t c = {1, 2, 3};
    CHECK(storage_init() == ESP_OK);
    CHECK(storage_load_counters(&c) == ESP_OK && c.pump_seconds == 0 && c.total_litres == 0);
    const ro_counters_t in = {5000000000ULL, 1234.56789, 1999.875};
    CHECK(storage_save_counters(&in) == ESP_OK && storage_load_counters(&c) == ESP_OK);
    CHECK(c.pump_seconds == in.pump_seconds && c.total_litres == in.total_litres &&
          c.filter_used_l == in.filter_used_l);

    // A blob written by newer firmware with extra fields must still load after a rollback.
    uint8_t blob[64] = {0};
    size_t len = sizeof(blob);
    nvs_handle_t h;
    CHECK(nvs_open("ro", NVS_READWRITE, &h) == ESP_OK);
    CHECK(nvs_get_blob(h, "counters", blob, &len) == ESP_OK && len == 32);
    blob[0] = 2;
    memset(blob + 32, 0xAB, 32);
    CHECK(nvs_set_blob(h, "counters", blob, 64) == ESP_OK);
    CHECK(storage_load_counters(&c) == ESP_OK && c.total_litres == in.total_litres);

    CHECK(storage_get_flag(STORAGE_FLAG_ATTACK) == 0);
    CHECK(storage_set_flag(STORAGE_FLAG_ATTACK, 1) == ESP_OK && storage_get_flag(STORAGE_FLAG_ATTACK) == 1);
    storage_ota_rec_t r = {.deployment_id = {1, 2, 3}, .version = "1.0.1", .installed = 1}, out;
    CHECK(!storage_get_ota_rec(&out));
    CHECK(storage_clear_ota_rec() == ESP_OK);
    CHECK(storage_set_ota_rec(&r) == ESP_OK && storage_get_ota_rec(&out) && !memcmp(&r, &out, sizeof(r)));
    CHECK(storage_clear_ota_rec() == ESP_OK && !storage_get_ota_rec(&out));
    const uint8_t dep_a[16] = {1, 2, 3}, dep_b[16] = {1, 2, 4};
    CHECK(!storage_is_last_deployment(dep_a));
    CHECK(storage_set_last_deployment(dep_a) == ESP_OK);
    CHECK(storage_is_last_deployment(dep_a) && !storage_is_last_deployment(dep_b));
    CHECK(storage_set_last_deployment(dep_b) == ESP_OK && !storage_is_last_deployment(dep_a));
}

void app_main(void)
{
    test_debounce();
    test_taps();
    test_button();
    test_debug_sm();
    test_line();
    test_led();
    test_sensors();
    test_link_watch();
    test_log_queue();
    test_storage();
    printf("RESULT: %d checks, %d failed\n", s_checks, s_failed);
}
