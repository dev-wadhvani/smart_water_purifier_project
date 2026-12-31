// Only owner of the RGB LED. It reads the shared state and picks the pattern itself.
#pragma once

#include "esp_err.h"

esp_err_t status_led_start(void);
