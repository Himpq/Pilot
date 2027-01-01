# 新机型 / 固件移植指南

[English](PORTING.md) · 中文

本文档面向希望将 **Pilot 框架本身**（以及目标配置）移植到新 Sony BIONZ XR 机型或新固件版本的开发者。若只需在已支持机型上开发功能模块，请直接阅读 [DEVELOPMENT.zh-CN.md](DEVELOPMENT.zh-CN.md)。

## 1. 两层 Target 架构说明

Pilot 将**框架引导层配置**与**模块 SDK 层目标配置**拆开，让简单模块可以低成本跨机型运行，不必一开始就找全所有业务固件地址：

| 层级 | 相关文件 | 负责内容 | 何时需要 |
|---|---|---|---|
| **第一层：框架与引导层** | [`models.json`](../models.json)、[`patch/pilot_model.h`](../patch/pilot_model.h)、`targets/<model>/patch.json`、`targets/<model>/cp/uipc_v4/` | DSO 路径与导出符号、引导岛字符串、`appFw.so` `DT_INIT` Hook、`cpapp-b.bin` UIPC v4 处理器、以及 `pilot_module_model_<id>` 机型防误加载校验 | 让 Pilot 在新机身启动，并构建带机型隔离标识的 `.so` 模块 |
| **第二层：模块 SDK Target 层** | `sdk/targets/<target_id>.json`、`sdk/cp_targets/<target_id>.json`，以及 `gen_target.py` / `gen_cp_target.py` 生成的头文件 | `pilot_pm_hook.h` / `pilot_general_hook.h` / `pilot_media_db.h` 所需的 AP 偏移，以及 `pilot_cpmem_alloc.h` / `sdk->cpmem` 所需的 CP 代码洞与 `rodata_unlock` L1 位 | 模块使用了 `pilot_target_select.h` 或 `sdk->cpmem`（如 `pilot_pm_hook`、拍照拦截 Hook 等） |

此外，直接修改原厂菜单表的独立模块（例如 [`modules/menu_ui/`](../modules/menu_ui/)）会在模块目录内维护分机型头文件 `modules/<mod>/targets/<model>.h`（参见 `modules/menu_ui/targets/fx30.h`）。

## 2. 当前机型迁移矩阵

