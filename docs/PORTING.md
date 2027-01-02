# Camera & Firmware Porting Guide

English · [中文](PORTING.zh-CN.md)

This guide explains how to port **Pilot itself** (and its target definitions) to a new Sony BIONZ XR camera body or firmware version. If you only want to write feature modules for already supported cameras, start with [DEVELOPMENT.md](DEVELOPMENT.md).

## 1. Two-Layer Target Architecture

Pilot separates **boot/framework targets** from **module SDK targets** so simple modules can run across bodies without needing every firmware address:

| Layer | Files | Controls | Required For |
|---|---|---|---|
| **Layer 1: Framework & Boot** | [`models.json`](../models.json), [`patch/pilot_model.h`](../patch/pilot_model.h), `targets/<model>/patch.json`, `targets/<model>/cp/uipc_v4/` | DSO path/symbols, boot island strings, `appFw.so` `DT_INIT` hook, `cpapp-b.bin` UIPC v4 handler, and `pilot_module_model_<id>` isolation | Booting Pilot on the body & building model-tagged `.so` modules |
| **Layer 2: Module SDK Targets** | `sdk/targets/<target_id>.json`, `sdk/cp_targets/<target_id>.json`, generated headers via `gen_target.py` & `gen_cp_target.py` | AP offsets for `pilot_pm_hook.h` / `pilot_general_hook.h` / `pilot_media_db.h`, and CP caves / `rodata_unlock` L1 bits for `pilot_cpmem_alloc.h` / `sdk->cpmem` | Modules that use `pilot_target_select.h` or `sdk->cpmem` (`pilot_pm_hook`, still-capture hooks, etc.) |

In addition, standalone modules that hook menu tables directly (for example [`modules/menu_ui/`](../modules/menu_ui/)) store per-body AP offsets under `modules/<mod>/targets/<model>.h` (see `modules/menu_ui/targets/fx30.h`).

## 2. Current Porting Matrix

