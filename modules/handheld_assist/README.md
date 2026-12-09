# `pilot_handheld_assist.so`（ILCE-6700 FW 2.00 手持防抖实时指示框）

独立 Pilot 扩展模块，为索尼 ILCE-6700（FW 2.00）提供类似 OM-System 风格的手持防抖稳定指示框。模块通过 `PilotApi::cp_mem->read` 只读轮询机身五轴防抖（IBIS）霍尔传感器实时位移遥测，**零 CP 代码补丁、零写内存**，以 60 Hz 阻尼插值实时渲染至取景器 / 屏幕 OSD。

<p align="center">
  <img width="75%" alt="Handheld IBIS Assist 实机效果" src="assets/ibis_sample.png" />
</p>

## 功能亮点

- **真实物理防抖行程反馈**：直接读取 CP DRAM 中的五轴防抖霍尔传感器位移环（`0x01A0E48A` / `0x01A0E48C`），实时反映机身防抖机构当前的物理偏移量。
- **三色安全区预警**：
  - **绿色**（≤ 65%）：处于防抖安全余量内，握持稳定；
  - **黄色**（65%–90%）：接近防抖行程边缘，建议稳住机身；
  - **红色**（> 90%）：接近 VCM 机械行程极限，画面存在抖动/漂移风险。
- **零侵入设计**：全程只读 CP 内存，不修改任何 CP 指令或固件二进制，进菜单与回放界面自动隐藏。
- **慢门自动唤起**：支持仅在快门速度 `>= 1/15s` 时自动显示，日常高速快门完全不遮挡构图。

## 菜单项

通过 `pilot_menu_ui.so` 注册，配置自动持久化至 `SD:/pilot/modules/pilot_handheld_assist/settings.cfg`：

- `防抖指示框`：`关闭` / `常显` / `慢门自动(>=1/15s)`（默认关闭）
- `指示灵敏度`：`标准`（1.0×） / `高灵敏`（1.4×） / `低灵敏`（0.7×）
- `显示位置`：`居中` / `右下角` / `右上角`

## 安装与加载顺序

1. 从 [Releases](https://github.com/Himpq/Pilot/releases/tag/handheld-assist-v0.1.0-test.1) 下载预编译的 `pilot_handheld_assist.so`，并确保已安装 `pilot_menu_ui.so` 与 [PilotCanvas v0.4.0+](https://github.com/Himpq/Pilot/releases/tag/pilot-canvas-v0.4.0)（`pilot_canvas.so`），复制到 SD 卡 `/pilot/` 目录。
2. 在 `/pilot/modules.json` 中确保 `pilot_menu_ui.so` 与 `pilot_canvas.so` 排在 `pilot_handheld_assist.so` 之前：

```json
{
  "modules": [
    { "path": "/pilot/pilot_menu_ui.so", "enabled": true },
    { "path": "/pilot/pilot_canvas.so", "enabled": true },
    { "path": "/pilot/pilot_handheld_assist.so", "enabled": true }
  ]
}
```


## 已知限制

- 单张 `> 1s` 长快门曝光黑屏期间，机身 CP 侧 VDF 硬件 Shutter Mute 会同时屏蔽整个硬件 OSD 平面（含原厂 B 门计时器），因此单张长曝黑屏阶段无法显示指示框；构图、半按对焦及正常取景下均全程 60 fps 实时响应。
