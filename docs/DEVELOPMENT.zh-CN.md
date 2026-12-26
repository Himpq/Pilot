# 模块开发与构建指南

[English](DEVELOPMENT.md) · 中文

本指南介绍如何使用 Pilot 框架 ABI（`patch/pilot.h`）、纯头文件 SDK（`sdk/`）、`MenuUI`（`modules/menu_ui/pilot_ui.h`）以及示例模板 [`modules/sample/`](../modules/sample/README.zh-CN.md) 编写、编译、测试和无线调试 Pilot 扩展模块（`.so`）。

> 如需将 Pilot 框架本身移植到新机型或新固件，请阅读 [PORTING.zh-CN.md](PORTING.zh-CN.md)。

## 1. 快速上手（`modules/sample/`）

每个 Pilot 模块都是一个 AArch64 ELF64 动态库，放在 **exFAT** SD 卡的 `/pilot/` 目录中，由 `/pilot/modules.json` 按顺序加载进 `appFw.so` 进程。

建议直接复制并修改 [`modules/sample/`](../modules/sample/README.zh-CN.md)：

- [`pilot_sample.c`](../modules/sample/pilot_sample.c)：最小完整生命周期模板，包含 ABI 校验、`PILOT_MODULE_META`、机型隔离导出符号（`PILOT_MODULE_MODEL_FN`）、`PilotSdk` 配置持久化（`config.txt`）、`MenuUI` 双语菜单注册与日志输出（`log` + `mlog`）。
- [`localization.h`](../modules/sample/localization.h)：中英文运行时菜单文本表（`PilotUiLangTexts`）。
- [`build.sh`](../modules/sample/build.sh)：多机型交叉编译脚本（支持 `PILOT_MODEL=a6700|fx30|a7c2|all`），并自动校验 ELF 与元数据。
- [`module.json`](../modules/sample/module.json) 与 [`modules.example.json`](../modules/sample/modules.example.json)：模块清单与 SD 卡加载顺序示例。
- [`tests/test_sample_host.c`](../modules/sample/tests/test_sample_host.c)：基于 Mock `PilotApi` 的宿主机单元测试。

在 Linux / WSL 下交叉编译示例模块：

```sh
PILOT_SYSROOT=/path/to/target/sysroot bash modules/sample/build.sh
# 指定目标机型构建：
PILOT_MODEL=fx30 PILOT_SYSROOT=/path/to/target/sysroot bash modules/sample/build.sh
PILOT_MODEL=all  PILOT_SYSROOT=/path/to/target/sysroot bash modules/sample/build.sh
```

运行宿主机单元测试（无需交叉编译器）：

```sh
cc -std=c11 -Wall -Wextra -Werror -I patch -I sdk -I modules/menu_ui -I modules/sample \
  modules/sample/tests/test_sample_host.c -o /tmp/test_sample_host -pthread -ldl
/tmp/test_sample_host
```

## 2. 模块生命周期与框架 ABI

模块导出 `pilot_module_init(const PilotApi *api)`，接口定义位于 [`patch/pilot.h`](../patch/pilot.h)：

```c
#include "pilot_compat.h"
#include "pilot_mod_util.h"
#include "pilot_sdk.h"

PILOT_MODULE_META("my_module", "0.1.0", "")

__attribute__((visibility("default")))
const char *PILOT_MODULE_MODEL_FN(void)
{
    return PILOT_MODEL_ID;
}

__attribute__((visibility("default")))
PilotStatus pilot_module_init(const PilotApi *api)
{
    if (!pm_api_compatible(api, sizeof(PilotApi)))
        return PILOT_STATUS_UNSUPPORTED;

    pm_emit_log(api, "my_module initialized");
    return PILOT_STATUS_OK;
}
```

核心 ABI 规范：

