// Smart RO water purifier. This file only holds the credentials and starts the modules.
#include "cloud.h"
#include "control.h"
#include "debug_lock.h"
#include "esp_log.h"
#include "net.h"
#include "ota.h"
#include "sensors.h"
#include "status_led.h"
#include "storage.h"

// ===== Firmware version =====
// Raise it for every OTA build. CMakeLists.txt reads this line, so keep its form. 31 characters at most.
#define FIRMWARE_VERSION        "1.0.7"

// ===== Device credentials =====
#define ANEDYA_CONNECTION_KEY   "e69c11b9c9c6a209d1034ea4333bbbce"
#define ANEDYA_DEVICE_ID        "b357ea14-d2ba-4922-b4df-b1ebd42a41b3"   // Physical Device ID
#define DEBUG_PASSWORD          "om1234"

static const char *TAG = "main";

// One broken module must not stop the pumps, so nothing here aborts.
static void check(const char *what, esp_err_t err)
{
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "%s failed to start: %s", what, esp_err_to_name(err));
    }
}

void app_main(void)
{
    control_pumps_off();        // before anything else runs
    debug_lock_gate_init();     // silent until the password is entered

    ro_counters_t counters;
    check("storage", storage_init());
    check("saved counters", storage_load_counters(&counters));     // zeros on failure

    check("status LED", status_led_start());
    check("control", control_start(counters.pump_seconds));
    check("sensors", sensors_start(&counters));
    check("debug lock", debug_lock_start(DEBUG_PASSWORD));
    check("network", net_start());
    check("cloud", cloud_start(ANEDYA_CONNECTION_KEY, ANEDYA_DEVICE_ID));
    check("OTA", ota_start());
}