| 机型 | 固件 | 第一层（`targets/` 与 `models.json`） | 第二层（`sdk/targets/` 与 `sdk/cp_targets/`） | 当前说明 |
|---|---|---|---|---|
| **Sony α6700**（`ILCE-6700`） | `2.00` | 已实机验证（`targets/a6700/`） | 已就绪（`a6700_fw200.json`） | 主力基线机型，全部官方模块均已支持 |
| **Sony α7C II**（`ILCE-7CM2`） | `2.01` | 已合入（`targets/a7c2/patch.json`、`targets/a7c2/cp/uipc_v4/`） | 离线就绪（`a7c2_fw201.json` 已含 `pm` / `dmm` / `media_db` / `state` / `nvram` 各组与 CP target，待实机验证） | AP 刷写兼容 `stock` 与 `fl23` 源镜像（`patch/on_camera_profiles.py`）；社区移植 [`Pilot-a7c2`](https://github.com/UzLung1435/Pilot-a7c2) 已收录至 `community.json`；用 `-DPILOT_TARGET_A7C2_FW201=1` 选择 SDK target（`cpmem` 与拍照 Hook 需先安装 Pilot CP UIPC v4） |
| **Sony FX30**（`ILME-FX30`） | `6.01` | 已合入（`targets/fx30/`、`pilot_fx30.so`） | 待补齐 | `menu_ui` 已完成移植（`modules/menu_ui/targets/fx30.h`）；`cp_flash.py` 已接入 FX30 6.01 |

## 3. 移植第一层：机型身份与 AP / CP 引导

### 第一步：在 `models.json` 与 `patch/pilot_model.h` 注册机型

一份 Pilot 构建产物严格绑定一台目标机身，防止不同机型的 `pilot.so` 或功能模块被误刷、误加载：

1. 在 [`models.json`](../models.json) 新增机型条目：填写 `camera`、`firmware`、`build_macro`（`PILOT_MODEL_<ID>`）、`dso_soname`、`dso_path`、`boot_trace_path`、`marker_symbol`、`mount_callback_symbol`、`get_api_symbol`、`module_model_symbol`（`pilot_module_model_<id>`）、`flash_header` 以及 `island_strings`（`0x400`..`0x490`，长度不得超过 `island_string_slots` 上限）。
2. 在 [`patch/pilot_model.h`](../patch/pilot_model.h) 添加对应的 `#elif defined(PILOT_MODEL_<ID>)` 分支并更新 `PILOT_MODEL_IDS`。
3. 校验 `models.json`、`patch/pilot_model.h` 与补丁映射之间完全一致：

   ```sh
   python tools/pilot_tool/models.py --check
   python -m unittest tools/tests/test_models.py tools/tests/test_profiles.py
   ```

### 第二步：编写 `targets/<model>/patch.json`（AP 补丁映射）

可参考 `targets/a6700/patch.json`、`targets/a7c2/patch.json` 与 `targets/fx30/patch.json`：

- **`target` 元信息**：填写 `model`、`firmware`、`binary_size`、`binary_sha256`、`patched_binary_sha256` 与 `coordinate_rule`。
  - 如果该机型存在“不改动 Pilot 补丁窗口和 ELF 头部”的合法社区改装基线（例如 A7C II 的 `fl23` 滤镜固件），可在 `target.accepted_sources` 中登记多套镜像哈希（由 `patch/on_camera_profiles.py` 校验）。
- **`segment` 段扩展**：核对 `PT_LOAD[0]` 的 `p_filesz` / `p_memsz` 偏移（`0x60` / `0x68`），确保扩展后的 `island_va + island_size` 不会覆盖下一个 `PT_LOAD` 段。
- **`patches` 补丁点位**：配置 `DT_INIT` 返回跳转（`post_fsys_mount_branch`）、AArch64 引导岛机器码（`post_fsys_mount_dlopen_island`，内联字符串需与 `models.json` 的 `island_strings` 一致）以及两处段长度更新。
- **注意**：仓库不分发任何索尼原厂固件；所有哈希校验、写前备份和写后回读均在 `prepare-ap` / `flash` 阶段直接通过 USB 从本机相机读取。

### 第三步：适配 CP UIPC v4（`targets/<model>/cp/uipc_v4/`）

若目标机型需要启用 `PilotCpMemApi`（`api->cp_mem`）和 `pilot_sdb` 的 `CPMEM` 能力，需补全 CP 侧支持：

- **`hook.S` 与 `link.ld`**：CP 侧拦截入口汇编及未使用的 CP 代码/数据区链接地址。
- **`patch_handler.c`**：UIPC v4 路由（`0x90030001`）与 DACR 权限处理及状态槽位地址。
- **`cp.patch`（`pilot.patch.v1`）**：在 `targets/<model>/patch.json` 中补充 `cpapp-b.bin` 的 `sha256`、`patched_sha256`、`size_bytes` 以及 `receiver-hook` / `uipc-v4-handler` 两段补丁窗口（新增 CP 机型时需同步在 `patch/cp_flash.py` 接入窗口校验）。

如果暂不适配 CP UIPC v4，纯 AP 模块仍可正常运行，调用 `api->cp_mem` 时会返回 `PILOT_STATUS_UNSUPPORTED`。

## 4. 移植第二层：模块 SDK Target JSON（`sdk/`）

若要让依赖 `pilot_pm_hook.h`、`pilot_general_hook.h`、`pilot_media_db.h` 或 `sdk->cpmem` 的模块通过 `-DPILOT_TARGET_<ID>=1` 跨机型编译，需补充以下两类 JSON：

### AP 与拍照 Hook 目标（`sdk/targets/<model>_fw<ver>.json`）

格式参考 [`sdk/targets/a6700_fw200.json`](../sdk/targets/a6700_fw200.json)（`schema: "pilot.still-target.v1"`）：

- `target_id`（如 `fx30_fw601`）、`macro_name`（`PILOT_TARGET_FX30_FW601`）、`model`、`firmware`。
- `ap_appfw.pm`：`suspend_bl_off` / `resume_bl_off`、原指令/目标地址以及 `engine_state_off` / `engine_mgr_ptr_off`（供 `pilot_pm_hook.h` 使用）。
- `cp_still_sites`、`ap_appfw.dmm`、`ap_appfw.media_db`（供 `pilot_general_hook.h` / `pilot_media_db.h` 使用）。
- `ap_appfw.state`（可选）：`pilot_appfw_state.h` 所需的拍摄/AF/录像/回放状态全局变量偏移（不包含 `pilot_appfw_state.h` 的消费者不需要它）。未核实的偏移应当省略，不要填猜测值。

`gen_target.py` 生成的 `sdk/targets/pilot_target_<id>.h` 会包含 `pilot_general_hook_blob_<id>.h` 与 `../cp_targets/cp_target_<id>.h`。若目标机的 `ImageParam_Capture` 结构体偏移或 `stock_encoder` 与 A6700 不同，需先用已核实的 `r4` 结构体偏移和 Thumb `stock_encoder` 地址生成该目标专属 blob（`cp_still_hook.S` 默认值保持 A6700 不变）：

```sh
python3 sdk/targets/gen_still_hook_blob.py --target <id> \
    --stock-encoder 0x... --yc-handle-off 0x... --seq-id-off 0x... \
    --planned-off 0x... --frame-idx-off 0x... --sub-type-off 0x... --desc-off 0x...
python sdk/targets/gen_target.py
```

执行脚本重新生成 `sdk/pilot_target_<id>.h` 与 `sdk/pilot_target_select.h`。

### CP 内存洞目标（`sdk/cp_targets/<model>_fw<ver>.json`）

格式参考 [`sdk/cp_targets/a6700_fw200.json`](../sdk/cp_targets/a6700_fw200.json)（`schema: "pilot.cp-target.v1"`）：

- `cp_image_sha256`、`cp_base_va`、`uipc_v4`（`hook_site_va`、`handler_va`、`status_slot_va`、`scratch_va`、`trigger_site_va` 等）。
- `rodata_unlock`：若存在位于 `.rodata`（`XN=1`）的代码洞，填写需要清除 `XN` 位的 L1 页表项范围。
- `code_caves` 与 `state_caves`：经静态审计确认未使用的 `.text` / `.rodata` / `.bss` 空洞区间。

执行脚本生成 `sdk/cp_targets/cp_target_<id>.h`：

```sh
python sdk/cp_targets/gen_cp_target.py sdk/cp_targets/<id>.json sdk/cp_targets/cp_target_<id>.h
```

实机测试前可先跑宿主离线检查（例如用 `-DPILOT_MODEL_A7C2=1 -DPILOT_TARGET_A7C2_FW201=1` 编译运行 `sdk/tests/test_target_a7c2_fw201.c`）。

## 5. 模块清单与构建脚本规范

- 在 `modules/<mod>/module.json` 中准确声明 `devices`、`abi: 2`、`requires` 与按机型区分的 `artifacts`（参考 [`modules/menu_ui/module.json`](../modules/menu_ui/module.json) 与 [`modules/sample/module.json`](../modules/sample/module.json)）。
- 在 `modules/<mod>/build.sh` 中支持通过 `PILOT_MODEL` 传入 `a6700` / `fx30` / `a7c2` 等，传递 `-D$model_macro`，并用 `readelf -sW` 验证导出符号中包含 `pilot_module_model_<id>`。

## 6. 实机验证清单

1. **交叉编译 DSO 并运行离线检查**：
   ```sh
   PILOT_MODEL=<model> PILOT_SYSROOT=/path/to/sysroot bash patch/build_pilot_dso.sh
   python tools/pilot_tool/models.py --check
   python -m unittest discover -s patch/tests -p 'test_*.py'
   python -m unittest discover -s tools/tests -p 'test_*.py'
   ```
2. **只读 AP 预检（不写入机身）**：
   ```sh
   python tools/pilot.py flash prepare-ap --map targets/<model>/patch.json --pilot ./build/<dso_soname> --output-dir ./ap-plan
   ```
   确认生成的 `preflight-report.json` 中所有位点与相机实际镜像一致。
3. **只读刷写器自检**：
   ```sh
   python tools/pilot.py flash writer-check --map ./ap-plan/patch.json --writer <writer.so> --pilot ./ap-plan/<dso_soname>
   ```
4. **刷入 AP 并核对启动日志**：安装后完整断电重启（拔出电池 ≥ 5 秒），检查 `/pilot/log.txt` 是否成功加载 `pilot_menu_ui` / `pilot_sample`。
5. **CP 路由验证（如已适配 UIPC v4）**：执行 `cp-check` → `cp-install`，再通过 `pilot_sdb`（`cpmem read`）或测试模块验证 `PilotCpMemApi` 读写正常。
6. **回滚验证**：确认 `flash restore` 与 `cp-restore` 可将固件哈希完整还原为出厂基线。

## 7. 提交社区移植

验证完成后欢迎发起 PR（见 [CONTRIBUTING.md](CONTRIBUTING.md)），并附上：

- 实机型号与固件版本号
- `models.py --check` / 离线单测通过情况及 `prepare-ap` 预检摘要
- 冷启动 `/pilot/log.txt` 日志片段及回滚恢复验证结果
- 若单独维护预编译发布包，可同步申请将条目加入 [`community.json`](../community.json) 的 `ports` 列表

[返回首页](../README.zh-CN.md)
