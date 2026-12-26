# Module Development & Build Guide

English · [中文](DEVELOPMENT.zh-CN.md)

This guide covers writing, building, testing, and wireless-debugging Pilot extension modules (`.so`) using the framework ABI (`patch/pilot.h`), the header-only SDK (`sdk/`), `MenuUI` (`modules/menu_ui/pilot_ui.h`), and the reference template in [`modules/sample/`](../modules/sample/).

> Looking to bring Pilot itself to a new camera body or firmware version? See [PORTING.md](PORTING.md).

## 1. Quick Start (`modules/sample/`)

Every Pilot module is an AArch64 ELF64 shared library loaded into `appFw.so` from `/pilot/` on an **exFAT** SD card via `/pilot/modules.json`.

Start by inspecting and copying [`modules/sample/`](../modules/sample/):

- [`pilot_sample.c`](../modules/sample/pilot_sample.c) — minimal module lifecycle: ABI compatibility check, `PILOT_MODULE_META`, model isolation symbol (`PILOT_MODULE_MODEL_FN`), `PilotSdk` config load/save (`config.txt`), `MenuUI` bilingual menu registration, and structured logging (`log` + `mlog`).
- [`localization.h`](../modules/sample/localization.h) — English / Simplified Chinese `PilotUiLangTexts` tables for runtime language switching.
- [`build.sh`](../modules/sample/build.sh) — multi-model cross-compile script (`PILOT_MODEL=a6700|fx30|a7c2|all`) with ELF & metadata validation.
- [`module.json`](../modules/sample/module.json) & [`modules.example.json`](../modules/sample/modules.example.json) — module manifest and SD-card load-order example.
- [`tests/test_sample_host.c`](../modules/sample/tests/test_sample_host.c) — host-side unit test with a mock `PilotApi`.

Build the sample module in Linux / WSL:

```sh
PILOT_SYSROOT=/path/to/target/sysroot bash modules/sample/build.sh
# Or build for a specific camera body:
PILOT_MODEL=fx30 PILOT_SYSROOT=/path/to/target/sysroot bash modules/sample/build.sh
PILOT_MODEL=all  PILOT_SYSROOT=/path/to/target/sysroot bash modules/sample/build.sh
```

Run the host unit test (no cross-compiler required):

```sh
cc -std=c11 -Wall -Wextra -Werror -I patch -I sdk -I modules/menu_ui -I modules/sample \
  modules/sample/tests/test_sample_host.c -o /tmp/test_sample_host -pthread -ldl
/tmp/test_sample_host
```

## 2. Module Lifecycle & Framework ABI

Modules export `pilot_module_init(const PilotApi *api)` as defined in [`patch/pilot.h`](../patch/pilot.h):

```c
#include "pilot_compat.h"
#include "pilot_mod_util.h"
#include "pilot_sdk.h"

PILOT_MODULE_META("my_module", "0.1.0", "")

__attribute__((visibility("default")))
const char *PILOT_MODULE_MODEL_FN(void)
{
    return PILOT_MODEL_ID;
}

__attribute__((visibility("default")))
PilotStatus pilot_module_init(const PilotApi *api)
{
    if (!pm_api_compatible(api, sizeof(PilotApi)))
        return PILOT_STATUS_UNSUPPORTED;

    pm_emit_log(api, "my_module initialized");
    return PILOT_STATUS_OK;
}
```

Key ABI rules:

1. **Always check compatibility first**: use `pm_api_compatible(api, sizeof(PilotApi))` (`sdk/pilot_compat.h`), and check `PM_FILE_HAS(...)` / `PM_CP_HAS(...)` before calling optional namespaces.
2. **Export `PILOT_MODULE_META(id, ver, caps)`**: embeds `@PILOT_META@id=<id>;ver=<semver>;caps=<caps>@` into `.rodata` for Pilot Manager version detection and `tools/verify_module_release.py`.
3. **Export `PILOT_MODULE_MODEL_FN` for multi-body isolation**: non-default Pilot builds (`a7c2`, `fx30`, etc. in `patch/pilot_modules.c`) verify `dlsym(handle, PILOT_MODULE_MODEL_SYMBOL)` before calling `pilot_module_init` so a foreign binary cannot be loaded on the wrong body. Including `pilot_model.h` (or `pilot.h`) and exporting `PILOT_MODULE_MODEL_FN` automatically handles `-DPILOT_MODEL_A6700`, `-DPILOT_MODEL_A7C2`, and `-DPILOT_MODEL_FX30`.
4. **Keep `pilot_module_init` non-blocking**: do minimal setup (load config, register MenuUI options, install hooks) in `pilot_module_init` and spawn a detached `pthread` for long-running polling or hardware initialization.
5. **CP async safety**: before using `api->cp_mem->write_async` / `patch_async`, check `PilotCpMemApi.struct_size` and ensure `user_data` outlives the callback (static/global/heap).

## 3. Header-Only Module SDK (`sdk/`)

