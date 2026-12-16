# Pilot: Utils (`pilot_utils.so`)

适用机型：**Sony ILCE-6700（FW 2.00）**

![Pilot Utils](assets/utils.png)

将多个实用 RAM 小工具统一收拢到一个 Pilot 扩展模块中，提供中/英文菜单、开机自动应用（`config.txt` 持久化）与实时开关。

## 已集成小工具

1. **绕过 SD 卡速限制（`sd_speed`）**
   - 修改 `libmpr.so + 0x0E3F0C`（`RateCheck::GetMediaTransferRateInh`）共 5 条指令（20 B），强制 `*ok = 1`、`*inhBit = 0`、返回 `0`，不改 `appFw.so`。
   - 支持热开 / 热关；若机身已永久固化 `libmpr.so`，状态检测会识别为 `PREPATCHED`。
2. **关机快门帘与静音联动（`shutter_off`）**
   - 放开 A6700 关机时关闭快门帘与对应菜单联动。
3. **FL2 / FL3 滤镜与 SD 卡热替换（`fl23`）**
   - 纯 RAM 注入 AP（`appFw.so + 0x34E5604` 112 B）、CP（48 段 4,456 B）与色彩单元（`0x016F1094` / `0x016F3594`）；自动识别已固化态。
   - 支持从 `SD:/pilot/modules/pilot_utils/` 读取 `unit01.bin`（8,192 B）、`unit0d.bin`（28,672 B）和 `gamma.bin`（2,304 B，仅纯 LUT 数据区）进行热替换，关闭时精准恢复应用前状态。
   - 在 Utils 菜单中提供 `Custom 5+ST` 与 `Custom 6+ST` 两个选项，可分别选择 `Off`、`FL2`、`FL3` 或 `SD:/pilot/modules/pilot_utils/filters.json` 中 `"filters"` 数组定义的自定义滤镜，并自动将滤镜 `"name"` 注入相机创意外观菜单标题。

## 创意外观设置说明

使用 `fl23` 滤镜时，需要在相机**创意外观**菜单中切换到 **Custom 5** 或 **Custom 6**，按右键进入微调菜单并将内部基础**外观**设为 **`ST`**（见下图）。若内部基础外观不是 `ST`，实时取景标题覆盖与滤镜色彩/伽马均不会生效，而继续沿用原厂外观逻辑。

![Custom Look 5/6 Base Look ST](assets/custom_look_st.png)

## 构建与部署

```bash
bash modules/utils/build.sh
```

构建产物位于 `build/pilot_utils.so`。将 `pilot_utils.so` 放入 SD 卡 `/pilot/` 并在 `modules.json` 中注册（参考 `modules.example.json`），确保位于 `pilot_menu_ui.so` 之后加载。
