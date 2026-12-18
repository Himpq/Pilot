# pilot_sdb (Sony Debug Bridge)

English · [中文](README.zh-CN.md)

A Pilot module that brings up Wi-Fi (`wlan0`) silently at boot and runs a lightweight TCP debug server on port `5555`.

![Pilot SDB Example](Pilot_SDB_ample.png)

> [!WARNING]
> **Security Notice**: Port `5555` exposes an **unauthenticated plaintext TCP** debug server with remote shell execution, SD card read/write, and AP/CP memory access. **Use only on a trusted private LAN or dedicated debugging hotspot.** Do not enable `pilot_sdb.so` on public or untrusted Wi-Fi networks, and remove it from `/pilot/modules.json` when you finish debugging.

## Features
- **Auto Wi-Fi Bring-up**: Invokes `libWlanResource.so` (`startWlan(0, 0, 0)`), starts `wpa_supplicant`, and runs `dhcpcd` without camera menu / WPS prompts.
- **Sleep / Wake Lifecycle Hooks**: Hooks `wlanResource_sus` and `wlanResource_res` via `pilot_ap_hook.h` to cleanly tear down `wpa_supplicant` / `dhcpcd` on sleep and re-bring up Wi-Fi after resume.
- **UI Status**: Displays `<SSID> | <IP>:5555` in the Pilot module detail description (`Pilot -> pilot_sdb.so`).
- **Remote Shell**: Executes non-destructive shell commands (`SHELL <cmd>`), blocking destructive commands (`rm`, `rmdir`, `unlink`, `dd`, `mkfs`, `fdisk`, `parted`, `format`, `halt`, `poweroff`).
- **Direct SD Card I/O (`Fsys`)**: `GET` / `PUT` with `sd:/...` paths read and write directly to the SD card via `Fsys_Open` / `Fsys_Read` / `Fsys_Write` / `Fsys_Flush` / `Fsys_Close` (plain Linux paths are also supported for `/tmp_wbshd/...` runtime logs).
- **CP Memory Access (`CPMEM`)**: `READ` / `WRITE` / `PATCH` against the camera processor through `PilotCpMemApi`. `PATCH` checks expected bytes before writing, making probes safe and idempotent.
- **AP Memory Access (`APMEM`)**: Wire-level `APMEM BASE <soname>`, `APMEM READ <addr> <len>`, and `APMEM WRITE <addr> <len>` (1..512 bytes) inside mapped regions of `appFw.so` / `im.elf`, automatically handling `mprotect` and I-cache flushing on executable pages.

## Configuration
Create `pilot/modules/pilot_sdb/wifi.conf` on the SD card:
```ini
ssid=YOUR_WIFI_SSID
psk=YOUR_WIFI_PASSWORD
```
Add `pilot_menu_ui.so` before `pilot_sdb.so` in `/pilot/modules.json` and cold-boot the camera.

## Client Usage (`tools/sdb.py`)
```sh
python tools/sdb.py <camera_ip> ping
python tools/sdb.py <camera_ip> shell "df -h"
python tools/sdb.py <camera_ip> pull sd:/pilot/log.txt log.txt
python tools/sdb.py <camera_ip> pull /tmp_wbshd/pilot/pilot-runtime.log pilot-runtime.log
python tools/sdb.py <camera_ip> push build/pilot_sample.so sd:/pilot/pilot_sample.so
python tools/sdb.py <camera_ip> cpmem read 0x011C6964 64
python tools/sdb.py <camera_ip> cpmem write 0x011C6964 deadbeef
python tools/sdb.py <camera_ip> cpmem patch 0x011C6964 deadbeef cafebabe
```

### Recommended Module Development Loop
1. Keep `pilot_sdb.so` enabled in `/pilot/modules.json` while developing on a private debugging hotspot.
2. Cross-compile your updated `.so` (for example `build/pilot_sample.so`) on your workstation.
3. Push the binary directly to the card over Wi-Fi:
   ```sh
   python tools/sdb.py <camera_ip> push build/pilot_sample.so sd:/pilot/pilot_sample.so
   ```
4. Power-cycle the camera (remove battery >= 5s so `pilot.so` reloads the updated `.so` at boot).
5. Once Wi-Fi reconnects, pull `/pilot/log.txt` and `/pilot/modules/pilot_sample/module.log` over Wi-Fi without touching the SD card slot.

## TCP Wire Protocol Reference

| Command | Arguments / Payload | Response |
|---|---|---|
| `PING` | — | `OK` |
| `SHELL <cmd>` | Shell command string | `OK <len>\n` + `<len>` bytes output |
| `GET <path>` | `sd:/...` (Fsys) or Linux path | `OK <len>\n` + `<len>` raw bytes |
| `PUT <path> <size>` | Followed by `<size>` raw bytes | `OK` |
| `CPMEM READ <addr> <len>` | `addr` (`0x` hex or dec), `len` (`1..512`) | `OK <len>\n` + `<len>` raw bytes |
| `CPMEM WRITE <addr> <len>` | Followed by `<len>` raw bytes | `OK` |
| `CPMEM PATCH <addr> <len> <exp-hex> <rep-hex>` | Two `<len>*2` hex strings | `OK` |
| `APMEM BASE <soname>` | e.g. `lib_appFw.so` | `OK 0x<hex>` |
| `APMEM READ <addr> <len>` | Mapped AP address, `len` (`1..512`) | `OK <len>\n` + `<len>` raw bytes |
| `APMEM WRITE <addr> <len>` | Followed by `<len>` raw bytes | `OK` |

`CPMEM` requires the CP UIPC v4 route (`pilot.py flash cp-install`). Without it, `CPMEM` calls return `ERR ... status=-7` (`PILOT_STATUS_UNSUPPORTED`).

## Known Caveats
- **Power-off behavior**: Disable `pilot_sdb.so` in `modules.json` when not actively debugging so the camera does not spend power bringing up Wi-Fi in the field; if you encounter an unexpected reboot after switching off on older builds, verify you are running a build with `wlanResource_sus`/`wlanResource_res` hooks (`commit 06c8e02` or later).
- **`tools/sdb.py` CLI coverage**: `tools/sdb.py` wraps `ping`, `shell`, `pull`, `push`, and `cpmem`; `APMEM` commands can be sent over a plain TCP socket to port `5555` using the table above.
