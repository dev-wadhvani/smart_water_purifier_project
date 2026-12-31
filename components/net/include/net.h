// Wi-Fi: SoftAP provisioning or the menuconfig credentials, reconnect, and time sync.
// Posts APP_EV_NET_READY once there is an IP address and SNTP has finished or given up.
#pragma once

#include "esp_err.h"

esp_err_t net_start(void);     // returns at once, the work happens in its own task