1. **先做兼容性检查**：入口先调用 `pm_api_compatible(api, sizeof(PilotApi))`（`sdk/pilot_compat.h`），访问可选字段前使用 `PM_FILE_HAS(...)` / `PM_CP_HAS(...)` 检查 `struct_size`。
2. **声明 `PILOT_MODULE_META(id, ver, caps)`**：在 `.rodata` 中嵌入 `@PILOT_META@id=<id>;ver=<semver>;caps=<caps>@`，供 Pilot Manager 识别版本和 `tools/verify_module_release.py` 校验发布包。
3. **导出 `PILOT_MODULE_MODEL_FN` 做机型隔离**：非默认机型的 Pilot 构建（如 `patch/pilot_modules.c` 中的 `a7c2`、`fx30`）会在初始化前检查 `dlsym(handle, PILOT_MODULE_MODEL_SYMBOL)`，防止误加载其他机型的 `.so`。包含 `pilot_model.h`（或 `pilot.h`）并导出 `PILOT_MODULE_MODEL_FN` 即可自动随 `-DPILOT_MODEL_A6700` / `-DPILOT_MODEL_A7C2` / `-DPILOT_MODEL_FX30` 切换。
4. **`pilot_module_init` 保持非阻塞**：在 `pilot_module_init` 中仅完成配置读取、MenuUI 注册和轻量初始化，耗时轮询或 CP 等待放到分离线程（`pthread`）中执行。
5. **CP 异步接口生命周期**：调用 `api->cp_mem->write_async` / `patch_async` 前检查 `PilotCpMemApi.struct_size`，并保证 `user_data` 在回调触发前保持有效（静态/全局/堆分配）。

## 3. 纯头文件模块 SDK（`sdk/`）

`sdk/` 下的头文件不改动 `pilot.so` ABI，直接编译进模块自身。完整说明与单测命令见 [`sdk/README.zh-CN.md`](../sdk/README.zh-CN.md)（[English](../sdk/README.md)）：

| 头文件 | 用途 |
|---|---|
| `pilot_compat.h` | `PilotApi`、`PilotFileApi`、`PilotCpMemApi` 的版本与 `struct_size` 兼容宏 |
| `pilot_sdk.h` | Schema 校验的 `key=value` 配置读写（`PilotConfigSchema`，上限 256 B）及 `pilot_sdk_bind` / `pilot_sdk_bind_cp` |
| `pilot_mod_util.h` | 字节序读写、`pm_sleep_ms`、`pm_emit_log`、`pm_toast_show`、`pm_find_so_base`、`pm_ap_patch_ro_multi`、`pm_cp_patch_idempotent`、`PILOT_MODULE_META` |
| `pilot_ap_hook.h` | 进程级近距 RX 跳板池（`PILOT_AP_HOOK_HUB_V1`）与 AArch64 `B`/`BL`/`ADRP` 编解码 |
| `pilot_cpmem_alloc.h` | 跨模块 CP 代码/状态洞分配器（`cp_alloc.lock`）与 `RO/X` 堆区（`sdk->cpmem`） |
| `pilot_pm_hook.h` | WBI 休眠/唤醒生命周期总线（`PILOT_PM_HUB_V1`）与声明式 CP 补丁自动重注入 |
| `pilot_general_hook.h` | 共享 CP 拍照三点 Hook 总线、ICDT DMA、DMM `0x649` 与 Global Domain 辅助 |
| `pilot_media_db.h` | 带目标指纹校验的 `sidb` / `mpr::Delete` 媒体库注册辅助 |
| `pilot_target_select.h` | 由 `sdk/targets/*.json` 自动生成的编译期机型选择器（`-DPILOT_TARGET_<ID>=1`） |

### 模块中的 Target 选择原则

- 若模块仅依赖 `PilotApi`、`MenuUI` 或 `PilotConfigSchema`，**不需要**引入 `pilot_target_select.h`，只需按 `-DPILOT_MODEL_<ID>` 构建隔离产物即可。
- 若模块使用 `pilot_pm_hook.h`、`pilot_general_hook.h`、`pilot_media_db.h` 或 `pilot_cpmem_alloc.h`，需引入 `pilot_target_select.h`（绑定 `pilot_sdk_bind_cp` 时还需对应的 `cp_target_<id>.h`）。目前 `sdk/targets/` 与 `sdk/cp_targets/` 提供了 `a6700_fw200.json`；为新机型补齐这些 JSON 的方法见 [PORTING.zh-CN.md](PORTING.zh-CN.md)。

