# pilot_sdb (Sony Debug Bridge)

A Pilot module for **Sony ILCE-6700 2.00** and **Sony ILCE-7CM2 (A7 C II) 2.01**.
It brings up `wlan0` without the camera menu, runs a token-authenticated TCP
debug server on port `5555`, and exposes remote shell, SD-card `Fsys` I/O,
AP/CP memory access, an AP debug-module loader and reboot.

This extends the Pilot-SDB 0.2.1 design: mandatory token authentication, a startup
gate before any socket/worker/Wi-Fi activity, APMEM, the MOD/RUNSO debug
lifecycle, and a hardened suspend/resume Wi-Fi adapter. The A7 C II 2.01
implementation is derived from the firmware's `libWlanResource.so` with IDA
Pro; see [`a7c2/A7C2_PORT.md`](a7c2/A7C2_PORT.md).

![Pilot SDB example](Pilot_SDB_ample.png)

> [!WARNING]
> **SDB requires a token, but its debug traffic is not encrypted.** It can
> expose sensitive debug operations to authenticated clients. Use only on a
> trusted private LAN or a dedicated debugging hotspot, and do not enable this
> module on public or untrusted Wi-Fi networks. There is no open/anonymous mode.

## Features

- **Auto Wi-Fi bring-up**: opens `libWlanResource.so`, calls
  `startWlan(0, 0, 0)`, starts `wpa_supplicant` with SDB's own config and runs
  `dhcpcd` without menu/WPS prompts. On A7 C II 2.01 the `startWlan` entry
  words are checked before the call.
- **System Wi-Fi reuse**: if `wlan0` already has an IPv4 address from the
  camera's stock Wi-Fi service, SDB reuses that connection and does not read
  the SDB SSID/PSK for bring-up or start its own `wpa_supplicant`/`dhcpcd`.
  During suspend it leaves the stock Wi-Fi process and interface untouched.
- **Wi-Fi configuration mode**: the MenuUI/SigmaUI-compatible module menu
  exposes `Default`, `Force wifi.conf`, and `System Wi-Fi only`. The selected
  value is persisted as `wifi_mode=0|1|2` in `wifi.conf`.
- **In-process SDB restart**: the `Restart SDB` / `重启 SDB` action in the
  module menu restarts only the SDB service, without rebooting the camera.
  It stops the TCP/UDP listeners and active clients, unloads SDB debug
  modules, stops SDB-owned Wi-Fi helpers (never the stock Wi-Fi service),
  reloads `wifi.conf`, and starts fresh service threads. Existing SDB
  connections are dropped during the restart.
- **Suspend/resume awareness**: inline-hooks `wlanResource_sus` and
  `wlanResource_res` through near trampolines that replay Sony's original
  instructions. SDB stops its standalone `wpa_supplicant`/`dhcpcd` and brings
  `wlan0` down before suspend, and re-arms bring-up after event `8` wakes the
  radio. A fingerprint mismatch leaves the original functions untouched.
- **UI status**: displays `<SSID> | <IP>:5555 [LOCK]` in the Pilot module
  description when a compatible menu UI provider is loaded.
- **Remote shell**: `SHELL <cmd>`, disabled by default; destructive commands
  (`rm`, `rmdir`, `unlink`, `dd`, `mkfs`, etc.) are blocked. Opt in with
  `allow_shell=1`. The desktop client also has an interactive REPL.
- **Direct SD card I/O (`Fsys`)**: `GET` / `PUT` with `sd:/...` paths use
  `Fsys_Open` / `Fsys_Read` / `Fsys_Write` / `Fsys_Flush` / `Fsys_Close`.
  `fs_scope=pilot` (default) limits access to `sd:/pilot/...` and hides
  `wifi.conf`; `fs_scope=all` widens it.
- **CP memory (`CPMEM`)**: `READ` / `WRITE` / `PATCH` through `PilotCpMemApi`,
  with read-modify-check on `PATCH` and 512-byte requests split into
  framework-sized chunks. Requires the target's CP UIPC v4 patch.
- **AP memory (`APMEM`)**: `BASE` / `READ` / `WRITE` / `PATCH` through
  `PilotApi.memory_read` / `memory_patch`.
