<img src="docs/assets/pilot-banner.jpg" alt="Pilot" width="100%" />

[![License: GPL v3](https://img.shields.io/badge/License-GPLv3-blue.svg)](LICENSE)
[![Platform: BIONZ XR](https://img.shields.io/badge/Platform-BIONZ%20XR-blue)](docs/USAGE.zh-CN.md)
[![Sony α6700](https://img.shields.io/badge/Sony-%CE%B16700-EA5B0C)](docs/USAGE.zh-CN.md)
[![Firmware 2.00](https://img.shields.io/badge/Firmware-2.00-555555)](docs/USAGE.zh-CN.md)
[![Downloads](https://img.shields.io/github/downloads/Himpq/Pilot/total)](https://github.com/Himpq/Pilot/releases) &nbsp; · &nbsp; 中文 · [English](README.md)

Pilot 是索尼相机的模块化扩展框架，支持运行时访问 AP / CP 内存、写入代码区，并从 SD 卡加载功能模块。

**[使用指南](docs/USAGE.zh-CN.md) · [开发文档](docs/DEVELOPMENT.zh-CN.md) · [机型移植](docs/PORTING.zh-CN.md) · [示例模块](modules/sample/README.zh-CN.md) · [研究来源与致谢](NOTICE.md)**

<table>
  <tr>
    <td width="50%"><img width="100%" alt="Pilot Manager 模块市场" src="gui/assets/market.png" /></td>
    <td width="50%"><img width="100%" alt="Pilot Manager 滤镜市场" src="gui/assets/filters.png" /></td>
  </tr>
</table>

## 功能

- **视频录制** — [2K / 4K / 5.76K OpenGate、6K 录制、1080p 超采](modules/video_modes/) · [快门角度控制](modules/shutter_angle/)
- **拍摄辅助** — [变形镜头反挤压](modules/desqueeze/) · [实时波形图](modules/pilot_canvas/) · [手持稳定性指示](modules/handheld_assist/)
- **照片拍摄** — [在照片模式下使用 PPLUT1–4](modules/pplut_still/)
- **Pilot Utils** — [FL2 / FL3 创意外观、绕过 SD 卡速度检查、关机时关闭快门帘](modules/utils/) · [浏览和分享滤镜](filters/)
- **系统扩展** — [在相机菜单中管理模块](modules/menu_ui/) · [无线调试](modules/sdb/)

[全部模块](modules/README.md) · [社区模块](community.json) · [下载](https://github.com/Himpq/Pilot/releases)

## Discussion
欢迎开 Issue 反馈问题、交流想法或分享实机成果。Fork 提 PR 或申请将插件收录至 [community.json](community.json) 请见 [docs/CONTRIBUTING.md](docs/CONTRIBUTING.md)。

## Develop

- **模块加载**：通过 SD 卡清单（`/pilot/modules.json`）组合模块并自动处理依赖顺序，配合 `models.json` / `patch/pilot_model.h` 做机型隔离。
- **内存操作**：`PilotApi` 统一读写 AP/CP 内存，支持异步 UIPC v4 批量写入与 CP 内存分配。
- **Hook 与 SDK**：提供 `sdk/pilot_sdk.h`、`sdk/pilot_ap_hook.h`、`sdk/pilot_cpmem_alloc.h`、`sdk/pilot_pm_hook.h`、`sdk/pilot_general_hook.h` 与 `sdk/pilot_mod_util.h`，统一配置、近距跳板、唤醒恢复与安全补丁。
- **日志系统**：SD 卡文件 I/O，框架（`log`）与各模块（`mlog`）日志独立隔离。
- **卡载与防变砖**：机身 AP 只挂极简引导钩子，所有功能模块与 `/pilot/modules.json` 均放在 SD 卡上；模块异常时拔卡或在配置中禁用即可恢复，不伤及机身固件。
- **纯内存热补丁（RAM-only）**：各功能由模块在运行时向 AP / CP 内存打补丁，不改写固化固件里的业务二进制，开关与卸载干净可逆。
- **SDB 无线调试**：通过 [`pilot_sdb`](modules/sdb/README.zh-CN.md) 在 Wi-Fi 下直接执行命令、推拉 SD 卡文件、查看日志与访问 AP/CP 内存，无需反复插拔卡和冷启动。

- [模块开发与 SDK 指南](docs/DEVELOPMENT.zh-CN.md) · [English](docs/DEVELOPMENT.md)
- [示例模块模板（`modules/sample/`）](modules/sample/README.zh-CN.md)
- [新机型 / 固件移植指南](docs/PORTING.zh-CN.md) · [English](docs/PORTING.md)
- [通用补丁工具](tools/README.md) · [English](tools/README.en.md)

## 机型迁移进度

| 机型 | 固件 | AP 引导与 DSO | CP UIPC v4 | SDK Target（`sdk/targets/`） | 模块适配与当前说明 |
|---|---|---|---|---|---|
| **Sony α6700**（`ILCE-6700`） | `2.00` | 已实机验证（`targets/a6700/`、`pilot.so`、`PilotManager`） | 已实机验证（`targets/a6700/patch.json`） | 已就绪（`a6700_fw200.json`） | 全部官方模块（[`modules/README.md`](modules/README.md)）+ `sample` 示例模块 |
| **Sony α7C II**（`ILCE-7CM2`） | `2.01` | 已合入 AP 目标与刷写支持（`targets/a7c2/`、`patch.a7c2.json`，兼容 `stock` 与 `fl23` 基线） | 已合入补丁与差分刷写器（`patch/cp/a7c2_uipc_v4/`、`cp_flash_a7c2.py`） | 待补齐 | 社区移植 [`Pilot-a7c2`](https://github.com/UzLung1435/Pilot-a7c2) 与 `a7c2-open-gate` 已收录于 `community.json`；`sample` 支持编译；官方模块待合并 |
| **Sony FX30**（`ILME-FX30`） | `6.01` | 已合入目标与映射（`targets/fx30/`、`pilot_fx30.so`） | 已合入映射与刷写支持（`targets/fx30/cp/uipc_v4/`、`cp_flash.py`） | 待补齐 | `menu_ui` 已完成移植（`targets/fx30.h`、`pilot_menu_ui_fx30.so`），`sample` 支持编译；其余官方业务模块待适配 |

机型隔离机制与 Target 配置格式详见 [新机型 / 固件移植指南](docs/PORTING.zh-CN.md) 与 [`models.json`](models.json)。

## 赞助与致谢

感谢每一位支持本项目的朋友，详见 [SPONSORS.md](SPONSORS.md)。
