# GPIO Map -- Waveshare ESP32-S3-Touch-AMOLED-2.06

Board: ESP32-S3R8 (8 MB OPI PSRAM, 32 MB flash). All assignments below are the
board's fixed wiring, taken from the Waveshare documentation and checked against
Waveshare's example code (`pin_config.h`). They live in `include/board_config.h`.

| GPIO | Signal | Component | Used by firmware as |
|------|--------|-----------|---------------------|
| 0  | BOOT | Side button, active LOW | **OK button** (confirm + unlock pattern); deep-sleep wake (ext0, LOW). Strapping pin: hold at reset = download mode |
| 1  | SD_MOSI (CMD) | TF slot | SD card (SPI, HSPI/SPI3) |
| 2  | SD_SCK (CLK)  | TF slot | SD card |
| 3  | SD_MISO (D0)  | TF slot | SD card (boot strapping pin, fine at runtime) |
| 4  | QSPI_SIO0 | CO5300 AMOLED | Display QSPI (SPI2_HOST) |
| 5  | QSPI_SIO1 | CO5300 AMOLED | Display QSPI |
| 6  | QSPI_SIO2 | CO5300 AMOLED | Display QSPI |
| 7  | QSPI_SIO3 | CO5300 AMOLED | Display QSPI |
| 8  | LCD_RESET | CO5300 AMOLED | Display reset |
| 9  | TP_RESET | FT3168 touch | Touch reset |
| 10 | SYS_OUT | AXP2101 PWR key | **PWR button**, active HIGH: hold 5 s on lock screen = power off |
| 11 | QSPI_SCL | CO5300 AMOLED | Display QSPI clock |
| 12 | LCD_CS | CO5300 AMOLED | Display chip select |
| 13 | LCD_TE | CO5300 AMOLED | Tearing-effect (not used) |
| 14 | I2C SCL | Shared bus | FT3168, AXP2101, QMI8658, PCF85063, ES8311, ES7210 |
| 15 | I2C SDA | Shared bus | same |
| 16 | I2S_MCLK | ES8311 / ES7210 | Audio |
| 17 | SDCS | TF slot (DAT3) | SD card chip select |
| 18 | MOTOR | Vibration motor (via R12 + Q1) | Haptic feedback — found in the schematic, not in Waveshare's pin table |
| 19 | USB_N | Native USB | USB-CDC serial / dashboard -- do not reuse |
| 20 | USB_P | Native USB | same |
| 21 | QMI_INT1 | QMI8658 IMU | not used (IMU polled) |
| 38 | TP_INT | FT3168 touch | read in diagnostics only |
| 39 | RTC_INT | PCF85063 | not used |
| 40 | I2S_DSDIN | ES8311 | Audio data out |
| 41 | I2S_SCLK (BCLK) | ES8311 / ES7210 | Audio |
| 42 | I2S_ASDOUT | ES7210 | Mic data in (not used) |
| 43 | U0TXD | UART0 debug pad | free |
| 44 | U0RXD | UART0 debug pad | free |
| 45 | I2S_LRCK | ES8311 / ES7210 | Audio |
| 46 | PA_CTRL | NS4150B amp | Speaker amp enable (HIGH = on; only while a tone plays) |

## I2C addresses (bus on GPIO14/15, 400 kHz)

| Address | Device | Driver |
|---------|--------|--------|
| 0x18 | ES8311 codec | `audio_manager.cpp` |
| 0x34 | AXP2101 PMU | `pmu_manager.cpp` (battery %, charge state) |
| 0x38 | FT3168 touch | `display_manager.cpp` |
| 0x40 | ES7210 mic ADC | unused |
| 0x51 | PCF85063 RTC | `rtc_manager.cpp` |
| 0x6B | QMI8658 IMU | `imu_manager.cpp` (auto-rotate) |

## Hardware the original board had that this one does not

| Original (EdgeHax S3 Pro) | Replaced by |
|---------------------------|-------------|
| ILI9341 320x240 SPI TFT | CO5300 410x502 AMOLED, QSPI. UI still draws 320x240; scaled 1.5x |
| XPT2046 resistive touch | FT3168 capacitive touch (I2C) |
| 5-way joystick on a resistor ladder (GPIO6) | Touchscreen. BOOT = OK |
| TTP223 touch pad (hold = power off) | PWR button (hold 5 s) |
| DS3231 RTC | PCF85063 RTC |
| AT24C32 EEPROM | **removed** -- no EEPROM on this board (was boot-checked only) |
| MPU6050 | QMI8658 |
| INA219 | AXP2101 battery gauge |
| CS4344 DAC / passive buzzer | ES8311 codec + NS4150B speaker amp |
