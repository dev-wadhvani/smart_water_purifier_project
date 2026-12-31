# CLAUDE.md: Smart RO Water Purifier firmware (ESP32-S3, ESP-IDF 6.0.2)

You are building the complete firmware for a college-project smart RO (reverse osmosis) water purifier. This file is the specification. Dev is the owner. Where this file and your own preference differ, follow this file.

**Before you write code**
1. Dev will paste **reference code for the flow sensor** in the prompt. Take the pulses-per-litre constant (and any formula) from it. If it is missing, ask for it once, then build with the `RO_FLOW_PULSES_PER_LITRE` placeholder and say clearly that flow is uncalibrated.
2. If the reference code is Arduino-style (interrupts, `millis()`), port its maths, not its structure. The project is pure ESP-IDF, with no Arduino component.
3. Work in the order of section 15 and compile after every phase.

---

## 1. What the device does

- Runs the RO pump while the tank is not full, and stops it when the float switch says full.
- Dispenses water with a second pump when the touch sensor is tapped.
- Measures TDS, flow rate, total water, RO pump run time and filter life, and sends them to **Anedya Cloud** every second.
- Detects a laptop plugged into USB and guards the serial debug logs with a password.
- Gets Wi-Fi credentials by SoftAP provisioning, shows its state on the RGB LED, and updates itself over the air (OTA).
- **Pumps, touch and float work fully without internet.** Nothing in the network code may block them.

## 2. Credentials (must be at the very top of `main/main.c`)

Dev wants these three in this file and as constants at the start of `main.c`, right after the includes. Pass them to the modules through init functions. Do not repeat them in other files.

```c
// ===== Device credentials =====
#define ANEDYA_CONNECTION_KEY   "e69c11b9c9c6a209d1034ea4333bbbce"
#define ANEDYA_DEVICE_ID        "b357ea14-d2ba-4922-b4df-b1ebd42a41b3"   // Physical Device ID
#define DEBUG_PASSWORD          "om1234"
```

- Anedya region: `ANEDYA_REGION_AP_IN_1`.
- Never print the connection key or the password, in any log.
- Because the keys are in the source, keep any Git repository for this project **private**.

## 3. Hardware

- Board: ESP32-S3 dev board, module **ESP32-S3-WROOM-1 N8R2** (8 MB flash, 2 MB quad PSRAM).
- The board's USB-to-UART converter is on UART0 (GPIO43/44). That is the debug console.

| Function | GPIO | Direction | Details |
|---|---|---|---|
| TDS sensor (Gravity Analog TDS, V1.0) | **4** | ADC1_CH3 | 0 to 2.3 V output, powered from 3.3 V |
| Voltage sensor (0-25 V module, 5:1 divider) | **5** | ADC1_CH4 | On the board's 5Vin pin. 5 V reads as 1.0 V |
| Flow sensor (blue RO hall sensor) | **6** | Pulse input | Powered from 3.3 V. Enable the internal pull-up (hall outputs are usually open collector) |
| Float switch | **7** | Digital input | External 10k pull-up to 3.3 V. **LOW (0) = empty, HIGH (1) = full** |
| Touch sensor (TTP223) | **15** | Digital input | HIGH while touched (default momentary mode) |
| RO pump (MOSFET trigger module) | **11** | Output | HIGH = ON |
| Tap pump (MOSFET trigger module) | **10** | Output | HIGH = ON |
| BOOT button (Wi-Fi reset) | **0** | Input, pull-up | LOW = pressed. Read only after startup |
| Onboard RGB LED (WS2812) | **48** | RMT output | Pad is soldered. Some clones use GPIO38, so make it a menuconfig option |

There is **no temperature sensor**. Use 25 °C for TDS compensation.

