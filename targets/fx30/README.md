# Sony ILME-FX30 · firmware 6.01

This contribution covers three optional SD modules and the CP patch map. It does **not** port the AP installer, Menu UI or the complete camera runtime. Use only with an existing FX30 ABI 2 runtime. A model tag is not a firmware version check. Never load an ILCE-6700 build on this body.

## Modules

Run from the repository root on Linux with a matching FX30 sysroot and AArch64 GNU toolchain. `PILOT_A6700_SYSROOT` is the historical variable name, **not** the required camera model.

```sh
bash modules/tests/run_fx30.sh
export PILOT_A6700_SYSROOT=/path/to/fx30-6.01-rootfs
bash modules/fx30_raw/build.sh
bash modules/fx30_fan/build.sh
bash modules/fx30_burst/build.sh
```

Each build produces `modules/fx30_<name>/build/pilot_<name>.so`. No release index or card manifest is changed. The three default outputs matched the previously read-back SD files in the reference build. This is not a claim of full capture validation.

- **RAW + ADC14**: exposes Sony RAW File Type. Mode 2 (default) observes ADC14 without CP writes. Mode 1 exposes just the native menu. To build the integrated, opt-in selector sync variant instead, run `PILOT_RAW_NATIVE_ONLY=3 bash modules/fx30_raw/build.sh`. It replaces the same `pilot_raw.so`; do not install two variants or a separate ADC14 module. Sony menu callbacks remain in place. The sync worker requests A000 for uncompressed/lossless RAW and stock for compressed or non-RAW, for single and continuous drive. It checks a stable context, paired selectors and the CP identity; mixed or unknown selectors are refused. A failed change stops automatic sync. Stable settings are **not** a shutter interlock. Do not change settings during capture or use another selector writer. A selector readback does not prove ARW bit depth. Verify stock readback before removing a writer; do not rely on unloading to restore RAM.
- **Fan**: exposes the native fourth option without changing the selected policy at load. The optional Still Fan control needs a compatible FX30 Menu UI loaded first and a matching UPM backend. Monitor temperatures; this is not thermal protection.
- **Burst**: exposes continuous drive and speed choices and refreshes the runtime support maps. The native functions and heap layout are build-specific. The seven gate checks are not an atomic transaction. Menu availability does not prove sustained frame rate.

## CP reference

`patch.json` → `cp.patch` is the canonical file mapping for this FX30 6.01 device readback. Reversing only the two declared windows reproduced the stock digest; all other bytes matched. The receiver is unchanged. Only seven bytes in the 624-byte handler differ from the previous static target, preserving Thumb state when calling `osal_msg_size`. The old static mapping is not a stock preimage. Do not apply this mapping over an already modified image.

| CP image | SHA-256 |
| --- | --- |
| Stock | `2877ba56332e9157bfea7610b2ac8561e6edfbea9c26ff8bafa0531f8fe3a247` |
| Device reference | `db3a6565e77861a6bc4f485d29808869c64b076e9b406add9f7970743c7250e7` |

The assembly and linker script document the corrected call and reserved literal. The full C build is toolchain-dependent; a local GCC 13 rebuild matched those two sites but **not** the whole handler. Do not substitute a regenerated blob for the pinned bytes. The offline tests compare the runtime classifier with the map. No firmware or private device data is included.

## Credits

Based on [Pilot](https://github.com/Himpq/Pilot) by Himpq and Pilot contributors and [FireHydrant](https://github.com/Himpq/FireHydrant) research. FX30 module adaptations and device validation by fantangCK, including the FX30 RAMFX selector work and the burst-v7 research profile. See also [chocotan/fx30-qemu](https://github.com/chocotan/fx30-qemu). The new module sources use GPL-3.0-only; see the repository [license](../../LICENSE). Existing third-party licenses are unchanged.
