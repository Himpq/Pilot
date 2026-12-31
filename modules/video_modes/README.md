# Video Modes

为 ILCE-6700（固件 2.00）提供统一的视频模式扩展模块，模块文件为 `pilot_video_modes.so`，通过单个互斥选项在以下 8 种模式间冷/热切换（并解锁原厂 XAVC HS 4K 25p / 30p 档位）：

- **Stock**：原厂默认模式
- **2K OpenGate**：在 HD 24–100p 档位输出 `1920×1280` 3:2 OpenGate（NTSC 24/30/60p，PAL 25/50/100p）。PAL 100p 可在 Pilot 菜单 `2K 100p Bitrate` 切换：
  - **`SI 375Mbps + 100M`（默认）**：原生录制设置第 1 行输出 **`SI 375Mbps 4:2:2 10b`**（All-Intra 全帧内 CBR，约 47.26 MB/s，需 V60/V90 卡，感谢 [#72](https://github.com/Himpq/Pilot/issues/72) `krishidas`），第 2 行提供 **`100M 4:2:0 8bit`** Long-GOP 常规码率档，互不干扰。
  - **`320M 4:2:2 10b`**：Long-GOP 高码率档。
  - **`100M 4:2:0 8b`**：原厂 100M 档位。
- **6K 420 (24/50p)**：在 XAVC HS 4K 4:2:0 10-bit 档位输出 `5760×3240`，NTSC 24p 支持 `100/150/200M`，PAL 50p 支持 `150/250/300M`
- **1080p (6K OS)**：在 HD 24–60p 档位启用 `5952×3348` 全读出超采至 1080p
- **3K OpenGate**：输出 `3072×2048` 3:2 OpenGate（**6K 全宽超采**：24/25p 由 `5952×3876` 超采、50p 由 `5612×3732` 超采，PAL 25/50p，NTSC 24/30p，支持机内回放无闪烁）
- **3K Bin OG (25-100p)**：2×2 Binning 读出 `3072×2048` 3:2 OpenGate，支持 25/30/50/60/100p 高帧率全画幅宽度 3:2 录制
- **4K OpenGate**：输出 `3840×2560`。NTSC 为 HS / S / S-I 4K 24p/30p，PAL 为 HS 4K 50p 或 S / S-I 4K 25p、50p
- **5.76K OpenGate**：输出 `5760×3840`。NTSC 为 HS / S / S-I 4K 24p，PAL 为 S / S-I 4K 25p

<table>
  <tr>
    <td><img src="assets/v030_3k_bin_og_menu.jpg" alt="Video Mode 菜单（含 3K Bin OG 25-100p）" width="100%"></td>
    <td><img src="assets/v030_hs4k_30p_menu.jpg" alt="XAVC HS 4K 30p 录制设置" width="100%"></td>
  </tr>
  <tr>
    <td><img src="assets/v020_2k_100p_bitrate_menu.jpg" alt="2K 100p Bitrate（SI 375Mbps + 100M / 320M / 100M）" width="100%"></td>
    <td><img src="assets/v020_6k_50p_bitrates.jpg" alt="6K 50p 150M / 250M / 300M 录制设置" width="100%"></td>
  </tr>
</table>

## 研究来源

4K 与 5.76K OpenGate 的设计参考了 [ArcaneLantern 的 A6700 OpenGate 项目](https://github.com/ArcaneLantern/a6700-open-gate-test)。[resaviewsgit](https://github.com/resaviewsgit)（Instagram @resaviews）分享了最初的 A6700 移植。Pilot 将这些模式整合到 VideoModes 中。

更多研究来源见 [NOTICE.md](../../NOTICE.md)。

## 依赖

- [Pilot v0.2.0](https://github.com/Himpq/Pilot/releases/tag/v0.2.0)（A6700）
- [MenuUI v0.2.0](https://github.com/Himpq/Pilot/releases/tag/menu-ui-v0.2.0)（需排在 `pilot_video_modes.so` 之前加载，用于提供模式切换菜单、忙等提示框与文件格式标签覆盖）

## 安装

1. 将 `pilot_video_modes.so` 复制到 SD 卡 `/pilot/`。
2. 在 `/pilot/modules.json` 中启用 `pilot_menu_ui.so` 与 `pilot_video_modes.so`（可参考 `modules.example.json`）。
3. 装卡并完整断电重启相机。

从旧版 `pilot_6k.so` 升级时，请从清单中移除 `pilot_6k.so`（以及旧版 `pilot_hs6k30_6k_ddrcd_ippp.so` / `pilot_cp_6k_og.so`），避免与本模块冲突。

## 使用

1. 打开 **设置 → 操作自定义 → Pilot → pilot_video_modes.so**。
2. 在 **Video Mode** 中选择目标模式，切换过程会弹出提示框并自动重载管线与相机菜单格式名称，配置会持久保存在模块目录 `config.txt` 中。
3. 模块日志位于 `/pilot/modules/pilot_video_modes/module.log`（或 `/pilot/log.txt`）。

切换时会保留目标模式支持的录像设置。已有设置不兼容时，模块会在重载前更新相机的文件格式或帧率。进入 6K 4:2:0 时，NTSC 选用 24p（100M/150M/200M），PAL 选用 50p（150M/250M/300M）。切回 Stock 会恢复原厂菜单选项与码率。

6K 50p 的 250M 和 300M 档、以及 2K 100p 的 `SI 375Mbps` 档（实际约 346–378 Mbps，~47 MB/s）建议使用 V60 或 V90 存储卡；V30 卡建议选 6K 150M 或 2K 100p 100M 档。

## v0.3.0 更新内容

- 新增 **3K Bin OG (25-100p)** 模式（`3072×2048` 3:2，支持最高 100p 与 AF 框坐标对齐）。
- 解锁 **XAVC HS 4K 25p / 30p** 原厂隐藏帧率档位，并补齐 NTSC **30p** OpenGate 支持。
- 新增机内 **OpenGate 3:2 RTMD 视频元数据修正**（`og_rtmd`）：录制 3:2 OpenGate 时自动将 RTMD KLV 中的传感器几何标签（`0xe405`、`0xe409`、`0xe40a`、`0xe42f`）由 16:9 修正为 3:2。
- 切模式与唤醒重载改用快速 EE 重启（`fast_ee`），并修复切换窗口内触发回放后被卡在回放模式的问题（`pb_guard`）。
- 新增德语（DE）菜单与格式标签本地化支持。

## v0.2.0 稳定性改进

- 修复切换大 OpenGate（3K/4K/5.76K）期间受外部按键/事件打断引发的 `4→3` 崩溃（`pb_guard`）。
- 切换窗口内同时拦截 AP 录像 UI 与 CP `seq 0x31`，避免切换过程中误触发录像（`rec_guard2`）。
- 隔离大 OG 3:2 代理配置，修复 3K/4K 回放底部 1/4 闪烁问题。
- 放宽每台机身不同的坏点表校验字节上限（8KB → 64KB，修复 [#66](https://github.com/Himpq/Pilot/issues/66)）。
- 修复拍照档切换大 OG 后再拧回录像档未重建 3:2 LCD 画面问题（修复 [#75](https://github.com/Himpq/Pilot/issues/75)）。
- 完整保留 `pm_hub=1` 休眠/唤醒协同、Fn 快捷菜单绑定与中英双语菜单。

## 停用

在 Pilot 菜单中将 **Video Mode** 切回 **Stock**，或从 `/pilot/modules.json` 中移除 `pilot_video_modes.so` 后完整断电重启。

## 2K OpenGate 容器尺寸

相机端容器高度修复、实机测试结果、构建方法与复现步骤见 [2K_OPENGATE_CONTAINER.md](2K_OPENGATE_CONTAINER.md)（英文）。该修复已在 ILCE-6700 实机上验证：XAVC S HD 的 23.976p、29.97p 与 59.94p 均写出正确的 `1920×1280` 容器，关闭 OpenGate 后的普通 HD 仍为 `1920×1080`。S-I HD、PAL 与 320M 本身尚未测试。

相机内回放的画幅取决于当前选中的模式，与文件无关。处于 OpenGate 模式时，修正后的 2K 与 4K OpenGate 素材都正确显示 3:2；切到普通视频模式后，两者都会被压成 16:9。因此该修复没有引入回放退化，修正后的 2K 在两种模式下的表现都与 4K 一致。把内嵌 XML 与 sidecar XML 一并改成 1280／3:2 不改变任何一种模式下的结果，4K 的 XML 同样写着错误高度，所以回放画幅不由元数据决定。
