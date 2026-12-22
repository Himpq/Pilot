# pilot_sdb（Sony Debug Bridge 无线调试桥）

[English](README.md) · 中文

在相机开机时静默拉起 Wi-Fi（`wlan0`），并在 TCP `5555` 端口提供轻量调试服务的 Pilot 模块，方便在不反复插拔 SD 卡的情况下推拉模块、查看日志、读写 AP/CP 内存、热加载 AP 调试探针及远程重启。

![Pilot SDB Example](Pilot_SDB_ample.png)

> [!WARNING]
> **安全警告**：SDB 已强制启用 token 鉴权，但 TCP 调试流量本身**未加密**，已鉴权客户端可访问敏感调试能力。**仅限在受信任的专用局域网或独立调试热点下使用**；切勿在公共或不信任 Wi-Fi 环境下开启，日常拍摄建议从 `/pilot/modules.json` 中停用 `pilot_sdb.so`。

## 核心能力
- **开机静默联网**：调用 `libWlanResource.so`（`startWlan(0, 0, 0)`）拉起 `wpa_supplicant` 与 `dhcpcd`，无需相机界面交互或 WPS 配对。
- **休眠 / 唤醒生命周期挂钩**：通过 `pilot_ap_hook.h` 拦截 `wlanResource_sus` 与 `wlanResource_res`，休眠时清理 `wpa_supplicant` / `dhcpcd` 并拉下 `wlan0`，唤醒后自动重连。
- **菜单状态显示**：在相机菜单“设置 → 操作自定义 → Pilot → `pilot_sdb.so`”详情页实时显示 `<SSID> | <IP>:5555 [LOCK]`。
- **受控远程 Shell**：`SHELL <cmd>` 执行只读/常规诊断命令，拦截高危破坏性命令（`rm`、`rmdir`、`unlink`、`dd`、`mkfs`、`fdisk`、`parted`、`format`、`halt`、`poweroff`）。
- **直通 SD 卡与 tmpfs 文件传输**：支持 `sd:/...`（经原厂 `Fsys_Open` / `Fsys_Read` / `Fsys_Write` / `Fsys_Flush` / `Fsys_Close` 读写 exFAT 卡）以及普通 Linux 路径（如 `/tmp_wbshd/pilot/pilot-runtime.log`）。
- **CP 内存访问（`CPMEM`）**：基于 `PilotCpMemApi` 提供 `READ` / `WRITE` / `PATCH`；`PATCH` 写入前校验期望原值，适合幂等验证与点位测试。
- **AP 内存访问（`APMEM`）**：支持 `APMEM BASE [soname]`（省略时默认 `appFw.so`）、`APMEM READ <addr> <len>`、`APMEM WRITE <addr> <len>` 与 `APMEM PATCH <addr> <len> <exp-hex> <rep-hex>`（1..512 字节）。
- **AP 调试模块生命周期（`MOD` / `RUNSO`）**：将探针 `.so` 写入 `/tmp_wbshd/pilot/sdb_debug/<name>_<gen>.so`（RAM tmpfs，使用单调递增代号避免 `SIGBUS` / `dlopen` 缓存冲突），通过 `sdb_mod_init` / `sdb_mod_call` / `sdb_mod_deinit` 支持热加载与回滚，或通过 `RUNSO` 执行一次性 `sdb_probe_main`。
- **远程硬件重启（`REBOOT`）**：先卸载活动调试模块、执行 `sync()` 刷新缓存，再调用 `reboot(RB_AUTOBOOT)` 触发 CXD90057 整机复位。

