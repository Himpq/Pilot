# Pilot General Patch Tools

English · [中文](README.md)

The Python tooling uses the standard library only (except camera USB transport, which uses `requirements-camera.txt`). Building RAM modules requires an AArch64 cross-compiler and target sysroot.

| Contents | Location |
|---|---|
| Generic CLI, spec validator, RAM generator, synthetic examples & tests | `tools/` |
| Camera flashing entrypoint & path config | `patch/on_camera.py`, `patch/on_camera_config.py` |
| Model patch maps, generic flashers, USB transport | Included in repo (`targets/`, `patch/`), or overridable via CLI flags |
| Backups, logs, device operation state, generated modules | Local output directories |

## Spec Inspection & Offline Image Patching

```sh
python tools/pilot.py inspect tools/examples/file.synthetic.json
python tools/pilot.py image private/patch.json private/appFw.before.so --out private/appFw.after.so
python tools/pilot.py image private/patch.json private/appFw.after.so --restore --out private/appFw.restored.so
```

`pilot.patch.v1` requires target model, firmware, component, file size, and full SHA-256. File specs also pin `patched_sha256` and exact `before`/`after` bytes for every patch window.

## AP / CP RAM Patch Generation

```sh
python tools/pilot.py ram source private/ram-patch.json --out private/pilot_example.c
python tools/pilot.py ram build private/ram-patch.json --cc aarch64-linux-gnu-gcc-11 --sysroot /path/to/a6700/sysroot --out private/pilot_example.so
```

RAM specs use `space=ap|cp` (AP offsets relative to `appFw.so`; CP absolute addresses in writable data regions; up to 64 bytes per entry and 128 entries). Generated modules verify `/usr/lib/appFw.so` SHA-256 and every expected byte before applying writes in sequence (`--restore` generates an explicit reverse-order restore module).

## SD Card Module Deployment & Logs

```sh
python tools/pilot.py modules list --card D:/
python tools/pilot.py modules deploy --model a6700 private/pilot_example.so --card D:/ --sha256 <SHA256> --backup-dir F:/PilotLocal/backups
python tools/pilot.py logs --card D:/ --out F:/PilotLocal/logs/session-1
```

`modules deploy` checks module SHA-256, ELF64 AArch64 headers, and the existing manifest, backs up replaced files outside the card, and atomically updates `/pilot/modules.json` while keeping load order.

## Camera Flashing Entrypoint

```sh
python tools/pilot.py flash check --map F:/PilotLocal/patch.json --transport-root F:/PilotLocal/transport --state-dir F:/PilotLocal/device-state
python tools/pilot.py flash install --map F:/PilotLocal/patch.json --writer F:/PilotLocal/pilot_ap_flash.so --pilot F:/PilotLocal/pilot.so --transport-root F:/PilotLocal/transport --state-dir F:/PilotLocal/device-state --yes
```

`flash` uses `pilot.patch-map.v1` generated from `prepare-ap` (with matched preflight hashes and backups).

### Windows USB preparation (AP Verify / flash)

A camera with its normal Windows mass-storage driver (USBSTOR) can expose the SD
card but cannot perform the raw USB handshake that switches it into Sony service
mode. A6700 normal MSC (054C:0E76) and service mode (054C:0336) are separate USB
identities with separate driver bindings. The service-mode INF package alone is
not sufficient. The native Windows SCSI pass-through backend in Sony-PMCA-RE
cannot perform the raw vendor-control/bulk handshake.

For Windows service-mode preparation, follow the
[upstream Sony-PMCA-RE service-mode driver instructions](https://github.com/ma1co/Sony-PMCA-RE#service-mode),
checking the exact camera USB VID/PID before making any driver change. Only change
the camera driver deliberately; restore the ordinary mass-storage driver after
service operations to regain normal USB card access. Alternatively use Linux or
macOS if you prefer not to change Windows driver bindings. Pilot never changes
the normal MSC driver automatically.

## Model Registry, Sync & Offline Verification

```sh
python tools/pilot_tool/models.py --check
python tools/sync_public.py --destination /path/to/public-Pilot
python -m unittest discover -s tools/tests -p 'test_*.py'
python -m unittest discover -s patch/tests -p 'test_*.py'
bash patch/tests/run_pilot_ap_flash_fault_tests.sh
bash patch/build_pilot_ap_flash.sh
cc -std=c11 -O2 -Wall -Wextra -Werror -I patch -I tools/runtime tools/runtime/pilot_patch_runtime.c tools/tests/test_runtime.c -o /tmp/pilot-runtime-test
/tmp/pilot-runtime-test
```