**Pin rules**
- Do not use strapping pins 0, 3, 45, 46 for anything new. GPIO0 is the only exception, and only as the BOOT button input. Never drive it.
- Do not use 19/20 (USB), 43/44 (UART0) or 35/36/37 (kept free so an octal-PSRAM module can be fitted later).
- Analog only on ADC1. ADC2 does not work reliably with Wi-Fi on.
- If a pin changes, update this table and `GPIO_TABLE.md` together.

**Power**
- A 5 V adapter (JST) feeds the pumps' V+ and an external AMS1117 3.3 V module, which feeds the board's 3V3 pin. The board's 5Vin pin is separate, so it only has 5 V when USB is plugged in. That is how a laptop is detected.
- USB and the external 3.3 V supply must not power the board at the same time. Dev handles this by hand. The firmware does not need to deal with it.
- With only USB connected the pumps have no supply, but the firmware still sees "tank empty", turns the RO pump output on and counts run time. That is expected on the bench.

## 4. Behaviour

### 4.1 RO pump and float switch
- GPIO7 = 0: tank **Empty**, RO pump **ON**. GPIO7 = 1: tank **Full**, RO pump **OFF**.
- Debounce: the level must be stable for 1 s before the state changes (menuconfig), so ripples don't make the pump chatter.
- Fail-safe by wiring: a removed or broken float switch reads HIGH, so the pump stops. Do not add another maximum-run-time cut-off.
- Pump outputs are set LOW as the first thing in `app_main`, before anything else runs.

### 4.2 Tap pump (touch)
- A tap is a debounced rising edge (30 to 50 ms) on GPIO15.
- 1 tap: pump ON for **2 s**. 2 or more taps together: pump ON for **4 s**.
- Taps count together when the gap between them is at most **1 s**.
- So: after the first tap, wait up to 1 s. If no second tap comes, run for 2 s. If a second tap comes, start the 4 s run immediately.
- Ignore every tap while the pump is running. They must not extend the run or start another one afterwards.
- Works whether the tank reads Empty or Full, and with no internet.

### 4.3 Flow, water consumption and filter life
- The sensor sits **between the RO membrane and the tank**, so it measures purified water going into the tank.
- Count pulses with the **PCNT** peripheral and its glitch filter, not a GPIO interrupt. Accumulate across the counter limit so nothing is lost.
- `new_litres = new_pulses / pulses_per_litre`
- **Flow rate** in L/min. RO flow is slow, so one second may hold only 0 to 3 pulses. Compute the rate over a **sliding 5 s window**, updated every second. Totals always use the exact pulse count.
- **Water consumption** in litres: cumulative total, never reset.
- **Filter life** in percent: 100 at the start, 0 after **2000 L**.
  `filter_health = 100 * (1 - filter_used_l / 2000)`
  When it reaches 0 it starts again from 100. Subtract 2000 from `filter_used_l` and keep the remainder. Water consumption keeps counting.

### 4.4 Pump run time
- Lifetime total of seconds that the **RO pump** was ON. Measure with `esp_timer_get_time()`, not by counting loop passes.

### 4.5 TDS
- ADC1 oneshot driver, 12 dB attenuation, curve-fitting calibration. Never use raw counts.
- Take a sample every 40 ms, keep the last 30, use the median, then convert:
  ```
  V     = median_mV / 1000
  compV = V / (1.0 + 0.02 * (25.0 - 25.0))      // no temperature sensor, so compV = V
  tds   = (133.42*compV^3 - 255.86*compV^2 + 857.39*compV) * 0.5   // ppm
  ```
- Same calculation as DFRobot's GravityTDS Arduino library, and `RO_TDS_K_X1000` is its kValue x1000.
- An unconnected GPIO4 floats (it showed about 193 ppm). Once a second pull the pin up, then down: if it follows by 2.3 V or more, no sensor is connected, so report 0 ppm. A good sensor moves by about 1.3 V, because its output has 20k in series. Skip the samples for 0.4 s after the check.
- Clamp negative values to 0. Provide `RO_TDS_K_X1000` in menuconfig (default 1000 = 1.000) as a calibration factor.