## 配置与启用
1. 在 SD 卡创建 `pilot/modules/pilot_sdb/wifi.conf`（也可由 `Pilot/GUI` 生成）：
   ```ini
   ssid=YOUR_WIFI_SSID
   psk=YOUR_WIFI_PASSWORD
   token=YOUR_RANDOM_TOKEN
   allow_shell=0
   allow_exec=0
   allow_reboot=0
   fs_scope=pilot
   ```
   - `token`：**必填**，用于 SHA-256 Challenge-Response 鉴权（UI 显示 `[LOCK]`）。长度需为 `1–127` 字节，不能全为空白或含控制字符。若缺少有效 `wifi.conf` / `token`，SDB 不会启动 Wi-Fi、TCP 服务或 UDP 发现（已移除 Open 无鉴权模式），且要求所在 Pilot 端口提供 `PilotFileApi.read_bytes`。
   - `allow_shell`：设为 `1` 才启用 `SHELL <cmd>`（默认 `0`）。
   - `allow_exec`：设为 `1` 才启用 `MOD` 与 `RUNSO`（默认 `0`）。
   - `allow_reboot`：设为 `1` 才启用 `REBOOT`（未显式配置时默认跟随 `allow_exec`；显式 `0`/`1` 会覆盖）。
   - `fs_scope`：默认 `pilot`，将 `LS` / `GET` / `PUT` 限制在 `sd:/pilot/...`（排除 `wifi.conf`）；设为 `all` 才允许访问完整文件系统。
2. 将编译好的 `pilot_sdb.so` 复制到 SD 卡 `/pilot/`，并在 `/pilot/modules.json` 中确保 `pilot_menu_ui.so` 排在 `pilot_sdb.so` 之前。
3. 装卡并完整断电重启相机，进入 Pilot 菜单查看分配到的 `<IP>:5555 [LOCK]`。

## 客户端用法（`tools/sdb.py`）
```sh
python tools/sdb.py discover
python tools/sdb.py -t <token> <camera_ip> ping
python tools/sdb.py -t <token> <camera_ip> ls sd:/pilot
python tools/sdb.py -t <token> <camera_ip> shell "df -h"
python tools/sdb.py -t <token> <camera_ip> pull sd:/pilot/log.txt log.txt
python tools/sdb.py -t <token> <camera_ip> push build/pilot_sample.so sd:/pilot/pilot_sample.so
python tools/sdb.py -t <token> <camera_ip> cpmem read 0x011C6964 64
python tools/sdb.py -t <token> <camera_ip> cpmem write 0x011C6964 deadbeef
python tools/sdb.py -t <token> <camera_ip> cpmem patch 0x011C6964 deadbeef cafebabe
python tools/sdb.py -t <token> <camera_ip> mod list
python tools/sdb.py -t <token> <camera_ip> mod load probe my_probe.so
python tools/sdb.py -t <token> <camera_ip> mod call probe status
python tools/sdb.py -t <token> <camera_ip> mod unload probe
python tools/sdb.py -t <token> <camera_ip> runso my_probe.so
python tools/sdb.py -t <token> <camera_ip> reboot
```

也支持通过环境变量 `SDB_TOKEN` 传递 token。

## 协议说明
- **CP 内存（`CPMEM`）**：`CPMEM READ <addr> <len>`、`CPMEM WRITE <addr> <len>`（后跟 `<len>` 字节原始数据）、`CPMEM PATCH <addr> <len> <exp-hex> <rep-hex>`。`addr` 支持 `0x` 十六进制或十进制，`len` 范围为 `1..512`。调用前需刷入 CP UIPC v4 补丁（`pilot.py flash cp-install`），否则返回 `status=-7`（`PILOT_STATUS_UNSUPPORTED`）。
- **AP 内存（`APMEM`）**：`APMEM BASE [soname]`、`APMEM READ <addr> <len>`、`APMEM WRITE <addr> <len>`、`APMEM PATCH <addr> <len> <exp-hex> <rep-hex>`。

## 已知问题与注意事项
- **破坏性变更（`0.2.0`+）**：强制要求 `wifi.conf` 配置 `token=` 且 Pilot 框架提供 `PilotFileApi.read_bytes`；旧的无 token 配置升级后会直接进入 `SDB_DISABLED` 状态，不会拉起 Wi-Fi 或监听端口。
- **不用时请停用**：非调试场景请在 `modules.json` 中关闭 `pilot_sdb.so`，减少待机功耗与安全暴露面；关机后若出现一次异常重启，请确保使用包含 `wlanResource_sus`/`wlanResource_res` 挂钩的最新构建。
