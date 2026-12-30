# ESP32 / ESP32-S3 `uart_boot` Port

Clean-room ESP32 / ESP32-S3 port of [`DavidBuchanan314/ILCE-7M4-RE`](https://github.com/DavidBuchanan314/ILCE-7M4-RE) `tools/uart_boot` (`uart_boot.ino` + `serialboot.pio`).

It implements the exact upstream `uart_boot 1` host protocol and open-drain serial boot waveform so it works directly with `ILCE-7M4-RE`'s [`scripts/push_payload.py`](https://github.com/DavidBuchanan314/ILCE-7M4-RE/blob/main/scripts/push_payload.py) (for example, pushing bare-metal payloads such as `payloads/fastboot`).

## Upstream Credit & License

- **Upstream project:** [DavidBuchanan314/ILCE-7M4-RE](https://github.com/DavidBuchanan314/ILCE-7M4-RE) (`tools/uart_boot` and `scripts/push_payload.py`)
- **License:** MIT License — `Copyright (c) 2026 David Buchanan` and `Himpq and Pilot contributors` (ESP32 / ESP32-S3 port and Windows host script).
- **Attribution notice:** Any human or AI-agent reuse must retain the MIT license notice and credit both `DavidBuchanan314/ILCE-7M4-RE` and `Pilot` (see root `AGENTS.md` and `NOTICE.md`).

## Hardware Wiring (1.8V Safe Open-Drain)

`MULTI_TX` and `MULTI_RST` are configured as **hardware open-drain** (`GPIO_MODE_INPUT_OUTPUT_OD`) with internal pull-ups and pull-downs disabled, so the ESP32 never drives 3.3V into the camera's 1.8V logic. `MULTI_RX` is configured as a high-impedance input with pulls disabled.

| Signal | ESP32-S3 Default | ESP32 Default | Mode | Camera Connection |
| :--- | :--- | :--- | :--- | :--- |
| `MULTI_TX` | `GPIO4` | `GPIO25` | Open-drain (no pulls) | Camera Multi-port / serial boot TX line (1.8V pulled-up by camera) |
| `MULTI_RX` | `GPIO5` | `GPIO26` | Input (no pulls) | Camera payload UART TX (optional, for console logs) |
| `MULTI_RST` | `GPIO6` | `GPIO27` | Open-drain (no pulls) | Camera reset line (optional, pulsed low for 10 µs on `CMD_RESET`) |
| `GND` | `GND` | `GND` | Common ground | Camera GND |

> **Warning:** Do **not** define `UART_TX` unless an external 3.3V ↔ 1.8V level shifter is installed on `MULTI_TX`. By default, `UART_TX` is disabled and `Serial1` only binds `MULTI_RX` (`TX = -1`).

## Architecture & Timing

- **Core 0 (`host_task`)**: Runs the binary `uart_boot 1` host protocol (`CMD_PING=0x01`, `CMD_RESET=0x02`, `CMD_CARRIER=0x03`, `CMD_BLOB=0x04`, `CMD_BAUD=0x05`, `CMD_UART=0x06`, `EVT_ACK=0x81`, `EVT_ERR=0x82`, `EVT_UART=0x83`) and UART RX forwarding (`Serial1`). Each reply packet is written in a single `Serial.write(buf, 3 + len)` call without `Serial.flush()` to avoid ESP32-S3 HWCDC stalls.
- **Core 1 (`waveform_task`)**: Generates the cycle-accurate open-drain waveform matching `serialboot_od.pio` (PIO clock = `2 * 48,000 = 96 kHz`):
  - **4 kHz carrier**: 12 PIO cycles HIGH (125 µs), 12 PIO cycles LOW (125 µs)
  - **2 kHz preamble**: 30 cycles of 24 PIO cycles LOW (250 µs) + 24 PIO cycles HIGH (250 µs)
  - **48,000 baud 8O1 bitstream**: 2 PIO cycles per bit (LSB-first start, 8 data, odd parity, stop, plus 32-bit word padding), followed by 2 PIO cycles post-bit hold before returning to carrier.
- **Log suppression**: `esp_log_level_set("*", ESP_LOG_NONE)` is called before GPIO setup so ESP-IDF never emits ASCII log lines onto the binary Serial stream.
- **Arduino-ESP32 compatibility**: Supports both Arduino-ESP32 2.x (`esp_cpu_get_ccount()`) and 3.x (`esp_cpu_get_cycle_count()`).

## Building & Flashing

### Arduino IDE

1. Open `esp32_uart_boot.ino`.
2. Select your board (e.g., **ESP32S3 Dev Module** or **ESP32 Dev Module**).
3. On ESP32-S3 using the native USB-Serial/JTAG port, enable **USB CDC On Boot: Enabled** (HWCDC mode).
4. Set CPU Frequency to **240 MHz** (exact integer divisor: `240 MHz / 96 kHz = 2500` cycles per PIO tick).
5. Flash to the board.

### PlatformIO (ESP32-S3 example)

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

## Usage with `ILCE-7M4-RE` `scripts/push_payload.py`

Clone [`DavidBuchanan314/ILCE-7M4-RE`](https://github.com/DavidBuchanan314/ILCE-7M4-RE) and run its `scripts/push_payload.py` directly against the ESP32 serial port:

```bash
python3 scripts/push_payload.py -p /dev/ttyACM0 path/to/payload.bin
```

On Windows, pass the ESP32 COM port (e.g., `-p COM5`) and `--no-forward` if you do not need interactive POSIX TTY forwarding (for example when pushing `payloads/fastboot` and interacting over USB fastboot afterwards):

```bash
python scripts/push_payload.py -p COM5 --no-forward path/to/fastboot.bin
```

Refer to `ILCE-7M4-RE`'s `scripts/push_payload.py` and `payloads/fastboot/README.md` for payload-specific options (`--addr`, `--entry`, `--unlock-code`, `--baud`, `--expect`, `--log`).