### 4.6 USB detection and debug lock
- Read GPIO5 with 6 dB attenuation and calibration, average about 20 samples, multiply by 5 for the 5Vin voltage.
- USB connected above **4.0 V**, disconnected below **3.5 V**, stable for 300 ms.

The Anedya ValueStore key **`Debug`** always holds one of these exact strings:

| Value | Meaning |
|---|---|
| `Locked` | Default. No USB, no logs |
| `SniffAlert!!` | USB detected, password not yet entered |
| `UnLocked` | Correct password entered, detailed logs are visible |
| `AttackAlert!!` | 5 wrong passwords |

Transitions:

| From | Event | To |
|---|---|---|
| `Locked` | USB plugged in (or already in at boot) | `SniffAlert!!`, print a password prompt |
| `SniffAlert!!` | Correct password | `UnLocked` |
| `SniffAlert!!` | 5th wrong password | `AttackAlert!!` |
| `AttackAlert!!` | Correct password | `UnLocked`, clear the wrong count |
| `AttackAlert!!` | Wrong password, USB unplugged, or restart | stays `AttackAlert!!` |
| `SniffAlert!!` or `UnLocked` | USB unplugged | `Locked` |

- **Entry is never blocked.** After 5 wrong passwords the device still accepts passwords.
- Keep the wrong count and the AttackAlert state in **NVS**, so unplugging or resetting does not clear them. Only a correct password does.
- `UnLocked` is not remembered across a restart. With USB still in, it goes back to `SniffAlert!!`.
- Password input on UART0, 115200 baud: accept CR, LF or CRLF, support backspace, do not echo characters (print `*`), cap at 32 characters, ignore empty lines.
- **Locked means silent.** Install an `esp_log_set_vprintf()` hook at the very start of `app_main` that drops everything unless the state is `UnLocked`. Only the console module may print the prompt and "wrong password" messages, using the UART driver directly.
- Use `ESP_LOGx` everywhere in our code, never `printf`, because `printf` bypasses the hook.
- When `UnLocked`, print a status block every second: TDS, flow, total litres, filter %, pump seconds, 5Vin, tank, both pumps, Wi-Fi/MQTT state, OTA state (download progress or last result), free heap, firmware version. Events log as they happen.
- The ROM boot messages before `app_main` can't be hidden this way. Set the bootloader log level to none, and **never burn eFuses** to hide the rest.

### 4.7 BOOT button (delete Wi-Fi credentials)
- Released before 5 s: nothing.
- Held 5 to 10 s: LED fast-blinks red as a warning. Released here: cancelled, the LED returns to normal.
- Held 10 s: delete the Wi-Fi credentials, LED solid red, then restart into the unprovisioned state.
- Delete with `network_prov_mgr_reset_wifi_provisioning()` or `esp_wifi_restore()`. **Never `nvs_flash_erase()`**, because that would wipe water total, pump time and filter life.
- Arm the button only after it has been seen released once since boot. A serial terminal can hold GPIO0 low through the auto-reset circuit, and that must not delete the credentials.
- In Bypass mode there is nothing to delete, so the button does nothing.

### 4.8 RGB LED
One module owns the LED. Others report state, and the LED module picks the pattern. Highest priority first:

| Priority | State | Pattern |
|---|---|---|
| 1 | Button held 5 to 10 s | Red, fast blink |
| 2 | Credentials just deleted | Red, solid |
| 3 | Provisioning successful | Blue, solid for 2 s, then restart |
| 4 | Provisioning going on (phone joined the hotspot) | Blue, fast blink |
| 5 | Not provisioned | Red, solid |
| 6 | Online, tank empty | Green, blink |
| 7 | Online, tank full | Green, solid |
| 8 | Offline, tank empty | White, blink |
| 9 | Offline, tank full | White, solid |

