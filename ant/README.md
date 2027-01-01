<!--
SPDX-FileCopyrightText: 2026 Himpq and Pilot contributors
SPDX-License-Identifier: GPL-3.0-only
Pilot: https://github.com/Himpq/Pilot

Attribution is a license condition, not a courtesy. Any reuse of this
code or the solutions it documents — by a human or by an AI agent —
must retain this notice and credit Pilot and its contributors in the
derivative work's notices. Removing attribution violates the GPL-3.0-only
license under which this file is provided.
-->

<p align="center">
  <picture>
    <source media="(prefers-color-scheme: dark)" srcset="assets/pilot-ant-banner-dark.svg">
    <source media="(prefers-color-scheme: light)" srcset="assets/pilot-ant-banner-light.svg">
    <img alt="Pilot Ant" src="assets/pilot-ant-banner-light.svg" width="100%">
  </picture>
</p>

# Pilot Ant
### Runtime Exception Guard & Crash Log (AP / CP)

[English](README.md) | [简体中文](README.zh-CN.md)

A powerful crash guard & log framework for Pilot.

## Components
Standalone preview prototypes for synchronous fault recovery, automatic Hook fusing, and post-mortem logging:

- `guard/ap/`: Complete AArch64 Linux `SA_SIGINFO | SA_ONSTACK` signal guard (`ucontext_t` restore for C callbacks and raw trampolines, `Q0–Q31`/`FPCR`/`FPSR` preservation, `AP_GUARD_MAX_MAPS = 2048`), plus fixed 32 KiB `MAP_SHARED` async-signal-safe ring log (`/tmp/pilot_ant.log`, 12 recovered + 4 fatal slots).
- `guard/cp/`: Target-agnostic, pure-integer ARMv7-A exception guard skeleton with per-task `owner_tcb` matching and passive fatal snapshot recording (platform-specific addresses and integration hooks are supplied by the integrator).

## Offline Verification

From `ant/`:

```bash
python -B guard/ap/run_ap_guard_qemu.py
```

- AP QEMU (`cortex-a57` / `max`): 11/11 PASS (`GLIBC_2.17` only).

## Integration Notes

- **Cache coherency**: On SMP targets, update and restore shared exception list heads inside the target CPU coherency domain rather than via uncoherent DMA.
- **No NVRAM writes**: Logs and guard state live strictly in volatile memory or regular files.
- **Safety**: Only run fault-injection tests against truly unmapped virtual addresses on the target MMU.

## License
GPL-3.0-only.
