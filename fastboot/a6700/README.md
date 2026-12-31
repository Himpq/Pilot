# Sony ILCE-6700 (A6700) Bare-Metal Fastboot Payload

Bare-metal AArch64 fastboot payload for Sony ILCE-6700 (FW 2.00), staged to `0xFE020000` over the BootROM serial-boot interface and communicating over the camera's USB-C port at USB 2.0 High-Speed.

## Upstream Credit & License

- **Upstream project:** [DavidBuchanan314/ILCE-7M4-RE](https://github.com/DavidBuchanan314/ILCE-7M4-RE) (`payloads/fastboot`)
- **License:** See [`LICENSE`](LICENSE) and repository root [`NOTICE.md`](../../NOTICE.md).

## A6700-Specific Adaptations

Compared to upstream `ILCE-7M4-RE` `payloads/fastboot`, only four files are modified:

1. **`src/usb_phy.c` — Single USB-C D+/D- analog mux (`GPIO17 bit 16 = 1`)**:
   - Unlike the ILCE-7M4 (which has separate Micro-USB Multi and USB-C ports), the A6700 shares a single USB-C connector between the BootROM serial-boot path and the DWC3 USB 2.0 PHY via an analog switch.
   - From A6700 `usb_portMonitor.ko` (`usb_portMonitor_dpdm_connect_init/to`) and live NVRAM lookup (`0x00F902C7 = 0x11`, `0x00F902C8 = 0x10`), **GPIO bank 17 (`0xF102E000`) bit 16** controls this switch (`0` = disconnected/UM serial path, `1` = Type-C USB PHY).
   - `usb_phy_init()` configures `GPIO17` bit 16 as GPIO output HIGH (`FUNC_SET 0xF102E034`, `DIR_SET 0xF102E004`, `WDATA_SET 0xF102E044`) before bringing up the USB clocks and DWC3 core.
2. **`src/led.c` — Direct MMIO LED init (`GPIO18 bit 0`)**:
   - Initializes `GPIO18` (`0xF102F000`) via `DIR_SET` (`0xF102F004`) and `FUNC_SET` (`0xF102F034`) directly rather than calling the ILCE-7M4 Mask ROM address `0xFFFF0784`.
3. **`src/main.c` — Fast USB bring-up & stage failure codes**:
   - Skips ILCE-7M4 `darwin` / `cetus` bring-up and defers `mmc_init()` until `oem partition` is invoked.
   - Reports fatal stage errors with distinct blink codes (`led_fail(2)` = `dwc3_core_init`, `led_fail(3)` = `usb_gadget_init`, `led_fail(4)` = `dwc3_connect`).
4. **`src/usb.c` — 3-state LED bring-up indicator**:
   - **1 Hz slow blink** (200 ms ON / 800 ms OFF): DWC3 running, waiting for any USB bus event.
   - **5 Hz fast blink** (100 ms ON / 100 ms OFF): DWC3 received at least one bus event, waiting for `SET_CONFIGURATION`.
   - **Solid ON → OFF when idle**: Host enumeration complete (`configured == 1`), entered `fastboot_loop()` (LED blinks on USB activity and turns off after 200 ms idle).

## Building

Requires `aarch64-linux-gnu-gcc` (Linux or WSL):

```bash
make
# Output: build/fastboot_a6700.bin (~38 KB)
```

## Hardware Verification Status (ILCE-6700 FW 2.00)

- [x] BootROM serial-boot injection via ESP32-S3 hardware RMT (`../esp32/`)
- [x] USB 2.0 High-Speed enumeration on Windows (`VID_18D1&PID_4EE0`, `fastboot devices`)
- [x] `fastboot oem help` / `fastboot getvar product`
- [x] `fastboot oem partition` (full SDM2 eMMC partition table)
- [x] Read-only SPACC hardware AES-XTS decryption (`fastboot oem partition dump nflasha15` + `fastboot get_staged`, 715 MB ext2 verified at ~12.5 MB/s)
- [ ] Darwin Virtual WDT keep-alive (currently the camera auto-reboots after ~2 minutes of idle time)
- [ ] Update USB product/serial descriptor strings from upstream `ILCE-7M4` to `ILCE-6700`
- [ ] Hardware verification of encrypted write-back (`fastboot flash` with Android sparse images)
