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

## 开发者支持

<table>
  <tr>
    <td width="50%">
      <strong>AP / CP 运行时与内存</strong><br />
      <sub><a href="sdk/pilot_ap_hook.h">AP / CP 运行时内存注入改写</a> · <a href="sdk/pilot_cpmem_alloc.h">CP Alloc</a> · <a href="sdk/pilot_pm_hook.h">休眠唤醒恢复</a></sub>
    </td>
    <td width="50%">
      <strong>相机管线与硬件</strong><br />
      <sub><a href="sdk/pilot_general_hook.h">拍照管线 Hook</a> · <a href="sdk/pilot_adam_hub.h">Adam NPU</a> · <a href="sdk/hardware/">Wi-Fi / P2P / BLE</a> · <a href="sdk/pilot_media_db.h">媒体库</a></sub>
    </td>
  </tr>
  <tr>
    <td width="50%">
      <strong>UI 与模块框架</strong><br />
      <sub><a href="modules/menu_ui/">MenuUI</a> · <a href="sdk/pilot_sigma_ui.h">SigmaUI</a> · <a href="sdk/pilot_ux_layer.h">UX 图层绘制</a> · <a href="sdk/pilot_sdk.h">配置与清单加载</a></sub>
    </td>
    <td width="50%">
      <strong>无线调试与安全机制</strong><br />
      <sub><a href="modules/sdb/README.zh-CN.md">SDB 无线调试（Wi-Fi Shell、文件推拉、日志与内存访问）</a> · 纯 RAM 热补丁 · 拔卡防变砖</sub>
    </td>
  </tr>
</table>

<p align="center">
  <a href="sdk/README.zh-CN.md">SDK 总览</a> · <a href="docs/DEVELOPMENT.zh-CN.md">开发文档</a> · <a href="docs/PORTING.zh-CN.md">机型移植</a> · <a href="modules/sdb/README.zh-CN.md">SDB 无线调试</a>
</p>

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