- **AP debug-module lifecycle (`MOD` / `RUNSO`)**: stages `.so` probes in
  `/tmp_wbshd/pilot/sdb_debug/<name>_<gen>.so`, supports hot reload and
  rollback, and calls `sdb_mod_init` / `sdb_mod_call` / `sdb_mod_deinit` (or
  one-shot `sdb_probe_main`). Opt in with `allow_exec=1`.
- **Remote reboot (`REBOOT`)**: unloads active debug modules, `sync()`s and
  calls `reboot(RB_AUTOBOOT)`. Opt in with `allow_reboot=1` (defaults to
  `allow_exec`).

## Supported targets

| Model | Firmware | SDB artifact | Wi-Fi adapter |
| --- | --- | --- | --- |
| Sony ILCE-6700 | 2.00 | `pilot_sdb.so` | Same `sus`/`res` entry contract as the previous upstream SDB hooks; `startWlan` call kept compatible with 0.1.0 |
| Sony ILCE-7CM2 (A7 C II) | 2.01 | `pilot_sdb_a7c2.so` | IDA-verified 2.01 entry words + A7 C II trampoline |

The module exports the per-model `pilot_module_model_<model>` marker. The
A7 C II loader rejects a module with a missing or wrong tag. Other bodies and
firmware versions are not claimed.

`pilot_sdb.so` is the generic module asset and A6700 artifact;
`pilot_sdb_a7c2.so` is the A7 C II build. Both are built from the same source
with `-DPILOT_MODEL_A6700` / `-DPILOT_MODEL_A7C2`. The module reads its own
loaded filename to derive its data directory (the filename stem) and the UI
description name, so either artifact name works in `modules.json`.

`pilot_menu_ui.so` is an **optional** UI provider; SDB still runs without it
(only the description update is skipped). The manifest therefore has no hard
`requires` entry.

## Build

From the repository root (WSL/Linux with an AArch64 cross compiler and the
matching camera sysroot):

```sh
# A6700 2.00 (Wi-Fi + USB ECM/NCM) -> build/pilot_sdb.so
PILOT_A6700_SYSROOT=/path/to/a6700-sysroot bash modules/sdb/build.sh

# A7 C II 2.01 (Wi-Fi) -> build/pilot_sdb_a7c2.so
PILOT_A7C2_SYSROOT=/path/to/a7c2-sysroot \
  PILOT_MODEL=a7c2 bash modules/sdb/build.sh

# both default artifacts
PILOT_SYSROOT=/path/to/sysroot PILOT_MODEL=all bash modules/sdb/build.sh
```

`PILOT_SYSROOT` overrides the model-specific sysroot variable; `PILOT_CC` /
`AARCH64_CC` select the cross compiler. The default A6700 sysroot is the
`cameraemu` path used by the other modules; for A7 C II set
`PILOT_A7C2_SYSROOT` (or `PILOT_SYSROOT`). An explicit output path overrides
the default artifact:

```sh
PILOT_SYSROOT=/path/to/a6700-sysroot \
  bash modules/sdb/build.sh build/custom/pilot_sdb.so
```

The A6700 cross build checks and embeds the [bundled USB drivers](usb/a6700/README.md).
The original toolchain and sysroot suffice for an offline build with Wi-Fi, ECM
and NCM. The A7 C II artifact includes Wi-Fi only.

To rebuild the drivers from kernel source and run the USB tests, prepare the
inputs listed in [usb/build.sh](usb/build.sh) and run the command below. Set
`A6700_ROOT` if the files live outside the default location two directories
above the repository. The default A6700 build also uses this Docker path when
no toolchain or sysroot is specified and no cross compiler is found.

```sh
bash modules/sdb/usb/build.sh
```

The build refuses an AArch64-less result, `TEXTREL`, a missing
`pilot_module_model_<model>`, `__isoc23_*` symbols, glibc newer than 2.25, or
anything other than exactly one embedded `@PILOT_META@` record.

Offline checks:

```sh
bash modules/sdb/tests/run_host_tests.sh
bash modules/sdb/tests/run_qemu_trampoline_test.sh
python3 modules/sdb/a7c2/verify_libwlanresource.py /path/to/libWlanResource.so
python3 -m unittest tools.tests.test_sdb_client
```

`run_host_tests.sh` runs the twelve mocked startup-gate scenarios plus the
host-side Wi-Fi adapter checks. The qemu test executes the generated AArch64
suspend/resume stubs, checks register restore, event-8 vs non-8 branches and
the prologue replay, and loads a mock `libWlanResource.so` to exercise the
full hook-install path (fingerprint checks, trampoline pool, entry patching,
callbacks and sticky flags). `test_sdb_client.py` covers the interactive-shell
cwd marker wrapper/scanner.

### USB networking (A6700 firmware 2.00)

Install `build/pilot_sdb.so` and choose **USB Ethernet (SDB)** in the camera's
cable dialog. The entry and connection screen follow the Pilot menu language
(English, Simplified Chinese or German).

The camera tries ECM first. If the computer addresses or
configures the device but leaves the data link down for six seconds, the
camera reconnects once using NCM. The camera checks the link, so an ECM
connection stays on ECM even before you set an IP address. Reopening the
dialog starts with ECM again.