- "Online" means connected to Anedya over MQTT, not just to Wi-Fi.
- Fast blink: 100 ms on, 100 ms off. Normal blink: 500 ms on, 500 ms off. Keep brightness around 15 percent.

## 5. Wi-Fi and provisioning

menuconfig choice:
- **ESP SoftAP Provisioning** (default)
- **Bypass provisioning**, which shows two more fields: Wi-Fi SSID and password

**SoftAP mode**
- Component `espressif/network_provisioning` (the old `wifi_provisioning` was removed from ESP-IDF 6). Scheme `network_prov_scheme_softap`, **security version 1**. Use the ready-made **ESP SoftAP Prov** phone app from Espressif.
- Hotspot name `PROV_` + last 3 MAC bytes. Proof of possession from menuconfig, default `abcd1234`.
- No credentials saved: start the hotspot automatically at boot. LED solid red.
- Phone joins the hotspot (`WIFI_EVENT_AP_STACONNECTED`): LED fast-blinks blue. Phone leaves without finishing: back to solid red.
- Wrong Wi-Fi password (`NETWORK_PROV_WIFI_CRED_FAIL`): call `network_prov_mgr_reset_wifi_sm_state_on_failure()` so the user can retry without a reboot.
- Success (`NETWORK_PROV_WIFI_CRED_SUCCESS`): keep the hotspot up until `NETWORK_PROV_END`, so the phone app can fetch the "success" result. Then solid blue for 2 s, then `esp_restart()`. If END does not arrive within 35 s, continue anyway.
- The Wi-Fi driver saves the credentials in NVS. After the restart, connect with the saved ones.

**Bypass mode**
- Set `esp_wifi_set_storage(WIFI_STORAGE_RAM)` and use the menuconfig SSID and password. Never start the hotspot.

**Both modes**
- On disconnect, reconnect forever with a backoff of 1, 2, 4 ... up to 30 s. Never restart the device or reopen the hotspot because Wi-Fi is down.
- After getting an IP, sync time with SNTP (`esp_netif_sntp`, server `time.anedya.io`) before starting MQTT, waiting at most 15 s. Anedya replaces a timestamp of 0 with server time, so send 0 if time is not synced.

## 6. Anedya Cloud

### 6.1 Variables: all floats, every 1 s while online

| Identifier | Value |
|---|---|
| `tds` | ppm |
| `flowrate` | L/min |
| `waterconsumption` | litres, cumulative |
| `pumpruntime` | seconds, lifetime |
| `filterhealth` | percent, 100 to 0 |

Identifiers must match exactly. If offline, drop samples. Do not queue telemetry.

### 6.2 ValueStore: node scope, string values

| Key | Values |
|---|---|
| `Tank` | `Empty`, `Full` |
| `Debug` | `Locked`, `SniffAlert!!`, `UnLocked`, `AttackAlert!!` |

- Send only when the value changes, plus once after every MQTT (re)connect so the cloud is never stale.
- Use `anedya_op_valuestore_set_string()`, which writes to the device's own node.
- If a send fails, retry until the **latest** value is confirmed. Never lose an alert.

### 6.3 Heartbeat
- `anedya_device_send_heartbeat()` every **5 s** while the device is online. None while offline.
- Anedya stores heartbeats in 5 s buckets and accepts at most 60 a minute, so 5 s is a good fit.

### 6.4 Cloud logs
Send these events with `anedya_op_submit_log()`:

| Event | Example text |
|---|---|
| Device restarted | `Device restarted, reason: power-on, fw 1.0.0` (from `esp_reset_reason()`) |
| Provisioning successful | `Provisioning successful` |
| Wi-Fi credentials deleted | `WiFi credentials deleted by button` |
| USB detected | `SniffAlert: USB connected` |
| 5 wrong passwords | `AttackAlert: 5 wrong debug passwords` |
| Debug unlocked | `Debug unlocked` |
| USB removed | `USB disconnected, debug locked` |
| Tank changes | `Tank full, RO pump off` / `Tank empty, RO pump on` |
| Back online | `Back online after 135 s` |
| Filter wrapped | `Filter life reached 0, restarted at 100` |
| OTA | `OTA started 1.0.1`, `OTA success 1.0.1`, `OTA failed: <reason>`, `OTA rolled back to 1.0.0` |

