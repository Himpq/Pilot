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
4. **灵活曝光模式（`flex_exposure`）**
   - 放开 FX30 的「灵活曝光模式」菜单组：光圈 / 快门 / ISO 可各自独立设为自动或手动。
   - a6700 固件已完整实现该功能，只是把本机身标记为「不支持」从而隐藏了菜单项；本工具在 RAM 中翻转该标记。
   - **100% 运行时 RAM 补丁**：不写 `/usr/lib/appFw.so`、`/cp/cpapp-b.bin`、WBI 或 `/setting/`。拔电池约 10 秒即回到原厂状态，菜单开关可逐字节还原。
   - **不改可执行代码**，只翻转数据字节；三组补丁在任何写入前都逐字节校验，任一校验失败则整体放弃、零写入：
     - 4 处 `.rodata` 机型可用性初始化字节（`0x00 → 0x01`），每处由前 4 字节的所属 PID 守卫
     - 13 处 `.data.rel.ro` 菜单权限字节（`0x00 → 0x01`），**按单字节写入**，不会波及相邻权限标志
     - 实时 support map 位（PID `0x497` / `0x50c` / `0x50d` / `0x50e`）+ 16 组禁止计数/标志对（计数仅在归零时才清标志，避免 `exclusion_manager` 下溢）
   - 开机自动应用需等待 `engine_manager` 完成 support map 初始化（约 15 秒），否则 map 仍为空、菜单不会出现。
   - ⚠️ **许可证**：`util_flex_exposure.c` / `.h` 为 **GPL-3.0-only**（偏移源自三个 GPL-3.0 项目），而 utils 其余文件为 MIT。GPL-3.0 不能并入 MIT 作品，因此这两个文件保留原 SPDX 标识，**是否接受由上游决定** —— 详见文件头的 LICENSE NOTE 与 PR #61。

## 创意外观设置说明

使用 `fl23` 滤镜时，需要在相机**创意外观**菜单中切换到 **Custom 5** 或 **Custom 6**，按右键进入微调菜单并将内部基础**外观**设为 **`ST`**（见下图）。若内部基础外观不是 `ST`，实时取景标题覆盖与滤镜色彩/伽马均不会生效，而继续沿用原厂外观逻辑。

![Custom Look 5/6 Base Look ST](assets/custom_look_st.png)

## 构建与部署

```bash
bash modules/utils/build.sh
```

构建产物位于 `build/pilot_utils.so`。将 `pilot_utils.so` 放入 SD 卡 `/pilot/` 并在 `modules.json` 中注册（参考 `modules.example.json`），确保位于 `pilot_menu_ui.so` 之后加载。
