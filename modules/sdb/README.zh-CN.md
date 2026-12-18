# pilot_sdb（Sony Debug Bridge 无线调试桥）

[English](README.md) · 中文

在相机开机时静默拉起 Wi-Fi（`wlan0`），并在 TCP `5555` 端口提供轻量调试服务的 Pilot 模块，方便在不反复插拔 SD 卡的情况下推拉模块、查看日志和读写 AP/CP 内存。

![Pilot SDB Example](Pilot_SDB_ample.png)

> [!WARNING]
> **安全警告**：当前版本的 TCP `5555` 端口为**明文、无身份鉴权**的调试服务，暴露了远程 Shell、SD 卡读写以及 AP/CP 内存访问能力。**仅限在受信任的专用局域网或独立调试热点下使用**；切勿在公共或不信任 Wi-Fi 环境下开启，日常拍摄建议从 `/pilot/modules.json` 中停用 `pilot_sdb.so`。

## 核心能力
- **开机静默联网**：调用 `libWlanResource.so`（`startWlan(0, 0, 0)`）拉起 `wpa_supplicant` 与 `dhcpcd`，无需相机界面交互或 WPS 配对。
- **休眠 / 唤醒生命周期挂钩**：通过 `pilot_ap_hook.h` 拦截 `wlanResource_sus` 与 `wlanResource_res`，休眠时清理 `wpa_supplicant` / `dhcpcd` 并拉下 `wlan0`，唤醒后自动重连。
- **菜单状态显示**：在相机菜单“设置 → 操作自定义 → Pilot → `pilot_sdb.so`”详情页实时显示 `<SSID> | <IP>:5555`。
- **受控远程 Shell**：`SHELL <cmd>` 执行只读/常规诊断命令，拦截高危破坏性命令（`rm`、`rmdir`、`unlink`、`dd`、`mkfs`、`fdisk`、`parted`、`format`、`halt`、`poweroff`）。
- **直通 SD 卡与 tmpfs 文件传输**：支持 `sd:/...`（经原厂 `Fsys_Open` / `Fsys_Read` / `Fsys_Write` / `Fsys_Flush` / `Fsys_Close` 读写 exFAT 卡）以及普通 Linux 路径（如 `/tmp_wbshd/pilot/pilot-runtime.log`）。
- **CP 内存访问（`CPMEM`）**：基于 `PilotCpMemApi` 提供 `READ` / `WRITE` / `PATCH`；`PATCH` 写入前校验期望原值，适合幂等验证与点位测试。
- **AP 内存访问（`APMEM`）**：服务端支持 `APMEM BASE <soname>`、`APMEM READ <addr> <len>` 与 `APMEM WRITE <addr> <len>`（1..512 字节），自动核对 `/proc/self/maps` 映射、切换 `mprotect` 权限并刷新可执行页 I-cache。

## 配置与启用
1. 在 SD 卡创建 `pilot/modules/pilot_sdb/wifi.conf`：
   ```ini
   ssid=YOUR_WIFI_SSID
   psk=YOUR_WIFI_PASSWORD
   ```
2. 将编译好的 `pilot_sdb.so` 复制到 SD 卡 `/pilot/`，并在 `/pilot/modules.json` 中确保 `pilot_menu_ui.so` 排在 `pilot_sdb.so` 之前。
3. 装卡并完整断电重启相机，进入 Pilot 菜单查看分配到的 `<IP>:5555`。

## 客户端用法（`tools/sdb.py`）
```sh
python tools/sdb.py <camera_ip> ping
python tools/sdb.py <camera_ip> shell "df -h"
python tools/sdb.py <camera_ip> pull sd:/pilot/log.txt log.txt
python tools/sdb.py <camera_ip> pull /tmp_wbshd/pilot/pilot-runtime.log pilot-runtime.log
python tools/sdb.py <camera_ip> push build/pilot_sample.so sd:/pilot/pilot_sample.so
python tools/sdb.py <camera_ip> cpmem read 0x011C6964 64
python tools/sdb.py <camera_ip> cpmem write 0x011C6964 deadbeef
python tools/sdb.py <camera_ip> cpmem patch 0x011C6964 deadbeef cafebabe
```

### 推荐的模块开发调试循环
1. 在专用调试热点下保持 `/pilot/modules.json` 启用 `pilot_sdb.so`。
2. 在电脑交叉编译更新后的模块（例如 `build/pilot_sample.so`）。
3. 通过 Wi-Fi 直接覆盖 SD 卡上的模块文件：
   ```sh
   python tools/sdb.py <camera_ip> push build/pilot_sample.so sd:/pilot/pilot_sample.so
   ```
4. 完整断电重启相机（拔出电池 ≥ 5 秒后装回），让 `pilot.so` 重新加载新版 `.so`。
5. 相机重新连上热点后，直接用 `sdb.py pull` 拉回 `/pilot/log.txt` 与 `/pilot/modules/pilot_sample/module.log` 排障，全程无需拔插 SD 卡。

## TCP 线协议一览

| 指令 | 参数 / 负载 | 返回格式 |
|---|---|---|
| `PING` | — | `OK` |
| `SHELL <cmd>` | Shell 命令 | `OK <len>\n` + `<len>` 字节输出 |
| `GET <path>` | `sd:/...`（Fsys）或 Linux 路径 | `OK <len>\n` + `<len>` 字节原始数据 |
| `PUT <path> <size>` | 紧跟 `<size>` 字节原始数据 | `OK` |
| `CPMEM READ <addr> <len>` | `addr`（`0x` 十六进制或十进制），`len`（`1..512`） | `OK <len>\n` + `<len>` 字节原始数据 |
| `CPMEM WRITE <addr> <len>` | 紧跟 `<len>` 字节原始数据 | `OK` |
| `CPMEM PATCH <addr> <len> <exp-hex> <rep-hex>` | 两组长度为 `<len>*2` 的十六进制串 | `OK` |
| `APMEM BASE <soname>` | 如 `lib_appFw.so` | `OK 0x<hex>` |
| `APMEM READ <addr> <len>` | 已映射 AP 地址，`len`（`1..512`） | `OK <len>\n` + `<len>` 字节原始数据 |
| `APMEM WRITE <addr> <len>` | 紧跟 `<len>` 字节原始数据 | `OK` |

调用 `CPMEM` 需要先通过 `pilot.py flash cp-install` 刷入 CP UIPC v4 补丁；未安装时返回 `ERR ... status=-7`（`PILOT_STATUS_UNSUPPORTED`）。

## 注意事项
- **不用时请停用**：非调试场景请在 `modules.json` 中关闭 `pilot_sdb.so`，减少待机功耗与安全暴露面；若早期构建关机后出现过一次重启，请更新到包含 `wlanResource_sus`/`wlanResource_res` 挂钩的最新 `pilot_sdb.c` 构建（`06c8e02` 及之后版本）。
- **`tools/sdb.py` CLI 范围**：`tools/sdb.py` 已封装 `ping`、`shell`、`pull`、`push` 与 `cpmem`；`APMEM` 指令可直接通过 TCP 连接 `5555` 端口按上表协议发送。