The headers under `sdk/` add zero ABI dependencies on `pilot.so` and compile directly into each module DSO. See [`sdk/README.md`](../sdk/README.md) ([中文](../sdk/README.zh-CN.md)) for full API details and host test commands:

| Header | Purpose |
|---|---|
| `pilot_compat.h` | `PilotApi`, `PilotFileApi`, and `PilotCpMemApi` ABI / `struct_size` guards |
| `pilot_sdk.h` | Schema-validated `key=value` config (`PilotConfigSchema`, max 256 B) + `pilot_sdk_bind` / `pilot_sdk_bind_cp` |
| `pilot_mod_util.h` | Endian helpers, `pm_sleep_ms`, `pm_emit_log`, `pm_toast_show`, `pm_find_so_base`, `pm_ap_patch_ro_multi`, `pm_cp_patch_idempotent`, `PILOT_MODULE_META` |
| `pilot_ap_hook.h` | Process-wide near-RX trampoline pool (`PILOT_AP_HOOK_HUB_V1`) & AArch64 `B`/`BL`/`ADRP` helpers |
| `pilot_cpmem_alloc.h` | Cross-DSO CP code/state cave allocator (`cp_alloc.lock`) & `RO/X` heap arena (`sdk->cpmem`) |
| `pilot_pm_hook.h` | Shared WBI suspend/resume lifecycle hub (`PILOT_PM_HUB_V1`) & declarative CP patch auto-reinjection |
| `pilot_general_hook.h` | Shared CP still-capture triple-site hook hub, ICDT DMA, DMM `0x649`, Global Domain |
| `pilot_media_db.h` | Target-guarded `sidb` / `mpr::Delete` media DB registration helper |
| `pilot_target_select.h` | Compile-time camera target selector generated from `sdk/targets/*.json` via `-DPILOT_TARGET_<ID>=1` |

### Target Selection in Modules

- Modules that only touch `PilotApi`, `MenuUI`, or `PilotConfigSchema` do **not** need `pilot_target_select.h`—only `-DPILOT_MODEL_<ID>` for model isolation.
- Modules using `pilot_pm_hook.h`, `pilot_general_hook.h`, `pilot_media_db.h`, or `pilot_cpmem_alloc.h` include `pilot_target_select.h` (and `cp_target_<id>.h` when binding `pilot_sdk_bind_cp`). Currently `sdk/targets/` and `sdk/cp_targets/` ship `a6700_fw200.json`; see [PORTING.md](PORTING.md) for adding new bodies.

## 4. Integrating with `MenuUI` (`modules/menu_ui/pilot_ui.h`)

Ensure `pilot_menu_ui.so` appears **before** your module in `/pilot/modules.json`. `pilot_ui.h` resolves exported symbols at runtime via `dlsym(RTLD_DEFAULT, ...)`, so modules do not link against `pilot_menu_ui.so` at build time:

- **Localized menu options (recommended)**: populate static `PilotUiOption` entries, define per-language `PilotUiLangTexts` tables (`"en"`, `"zh"`), and call `pilot_ui_register_menu(MODULE_SO_NAME, &menu_spec)`. `MenuUI` switches languages live and falls back cleanly on older `pilot_menu_ui.so` builds.
- **Dynamic module subtitle**: call `pilot_ui_set_module_desc(MODULE_SO_NAME, text)` to show live status (for example IP:port or active mode) on the module detail page.
- **Live View text & toast**: call `pm_toast_show(...)` (uses `pilot_canvas` if loaded, otherwise `pilot_ui_show_text(...)`) or `pilot_ui_show_text(text, duration_ms)` (UTF-8, max 159 bytes).
- **Modal busy spinner**: bracket short hot-switches with `pilot_ui_show_busy(text)` / `pilot_ui_hide_busy()`.
- **Native option list extension**: `pilot_ui_register_native_option_ext(&spec)` appends virtual rows to stock Sony picker groups without mutating static tables or NVRAM.

## 5. Fast Iteration with SDB (Wireless Debugging)

Instead of swapping the SD card and power-cycling for every test build, enable [`pilot_sdb.so`](../modules/sdb/README.md) on a **trusted private LAN or dedicated hotspot**:

1. Create the module's `wifi.conf` on the SD card (the data directory matches the
   module filename stem: `/pilot/modules/pilot_sdb/wifi.conf` for A6700, or
   `/pilot/modules/pilot_sdb_a7c2/wifi.conf` for the A7 C II artifact):

   ```ini
   ssid=YOUR_WIFI_SSID
   psk=YOUR_WIFI_PASSWORD
   token=YOUR_LONG_RANDOM_TOKEN
   ```

2. Enable `pilot_menu_ui.so` followed by `pilot_sdb.so` (or `pilot_sdb_a7c2.so` on
   A7 C II) in `/pilot/modules.json` and cold-boot the camera. The camera's IP
   appears under the matching module name as `<SSID> | <IP>:5555 [LOCK]`.