## 4. 接入 `MenuUI`（`modules/menu_ui/pilot_ui.h`）

在 `/pilot/modules.json` 中确保 `pilot_menu_ui.so` 排在调用模块**之前**。`pilot_ui.h` 在运行时通过 `dlsym(RTLD_DEFAULT, ...)` 解析接口，因此模块编译时无需链接 `pilot_menu_ui.so`：

- **双语菜单注册（推荐）**：准备静态 `PilotUiOption` 数组与分语言 `PilotUiLangTexts` 文本表（`"en"`、`"zh"`），调用 `pilot_ui_register_menu(MODULE_SO_NAME, &menu_spec)`。`MenuUI` 支持运行期热切换语言，且在旧版 `pilot_menu_ui.so` 上会自动回退为按开机语言注册。
- **动态模块说明**：调用 `pilot_ui_set_module_desc(MODULE_SO_NAME, text)` 在模块详情页动态展示实时状态（例如 IP:端口或当前开关模式）。
- **Live View 提示文本**：调用 `pm_toast_show(...)`（优先走 `pilot_canvas`，回退到 `pilot_ui_show_text(...)`）或直接调用 `pilot_ui_show_text(text, duration_ms)`（UTF-8，最多 159 字节）。
- **原厂忙等遮罩框**：热切换耗时操作前后可用 `pilot_ui_show_busy(text)` / `pilot_ui_hide_busy()`。
- **扩展原厂选项列表**：`pilot_ui_register_native_option_ext(&spec)` 可向原厂选择器分组追加虚拟选项，不改动静态固件表与 NVRAM。

## 5. 使用 SDB 无线调试快速迭代

日常模块调试不必每次拔插 SD 卡，可在**受信任的专用局域网或调试热点**下启用 [`pilot_sdb.so`](../modules/sdb/README.zh-CN.md)：

1. 在 SD 卡写入模块的 `wifi.conf`（数据目录与模块文件名 stem 一致：A6700 为
   `/pilot/modules/pilot_sdb/wifi.conf`，A7 C II 产物为
   `/pilot/modules/pilot_sdb_a7c2/wifi.conf`）：

   ```ini
   ssid=YOUR_WIFI_SSID
   psk=YOUR_WIFI_PASSWORD
   token=YOUR_LONG_RANDOM_TOKEN
   ```

2. 在 `/pilot/modules.json` 中启用 `pilot_menu_ui.so` 与 `pilot_sdb.so`（A7 C II 为
   `pilot_sdb_a7c2.so`）并冷启动相机，在“设置 → 操作自定义 → Pilot → 对应模块名”
   即可看到 `<SSID> | <IP>:5555 [LOCK]`。
3. 通过 [`tools/sdb.py`](../tools/sdb.py) 推送新编译模块、拉取日志与读写 CP 内存：

   ```sh
   export SDB_TOKEN='wifi.conf里的token'   # 或者每条命令加 -t <token>
   python tools/sdb.py <camera_ip> ping
   python tools/sdb.py <camera_ip> push build/pilot_sample.so sd:/pilot/pilot_sample.so
   python tools/sdb.py <camera_ip> pull sd:/pilot/log.txt log.txt
   python tools/sdb.py <camera_ip> pull sd:/pilot/modules/pilot_sample/module.log module.log
   python tools/sdb.py <camera_ip> cpmem read 0x011C6964 64
   python tools/sdb.py <camera_ip> cpmem patch 0x011C6964 deadbeef cafebabe
   ```

4. 替换 `.so` 后完整断电重启相机（若模块已加载，拔电池 ≥ 5 秒后装回），`pilot.so` 即可加载新版模块。
5. SDB 的 token/认证配置、交互式 shell、完整命令（含 `APMEM BASE/READ/WRITE`、`CPMEM`、`Fsys`）与安全说明见 [`modules/sdb/README.zh-CN.md`](../modules/sdb/README.zh-CN.md)（[English](../modules/sdb/README.md)）。SDB 强制 token 认证，没有匿名模式。