Windows 11 includes the [Microsoft NCM driver](https://learn.microsoft.com/en-us/windows-hardware/drivers/usbcon/supported-usb-classes).
Wait for the USB network adapter to appear before assigning the IPv4 address
below. Windows 10 may require a compatible driver. Both protocols share the
SDB listener, token, permissions and CLI. Wi-Fi pauses on link-up and resumes
according to `wifi.conf` on exit or unplug.

Use `192.168.77.1/30` on the computer and connect to `192.168.77.2:5555`.
On macOS, set `SDB_TOKEN` and enable the USB interface on the camera. The ping
checks routing and SDB authentication and prints `OK` on success. Run `down`
before unplugging to remove the temporary address.

```sh
bash modules/sdb/usb/mac.sh up
bash modules/sdb/usb/mac.sh ping
python3 tools/sdb.py 192.168.77.2 ls sd:/pilot
bash modules/sdb/usb/mac.sh down
```

## Deployment

1. Build/pick the artifact for the body and copy it to the card's `/pilot/`
   directory:

   | Body | File on card | `wifi.conf` location |
   | --- | --- | --- |
   | A6700 | `pilot_sdb.so` | `/pilot/modules/pilot_sdb/wifi.conf` |
   | A7 C II | `pilot_sdb_a7c2.so` | `/pilot/modules/pilot_sdb_a7c2/wifi.conf` |

   The data directory is always `/pilot/modules/<module filename without .so>/`.
   If you rename the artifact, use the new stem for `wifi.conf` and
   `modules.json`.

2. Add the module to `/pilot/modules.json`. Put `pilot_menu_ui.so` first when
   using the UI provider:

   ```json
   {"modules": ["pilot_menu_ui.so", "pilot_sdb_a7c2.so"]}
   ```

3. Create the `wifi.conf` shown below under the module data directory.
4. Cold boot (or reload the module). The description becomes
   `<SSID> | <IP>:5555 [LOCK]` once `wpa_supplicant` reports
   `wpa_state=COMPLETED` and DHCP has assigned an IPv4 address.

### `wifi.conf`

```ini
ssid=YOUR_WIFI_SSID
psk=YOUR_WIFI_PASSWORD
token=YOUR_LONG_RANDOM_TOKEN
country=CN
allow_shell=0
allow_exec=0
allow_reboot=0
fs_scope=pilot
```

The module reads `wifi.conf` through `PilotFileApi.read_bytes` from its module
data directory. Missing/invalid config, missing `read_bytes`, a missing token
or an embedded NUL leaves SDB inactive **before** any socket, worker thread,
Wi-Fi bring-up or discovery starts. Put no quotes around values and save the
file without a BOM; LF or CRLF both work.

- `token` (required): 1–127 bytes, not whitespace-only, no control characters,
  exactly one `token=` line. Use a long random value. Authentication is
  challenge-response over SHA-256; traffic is not encrypted.
- `ssid`, `psk` (required for bring-up): network credentials. The SSID/PSK are
  inserted in quotes in the generated wpa config, so do not add quotes here.
  They are not used when the stock Wi-Fi already provides an IPv4 address on
  `wlan0`.
- `country` (optional, default `CN`): two uppercase ASCII letters or `00`.
  Invalid values are ignored and leave the default `CN`. Applied best-effort
  with `iw reg set` and in the generated wpa config.
- `allow_shell` (default `0`): enables `SHELL`.
- `allow_exec` (default `0`): enables `MOD` and `RUNSO`.
- `allow_reboot` (default follows `allow_exec`; explicit `0`/`1` wins):
  enables `REBOOT`.
- `fs_scope` (`pilot` default; `all`): controls `LS`/`GET`/`PUT`. In `pilot`
  scope only `sd:/pilot/...` is reachable and paths containing `wifi.conf`
  (ASCII case-insensitive) are rejected.

### Security model and exposure

The token is the only authentication gate. A client that knows it can issue
every protocol command; **`CPMEM` and `APMEM` writes are not gated by
`allow_shell`, `allow_exec` or `allow_reboot`**. Treat token disclosure as
equivalent to arbitrary AP/CP memory write capability.

`fs_scope=pilot` is a path boundary, not a read-only sandbox: an authenticated
client can `PUT` files under `/pilot`, including `modules.json` and module
`.so` files. The `wifi.conf` filter is a substring check; `fs_scope=all` can
read `wifi.conf` directly. `SHELL`'s blacklist is best-effort, not a security
boundary; `allow_shell=1` grants a root shell. UDP discovery reveals the SSID,
IP and capability flags to the local network, and all traffic is plaintext.
Use a long random token, an isolated development network and `allow_*=0` for
initial bring-up.

## Client (`tools/sdb.py`)

```bash
python tools/sdb.py discover
python tools/sdb.py -t "$SDB_TOKEN" <camera_ip> ping
python tools/sdb.py -t "$SDB_TOKEN" <camera_ip> ls sd:/pilot
python tools/sdb.py -t "$SDB_TOKEN" <camera_ip> shell "df -h"
python tools/sdb.py -t "$SDB_TOKEN" <camera_ip> pull sd:/pilot/log.txt log.txt
python tools/sdb.py -t "$SDB_TOKEN" <camera_ip> push local.so sd:/pilot/local.so
python tools/sdb.py -t "$SDB_TOKEN" <camera_ip> cpmem read 0x011C6964 64
python tools/sdb.py -t "$SDB_TOKEN" <camera_ip> apmem base
python tools/sdb.py -t "$SDB_TOKEN" <camera_ip> apmem read 0x165CFC4 32
python tools/sdb.py -t "$SDB_TOKEN" <camera_ip> mod list
python tools/sdb.py -t "$SDB_TOKEN" <camera_ip> mod load probe local_probe.so
python tools/sdb.py -t "$SDB_TOKEN" <camera_ip> mod call probe status
python tools/sdb.py -t "$SDB_TOKEN" <camera_ip> runso local_probe.so
python tools/sdb.py -t "$SDB_TOKEN" <camera_ip> reboot
```

The token can also be supplied via the `SDB_TOKEN` environment variable.
`discover` prints the camera-provided model (`ILCE-6700` or `ILCE-7CM2`).

### Interactive shell

Run `shell` with no command to enter a local interactive prompt:

```text
python tools/sdb.py -t "$SDB_TOKEN" <camera_ip> shell
sdb> pwd
/usr/share/app
sdb:/usr/share/app> cd /tmp
sdb:/tmp> ls
...
sdb:/tmp> exit
```

Every line is sent as one authenticated SDB request (the camera endpoint
handles one `SHELL` command per connection). The client tracks the current
directory across lines and shows it in the prompt; environment variables,
shell functions and background jobs do **not** persist across lines. Use
`exit`, `quit`, Ctrl-D to leave and Ctrl-C to clear the current line. Piped
stdin is also accepted.

The interactive shell sees the camera's internal root filesystem. SD-card
files are exposed through Fsys as `sd:/pilot`; use `ls`/`pull`/`push` on the
client rather than `cd /pilot`.

## A7 C II Wi-Fi hardware adapter

The A7 C II 2.01 `libWlanResource.so` is PIE, so hook sites are resolved with
`dlsym()` at runtime. IDA Pro analysis of that image produced:

| Symbol | IDA VA | Entry words / role |
| --- | ---: | --- |
| `_Z9startWlanbhh` | `0x005c4c` | `a9bb7bfd 910003fd a9025bf5 53001c16` — `startWlan(0,0,0)` |
| `wlanResource_sus` | `0x004320` | `a9bc7bfd 910003fd a90153f3` — 3-word prologue replayed |
| `wlanResource_res` | `0x003ea4` | `7100201f 54000481 a9be7bfd` — `cmp w0,#8; b.ne 0x3f38; stp …` |
| `wlanResource_init` | `0x003d20` | library/OSAL setup, analyzed for reference |
| `_Z8stopWlanb` | `0x006018` | stock stop entry, not called by SDB |

`pilot_wifi_install_sus_res_hooks()` patches only the first word at each entry,
after checking the bytes above (and the exact `b.ne` target for `res`). It
allocates an RX trampoline within ±112 MB using the shared `pilot_ap_hook.h`
pool, saves/restores `x0`–`x7`, `x29` and `x30`, calls the SDB callback, then
replays the overwritten instructions:

- `sus`: replays `stp x29,x30,[sp,#-0x40]!; mov x29,sp; stp x19,x20,[sp,#0x10]`
  and continues at `site+0x0c`.
- `res`: replays `cmp w0,#8`; event `8` continues at `site+0x08` and other
  events continue at the original `b.ne` target `0x3f38` (`site+0x94`). The
  conditional branch is local; long jumps use unconditional `B` because
  `B.cond` only reaches ±1 MB.

The A7 C II 2.01 IDA values match the constants used by the previous A6700
SDB inline hooks (`06c8e02`). A7 C II is gated on its own verified
fingerprints; the A6700 `startWlan` call keeps the previous dlsym+call
behavior. Details and the offline/hardware evidence are in
[`a7c2/A7C2_PORT.md`](a7c2/A7C2_PORT.md).

## Verification status

- **Offline**: both a6700 and a7c2 artifacts cross-build; startup gate
  12/12; adapter host checks; qemu trampoline + mock hook installation;
  `test_sdb_client` 5/5; A7 C II `libWlanResource.so` byte fingerprints.
- **A7 C II 2.01 hardware (2026-12-22, partial)**: module load status 0,
  `SDB_HOOK sus=1 res=1`, `SDB_WIFI_UP start_wlan=0`, discovery as
  `model=ILCE-7CM2`, authenticated `ping`, `ls sd:/pilot`,
  `pull sd:/pilot/log.txt`, one-shot `shell`, and the interactive client
  prompt were observed on a real body. The hardware check used the same
  source built as `pilot_sdb.so`; the submitted A7 C II artifact is named
  `pilot_sdb_a7c2.so`.
- **Not verified**: full suspend/resume reconnection (`SDB_STOP rc=7`,
  `SDB_RESUME`), shutdown/power-off stability, `CPMEM`/`APMEM` writes, and
  A6700 2.00 hardware with this new build. See
  [`a7c2/A7C2_PORT.md`](a7c2/A7C2_PORT.md) §5.

## Known issues

- **Inherited power-off caveat:** on A6700, enabling `pilot_sdb.so` and then
  powering the camera OFF could cause one crash-reboot ~10–15 s later because
  `wlan0` was brought up with standalone `wpa_supplicant`/`dhcpcd` processes
  outside the stock shutdown lifecycle. The 0.2.1 suspend/resume handling is
  intended to reduce this class of problem, but it has not been verified on
  an A7 C II. Disable the module in `modules.json` when not debugging.
- **CPMEM** needs the target's CP UIPC v4 patch; without it calls return
  `status=-7 (UNSUPPORTED)`.
- The A7 C II DSO is bound to firmware 2.01 `libWlanResource.so`; other
  firmware versions or bodies are rejected/not claimed.
