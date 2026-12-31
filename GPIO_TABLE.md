# Smart RO – ESP32-S3 GPIO Table

Board: ESP32-S3 DevKit with an **ESP32-S3-WROOM-1 N8R2** module (8 MB flash, 2 MB quad PSRAM)
Pump driver: one MOSFET trigger module per pump (on/off control)

## Pin rules for this board
- **Strapping pins not used:** GPIO 3, 45, 46. GPIO 0 is used only as the onboard BOOT button input, read after startup and never driven.
- **USB pins not used:** GPIO 19 (D−) and GPIO 20 (D+).
- **UART0 not used:** GPIO 43 (TX) and GPIO 44 (RX), kept for the serial monitor and flashing.
- **Not used:** GPIO 35, 36, 37. They are free on N8R2, but modules with octal PSRAM (such as N16R8) need them, so leaving them alone keeps both modules usable.
- **Analog reads on ADC1 only** (GPIO 1 to 10). ADC2 (GPIO 11 to 20) doesn't work while Wi-Fi is on.
- Every pin is 3.3 V only. No pin may see 5 V.

## Pin map (Dev's final, Dec 2026)

| # | Function | GPIO | Direction | Type | Pull / extra parts | Active level | Notes |
|---|----------|------|-----------|------|--------------------|--------------|-------|
| 1 | TDS sensor | **GPIO4** | Input | ADC1_CH3 | None | Analog 0 to 2.3 V | Gravity TDS module on 3.3 V. Use 11 dB attenuation. |
| 2 | Voltage sensor (USB detect on 5Vin) | **GPIO5** | Input | ADC1_CH4 | None | Analog, 5 V gives 1.0 V | 0-25 V module (ratio 5:1) across the board's 5Vin pin and GND. Above 4.0 V means the laptop USB is plugged in. |
| 3 | Flow sensor (blue RO hall sensor) | **GPIO6** | Input | Digital, pulse counter (PCNT) | Internal pull-up. No divider, sensor runs on 3.3 V | Pulses, count on rising edge | Sits between the RO membrane and the tank. |
| 4 | Float switch | **GPIO7** | Input | Digital | External 10 kΩ pull-up to 3.3 V, switch to GND | **LOW = tank empty (RO pump ON), HIGH = tank full** | Debounce 1 s in software. A disconnected switch reads full, so the pump stops. |
| 5 | Touch sensor (TTP223) | **GPIO15** | Input | Digital | None (TTP223 drives the line) | HIGH = touched | Power the TTP223 from 3.3 V. |
| 6 | RO pump (MOSFET module SIG/TRIG) | **GPIO11** | Output | Digital | **10 kΩ from pin to GND** | HIGH = pump ON | Keeps the pump OFF while the S3 boots and the pin floats. |
| 7 | Tap pump (MOSFET module SIG/TRIG) | **GPIO10** | Output | Digital | **10 kΩ from pin to GND** | HIGH = pump ON | Same as the RO pump. |
| 8 | BOOT button (delete Wi-Fi credentials) | **GPIO0** | Input | Digital | Internal pull-up | LOW = pressed | Onboard. Hold 10 s to delete. Do not hold while powering on. |
| 9 | Onboard RGB LED (WS2812) | **GPIO48** | Output | RMT | None | Data | RGB pad is soldered. Some clone boards use GPIO38. |

Except for the onboard BOOT button on GPIO0, none of these are strapping, USB or UART0 pins, and none are the octal-PSRAM pins.

## Free pins left for later
GPIO 1, 2, 8, 9 (ADC1, good for more analog sensors), 12, 13, 14, 16, 17, 18, 21, 38, 39, 40, 41, 42, 47
- GPIO 8/9 are the usual I2C SDA/SCL for an OLED or LCD.

## Pump wiring (one MOSFET module per pump)
```
5 V adapter (+) ──── Pump (+)
Pump (−) ──── MOSFET module OUT− / DRAIN
MOSFET module OUT+ / V+ ──── 5 V adapter (+)  (module dependent, check silkscreen)
MOSFET module GND / VIN− ──── adapter GND ── common with ESP32 GND
ESP32 GPIO ──── module SIG / TRIG / PWM
GPIO ──[10 kΩ]── GND
Flyback diode (1N5819 / 1N4007) across each pump: cathode to Pump (+), anode to Pump (−)
```

## Power circuit
```
5 V adapter (JST) ──┬──► Pump V+ (via MOSFET modules)
                    └──► External AMS1117 module ──[jumper]──► board 3V3 pin
Laptop USB ──► board USB ──► board 5Vin pin ──► voltage sensor ──► GPIO5
All GNDs common.
```
- **Remove the jumper before you plug in USB.** Otherwise the board's onboard regulator and the external AMS1117 both drive 3V3, which Espressif says not to do (USB, 5V pin and 3V3 pin are separate supply options).
- **IN-OUT pad:** soldered, and 5Vin now reads USB 5 V correctly.
