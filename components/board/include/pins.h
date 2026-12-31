// The only place with GPIO numbers. Keep in step with GPIO_TABLE.md and CLAUDE.md section 3.
#pragma once

#include "sdkconfig.h"

#define PIN_TDS_ADC         4    // ADC1_CH3
#define PIN_USB_VSENSE_ADC  5    // ADC1_CH4, 5Vin through a 5:1 divider
#define PIN_FLOW            6    // hall sensor pulses
#define PIN_FLOAT           7    // LOW = empty, HIGH = full
#define PIN_TOUCH           15   // HIGH = touched
#define PIN_RO_PUMP         11   // HIGH = on
#define PIN_TAP_PUMP        10   // HIGH = on
#define PIN_BOOT_BUTTON     0    // LOW = pressed, input only, never drive it
#define PIN_RGB_LED         CONFIG_RO_RGB_LED_GPIO
#define PIN_CONSOLE_TX      43
#define PIN_CONSOLE_RX      44