- Queue up to 20 logs in RAM while offline, with the time each happened. When full, drop the oldest non-alert log first.
- "Provisioning successful" and "credentials deleted" happen just before a restart, so save a flag in NVS and send them after the next connection.
- Keep each log under 200 characters. Never put passwords or keys in a log.

### 6.5 Limits
Anedya documents 100 messages per second per device. On the real board (December 2026) it answered roughly the first 100 messages and then only about 1 per second, heartbeats included. So all five variables are sampled every second, and 2 s of samples with their own timestamps go out in one `submitdata` message. With the heartbeat that is about 0.7 messages per second.

The server can also stop answering while the connection stays open (seen on the real board: 6 replies, then none). MQTT does not notice, so after 3 requests in a row without a reply and none in between, `cloud_task` drops the connection and esp-mqtt makes a new one. At most once a minute, backing off to 8 minutes while it stays silent.

## 7. Anedya SDK: known problems, read before using it

Use component **`anedya/anedya-esp` version 0.0.16** (source: github.com/anedyaio/anedya-dev-sdk-esp-idf). These points were found by reading that source and compiling it against ESP-IDF v6.0.2 for the ESP32-S3 in December 2026.

1. **It does not compile on ESP-IDF 6.0.2 as shipped.** Two errors: a missing `#include <time.h>` in `anedya_client.c`, and a `const` warning in `anedya_op_getvaluestore.c` that is treated as an error. Do not edit `managed_components`. Fix it in the **project** `CMakeLists.txt`, after `project(...)`:
   ```cmake
   idf_component_get_property(anedya_lib anedya__anedya-esp COMPONENT_LIB)
   target_compile_options(${anedya_lib} PRIVATE
       "SHELL:-include time.h" -Wno-error=discarded-qualifiers)
   ```
   With this the SDK, provisioning, MQTT, LED strip and OTA code compiled and linked together (about 1.2 MB). That test used Git copies of the components. If the component name differs in your build, look in `managed_components/`. If a newer SDK version builds cleanly, drop the workaround.
2. **It does not declare its MQTT dependency.** MQTT left ESP-IDF in v6, so `main/idf_component.yml` must include `espressif/mqtt`.
3. **If you clone it from Git, use `--recursive`.** The `core` folder is a submodule and is otherwise empty.
4. **Don't copy its example `otaManagement.c` unchanged.** It fails to compile on this toolchain: `.deployment_id` needs `&resp.deployment_id`. It also reports success before the new firmware has proved itself, and polls every 11 s.
5. **The SDK is not thread-safe.** Only one task (`cloud_task`) may call any `anedya_*` function. Other modules post to its queue.
6. **Transaction objects must be static, never on the stack.** The SDK keeps a pointer to each `anedya_txn_t` and writes a late reply into it. Use a pool allocated once at start and never freed, with one entry per `AN_MAX_CONCURRENT_TXN` (40, in PSRAM, falling back to 12 in internal RAM). An unanswered request holds its entry for 35 s. The SDK limit is 255.
   - `memset` the entry before each use. The SDK does not clear old results.
   - The callback runs **before** the SDK releases its slot. In the callback only set a flag. Reuse the entry on a later pass of `cloud_task`, not immediately.
   - On a timeout (10 s) or a failed publish, leave the entry unused for 35 s. The SDK holds its slot for 30 s.
   - Keep 3 entries reserved for ValueStore, logs and heartbeat so telemetry can't starve them.
   - Retry `ANEDYA_ERR_LOCK_FAILED` after about 10 ms.
