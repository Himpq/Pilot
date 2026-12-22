# pilot_sdb (Sony Debug Bridge)

A Pilot module for Sony A6700 that brings up Wi-Fi (`wlan0`) silently at boot and runs a lightweight TCP debug server on port `5555`.

![Pilot SDB Example](Pilot_SDB_ample.png)

> [!WARNING]
> **Security Notice**: SDB requires a token but its debug traffic is not encrypted. It can expose sensitive debug operations to authenticated clients. **Use only on a trusted private LAN or dedicated debugging hotspot.** Do not enable this module on public or untrusted Wi-Fi networks.

## Features
- **Auto Wi-Fi Bring-up**: Invokes `libWlanResource.so` (`startWlan(0, 0, 0)`), starts `wpa_supplicant`, and runs `dhcpcd` without needing camera menu / WPS prompts.
- **UI Status**: Displays `<SSID> | <IP>:5555` in the Pilot module description.
- **Remote Shell**: Execute non-destructive shell commands (`SHELL <cmd>`), blocking dangerous commands (`rm`, `rmdir`, `unlink`, `dd`, `mkfs`, etc.).
- **Direct SD Card I/O (`Fsys`)**: `GET` / `PUT` with `sd:/...` paths read and write directly to the SD card via `Fsys_Open` / `Fsys_Read` / `Fsys_Write` / `Fsys_Flush` / `Fsys_Close`.
- **CP memory access (`CPMEM`)**: `READ` / `WRITE` / `PATCH` against the camera processor through `PilotCpMemApi`, so a remote session can inspect or patch CP memory the same way an on-camera module does. `PATCH` verifies the expected bytes before writing, which makes repeated probes idempotent and safe to re-run.
- **AP debug module lifecycle (`MOD` / `RUNSO`)**: Stage `.so` probes into `/tmp_wbshd/pilot/sdb_debug/<name>_<gen>.so` (RAM tmpfs, kept until power-off with monotonic generations to avoid `SIGBUS` / `dlopen` cache collisions), call `sdb_mod_init` / `sdb_mod_call` / `sdb_mod_deinit` for hot-reload and rollback, or run one-shot `sdb_probe_main` probes via `RUNSO`.
- **Remote hardware reboot (`REBOOT`)**: Gracefully unloads active debug modules, flushes filesystem buffers with `sync()`, and invokes `reboot(RB_AUTOBOOT)` (CXD90057 `XRESET_REQ` full AP+CP cold reset).

## Configuration
Create `wifi.conf` inside `pilot/modules/pilot_sdb/` on the SD card (or generate it from `Pilot/GUI`):
```ini
ssid=YOUR_WIFI_SSID
psk=YOUR_WIFI_PASSWORD
token=YOUR_RANDOM_TOKEN
allow_shell=0
allow_exec=0
allow_reboot=0
fs_scope=pilot
```
- `token`: Required for challenge-response authentication (`[LOCK]` in UI). Use one strong random token (1–127 bytes, not whitespace-only, no control characters). Without a valid `wifi.conf` and token, SDB does not start Wi-Fi, the TCP service or UDP discovery. Open mode is no longer available. Changes take effect the next time the module is loaded. The Pilot port must provide the bounded `PilotFileApi.read_bytes` reader; otherwise SDB stays inactive.
- `allow_shell`: Set `1` to enable `SHELL <cmd>` (default `0`, disabled).
- `allow_exec`: Set `1` to enable `MOD` and `RUNSO` (default `0`, disabled).
- `allow_reboot`: Set `1` to enable `REBOOT` (defaults to `allow_exec` if omitted; explicit `0`/`1` overrides).
- `fs_scope`: `pilot` (default) restricts `LS` / `GET` / `PUT` to `sd:/pilot/...` (excluding `wifi.conf`); `all` allows full filesystem access.

## Client Usage (`tools/sdb.py`)
```bash
python tools/sdb.py discover
python tools/sdb.py -t <token> <camera_ip> ping
python tools/sdb.py -t <token> <camera_ip> ls sd:/pilot
python tools/sdb.py -t <token> <camera_ip> shell "df -h"
python tools/sdb.py -t <token> <camera_ip> pull sd:/pilot/log.txt log.txt
python tools/sdb.py -t <token> <camera_ip> push local.so sd:/pilot/local.so
python tools/sdb.py -t <token> <camera_ip> cpmem read 0x011C6964 64
python tools/sdb.py -t <token> <camera_ip> cpmem write 0x011C6964 deadbeef
python tools/sdb.py -t <token> <camera_ip> cpmem patch 0x011C6964 deadbeef cafebabe
python tools/sdb.py -t <token> <camera_ip> mod list
python tools/sdb.py -t <token> <camera_ip> mod load probe my_probe.so
python tools/sdb.py -t <token> <camera_ip> mod call probe status
python tools/sdb.py -t <token> <camera_ip> mod unload probe
python tools/sdb.py -t <token> <camera_ip> runso my_probe.so
python tools/sdb.py -t <token> <camera_ip> reboot
```

## CP Memory Protocol
`CPMEM READ <address> <length>`, `CPMEM WRITE <address> <length>` (followed by `length` raw bytes), and `CPMEM PATCH <address> <length> <expected-hex> <replacement-hex>`. Addresses accept `0x` hex or decimal, `length` is 1..512, and requests are split into framework-sized chunks internally.

`CPMEM` needs the CP v4 route, which comes from the CP patch (`pilot.py flash cp-install`, or `--cp-install` on the branch scripts). Without it every call returns `status=-7` (`PILOT_STATUS_UNSUPPORTED`) with a hint in the error text.

## Known Issues
- **Crash-reboot after power-off**: When `pilot_sdb.so` is enabled, flipping the power switch to OFF will cause the camera to crash-reboot once ~10–15 seconds later (and then power off again upon detecting the OFF switch). This happens because `pilot_sdb` brings up `wlan0` (`startWlan`) along with standalone `wpa_supplicant` / `dhcpcd` processes outside the stock shutdown lifecycle. Disable `pilot_sdb.so` in `modules.json` when not actively debugging.
