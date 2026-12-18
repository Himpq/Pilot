# Sample Module (`pilot_sample.so`)

English · [中文](README.zh-CN.md)

Minimal starter template demonstrating recommended Pilot module practices:

- **ABI & metadata**: `pm_api_compatible()` check, `PILOT_MODULE_META("sample", "0.1.0", "sdk=1")`, and `PILOT_MODULE_MODEL_FN` export for multi-model isolation (`a6700`, `a7c2`, `fx30`).
- **Config persistence**: schema-validated `key=value` load/save via `sdk/pilot_sdk.h` (`config.txt`).
- **Bilingual `MenuUI` integration**: `pilot_ui_register_menu()` with live EN/ZH language switching (`localization.h`), dynamic module description (`pilot_ui_set_module_desc()`), and toast notifications (`pm_toast_show()`).
- **Non-blocking initialization**: quick setup in `pilot_module_init()`, heavy or CP checks inside a detached `pthread`.

## Build

```sh
# Default (a6700 -> build/pilot_sample.so)
PILOT_SYSROOT=/path/to/target/sysroot bash modules/sample/build.sh

# Build for FX30 or A7C II, or all supported models
PILOT_MODEL=fx30 PILOT_SYSROOT=/path/to/target/sysroot bash modules/sample/build.sh
PILOT_MODEL=a7c2 PILOT_SYSROOT=/path/to/target/sysroot bash modules/sample/build.sh
PILOT_MODEL=all  PILOT_SYSROOT=/path/to/target/sysroot bash modules/sample/build.sh
```

`build.sh` automatically checks ELF64 AArch64 headers, zero `TEXTREL`, exported `pilot_module_init` + `pilot_module_model_<id>`, and validates `@PILOT_META@` with `tools/verify_module_release.py`.

## Host Test

```sh
cc -std=c11 -Wall -Wextra -Werror -I patch -I sdk -I modules/menu_ui -I modules/sample \
  modules/sample/tests/test_sample_host.c -o /tmp/test_sample_host -pthread -ldl
/tmp/test_sample_host
```

## Deploy to Camera

1. Copy `pilot_menu_ui.so` (or `pilot_menu_ui_fx30.so` on FX30) and the matching `pilot_sample*.so` to `/pilot/` on the exFAT SD card.
2. Add both to `/pilot/modules.json` with `pilot_menu_ui*.so` listed **before** `pilot_sample*.so` (see [`modules.example.json`](modules.example.json)).
3. For quick iteration over Wi-Fi using [`pilot_sdb`](../sdb/README.md):
   ```sh
   python tools/sdb.py <camera_ip> push build/pilot_sample.so sd:/pilot/pilot_sample.so
   ```
   Cold-reboot the camera, then pull logs:
   ```sh
   python tools/sdb.py <camera_ip> pull sd:/pilot/log.txt log.txt
   python tools/sdb.py <camera_ip> pull sd:/pilot/modules/pilot_sample/module.log module.log
   ```