## 6. 构建与测试框架核心

### 构建 Pilot DSO（`pilot.so` / `pilot_fx30.so`）

```sh
PILOT_SYSROOT=/path/to/target/sysroot bash patch/build_pilot_dso.sh
PILOT_MODEL=fx30 PILOT_SYSROOT=/path/to/target/sysroot bash patch/build_pilot_dso.sh
PILOT_SYSROOT=/path/to/target/sysroot bash patch/tests/run_pilot_runtime_smoke.sh
```

相机菜单显示的 `PilotApi.version_string` 由 `build_pilot_dso.sh` 按以下优先级自动写入：

1. 环境变量 `PILOT_VERSION`（原样写入，例如 `PILOT_VERSION="Pilot v0.2.3"`）；
2. 仓库最近的 `vN.N.N` 核心 tag（例如 `v0.2.2` → `"Pilot v0.2.2"`，忽略 `menu-ui-v0.4.0` 等模块 tag）；
3. 回退到 `patch/pilot.h` 中的字面量。

相关逻辑由 `patch/tests/test_version_stamp.py` 覆盖。

### AP / CP 刷写器与离线测试套件

```sh
# 重建 AP 刷写器（4096 页对齐、无 NEEDED/TEXTREL、<= 64 KiB）
PILOT_CC=aarch64-linux-gnu-gcc PILOT_FLASH_OUT=./pilot_ap_flash.so bash patch/build_pilot_ap_flash.sh
PILOT_CC=aarch64-linux-gnu-gcc bash patch/build_pilot_ap_flash_a7c2.sh

# 重建 CP 刷写器（Linux / WSL）
bash patch/build_pilot_cp_flash.sh

# 宿主机故障注入与 Python 单元测试
bash patch/tests/run_pilot_ap_flash_fault_tests.sh
python -m unittest discover -s patch/tests -p 'test_*.py'
python -m unittest discover -s tools/tests -p 'test_*.py'
```

在 Linux / WSL 运行 CP 刷写器 C 故障注入测试时，`TMPDIR` 必须指向 Linux 本地路径（`/mnt/...` 下 `mkdtemp` 会失败）：

```sh
mkdir -p build
cc -std=c11 -g -O1 -Wall -Wextra -Werror -fsanitize=address,undefined \
  -fno-omit-frame-pointer -o build/test_cp_flash_host patch/tests/test_cp_flash_host.c
TMPDIR=/tmp build/test_cp_flash_host
```

## 7. 产物校验与 SD 卡部署

校验编译产物的 ELF64 AArch64 格式与 `@PILOT_META@` 语义版本：

```sh
python tools/verify_module_release.py sample build/pilot_sample.so --inspect
```

将模块安全部署到 SD 卡（校验 SHA-256 与 ELF64 AArch64，先备份原文件再原子更新 `/pilot/modules.json`）：

```sh
python tools/pilot.py modules deploy --model a6700 build/pilot_sample.so --card D:/ --sha256 <SHA256> --backup-dir F:/PilotLocal/backups
```

## 8. 目录总览

| 路径 | 内容 |
|---|---|
| `patch/` | 框架核心（`pilot.so`）、`PilotApi`、机型注册头文件、AP/CP 刷写器 |
| `targets/` | 分机型 AP/CP 补丁映射与汇编/处理源码（`a6700`、`a7c2`、`fx30`） |
| `sdk/` | 纯头文件模块 SDK、目标 JSON 描述、头文件生成脚本与宿主机单测 |
| `modules/` | 官方功能模块、`sample/` 示例模板、发布索引 `modules.json` |
| `tools/` | `pilot.py` CLI、`sdb.py` 调试客户端、`verify_module_release.py`、`models.py` |
| `gui/` | `PilotManager` 桌面管理工具（Tauri v2 + React + Rust） |
| `docs/` | 使用、开发、移植与贡献指南 |

[返回首页](../README.zh-CN.md)
