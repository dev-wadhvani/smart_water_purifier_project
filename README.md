# Smart RO water purifier firmware

ESP32-S3 (WROOM-1 N8R2), ESP-IDF 6.0.2. The full specification is in [CLAUDE.md](CLAUDE.md), the wiring in [GPIO_TABLE.md](GPIO_TABLE.md).

**Keep this repository private.** The Anedya keys and the debug password are in `main/main.c` and `CLAUDE.md`.

## Set up

1. Wire the board as in `GPIO_TABLE.md`. Fit the 10 kΩ resistors from GPIO10 and GPIO11 to GND.
2. **Remove the 3V3 jumper before you plug in USB.** Only one supply may drive the board.
3. In an ESP-IDF 6.0.2 terminal, in this folder:

   ```
   idf.py set-target esp32s3
   idf.py menuconfig            # "Smart RO Configuration": SoftAP or Bypass
   idf.py build
   idf.py -p COMx erase-flash   # first time only, also wipes totals and Wi-Fi
   idf.py -p COMx flash monitor
   ```

`set-target` recreates `sdkconfig`, so run it once and use `menuconfig` afterwards.

## In Anedya

- Create five float variables: `tds`, `flowrate`, `waterconsumption`, `pumpruntime`, `filterhealth`.
- The ValueStore keys `Tank` and `Debug` are created by the device.

## Connect to Wi-Fi

1. The LED is solid red and a hotspot `PROV_xxxxxx` is open.
2. Open Espressif's **ESP SoftAP Prov** app and join the hotspot. The LED blinks blue quickly.
3. Enter the proof of possession, `abcd1234` by default, and pick your Wi-Fi.
4. On success the LED is solid blue for 2 s and the device restarts.

To delete the credentials, hold BOOT for 10 s. The LED blinks red from 5 s on; letting go before 10 s cancels. Totals are kept.

## LED

| LED | Meaning |
|---|---|
| Green | Online (connected to Anedya) |
| White | Offline, pumps still work |
| Blinking slowly | Tank empty |
| Solid green or white | Tank full |
| Solid red | Not provisioned, or credentials just deleted |
| Fast blue, then solid blue | Provisioning, then success |
| Fast red | BOOT held, letting go cancels |

## Debug console

UART0 at 115200 baud. It stays silent until the debug password is entered, then prints a status block every second. A silent monitor is correct behaviour. A few lines from the chip's ROM at reset cannot be hidden, and a crash still prints its backtrace.

After 5 wrong passwords the state is `AttackAlert!!`. Only the correct password clears it.

## Calibration

- **Flow:** collect a measured volume in a jug and compare it with the change in `waterconsumption`.
  New `RO_FLOW_PULSES_PER_LITRE` = old value × reported litres ÷ real litres.
  The default of 8580 comes from the reference code (`pulses × 2 / 286` L/min) and has not been checked against a jug.
- **TDS:** new `RO_TDS_K_X1000` = old value × real ppm ÷ reported ppm.

## Over-the-air update

1. Raise `FIRMWARE_VERSION` at the top of `main/main.c` and build.
2. In Anedya, upload `build/smart_ro.bin` with any asset version. The device installs every new deployment, even with the same or an older version. Each deployment is tried once.
3. Create a deployment. The device checks at boot and every 5 minutes, waits until both pumps are off, installs and restarts.

Anedya offers the **oldest** open deployment first, so abort old ones before creating a new one. Otherwise the device installs the old file first. The `fw` line in the console shows the version inside the file, which can differ from the asset version typed in Anedya. The console locks again after the restart; once unlocked, its `OTA:` line shows how the last update ended.

The new firmware has 5 minutes to get online and send a heartbeat. If it does not, or if it crashes or loses power in that time, the old version comes back and `failure` is reported.

## Tests

`test_apps/logic` tests the decision logic and the saved data. It needs no wiring. It runs on QEMU or on a board, where it replaces the firmware and uses the same NVS area, so **do not run it on a device whose totals you want to keep**.

```
cd test_apps/logic
idf.py build qemu monitor
```

## Code

| Component | Job |
|---|---|
| `board` | GPIO numbers, nowhere else |
| `app_state` | Shared snapshot and events |
| `storage` | NVS |
| `control` | Pumps, float, touch, BOOT button, OTA lock |
| `sensors` | TDS, USB voltage, flow, 5 s save |
| `debug_lock` | Log gate, password, status block |
| `status_led` | LED patterns |
| `net` | Provisioning or bypass, reconnect, time |
| `cloud` | The only user of the Anedya SDK |
| `ota` | Check, install, verify, roll back |
