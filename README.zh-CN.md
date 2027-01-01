<p align="center">
  <img src="docs/assets/pilot-hero-flight.jpg" alt="Pilot" width="100%" />
</p>

<p align="center">
  <a href="LICENSE"><img src="https://img.shields.io/badge/GPLv3-52788A?label=license&labelColor=26292b&style=flat" alt="License: GPL v3" /></a>
  &nbsp;
  <a href="docs/USAGE.zh-CN.md"><img src="https://img.shields.io/badge/BIONZ_XR-986D50?label=platform&labelColor=26292b&style=flat" alt="Platform: BIONZ XR" /></a>
  &nbsp;
  <a href="https://github.com/Himpq/Pilot/releases"><img src="https://img.shields.io/github/downloads/Himpq/Pilot/total?label=downloads&labelColor=26292b&color=527E70&style=flat" alt="Downloads" /></a>
  &nbsp;
  <a href="https://github.com/Himpq/Pilot/stargazers"><img src="https://img.shields.io/github/stars/Himpq/Pilot?label=stars&labelColor=26292b&color=94835B&style=flat" alt="GitHub stars" /></a>
</p>

<p align="center">
  <strong>面向索尼相机的模块化扩展框架。</strong>
</p>

<p align="center">
  Pilot 支持运行时访问 AP / CP 内存、写入代码区，并从 SD 卡加载功能模块。
</p>

<p align="center">
  <strong><a href="docs/USAGE.zh-CN.md">使用指南</a> · <a href="docs/DEVELOPMENT.zh-CN.md">开发文档</a> · <a href="docs/PORTING.zh-CN.md">机型移植</a> · <a href="NOTICE.md">研究来源与致谢</a></strong>
  &nbsp; | &nbsp;
  中文 · <a href="README.md">English</a>
</p>

---

## 功能

<table>
  <tr>
    <td colspan="2">
      <img src="docs/assets/pilot-features-osd.jpg" alt="Pilot OSD 功能展示" width="100%" />
    </td>
  </tr>
  <tr>
    <td width="50%">
      <strong>视频录制</strong><br />
      <sub><a href="modules/video_modes/">OpenGate 与 6K 录制</a> · <a href="modules/shutter_angle/">快门角度</a></sub>
    </td>
    <td width="50%">
      <strong>拍摄辅助</strong><br />
      <sub><a href="modules/desqueeze/">反挤压</a> · <a href="modules/pilot_canvas/">实时波形</a> · <a href="modules/handheld_assist/">防抖辅助</a></sub>
    </td>
  </tr>
  <tr>
    <td width="50%">
      <strong>照片与工具</strong><br />
      <sub><a href="modules/comp_photo/">计算摄影</a> · <a href="modules/auto_recog/">自动主体识别</a> · <a href="https://github.com/zhuorantiancheng/a6700-precapture">预拍摄（社区）</a> · <a href="modules/pplut_still/">照片 PPLUT</a> · <a href="modules/utils/">FL2/FL3 与卡速绕过</a> · <a href="filters/">滤镜</a></sub>
    </td>
    <td width="50%">
      <strong>系统扩展</strong><br />
      <sub><a href="modules/menu_ui/">MenuUI</a> · <a href="modules/sigma_ui/">SigmaUI</a> · <a href="modules/sdb/">无线调试</a></sub>
    </td>
  </tr>
</table>

<table>
  <tr>
    <td width="50%"><img width="100%" alt="Pilot Manager 模块市场" src="gui/assets/market.png" /></td>
    <td width="50%"><img width="100%" alt="Pilot Manager 滤镜市场" src="gui/assets/filters.png" /></td>
  </tr>
</table>

<p align="center">
  <a href="modules/README.md">全部模块</a> · <a href="community.json">社区模块</a> · <a href="https://github.com/Himpq/Pilot/releases">下载</a>
</p>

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

## 机型迁移进度

| 机型 | 固件 | AP / CP | SDK Target | 模块 |
|---|---|---|---|---|
| **α6700** | 2.00 | 已验证 | 已就绪 | 全部官方模块 |
| **α7C II** | 2.01 | 已合入 | 待补齐 | 移植模块调试中 |
| **FX30** | 6.01 | 已合入 | 待补齐 | 已适配 `menu_ui` |

欢迎所有潜在支持机型及有经验的爱好者加入，共同推进这些设备的模块移植工作。

Target 配置与移植细节详见 [docs/PORTING.zh-CN.md](docs/PORTING.zh-CN.md) 与 [`models.json`](models.json)。

## 赞助与致谢

感谢每一位支持本项目的朋友，详见 [SPONSORS.md](SPONSORS.md)。