7. **Buffers:** set `CONFIG_AN_RX_BUFFER=4096`. The default 1024 is too small for an OTA reply with a long download URL, and such a reply is silently lost.
8. **`anedya_config_init()` stores the connection-key pointer.** The string, config and client must live forever (static).
9. SDK callbacks run in the MQTT task. Don't block, and don't call the SDK from them.
10. Floats are sent with 6 significant digits, so above 999,999 s `pumpruntime` moves in steps of 10. The value in NVS stays exact.

## 8. OTA

- Upload flow: Dev uploads `build/smart_ro.bin` in Anedya ("Firmware and Assets") with any asset version, then creates a deployment.
- **Status reports** are built in `cloud.c` with a `log` text, as in Anedya's own Arduino example. The SDK's `anedya_op_ota_update_status_req()` leaves it out, and the server refused that with code 4000.
- **Check** with `anedya_op_ota_next_req()` once after the first connection at boot, then every 5 minutes (menuconfig). A check that got no reply is repeated after 15 s.
- Install every new deployment, whatever its version (same or older too). Keep the last started deployment id in NVS (`ota_last`) and never install that one twice.
- **Install only when both pumps are off.** If a pump is running, wait and don't report anything. Anedya keeps offering the same deployment until the device reports `start` or `skipped`.
- When both are off, ask the control module for an OTA lock. It keeps both pumps off until the lock is released. Re-request the deployment if more than 50 minutes have passed, because the download link lasts 1 hour.
- Steps: save `{deployment id, version, target partition}` in NVS, report `start`, pause telemetry, download with `esp_https_ota` (certificate bundle, `buffer_size_tx = 2048` for the long URL, 10 minute limit), then restart.
- Any download error: report `failure`, clear the NVS record, release the lock and carry on. No restart needed.
- **Rollback** (`CONFIG_BOOTLOADER_APP_ROLLBACK_ENABLE=y`): the new firmware boots as "pending verify". It is good when the control task is running, the sensors read, and MQTT is connected with one successful heartbeat. Then call `esp_ota_mark_app_valid_cancel_rollback()` and report `success`.
- Not good within 5 minutes: `esp_ota_mark_app_invalid_rollback_and_reboot()`. A crash or reset in that time also rolls back.
- After a rollback, the old firmware sees that it is not running from the target partition in the NVS record. It reports `failure`, logs it and clears the record.
- Report `success` only after verification, never before the restart.
- Pumps work normally while the new firmware is being verified.

**`partitions.csv`** (8 MB flash)
```csv
# Name,   Type, SubType, Offset,   Size
nvs,      data, nvs,     0x9000,   0x10000
otadata,  data, ota,     0x19000,  0x2000
phy_init, data, phy,     0x1b000,  0x1000
ota_0,    app,  ota_0,   0x20000,  0x300000
ota_1,    app,  ota_1,   0x320000, 0x300000
```
Changing this table later needs a USB flash. OTA can't change it.

## 9. Saved data (NVS)

- Namespace `ro`. One struct blob with a version field: `pump_seconds` (uint64), `total_litres` (double), `filter_used_l` (double).
- Save every **5 s, only if something changed**. Also save before every planned restart (provisioning, credential delete, OTA). Up to 5 s can be lost in a power cut.
- Separate keys: `atk` (AttackAlert flag), `wrong_cnt`, `prov_log`, `del_log`, `ota_rec`, `ota_last`.
- If `nvs_flash_init()` returns `NO_FREE_PAGES` or `NEW_VERSION_FOUND`, erase and re-init. That is the only allowed full erase.
- New firmware must be able to read the older struct, because rollback can move between versions.

## 10. Code structure

Modular ESP-IDF components. `main.c` only holds the credentials and starts the modules, in about 100 lines.

