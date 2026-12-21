# Pilot Comp Photo (`pilot_comp_photo.so`)

面向 Sony ILCE-6700 (FW 2.00) 的统一**计算摄影（Comp Photo）**模块，将多个互斥的计算静态拍摄后端整合到同一个单选切换菜单下：

- **关闭** (`Off`)
- **Live ND**（含三脚架 ND、手持防抖 ND、车轨/星轨 Max，支持 4 / 8 / 16 / 32 张与等效快门角标）
- **实时合成** (`Live Comp`，复用 Live ND 管线；当前已知问题见下方说明)
- **多重曝光** (`Multi-Exp`，支持变亮 / 变暗 / 正片叠底 / 滤色 / 平均及 LV 叠影预览)
- **HDR 合成** (`HDR Merge`，基于 26MP `cp_hdr`)

## 界面预览

| SigmaUI 菜单 | 原厂 Fn 菜单 | Live ND 等效快门角标 |
| :---: | :---: | :---: |
| <img src="assets/comp_photo_sigmaui.png" width="280" alt="Comp Photo in SigmaUI" /> | <img src="assets/comp_ph_fn_menu.png" width="280" alt="Comp Photo Mode in native Fn menu" /> | <img src="assets/nd_bar.png" width="280" alt="Live ND shutter speed badge" /> |

## 使用要求

- **文件格式**：必须使用 **JPEG** 或 **RAW+JPEG**（三个后端均挂在 `Stage_MainEnc`，**纯 RAW 下不会触发**）。
- **依赖与顺序**：需配套 `pilot_menu_ui.so` 与 `pilot_canvas.so`（在 `/pilot/modules.json` 中排在二者之后）。
- **互斥提示**：**不要**与独立的 `pilot_live_nd.so`、`pilot_multi_exp.so`、`pilot_cp_hdr.so` 同时启用。
- **Fn 菜单**：主菜单「计算摄影模式 / `Comp Photo Mode`」支持绑定到原厂 Fn 菜单（静态照片档，需支持 `pilot_ui_register_menu_v2` 的 `MenuUI`）。
- **双语支持**：主菜单及 `Live ND`、`多重曝光`、`HDR` 三个子菜单均支持 `en` / `zh` 即时切换。

## 当前状态

- **Live ND / 多重曝光 / HDR 合成**：已验证可用（配置隔离、互斥切换与 `StillHub` 注册正常）。
- **实时合成 (`Live Comp`)**：**WIP / 已知问题**。实机 SDB 日志中可完成采集、S2 停止并合并生成 `scn`/`thm`，但存在保留帧计数异常（`cap=76 kept=0 drop_req=76 drop_done=76`），待进一步定位修复。

## 架构特点

- **单选互斥切换**：切换「计算摄影模式」时先关闭旧后端（若正在拍摄中则拒绝切换并回滚 UI 选项），再开启新后端。
- **配置隔离**：三个后端原有的 `settings.cfg` 自动重定向到 `live_nd.cfg`、`multi_exp.cfg`、`cp_hdr.cfg`，统一模式保存在 `comp_photo.cfg`，互不覆盖。

## 构建

```sh
bash Pilot/modules/comp_photo/build.sh
```

产物输出到 `Pilot/build/pilot_comp_photo.so`（构建脚本默认执行 `strip --strip-all`，且保留 `.rodata` 中的 `PILOT_MODULE_META`）。

## 安装

将 `pilot_comp_photo.so` 放入 SD 卡 `/pilot/`，并在 `/pilot/modules.json` 中排在 `pilot_menu_ui.so` 和 `pilot_canvas.so` 之后启用。
