# Power & battery — what was wrong and what changed

I could not measure current on the real watch, so the causes below come from reading the
code, the sdkconfig and the Waveshare schematic. The new firmware logs battery data every
minute so you can verify the result (see "How to check").

## Why the battery emptied

| # | Cause (found in the code/config) | Effect |
|---|---|---|
| 1 | The display **never turned off** on idle (only auto-lock ran). AMOLED is the biggest consumer. | Constant 60-120 mA |
| 2 | `CONFIG_BT_CTRL_MODEM_SLEEP` was **off** | BLE radio never slept between events — the "pair a device and it drains" symptom |
| 3 | BLE TX power ≈ +7 dBm, **fast advertising forever**, restart after every disconnect, **no connection parameters** (host default 7.5-15 ms, latency 0) | Radio busy continuously |
| 4 | CPU fixed at 160 MHz, loop polled I2C every 8 ms, IMU every 50 ms, never sleeping | Constant CPU load |
| 5 | My audio port left the **ES8311 codec, I2S clock and DMA running forever** | A few mA permanently (regression I introduced) |
| 6 | "Power off" used **deep sleep**. On this board the AMOLED supply rails, the audio analog rail and sensors all come from the AXP2101 and **stay powered in deep sleep** (schematic: VL1/VL2 3.3 V, VL3 1.8 V, VL 1.2/2.8 V, A3V3) | Battery kept draining while "off" |
| 7 | Battery % used a 6-point linear curve and trusted the gauge blindly; PMU discharge cutoff left at the 2.6 V default | Wrong %, and the cell could be over-discharged |

Note: BLE alone cannot draw ~1.2 A (600 mAh in 30 min). Real drain with the causes above is
roughly 150-250 mA (about 2.5-4 h); a faster "drop" on screen means the % readout was also wrong.

## What changed

* **Screen policy** (`power_manager.*`): ACTIVE → dim after 15 s → OFF after 30 s. Tap / BOOT / PWR wakes it
  (the waking touch is ignored). PWR short press = screen off. Stays lit during BLE pairing and the
  dashboard code screen. The vault still auto-locks while the screen is dark.
* **CPU**: 160 MHz active, 80 MHz while the screen is off **and USB is not connected**. Loop delay 8 ms → 50 ms when dark.
* **BLE**: modem sleep ON, 0 dBm, 30 s fast advertising then slow (1-1.5 s), connection 30-50 ms / latency 3 / 4 s timeout.
* **Audio**: codec + I2S clock only run while a tone plays; powered down 2 s later with Espressif's `es8311_suspend` sequence.
* **Power off = real power off**: `PmuManager::powerOff()` cuts all AXP2101 rails (µA). Press **PWR** to start again
  (BOOT no longer wakes it). Deep sleep remains only as a fallback.
* **Battery**: charger set to 4.2 V / 300 mA / 25 mA termination; discharge cutoff 3.1 V; % from a 21-point Li-ion curve,
  median-filtered and smoothed, cross-checked with the AXP2101 gauge, never jumps (falls 1 %/step, rises only while charging).
  Edit the numbers in `board_config.h` (`PMU_*`) if your pack is not 600 mAh.

## How to check
1. `pio device monitor` — once a minute you get:
   `[PWR] state=OFF cpu=80MHz [PMU] vbat=3871 mV gauge=58% shown=61% charging=0 usb=0 battery=1`
2. Fully charge, unplug, leave the screen to time out, and compare `vbat` after 1 hour:
   a healthy result is a few tens of mV, not hundreds.
3. If `gauge` and `shown` differ by a lot, send me the lines — the estimator can be re-tuned from them.

## v7.1 + Agent 2 (supersedes the screen and CPU bullets above)
* "Screen timeout" is now the time until the screen goes dark (AOD or off); it dims shortly before.
* `esp_pm`: 240/80 MHz, plus light sleep while dark and no USB (needs the co5300 change).
* Battery log: one line a minute to flash on battery, printed when USB is reconnected.
* Not measured on hardware yet. No CO5300 low-power mode; no interrupt wake (50 ms polling).
