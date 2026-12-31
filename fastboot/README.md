# Pilot Fastboot & Serial-Boot Recovery Tooling

**English** | [简体中文](README.zh-CN.md)

Bare-metal serial-boot injection and USB-C Fastboot tooling for Sony ILCE-6700 (A6700, FW 2.00), based on [`DavidBuchanan314/ILCE-7M4-RE`](https://github.com/DavidBuchanan314/ILCE-7M4-RE).

> **Note:** The payload runs strictly in camera RAM (eSRAM) and does not modify flash on its own. Powering off or removing the battery returns the camera to normal boot.

## Directory Layout

- [`esp32/`](esp32/README.md): **ESP32-S3 hardware RMT open-drain** serial-boot bridge (`esp32_uart_boot.ino`) and Windows/Python host uploader (`push_payload.py`).
- [`a6700/`](a6700/README.md): Bare-metal **ILCE-6700 (A6700) Fastboot payload** with single USB-C D+/D- analog switch support (`GPIO17 bit 16 = 1`), `GPIO18` LED diagnostics, eMMC SDM2 partition listing, and SPACC hardware AES-XTS decryption.

---

## 1. Prerequisites

### Hardware
- **ESP32-S3 dev board** × 1 (exposing `5V/VBUS`, `GND`, `GPIO4`)
- **USB-C 24P male breakout board** × 1 (exposing `VBUS`, `GND`, `A5`, `B5`, `A-side D−`)
- **56 kΩ resistors** × 2 (one each for `A5/CC1` and `B5/CC2`)
- **470 Ω resistor** × 1 (in series between `GPIO4` and `A-side D−`)
- Short jumper wires / breadboard
- **USB-A to USB-C data cable** × 1 (for connecting the camera to the PC after injection; USB-A to USB-C is recommended over C-to-C to avoid PD/CC negotiation issues)

### Host Software
- Python 3 + `pyserial` (`pip install pyserial`)
- Android Platform Tools (`fastboot` in `PATH`)
- [Zadig](https://zadig.akeo.ie/) on Windows (if WinUSB does not bind automatically)
- `aarch64-linux-gnu-gcc` and `make` on Linux / WSL (for building `a6700/`)
- PlatformIO or Arduino IDE (for flashing the ESP32-S3)

---

## 2. Wiring & Pre-Connect Multimeter Check

`GPIO4` is configured as **hardware RMT true open-drain** (internal pulls disabled), so the ESP32-S3 never drives 3.3 V into the camera's 1.8 V logic.

| ESP32-S3 Pin | Series Resistor | USB-C 24P Breakout Pin | Notes |
| :--- | :--- | :--- | :--- |
| `5V` (VBUS) | Direct | `VBUS` | 5 V from PC USB |
| `5V` (VBUS) | `56 kΩ` | `A5` (CC1) | Standard Type-C Rp pull-up |
| `5V` (VBUS) | `56 kΩ` | `B5` (CC2) | Standard Type-C Rp pull-up (separate resistor, do not short A5/B5) |
| `GND` | Direct | `GND` | Common ground |
| `GPIO4` (`MULTI_TX`) | `470 Ω` | `A-side D−` (next to A8) | Hardware RMT open-drain (no external pull-up) |

### Multimeter Check (Before Connecting to Camera)
1. Unpowered continuity check: confirm no short between `VBUS` and `GND`, and confirm `GPIO4` is not shorted to `5V` or `GND`.
2. Plug only the ESP32-S3 into the PC (**camera disconnected**) and check DC voltages on the 24P breakout:
   - `VBUS` to `GND` ≈ `5 V`
   - `A5` and `B5` to `GND` ≈ `5 V` (each via its own 56 kΩ resistor)
   - `A-side D−` to `GND` floating/low (not 5 V)

---

## 3. Flashing ESP32-S3 & Building the Payload

### Flash ESP32-S3
Flash [`esp32/esp32_uart_boot.ino`](esp32/esp32_uart_boot.ino) via PlatformIO or Arduino IDE (see [`esp32/README.md`](esp32/README.md); enable `USB CDC On Boot`, 240 MHz CPU). Note the assigned serial port (e.g., `COM16` on Windows).

### Build A6700 Fastboot Payload
In Linux / WSL from the `fastboot/` directory:

```bash
make -C a6700
# Output: a6700/build/fastboot_a6700.bin (~38 KB)
```

---

## 4. Step-by-Step Cold-Boot Injection & Fastboot Flow

> **Key sequence:** Start the 4 kHz carrier on ESP32-S3 **first** → plug the 24P breakout while the camera is **powered OFF** → then **power ON** the camera.

1. **Prepare camera:** Insert a charged battery, keep the camera **powered OFF**, with USB-C unplugged.
2. **Arm the uploader (`ARMED`):** Run from the `fastboot/` directory (Windows example; replace `COM16` with your actual port, or `/dev/ttyACM0` on Linux/macOS):
   ```powershell
   python esp32/push_payload.py --port COM16 --auto-arm --start-delay 0.5 --unlock 0x2CF25621 --payload a6700/build/fastboot_a6700.bin
   ```
   Common flags:
   - `--port`: ESP32-S3 serial port (e.g., `COM16` on Windows, `/dev/ttyACM0` on Linux)
   - `--auto-arm`: enable 4 kHz carrier and trigger automatically when the camera pulls D− high at power-on
   - `--start-delay 0.5`: wait 0.5 s after trigger before sending the first record
   - `--unlock 0x2CF25621`: A6700 BootROM unlock word
   - `--payload`: path to the bare-metal payload binary
   - Optional transport self-test (sends 3 probe records without a payload; expect **1 short blink `0x1001`**):
     ```powershell
     python esp32/push_payload.py --port COM16 --auto-arm --self-test
     ```
   The ESP32-S3 starts the 4 kHz carrier and waits in `ARMED` mode.
3. **Plug 24P while powered OFF:** Firmly insert the 24P breakout into the powered-off camera's USB-C port (terminal should remain `ARMED`).
4. **Power ON the camera:** Flip the power switch to **ON**.
   - The BootROM pulls D− high (1.8 V); the uploader prints `TRIGGERED`, waits `--start-delay 0.5` s, and streams all records (~11 s total) with per-record `ACK`.
5. **Confirm payload entry via LED:**
   - **1 Hz slow blink** (200 ms ON / 800 ms OFF) → payload is running and waiting for USB host connection.
   - If an error blink pattern appears (e.g., 12 short or 1 long + 4 short), see troubleshooting below.
6. **Swap 24P for a USB-A to USB-C data cable:**
   - Unplug the entire 24P breakout (the LED typically switches to **5 Hz fast blink** as DWC3 sees the bus event).
   - Connect the camera directly to the PC with a **USB-A to USB-C data cable**.
   - Once enumerated, the LED turns **OFF when idle** (blinking briefly only during USB traffic).
7. **Verify Fastboot on PC:**
   ```powershell
   fastboot devices
   ```
   Expected output: `ILCE7M4-fastboot	fastboot` (upstream placeholder serial string).
   - **If empty on Windows:** Check Device Manager for `Android` / `USB\VID_18D1&PID_4EE0` with a yellow warning icon, install the **WinUSB** driver via **Zadig**, and re-run `fastboot devices`.

---

## 5. Common Read-Only Commands & Exiting

### List OEM Commands & eMMC Partitions
```powershell
fastboot oem help
fastboot oem partition
```

### Read-Only Decrypted Partition Dump (Example: `nflasha15` / `/usr`)
Hardware SPACC AES-XTS decrypts sectors on the fly:
```powershell
fastboot oem partition dump nflasha15
fastboot get_staged nflasha15.img
```
(Verified on 715 MB `nflasha15`: ~57.5 s, ~12.5 MB/s, yielding a plain ext2 image readable by `debugfs` / `e2fsck`.)

### Exiting Fastboot
Unplug the USB cable and power off / re-insert the battery to boot normally.

---

## 6. LED Indicators & Troubleshooting

### Payload 3-State LED
| Camera LED | Meaning |
| :--- | :--- |
| **1 Hz slow blink** (200 ms ON / 800 ms OFF) | Payload running; DWC3 has not seen any USB bus event yet |
| **5 Hz fast blink** (100 ms ON / 100 ms OFF) | DWC3 received a bus event; waiting for `SET_CONFIGURATION` |
| **OFF (blinks on USB traffic)** | Enumerated (`configured == 1`), in `fastboot` command loop |
| **1.5 s solid + 2/3/4 short blinks (loop)** | Stage init failed (`2`=`dwc3_core_init`, `3`=`usb_gadget_init`, `4`=`dwc3_connect`) |

### BootROM Error Blink Codes
Format: `X` long blinks = `(code >> 12) - 1`, `Y` short blinks = `code & 0xFFF`.

| Blink Pattern | Code | Meaning | Common Cause |
| :--- | :--- | :--- | :--- |
| 1 short | `0x1001` | Records accepted, no `SET_ENTRY` | Expected for `--self-test` |
| 12 short | `0x100C` | Framing / bit-stability error | Loose wiring, wrong resistor, or noise |
| 13 short | `0x100D` | Odd parity error | Check 470 Ω resistor and ground |
| 1 long + 3 short | `0x2003` | CRC mismatch | Intermittent contact during transfer |
| 1 long + 4 short | `0x2004` | 1.44 s preamble / record timeout | Carrier not active before power-on, or `--start-delay` too large |

### Common Issues
- **`TRIGGERED` before powering on the camera:** Verify `A-side D−` wiring is not shorted to 5 V / 3.3 V and that the ESP32-S3 is running the hardware RMT firmware.
- **Stays `ARMED` after powering on:** Check 24P seating, 5 V on `VBUS`/`A5`/`B5`, and confirm `GPIO4` is connected to **A-side D−** (not B-side or D+).
- **Camera auto-reboots after ~2 minutes in Fastboot:** Known limitation (Darwin Virtual WDT keep-alive is not yet ported for A6700). Run dumps promptly after connecting or re-inject after reboot.

---

## 7. A6700 Adaptations & Verification Status

Compared to upstream `ILCE-7M4-RE` `payloads/fastboot`, `a6700/` modifies 4 source files:

1. `src/usb_phy.c`: Drives single USB-C D+/D- analog switch `GPIO17 bit 16 = 1` (`0xF102E000`) to route D+/D- to the DWC3 USB 2.0 PHY.
2. `src/led.c`: Direct MMIO initialization of `GPIO18 bit 0` (`0xF102F004` / `0xF102F034`).
3. `src/main.c`: Skips A7M4 `darwin`/`cetus` bring-up, defers `mmc_init()` to `oem partition`, adds stage failure blink codes (2/3/4).
4. `src/usb.c`: Adds 1 Hz / 5 Hz / configured 3-state LED feedback.

### Status
- [x] ESP32-S3 hardware RMT cold-boot injection
- [x] USB 2.0 High-Speed enumeration (`fastboot devices`, `oem help`, `oem partition`)
- [x] Read-only SPACC hardware AES-XTS decryption (715 MB `nflasha15` verified at ~12.5 MB/s)
- [ ] Darwin WDT keep-alive (~2 min idle auto-reboot)
- [ ] Update USB descriptors from `ILCE-7M4` to `ILCE-6700`
- [ ] Hardware verification of encrypted write-back (`fastboot flash` with sparse images)

## Attribution

Bare-metal fastboot core drivers and the `uart_boot 1` protocol originate from [`DavidBuchanan314/ILCE-7M4-RE`](https://github.com/DavidBuchanan314/ILCE-7M4-RE). The ESP32-S3 hardware RMT port and ILCE-6700 adaptations are maintained by Himpq and Pilot contributors. See [`a6700/LICENSE`](a6700/LICENSE) and repository root [`NOTICE.md`](../NOTICE.md).
