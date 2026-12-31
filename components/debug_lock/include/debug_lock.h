// Log gate, password prompt on UART0 and the one-second status block.
#pragma once

#include "esp_err.h"

void debug_lock_gate_init(void);                     // silences all logs until UnLocked
esp_err_t debug_lock_start(const char *password);    // the string must stay valid forever