3. Use [`tools/sdb.py`](../tools/sdb.py) to push new builds, inspect logs, and probe CP memory:

   ```sh
   export SDB_TOKEN='the-token-from-wifi.conf'   # or pass -t <token> to every command
   python tools/sdb.py <camera_ip> ping
   python tools/sdb.py <camera_ip> push build/pilot_sample.so sd:/pilot/pilot_sample.so
   python tools/sdb.py <camera_ip> pull sd:/pilot/log.txt log.txt
   python tools/sdb.py <camera_ip> pull sd:/pilot/modules/pilot_sample/module.log module.log
   python tools/sdb.py <camera_ip> cpmem read 0x011C6964 64
   python tools/sdb.py <camera_ip> cpmem patch 0x011C6964 deadbeef cafebabe
   ```

4. Power-cycle the camera (remove the battery for >= 5 seconds if `pilot_sample.so` was already loaded) so `pilot.so` reloads the updated `.so` from `/pilot/`.
5. See [`modules/sdb/README.md`](../modules/sdb/README.md) ([中文](../modules/sdb/README.zh-CN.md)) for token/auth setup, the interactive shell, protocol details (`APMEM BASE/READ/WRITE`, `CPMEM`, `Fsys`) and security notices. SDB is token-authenticated and has no anonymous mode.

## 6. Building & Testing the Core Framework

### Pilot DSO (`pilot.so` / `pilot_fx30.so`)

```sh
PILOT_SYSROOT=/path/to/target/sysroot bash patch/build_pilot_dso.sh
PILOT_MODEL=fx30 PILOT_SYSROOT=/path/to/target/sysroot bash patch/build_pilot_dso.sh
PILOT_SYSROOT=/path/to/target/sysroot bash patch/tests/run_pilot_runtime_smoke.sh
```

`PilotApi.version_string` (shown in the camera menu) is stamped by `build_pilot_dso.sh` in the following priority:

1. `PILOT_VERSION` environment variable (e.g., `PILOT_VERSION="Pilot v0.2.3"`).
2. Nearest core release tag matching `vN.N.N` (e.g., `v0.2.2` -> `"Pilot v0.2.2"`). Module tags like `menu-ui-v0.4.0` are ignored.
3. Fallback literal in `patch/pilot.h`.

Covered by `patch/tests/test_version_stamp.py`.

### AP & CP Flashers and Offline Test Suite

```sh
# Rebuild AP flashers (4096-byte page alignment, no NEEDED/TEXTREL, <= 64 KiB)
PILOT_CC=aarch64-linux-gnu-gcc PILOT_FLASH_OUT=./pilot_ap_flash.so bash patch/build_pilot_ap_flash.sh
PILOT_CC=aarch64-linux-gnu-gcc bash patch/build_pilot_ap_flash_a7c2.sh

# Rebuild CP flasher (Linux / WSL)
bash patch/build_pilot_cp_flash.sh

# Host fault-injection & Python unit tests
bash patch/tests/run_pilot_ap_flash_fault_tests.sh
python -m unittest discover -s patch/tests -p 'test_*.py'
python -m unittest discover -s tools/tests -p 'test_*.py'
```

For the CP flasher host fault-injection tests in Linux / WSL, keep `TMPDIR` on a Linux filesystem (not `/mnt/...` Windows mounts, where `mkdtemp` fails):

```sh
mkdir -p build
cc -std=c11 -g -O1 -Wall -Wextra -Werror -fsanitize=address,undefined \
  -fno-omit-frame-pointer -o build/test_cp_flash_host patch/tests/test_cp_flash_host.c
TMPDIR=/tmp build/test_cp_flash_host
```

## 7. Packaging, Verification & Release Checks

Inspect any built `.so` artifact for ELF64 AArch64 format and valid `@PILOT_META@`:

```sh
python tools/verify_module_release.py sample build/pilot_sample.so --inspect
```

Deploy a module safely to an SD card (verifies SHA-256, ELF64 AArch64, and backs up existing files before updating `/pilot/modules.json`):

```sh
python tools/pilot.py modules deploy --model a6700 build/pilot_sample.so --card D:/ --sha256 <SHA256> --backup-dir F:/PilotLocal/backups
```

## 8. Repository Layout

| Path | Contents |
|---|---|
| `patch/` | Framework core (`pilot.so`), `PilotApi`, model registry header, AP/CP flashers |
| `targets/` | Per-camera AP/CP patch maps and target assembly/handlers (`a6700`, `a7c2`, `fx30`) |
| `sdk/` | Header-only module SDK, target JSON definitions, header generators, and host tests |
| `modules/` | Official modules, `sample/` starter template, `modules.json` release index |
| `tools/` | `pilot.py` CLI, `sdb.py` debug client, `verify_module_release.py`, `models.py` |
| `gui/` | `PilotManager` desktop app (Tauri v2 + React + Rust) |
| `docs/` | Usage, development, porting, and contribution guides |

[Back to README](../README.md)
