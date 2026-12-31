# ESP32-S3 `uart_boot` Port (Hardware RMT Open-Drain)

ESP32-S3 port of [`DavidBuchanan314/ILCE-7M4-RE`](https://github.com/DavidBuchanan314/ILCE-7M4-RE) `tools/uart_boot` (`uart_boot.ino` + `serialboot.pio`), using the ESP32-S3 **hardware RMT peripheral** (`RMT_CHANNEL_0` @ 80 MHz, 12.5 ns resolution) for open-drain serial-boot waveform generation.

## Upstream Credit & License

- **Upstream project:** [DavidBuchanan314/ILCE-7M4-RE](https://github.com/DavidBuchanan314/ILCE-7M4-RE) (`tools/uart_boot` and `scripts/push_payload.py`)
- **License:** MIT License — `Copyright (c) 2026 David Buchanan` and `Himpq and Pilot contributors`. See root [`NOTICE.md`](../../NOTICE.md).

## Hardware Wiring (1.8V Safe Open-Drain)

`MULTI_TX` and `MULTI_RST` are configured as **true hardware open-drain** (`pad_driver = 1`, internal pull-ups/pull-downs disabled), so the ESP32-S3 never drives 3.3V into the camera's 1.8V logic.

### A6700 (ILCE-6700) Single USB-C 24P Breakout Wiring

On the A6700, the BootROM serial-boot input is exposed on the **A-side D−** pin of the USB-C port when VBUS and both CC lines are powered with standard 56 kΩ Rp pull-ups:

| ESP32-S3 Pin | Series Resistor | USB-C 24P Breakout Pin | Notes |
| :--- | :--- | :--- | :--- |
| `5V` (VBUS) | Direct | `VBUS` | 5V from PC USB |
| `5V` (VBUS) | `56 kΩ` | `A5` (CC1) | Standard Type-C Rp pull-up |
| `5V` (VBUS) | `56 kΩ` | `B5` (CC2) | Standard Type-C Rp pull-up (separate resistor, do not short A5/B5) |
| `GND` | Direct | `GND` | Common ground |
| `GPIO4` (`MULTI_TX`) | `470 Ω` | `A-side D−` (next to A8) | Hardware RMT open-drain (no external pull-up) |

> **Warning:** Double-check polarity and continuity with a multimeter before connecting to the camera. Never connect 5V directly to `GPIO4`. Do **not** define `UART_TX` unless an external 3.3V ↔ 1.8V level shifter is installed.

## Architecture & Timing

- **Hardware RMT TX (`RMT_CHANNEL_0`, `clk_div = 1`, 80 MHz APB)**:
  - Generates cycle-exact open-drain transitions without CPU bit-bang jitter (avoiding the BootROM's `0.25 µs` edge debounce filter):
    - **4 kHz carrier**: 10,000 ticks LOW (125 µs) + 10,000 ticks HIGH/released (125 µs), driven in hardware TX loop mode.
    - **2 kHz preamble**: 30 cycles of 20,000 ticks LOW (250 µs) + 20,000 ticks HIGH/released (250 µs).
    - **48,000 baud 8O1 bitstream**: 1,667 ticks/bit (20.833 µs), LSB-first start + 8 data + odd parity + stop + 32-bit word padding, followed by clean transition back to 4 kHz carrier.
  - Because `rmt_config()` resets pin pad mode to push-pull, open-drain (`GPIO.pin[MULTI_TX].pad_driver = 1`, `GPIO_FLOATING`, `PIN_INPUT_ENABLE`) is explicitly re-applied after configuration.
- **On-chip Loopback Self-Test (`CMD_SELFTEST = 0x08`)**:
  - Uses `RMT_CHANNEL_4` RX on the same `GPIO4` pad to verify preamble timing, edge count, and 8O1 parity decoding without external hardware.
- **Protocol (`uart_boot 1`)**:
  - `CMD_PING (0x01)`, `CMD_RESET (0x02)`, `CMD_CARRIER (0x03)`, `CMD_BLOB (0x04)`, `CMD_BAUD (0x05)`, `CMD_UART (0x06)`, `CMD_SENSE (0x07)`, `CMD_SELFTEST (0x08)`.
  - `esp_log_level_set("*", ESP_LOG_NONE)` suppresses ESP-IDF ASCII logs on the binary USB-CDC stream.

## Verified A6700 Cold-Boot Trigger Flow

1. Keep the camera **powered OFF** (with battery inserted).
2. Start `push_payload.py` on the PC — the ESP32-S3 turns on the 4 kHz carrier and enters `ARMED` mode:
   ```powershell
   python push_payload.py --port COM16 --auto-arm --start-delay 0.5 --unlock 0x2CF25621 --payload ..\a6700\build\fastboot_a6700.bin
   ```
3. Plug the 24P breakout into the powered-off camera.
4. **Power ON** the camera. `--auto-arm` detects the camera's 1.8V pull-up on `GPIO4` during released carrier half-cycles (`TRIGGERED`), waits `--start-delay 0.5` s, and streams all records (~11 s for ~38 KB).
5. Wait for the camera's LED to enter **1 Hz slow heartbeat** (payload running).
6. **Unplug the 24P breakout** (LED switches to 5 Hz fast blink), then connect a standard **USB-A to USB-C data cable** to the PC.
7. Once enumerated (`VID_18D1&PID_4EE0`), the LED turns off when idle and `fastboot devices` lists the camera.

### BootROM Blink-Code Reference

| Blink Pattern | Code | Meaning |
| :--- | :--- | :--- |
| 1 short | `0x1001` | Records accepted, no `SET_ENTRY` flag (expected for `--self-test`) |
| 12 short | `0x100C` | Framing / bit-stability error (preamble edge or data bit) |
| 13 short | `0x100D` | Odd parity error |
| 1 long + 3 short | `0x2003` | CRC mismatch |
| 1 long + 4 short | `0x2004` | 1.44 s preamble / record budget timeout |

`X` long blinks = `(code >> 12) - 1`, `Y` short blinks = `code & 0xFFF`.

## Building & Flashing (`esp32_uart_boot.ino`)

### PlatformIO (ESP32-S3, verified)

```ini
[env:esp32s3]
platform = espressif32
board = esp32-s3-devkitc-1
framework = arduino
board_build.f_cpu = 240000000L
build_flags =
    -DARDUINO_USB_MODE=1
    -DARDUINO_USB_CDC_ON_BOOT=1
```

### Arduino IDE

1. Open `esp32_uart_boot.ino`.
2. Select **ESP32S3 Dev Module**, enable **USB CDC On Boot: Enabled**, CPU Frequency **240 MHz**.
3. Flash to the board.