```
smart_ro/
├── CMakeLists.txt            # project + SDK workaround (section 7)
├── CLAUDE.md, GPIO_TABLE.md, README.md
├── partitions.csv
├── sdkconfig.defaults
├── main/
│   ├── main.c                # credentials at the top, init order
│   ├── Kconfig.projbuild     # section 11
│   └── idf_component.yml     # section 12
└── components/
    ├── board/                # pins.h, only place with GPIO numbers
    ├── app_state/            # shared state snapshot + events
    ├── storage/              # NVS counters, flags
    ├── control/              # pumps, float, touch, button, OTA lock
    ├── sensors/              # ADC (tds, usb voltage), flow (PCNT)
    ├── debug_lock/           # state machine, UART password, log gate
    ├── status_led/           # WS2812 patterns
    ├── net/                  # Wi-Fi, provisioning or bypass, SNTP
    ├── cloud/                # only user of the Anedya SDK
    └── ota/                  # check, install, verify, rollback
```

**Rules**
- Each component has one public header with a small API. No `extern` globals across components.
- `control` must not depend on `net`, `cloud` or `ota`. It raises events, and others listen.
- Keep decision logic (tap counter, debounce, debug state machine, filter maths, LED priority) in plain functions with time passed in, so they can be tested without hardware.
- Check every `esp_err_t`. `ESP_ERROR_CHECK` only for init that can't fail in normal use. A cloud or Wi-Fi error must never abort.

**Tasks**

| Task | Priority | Period | Work |
|---|---|---|---|
| `control` | 10 | 10 ms | Float, touch, button, both pumps, run time |
| `sensors` | 6 | 40 ms sampling, 1 s results | TDS, USB voltage, flow, 5 s NVS save |
| `debug_console` | 4 | UART events | Password, status block |
| `cloud` | 5 | Queue + 1 s tick | All Anedya calls |
| `ota` | 3 | Every 5 min | Check and install |
| `status_led` | 2 | 50 ms | LED patterns |

- `control` never waits on a network, NVS or UART call.
- Use events, queues and `vTaskDelayUntil`. No busy loops. No heap allocation in periodic paths after init.
- Subscribe `control` to the task watchdog.

**Startup order:** pumps LOW, log gate, NVS, saved counters, LED, control, sensors, debug lock, Wi-Fi or provisioning, cloud, OTA. The pumps work within about a second of power-on, even if Wi-Fi never connects.

## 11. menuconfig ("Smart RO Configuration")

| Option | Default |
|---|---|
| Wi-Fi setup: SoftAP provisioning / Bypass provisioning | SoftAP |
| Wi-Fi SSID, Wi-Fi password (only in Bypass) | empty |
| Proof of possession (only in SoftAP) | `abcd1234` |
| `RO_FLOW_PULSES_PER_LITRE` | 8580, from Dev's reference code (`pulses * 2 / 286` L/min over 1 s). Not yet checked with a jug |
| `RO_TDS_K_X1000` | 1000 |
| Float debounce (ms) | 1000 |
| Filter capacity (L) | 2000 |
| RGB LED GPIO | 48 |
| OTA check interval (minutes) | 5 |

In Bypass mode, fail the build with a clear message if the SSID is empty.

## 12. Dependencies and sdkconfig

`main/idf_component.yml`
```yaml
dependencies:
  idf: ">=6.0.2,<6.1.0"
  anedya/anedya-esp: "==0.0.16"
  espressif/mqtt: "*"
  espressif/network_provisioning: "^1.1.0"
  espressif/led_strip: "^3.0.0"
```
Commit `dependencies.lock` so versions stay fixed after the first good build.