| Camera | Firmware | Layer 1 (`targets/` & `models.json`) | Layer 2 (`sdk/targets/` & `sdk/cp_targets/`) | Notes |
|---|---|---|---|---|
| **Sony α6700** (`ILCE-6700`) | `2.00` | Verified (`targets/a6700/`) | Ready (`a6700_fw200.json`) | Baseline camera; all official modules supported |
| **Sony α7C II** (`ILCE-7CM2`) | `2.01` | Merged (`targets/a7c2/patch.json`, `targets/a7c2/cp/uipc_v4/`) | Ready offline (`a7c2_fw201.json` incl. `pm` / `dmm` / `media_db` / `state` / `nvram` groups and CP target, pending on-camera validation) | Supports both `stock` and `fl23` source profiles (`patch/on_camera_profiles.py`); community port [`Pilot-a7c2`](https://github.com/UzLung1435/Pilot-a7c2) listed in `community.json`; SDK target selectable with `-DPILOT_TARGET_A7C2_FW201=1` (requires Pilot CP UIPC v4 installed for `cpmem` / still hook) |
| **Sony FX30** (`ILME-FX30`) | `6.01` | Merged (`targets/fx30/`, `pilot_fx30.so`) | Pending | `menu_ui` ported (`modules/menu_ui/targets/fx30.h`); `cp_flash.py` supports FX30 6.01 |

## 3. Porting Layer 1: Model Identity & AP/CP Boot

### Step 1: Register the Body in `models.json` & `patch/pilot_model.h`

One Pilot build targets exactly one camera body so foreign binaries cannot be flashed or loaded by mistake:

1. Add an entry in [`models.json`](../models.json) with `camera`, `firmware`, `build_macro` (`PILOT_MODEL_<ID>`), `dso_soname`, `dso_path`, `boot_trace_path`, `marker_symbol`, `mount_callback_symbol`, `get_api_symbol`, `module_model_symbol` (`pilot_module_model_<id>`), `flash_header`, and `island_strings` (`0x400`..`0x490`, constrained by `island_string_slots`).
2. Add the matching `#elif defined(PILOT_MODEL_<ID>)` branch and `PILOT_MODEL_IDS` entry in [`patch/pilot_model.h`](../patch/pilot_model.h).
3. Verify zero drift between `models.json`, `patch/pilot_model.h`, and `targets/a7c2/patch.json`:

   ```sh
   python tools/pilot_tool/models.py --check
   python -m unittest tools/tests/test_models.py tools/tests/test_profiles.py
   ```

### Step 2: Author `targets/<model>/patch.json` (AP Map)

Use `targets/a6700/patch.json`, `targets/a7c2/patch.json`, and `targets/fx30/patch.json` as references:

- **`target`**: set `model`, `firmware`, `binary_size`, `binary_sha256`, `patched_binary_sha256`, and `coordinate_rule`.
  - If a body legitimately runs modified stock images (like `a7c2` `fl23`) that leave all Pilot hook windows and headers untouched, add them under `target.accepted_sources` (validated by `patch/on_camera_profiles.py`).
- **`segment`**: verify `PT_LOAD[0]` `p_filesz` / `p_memsz` extension offsets (`0x60` / `0x68`) and confirm `island_va` + `island_size` do not overlap the next `PT_LOAD` segment.
- **`patches`**: encode the `DT_INIT` epilogue branch (`post_fsys_mount_branch`), the AArch64 loader island (`post_fsys_mount_dlopen_island` with inline strings matching `models.json` `island_strings`), and the two `PT_LOAD[0]` size patches.
- **Note**: the repository distributes zero Sony firmware binaries. All SHA-256 checks, pre-write backups, and readback verification happen over USB during `prepare-ap` / `flash`.

### Step 3: Port CP UIPC v4 (`targets/<model>/cp/uipc_v4/`)

Required if modules on the new body need `PilotCpMemApi` (`api->cp_mem`) or `pilot_sdb` `CPMEM`:

- **`hook.S` & `link.ld`**: thumb/ARM hook entry and free CP code/data cave addresses.
- **`patch_handler.c`**: UIPC v4 route (`0x90030001`) + DACR patcher + status slot VA.
- **`cp.patch` (`pilot.patch.v1`)**: attach the `cpapp-b.bin` SHA-256, `patched_sha256`, `size_bytes`, and `receiver-hook` / `uipc-v4-handler` byte windows inside `targets/<model>/patch.json` (and wire writer validation in `patch/cp_flash.py` if adding a new CP target).

If CP UIPC v4 is not ported yet, AP-only modules still load and `api->cp_mem` calls return `PILOT_STATUS_UNSUPPORTED`.

## 4. Porting Layer 2: Module SDK Target JSONs (`sdk/`)

To allow SDK-based modules (using `pilot_pm_hook.h`, `pilot_general_hook.h`, `pilot_media_db.h`, or `sdk->cpmem`) to compile for a new body with `-DPILOT_TARGET_<ID>=1`:

### AP & Still-Capture Target (`sdk/targets/<model>_fw<ver>.json`)

Follow [`sdk/targets/a6700_fw200.json`](../sdk/targets/a6700_fw200.json) (`schema: "pilot.still-target.v1"`):

- `target_id` (e.g. `fx30_fw601`), `macro_name` (`PILOT_TARGET_FX30_FW601`), `model`, `firmware`.
- `ap_appfw.pm`: `suspend_bl_off` / `resume_bl_off` + original instructions/targets + `engine_state_off` / `engine_mgr_ptr_off` (required by `pilot_pm_hook.h`).
- `cp_still_sites`, `ap_appfw.dmm`, and `ap_appfw.media_db` (required by `pilot_general_hook.h` / `pilot_media_db.h`).
- `ap_appfw.state` (optional): shooting/AF/movie-rec/playback state globals used by `pilot_appfw_state.h` (`pilot_target_select.h` consumers that do not include `pilot_appfw_state.h` work without it). Omit unverified offsets rather than guessing.

`gen_target.py` emits `sdk/targets/pilot_target_<id>.h`, which includes `pilot_general_hook_blob_<id>.h` and `../cp_targets/cp_target_<id>.h`. Generate the per-target still-hook blob first if `ImageParam_Capture` offsets or `stock_encoder` differ from A6700 (pass the verified `r4` struct offsets and Thumb `stock_encoder` VA; `cp_still_hook.S` defaults keep A6700 unchanged):

```sh
python3 sdk/targets/gen_still_hook_blob.py --target <id> \
    --stock-encoder 0x... --yc-handle-off 0x... --seq-id-off 0x... \
    --planned-off 0x... --frame-idx-off 0x... --sub-type-off 0x... --desc-off 0x...
python sdk/targets/gen_target.py
```

This regenerates `sdk/targets/pilot_target_<id>.h` and `sdk/pilot_target_select.h`.

### CP Memory Cave Target (`sdk/cp_targets/<model>_fw<ver>.json`)

Follow [`sdk/cp_targets/a6700_fw200.json`](../sdk/cp_targets/a6700_fw200.json) (`schema: "pilot.cp-target.v1"`):

- `cp_image_sha256`, `cp_base_va`, `uipc_v4` (`hook_site_va`, `handler_va`, `status_slot_va`, `scratch_va`, `trigger_site_va`, etc.).
- `rodata_unlock`: L1 descriptor range if any code caves sit in `.rodata` (`XN=1`).
- `code_caves` and `state_caves`: audited unused `.text` / `.rodata` / `.bss` spans.

Generate `sdk/cp_targets/cp_target_<id>.h`:

```sh
python sdk/cp_targets/gen_cp_target.py sdk/cp_targets/<id>.json sdk/cp_targets/cp_target_<id>.h
```

Run host offline checks (for example `sdk/tests/test_target_a7c2_fw201.c` with `-DPILOT_MODEL_A7C2=1 -DPILOT_TARGET_A7C2_FW201=1`) before on-camera testing.

## 5. Module Compatibility Declarations (`module.json` & `build.sh`)

- In `modules/<mod>/module.json`, list supported `devices`, `abi: 2`, `requires`, and per-model `artifacts` (see [`modules/menu_ui/module.json`](../modules/menu_ui/module.json) and [`modules/sample/module.json`](../modules/sample/module.json)).
- In `modules/<mod>/build.sh`, accept `PILOT_MODEL` (`a6700`, `fx30`, `a7c2`, ...), pass `-D$model_macro`, and assert via `readelf -sW` that `pilot_module_model_<id>` is exported.

## 6. On-Camera Verification Checklist

1. **Cross-build DSO & run offline checks**:
   ```sh
   PILOT_MODEL=<model> PILOT_SYSROOT=/path/to/sysroot bash patch/build_pilot_dso.sh
   python tools/pilot_tool/models.py --check
   python -m unittest discover -s patch/tests -p 'test_*.py'
   python -m unittest discover -s tools/tests -p 'test_*.py'
   ```
2. **Read-only AP preflight (no flash writes)**:
   ```sh
   python tools/pilot.py flash prepare-ap --map targets/<model>/patch.json --pilot ./build/<dso_soname> --output-dir ./ap-plan
   ```
   Confirm `preflight-report.json` matches every stock window byte on the camera.
3. **Read-only flasher check**:
   ```sh
   python tools/pilot.py flash writer-check --map ./ap-plan/patch.json --writer <writer.so> --pilot ./ap-plan/<dso_soname>
   ```
4. **Flash AP & inspect SD boot log**: install, cold power-cycle (remove battery >= 5s), and verify `/pilot/log.txt` loads `pilot_menu_ui` / `pilot_sample` cleanly.
5. **Verify CP UIPC v4 (if ported)**: run `cp-check` → `cp-install` → verify `PilotCpMemApi` via `pilot_sdb` (`cpmem read`) or an SDK test module.
6. **Verify rollback**: confirm `flash restore` and `cp-restore` cleanly restore stock SHA-256 checksums.

## 7. Submitting a Community Port

Open a PR ([CONTRIBUTING.md](CONTRIBUTING.md)) with:

- Camera model and firmware version
- `models.py --check` / offline unit test results and read-only `prepare-ap` summary
- Cold-boot `/pilot/log.txt` snippet and rollback confirmation
- Optional entry in [`community.json`](../community.json) (`ports[]`) if distributing standalone prebuilt binaries

[Back to README](../README.md)
