#include "led_logic.h"

led_pattern_t led_pick(const app_state_t *s)
{
    if (s->button == BUTTON_WARNING) {
        return (led_pattern_t){LED_RED, LED_FAST_BLINK};
    }
    if (s->button == BUTTON_DELETED) {
        return (led_pattern_t){LED_RED, LED_SOLID};
    }
    switch (s->net) {
    case NET_PROV_SUCCESS:  return (led_pattern_t){LED_BLUE, LED_SOLID};
    case NET_PROVISIONING:  return (led_pattern_t){LED_BLUE, LED_FAST_BLINK};
    case NET_UNPROVISIONED: return (led_pattern_t){LED_RED, LED_SOLID};
    default: break;
    }
    return (led_pattern_t){
        s->online ? LED_GREEN : LED_WHITE,
        s->tank == TANK_EMPTY ? LED_BLINK : LED_SOLID,
    };
}

bool led_is_lit(led_mode_t mode, int64_t elapsed_us)
{
    int64_t half = mode == LED_BLINK ? 500000 : 100000;
    return mode == LED_SOLID || (elapsed_us / half) % 2 == 0;
}
