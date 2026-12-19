# Pilot SigmaUI (`pilot_sigma_ui.so`)

面向 Sony ILCE-6700（FW 2.00）与 ILCE-7CM2（FW 2.01）的自绘快捷菜单与 Live UI 大菜单模块。

## 核心功能

1. **双层自绘菜单**
   - **快捷菜单层（Quick Pilot Menu）**：呼出时自动隐藏原厂 LiveView HUD 与对焦框；左侧动态枚举全部已加载的 Pilot 模块（并记忆上次打开位置），右侧直调模块选项与子菜单，标题下方显示实时模块 `desc` 状态条（优先读取运行期 `pilot_ui_get_module_desc_v1()`，为空时回退 `config.json` 描述）。
   - **SDB 实时状态条目**：即使 `pilot_sdb.so` 未注册选项，也会在左侧列表底部（`SigmaUI 设置` 上方）自动显示 `SDB` 条目，实时展示 Wi-Fi / IP / 端口状态。
   - **Live UI 全屏层**：支持插件注册实时交互页面（内置 **SD Benchmark** 实时测速仪表盘与曲线图、系统概览页）。
2. **输入路由与触屏拦截**
   - 链式拦截 `appFw.so` `osal_rcv_msg_tmo` GOT 与 `WidgetSystem::postMouse*` 触屏事件；
   - 支持 **长按 Fn**（默认）、**长按 MENU**、**单按 C1**、**长按 C3（删除键）**、**单按 Fn**、**长按 AF-ON** 六种触发方式（长按 `>= 350ms` 呼出，短按原样回放给原厂固件，长按未松手时自动吞掉连发防止秒退）；
   - 半按快门（S1）立即退出 SigmaUI 并无延迟透传对焦。
3. **机型抽象**
   - 固件偏移、GOT 槽、队列 ID 与按键码均已抽离至 `targets/a6700_fw200.h` 与 `targets/a7c2_fw201.h`。

## 依赖与加载顺序

依赖新版 `pilot_menu_ui.so`（已内嵌 `ui_registry`，需导出 `pilot_ui_list_modules_v1`、`pilot_ui_get_module_desc_v1`、`pilot_ui_resolve_option_text_v1`、`pilot_ui_registry_ops_v1`）与新版 `pilot_canvas.so`（需导出 `pilot_shared_canvas_v1`、`pilot_canvas_overlay_*_rgba4444_v1`、`pilot_canvas_set_text_suppressed_v1`、`pilot_canvas_run_on_ui_v1`）。

在 SD 卡 `/pilot/modules.json` 中确保加载顺序：

```json
{
  "modules": {
    "pilot_menu_ui.so": true,
    "pilot_canvas.so": true,
    "pilot_sigma_ui.so": true
  }
}
```

## 构建

```sh
# Sony ILCE-6700 (FW 2.00)
PILOT_MODEL=a6700 bash Pilot/modules/sigma_ui/build.sh Pilot/build/pilot_sigma_ui.so

# Sony ILCE-7CM2 (FW 2.01)
PILOT_MODEL=a7c2 bash Pilot/modules/sigma_ui/build.sh Pilot/build/pilot_sigma_ui_a7c2.so
```

## 已知限制

- 当前纹理通道为 16-bit `RGBA4444`，暗部渐变会有轻微色阶；
- 独立 `pilot_sdb.so` 需配套导出 `pilot_ui_get_module_desc_v1` 的新版 `pilot_menu_ui.so` 才能在 SigmaUI 中显示实时连接状态。
