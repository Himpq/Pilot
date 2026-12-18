# 示例模块模板（`pilot_sample.so`）

[English](README.md) · 中文

面向模块开发者的最小完整参考模板，演示推荐工程规范：

- **ABI 与元数据**：`pm_api_compatible()` 兼容校验、`PILOT_MODULE_META("sample", "0.1.0", "sdk=1")` 元数据以及 `PILOT_MODULE_MODEL_FN` 多机型隔离导出（支持 `a6700`、`a7c2`、`fx30`）。
- **配置持久化**：使用 `sdk/pilot_sdk.h` 对 `config.txt` 做带范围校验的 `key=value` 读写。
- **双语 `MenuUI` 集成**：使用 `pilot_ui_register_menu()` 支持中英文热切换（`localization.h`）、动态模块详情说明（`pilot_ui_set_module_desc()`）与提示条（`pm_toast_show()`）。
- **非阻塞初始化**：`pilot_module_init()` 仅做快速初始化，后续耗时或 CP 探测逻辑放进分离线程（`pthread`）。

## 编译

```sh
# 默认构建（a6700 -> build/pilot_sample.so）
PILOT_SYSROOT=/path/to/target/sysroot bash modules/sample/build.sh

# 指定 FX30 / A7C II 或一次构建全部机型
PILOT_MODEL=fx30 PILOT_SYSROOT=/path/to/target/sysroot bash modules/sample/build.sh
PILOT_MODEL=a7c2 PILOT_SYSROOT=/path/to/target/sysroot bash modules/sample/build.sh
PILOT_MODEL=all  PILOT_SYSROOT=/path/to/target/sysroot bash modules/sample/build.sh
```

`build.sh` 会自动检查 ELF64 AArch64、无 `TEXTREL`、`pilot_module_init` 与 `pilot_module_model_<id>` 符号，并调用 `tools/verify_module_release.py` 校验内嵌元数据。

## 宿主机单元测试

```sh
cc -std=c11 -Wall -Wextra -Werror -I patch -I sdk -I modules/menu_ui -I modules/sample \
  modules/sample/tests/test_sample_host.c -o /tmp/test_sample_host -pthread -ldl
/tmp/test_sample_host
```

## 部署与无线调试

1. 将 `pilot_menu_ui.so`（FX30 用 `pilot_menu_ui_fx30.so`）与对应机型的 `pilot_sample*.so` 复制到 exFAT SD 卡 `/pilot/` 目录。
2. 在 `/pilot/modules.json` 中启用模块，并保证 `pilot_menu_ui*.so` 排在 `pilot_sample*.so` **之前**（参考 [`modules.example.json`](modules.example.json)）。
3. 配合 [`pilot_sdb`](../sdb/README.zh-CN.md) 可通过 Wi-Fi 快速覆盖更新和查看日志：
   ```sh
   python tools/sdb.py <camera_ip> push build/pilot_sample.so sd:/pilot/pilot_sample.so
   # 拔电池冷启动后拉取日志：
   python tools/sdb.py <camera_ip> pull sd:/pilot/log.txt log.txt
   python tools/sdb.py <camera_ip> pull sd:/pilot/modules/pilot_sample/module.log module.log
   ```
