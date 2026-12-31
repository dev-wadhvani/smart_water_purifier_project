#include "sensor_logic.h"

#include <math.h>

#define MEDIAN_MAX 32

int median_int(const int *samples, size_t n)
{
    int v[MEDIAN_MAX];
    if (n == 0) {
        return 0;
    }
    if (n > MEDIAN_MAX) {
        n = MEDIAN_MAX;
    }
    for (size_t i = 0; i < n; i++) {        // insertion sort
        int x = samples[i];
        size_t j = i;
        for (; j > 0 && v[j - 1] > x; j--) {
            v[j] = v[j - 1];
        }
        v[j] = x;
    }
    return n % 2 ? v[n / 2] : (v[n / 2 - 1] + v[n / 2]) / 2;
}

float tds_from_mv(int median_mv, int k_x1000)
{
    // Same steps as DFRobot's GravityTDS library: voltage -> EC -> EC at 25 C -> TDS.
    const float temperature = 25.0f;       // there is no temperature sensor
    float k = k_x1000 / 1000.0f;           // the library's kValue
    float v = median_mv / 1000.0f;
    float ec = (133.42f * v * v * v - 255.86f * v * v + 857.39f * v) * k;
    float ec25 = ec / (1.0f + 0.02f * (temperature - 25.0f));
    float ppm = ec25 * 0.5f;               // the library's TdsFactor
    return ppm > 0 ? ppm : 0;
}

bool tds_connected(int pulled_up_mv, int pulled_down_mv)
{
    // The sensor's output goes through about 20k plus a rectifier, so even a good one moves by
    // 1.3 V or so (measured). An open pin moves by nearly the whole 3.3 V.
    return pulled_up_mv - pulled_down_mv < 2300;
}

bool usb_detect_update(usb_detect_t *u, float volts, int64_t now)
{
    bool raw = u->present ? volts >= 3.5f : volts > 4.0f;
    if (raw == u->present) {
        u->pending = false;
        return false;
    }
    if (!u->pending) {
        u->pending = true;
        u->since = now;
    }
    if (now - u->since < 300000) {
        return false;
    }
    u->present = raw;
    u->pending = false;
    return true;
}

float flow_window_add(flow_window_t *w, uint32_t pulses, int64_t span_us, int pulses_per_litre)
{
    w->pulses[w->next] = pulses;
    w->span_us[w->next] = span_us;
    w->next = (w->next + 1) % FLOW_WINDOW;

    uint64_t sum = 0;
    int64_t span = 0;
    for (int i = 0; i < FLOW_WINDOW; i++) {
        sum += w->pulses[i];
        span += w->span_us[i];
    }
    if (span <= 0 || pulses_per_litre <= 0) {
        return 0;
    }
    return (float)((double)sum / pulses_per_litre / (span / 60e6));
}

bool filter_add(double *used_l, double add_l, double capacity_l)
{
    *used_l += add_l;
    if (*used_l < capacity_l) {
        return false;
    }
    *used_l = fmod(*used_l, capacity_l);
    return true;
}

float filter_percent(double used_l, double capacity_l)
{
    double pct = 100.0 * (1.0 - used_l / capacity_l);
    return (float)(pct < 0 ? 0 : pct > 100 ? 100 : pct);
}
