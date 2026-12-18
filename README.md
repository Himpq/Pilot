<img src="docs/assets/pilot-banner.jpg" alt="Pilot" width="100%" />

[![License: GPL v3](https://img.shields.io/badge/License-GPLv3-blue.svg)](LICENSE)
[![Platform: BIONZ XR](https://img.shields.io/badge/Platform-BIONZ%20XR-blue)](docs/USAGE.md)
[![Sony α6700](https://img.shields.io/badge/Sony-%CE%B16700-EA5B0C)](docs/USAGE.md)
[![Firmware 2.00](https://img.shields.io/badge/Firmware-2.00-555555)](docs/USAGE.md)
[![Downloads](https://img.shields.io/github/downloads/Himpq/Pilot/total)](https://github.com/Himpq/Pilot/releases) &nbsp; · &nbsp; English · [中文](README.zh-CN.md)

Pilot is a modular extension framework for Sony cameras. It supports runtime access to AP / CP memory, writing to code regions, and loading feature modules from the SD card.

**[Usage](docs/USAGE.md) · [Development](docs/DEVELOPMENT.md) · [Porting](docs/PORTING.md) · [Sample Module](modules/sample/) · [Research Credits](NOTICE.md)**

## Features

- **Video** — [2K / 4K / 5.76K OpenGate, 6K recording and oversampled 1080p](modules/video_modes/) · [Shutter angle control](modules/shutter_angle/)
- **Monitoring** — [Anamorphic de-squeeze](modules/desqueeze/) · [Live waveform](modules/pilot_canvas/) · [Handheld stability indicator](modules/handheld_assist/)
- **Photography** — [Picture Profile LUTs (PPLUT1–4) for stills](modules/pplut_still/)
- **Pilot Utils** — [FL2 / FL3 Creative Looks, SD card speed check bypass and shutter closing at power-off](modules/utils/) · [Browse and contribute filters](filters/)
- **Extensions** — [Manage modules in the camera menu](modules/menu_ui/) · [Wireless debugging](modules/sdb/)

[All modules](modules/README.md) · [Community modules](community.json) · [Downloads](https://github.com/Himpq/Pilot/releases)

## Discussion
Feel free to open an issue to report bugs, suggest new ideas, or share your success stories. See [docs/CONTRIBUTING.md](docs/CONTRIBUTING.md) for PRs and adding your plugin to [community.json](community.json).

## Develop

- **Module loading**: SD-card manifest (`/pilot/modules.json`) with dependency ordering and per-model isolation (`models.json` / `patch/pilot_model.h`).
- **Memory ops**: AP/CP read/write via `PilotApi`, async UIPC v4 batching, CP alloc helpers.
- **Hook & SDK**: `sdk/pilot_sdk.h`, `sdk/pilot_ap_hook.h`, `sdk/pilot_cpmem_alloc.h`, `sdk/pilot_pm_hook.h`, `sdk/pilot_general_hook.h`, and `sdk/pilot_mod_util.h` for safe patching and lifecycle management.
- **Logging**: SD-card I/O plus isolated framework (`log`) and per-module (`mlog`) logs.
- **SD-card loaded & crash-safe**: Only a minimal boot hook lives on the AP. Modules and `/pilot/modules.json` stay on the SD card—if a module misbehaves, pull the card or disable it in `modules.json` to recover without touching internal flash.
- **RAM-only patching**: Modules patch AP/CP memory at runtime instead of baking feature changes into persistent firmware binaries, keeping installs clean and reversible.
- **Wireless debugging (`sdb`)**: Run shell commands, push/pull SD card files, inspect logs, and access AP/CP memory over Wi-Fi via [`pilot_sdb`](modules/sdb/) without repeated card swaps and cold reboots.

- [Development & SDK Guide](docs/DEVELOPMENT.md) · [中文](docs/DEVELOPMENT.zh-CN.md)
- [Sample Module Template (`modules/sample/`)](modules/sample/)
- [Porting to a New Camera / Firmware](docs/PORTING.md) · [中文](docs/PORTING.zh-CN.md)
- [General Patch Tools](tools/README.en.md) · [中文](tools/README.md)

## Camera Porting Status

| Camera | Firmware | AP Boot & DSO | CP UIPC v4 | SDK Target (`sdk/targets/`) | Modules & Notes |
|---|---|---|---|---|---|
| **Sony α6700** (`ILCE-6700`) | `2.00` | Verified on hardware (`targets/a6700/`, `pilot.so`, `PilotManager`) | Verified on hardware (`targets/a6700/patch.json`) | Ready (`a6700_fw200.json`) | All official modules (`modules/README.md`) + `sample` |
| **Sony α7C II** (`ILCE-7CM2`) | `2.01` | Target & flasher merged (`targets/a7c2/`, `patch.a7c2.json`, `stock` / `fl23` profiles) | Patch & delta writer merged (`patch/cp/a7c2_uipc_v4/`, `cp_flash_a7c2.py`) | Pending | Community port [`Pilot-a7c2`](https://github.com/UzLung1435/Pilot-a7c2) & `a7c2-open-gate` in `community.json`; `sample` builds; official modules pending |
| **Sony FX30** (`ILME-FX30`) | `6.01` | Target & map merged (`targets/fx30/`, `pilot_fx30.so`) | Map & writer support merged (`targets/fx30/cp/uipc_v4/`, `cp_flash.py`) | Pending | `menu_ui` ported (`targets/fx30.h`, `pilot_menu_ui_fx30.so`) + `sample` builds; other official modules pending |

See [docs/PORTING.md](docs/PORTING.md) and [models.json](models.json) for how model isolation and target configs work.

## Sponsors

Thank you to our supporters — see [SPONSORS.md](SPONSORS.md).