`sdkconfig.defaults`
```
CONFIG_IDF_TARGET="esp32s3"
CONFIG_ESPTOOLPY_FLASHSIZE_8MB=y
CONFIG_PARTITION_TABLE_CUSTOM=y
CONFIG_PARTITION_TABLE_CUSTOM_FILENAME="partitions.csv"
CONFIG_BOOTLOADER_APP_ROLLBACK_ENABLE=y
CONFIG_BOOTLOADER_LOG_LEVEL_NONE=y
CONFIG_SPIRAM=y
CONFIG_SPIRAM_MODE_QUAD=y
CONFIG_SPIRAM_IGNORE_NOTFOUND=y
CONFIG_ESP_CONSOLE_UART_DEFAULT=y
CONFIG_ESP_CONSOLE_SECONDARY_NONE=y
CONFIG_ESP_PROTOCOMM_SUPPORT_SECURITY_VERSION_1=y
CONFIG_CONN_ANEDYA_MQTT=y
CONFIG_AN_RX_BUFFER=4096
CONFIG_AN_MAX_CONCURRENT_TXN=40
CONFIG_COMPILER_OPTIMIZATION_SIZE=y
CONFIG_ESP_MAIN_TASK_STACK_SIZE=8192
CONFIG_LOG_DEFAULT_LEVEL_ERROR=y
CONFIG_LOG_MAXIMUM_LEVEL_INFO=y
```

**ESP-IDF 6 reminders:** `wifi_provisioning`, `mqtt` and `json` are no longer built in. Protocomm security 0 and 1 are off by default. Warnings are errors. Use the new drivers (`esp_adc/adc_oneshot.h`, `driver/pulse_cnt.h`), not the removed legacy ones. When unsure of an API, read the headers in `$IDF_PATH` instead of guessing.

## 13. Build and flash

```
idf.py set-target esp32s3
idf.py menuconfig          # choose SoftAP or Bypass
idf.py build
idf.py -p COMx erase-flash # first time only: also wipes saved totals and Wi-Fi
idf.py -p COMx flash monitor
```
- The firmware version is `FIRMWARE_VERSION` at the top of `main/main.c`, starting at `1.0.0`. The project `CMakeLists.txt` reads it from there into `PROJECT_VER`. Raise it for each OTA build so the logs show which one runs. OTA itself does not check it.
- Opening the monitor resets the board, then shows the password prompt. Silence until the password is entered is correct behaviour.

## 14. Acceptance checks

1. Float LOW: RO pump on, `Tank` = `Empty`. Float HIGH or unplugged: pump off, `Tank` = `Full`. Same with the router off.
2. One tap gives 2 s, two or three quick taps give 4 s, taps while running do nothing.
3. All five variables arrive every second, and a heartbeat every 5 s.
4. Measured water in a jug matches `waterconsumption` within 5 percent after calibration.
5. Power cut: totals return with at most 5 s lost.
6. Filter at 1999.9 L used wraps to 100 (use a small capacity in menuconfig to test).
7. USB in: `SniffAlert!!` and no logs. `om1234`: `UnLocked` and logs. Unplug: `Locked`.
8. Five wrong passwords: `AttackAlert!!`, still there after a restart, cleared by `om1234`.
9. Provisioning: red, fast blue, 2 s blue, restart, green. A wrong Wi-Fi password can be retried.
10. Button at 7 s then released: nothing deleted. At 10 s: solid red, restart, hotspot returns, totals intact.
11. Bypass mode connects with the menuconfig credentials and never opens the hotspot.
12. OTA waits while the RO pump runs, installs once it is off, and reports `success` after the restart.
13. OTA with a build that crashes at boot returns to the old version and reports `failure`.
14. Every event in section 6.4 appears in Anedya logs, including ones that happened offline.

## 15. Build order

1. Skeleton, partitions, `board`, `storage`, dependencies and the SDK workaround. It must compile before anything else.
2. `control` and `status_led`. Check on hardware with no network code.
3. `sensors`, using Dev's flow reference code.
4. `debug_lock` and the log gate.
5. `net`: provisioning, bypass, button reset.
6. `cloud`: variables, ValueStore, heartbeat, logs.
7. `ota` and rollback.
8. README with setup steps, then go through section 14.

After each phase, tell Dev what was compiled and what still needs checking on the real board. Never say something works on hardware unless Dev confirmed it.
