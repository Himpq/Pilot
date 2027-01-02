# pilot_sdb（Sony Debug Bridge 无线调试桥）

[English](README.md) · 中文

面向 **Sony ILCE-6700 2.00** 与 **Sony ILCE-7CM2（A7 C II）2.01** 的 Pilot
模块。相机开机时静默拉起 `wlan0`，在 TCP `5555` 端口运行带 token 认证的
调试服务：远程 shell、SD 卡 `Fsys` 文件传输、AP/CP 内存读写、AP 调试模块
装载以及远程重启。

这是 Pilot-SDB 0.2.1 设计的 A7 C II / 双机型扩展：强制 token 认证、启动门禁（配置无效时在任何
socket / 线程 / Wi-Fi / discovery 之前直接 inactive）、`APMEM`、`MOD`/`RUNSO`
调试模块生命周期，以及加固后的 suspend/resume Wi-Fi 适配层。A7 C II 2.01
部分通过 IDA Pro 对原厂 `libWlanResource.so` 逆向得到，详见
[`a7c2/A7C2_PORT.md`](a7c2/A7C2_PORT.md)。

![Pilot SDB 示例](Pilot_SDB_ample.png)

> [!WARNING]
> **SDB 强制 token，但调试流量不加密。** 拿到 token 的客户端可以做敏感调试
> 操作。**仅限在受信任的专用局域网或独立调试热点使用**；不要在公共或不信任
> 的 Wi-Fi 下启用。没有匿名/开放模式。

## 功能

- **自动起网**：打开 `libWlanResource.so`，调用 `startWlan(0, 0, 0)`，用 SDB
  自己的配置启动 `wpa_supplicant` 并运行 `dhcpcd`，无需菜单/WPS 操作。
  A7 C II 2.01 在调用前校验 `startWlan` 入口字节指纹。
- **复用原厂 Wi-Fi**：如果 `wlan0` 已经由相机原厂 Wi-Fi 服务获取 IPv4，
  SDB 直接复用该连接，不读取 SDB 的 SSID/PSK 来起网，也不会额外启动
  `wpa_supplicant`/`dhcpcd`。此时 suspend 时不触碰原厂 Wi-Fi 进程和接口。
- **WiFi 配置模式**：模块菜单提供 `默认`、`强制使用 wifi.conf`、`仅使用系统
  Wi-Fi` 三种模式，选择会持久化为 `wifi_mode=0|1|2`。
- **进程内重启 SDB**：模块菜单中的 `重启 SDB` / `Restart SDB` 只重启 SDB
  服务，不重启相机。它会停止 TCP/UDP 监听和现有客户端、卸载 SDB 调试模块、
  停止 SDB 自己拉起的 Wi-Fi helper（不会触碰原厂 Wi-Fi）、重新读取
  `wifi.conf` 并启动新的服务线程。重启期间现有 SDB 连接会断开。
- **休眠/唤醒生命周期**：通过近地址 trampoline inline-hook
  `wlanResource_sus` 与 `wlanResource_res`，重放原厂指令后再继续原流程；
  SDB 在挂起前停止自己拉起的 `wpa_supplicant`/`dhcpcd` 并拉下 `wlan0`，
  在事件 `8` 唤醒后重新准备起网。指纹不匹配时不修改原函数。
- **菜单状态显示**：有兼容的 menu UI provider 时，在模块详情页显示
  `<SSID> | <IP>:5555 [LOCK]`。
- **受控远程 Shell**：`SHELL <cmd>`，默认关闭；拦截 `rm`、`rmdir`、`unlink`、
  `dd`、`mkfs` 等破坏性命令；`allow_shell=1` 才启用。桌面客户端还提供交互式
  REPL。
- **SD 卡直通（Fsys）**：`GET`/`PUT` 的 `sd:/...` 路径走原厂
  `Fsys_Open`/`Fsys_Read`/`Fsys_Write`/`Fsys_Flush`/`Fsys_Close`。
  默认 `fs_scope=pilot` 只允许 `sd:/pilot/...` 并隐藏 `wifi.conf`；
  `fs_scope=all` 放开。
- **CP 内存（`CPMEM`）**：通过 `PilotCpMemApi` 提供 `READ`/`WRITE`/`PATCH`；
  `PATCH` 先校验原字节，512 字节内请求按框架块大小拆分；需要目标机身已安装
  CP UIPC v4 补丁。
- **AP 内存（`APMEM`）**：通过 `PilotApi.memory_read`/`memory_patch` 提供
  `BASE`/`READ`/`WRITE`/`PATCH`。
- **AP 调试模块（`MOD`/`RUNSO`）**：把 `.so` 暂存到
  `/tmp_wbshd/pilot/sdb_debug/<name>_<gen>.so`，支持热重载/回滚，调用
  `sdb_mod_init`/`sdb_mod_call`/`sdb_mod_deinit` 或一次性 `sdb_probe_main`；
  `allow_exec=1` 才启用。
- **远程重启（`REBOOT`）**：先卸载活动调试模块、`sync()` 再
  `reboot(RB_AUTOBOOT)`；`allow_reboot=1` 启用（未写时跟随 `allow_exec`）。

## 支持目标

| 机型 | 固件 | SDB 产物 | Wi-Fi 适配 |
| --- | --- | --- | --- |
| Sony ILCE-6700 | 2.00 | `pilot_sdb.so` | `sus`/`res` 沿用既有上游 hook 入口契约；`startWlan` 保持 0.1.0 的 dlsym+调用行为 |
| Sony ILCE-7CM2（A7 C II） | 2.01 | `pilot_sdb_a7c2.so` | IDA 实测的 2.01 入口指纹 + A7 C II trampoline |

模块导出对应机型的 `pilot_module_model_<model>` 标记；A7 C II loader 会拒绝
缺失或错误标记的模块。其他机型/固件不在声明范围内。

`pilot_sdb.so` 是通用模块资产与 A6700 产物，`pilot_sdb_a7c2.so` 是 A7 C II
产物；两者由同一份源码分别以 `-DPILOT_MODEL_A6700` / `-DPILOT_MODEL_A7C2`
构建。模块根据自身加载文件名（`dladdr`）推导数据目录（文件名去掉 `.so`）
和 UI 描述名，因此两种产物名都可用于 `modules.json`。

`pilot_menu_ui.so` 是**可选** UI provider；没有它 SDB 仍可运行，只是不更新
模块描述。因此 manifest 不声明硬性 `requires`。

## 构建

在仓库根目录（WSL/Linux、AArch64 交叉编译器、匹配的机身 sysroot）：

```sh
# A6700 2.00 (Wi-Fi + USB ECM/NCM) -> build/pilot_sdb.so
PILOT_A6700_SYSROOT=/path/to/a6700-sysroot bash modules/sdb/build.sh

# A7 C II 2.01 (Wi-Fi) -> build/pilot_sdb_a7c2.so
PILOT_A7C2_SYSROOT=/path/to/a7c2-sysroot \
  PILOT_MODEL=a7c2 bash modules/sdb/build.sh

# 同时构建两个默认产物
PILOT_SYSROOT=/path/to/sysroot PILOT_MODEL=all bash modules/sdb/build.sh
```

`PILOT_SYSROOT` 优先；也可用 `PILOT_A6700_SYSROOT` / `PILOT_A7C2_SYSROOT`。
`PILOT_CC` / `AARCH64_CC` 选择交叉编译器。A6700 默认 sysroot 为其他模块使用的
`cameraemu` 路径；A7 C II 请设置 `PILOT_A7C2_SYSROOT`（或 `PILOT_SYSROOT`）。
显式传入输出路径可覆盖默认产物名：

```sh
PILOT_SYSROOT=/path/to/a6700-sysroot \
  bash modules/sdb/build.sh build/custom/pilot_sdb.so
```

A6700 的交叉编译会校验并嵌入[随仓库提供的 USB 驱动](usb/a6700/README.md)，
只需原有工具链和 sysroot，即可离线构建 Wi-Fi、ECM 和 NCM。A7 C II 仅编入 Wi-Fi。

如需从内核源码重新生成驱动并运行 USB 测试，准备好 [usb/build.sh](usb/build.sh)
列出的本地文件后执行以下命令。脚本默认在仓库上两级目录查找这些文件，也可用
`A6700_ROOT` 指定目录。未指定工具链和 sysroot 且找不到交叉编译器时，
A6700 默认构建也会使用这条 Docker 路径。

```sh
bash modules/sdb/usb/build.sh
```

构建脚本会拒绝：非 AArch64、存在 `TEXTREL`、缺少
`pilot_module_model_<model>`、含 `__isoc23_*`、要求 glibc > 2.25、或嵌入的
`@PILOT_META@` 记录不是恰好一条。

离线检查：

```sh
bash modules/sdb/tests/run_host_tests.sh
bash modules/sdb/tests/run_qemu_trampoline_test.sh
python3 modules/sdb/a7c2/verify_libwlanresource.py /path/to/libWlanResource.so
python3 -m unittest tools.tests.test_sdb_client
```

`run_host_tests.sh` 运行 12 个 mock 启动门禁场景与宿主 Wi-Fi 适配检查；
qemu 测试实际执行生成的 AArch64 suspend/resume stub、校验寄存器恢复与
事件 8/非 8 分支，并加载 mock `libWlanResource.so` 验证完整 hook 安装路径；
`test_sdb_client.py` 覆盖交互 shell 的 cwd 标记包装/剥离。

### USB 网卡（A6700 固件 2.00）

安装 `build/pilot_sdb.so` 后插线，在相机弹窗里选择「USB 网卡 (SDB)」。
入口和连接页面跟随 Pilot 菜单的语言设置，支持简体中文、英语和德语。

相机会先尝试 ECM。电脑已为 USB 设备分配地址或完成枚举后，若 6 秒内仍未建立
数据链路，相机会自动断开并用 NCM 重新连接一次。只要 ECM 成功连通过，即使
电脑还没设置 IP 或进入睡眠，本次连接都会保留 ECM。重新打开弹窗会再次从 ECM 开始。

Windows 11 自带 [NCM 驱动](https://learn.microsoft.com/zh-cn/windows-hardware/drivers/usbcon/supported-usb-classes)，
等 USB 网卡出现后再按下方地址配置 IPv4。Windows 10 可能需要另装兼容驱动。
两种协议共用 SDB 的监听、token、权限和客户端命令。链路建立后暂停 Wi-Fi，
退出或拔线后按 `wifi.conf` 恢复 Wi-Fi。

电脑端使用 `192.168.77.1/30`，相机端为 `192.168.77.2:5555`。
在 Mac 上设置好 `SDB_TOKEN` 后，插线并启用网卡，再运行以下命令。
`ping` 会检查 USB 路由并完成 SDB 认证，成功时输出 `OK`。拔线前用 `down` 移除临时地址。

```sh
bash modules/sdb/usb/mac.sh up
bash modules/sdb/usb/mac.sh ping
python3 tools/sdb.py 192.168.77.2 ls sd:/pilot
bash modules/sdb/usb/mac.sh down
```

## 部署

1. 按机型选择产物，复制到 SD 卡 `/pilot/`：

   | 机型 | 卡上文件 | `wifi.conf` 位置 |
   | --- | --- | --- |
   | A6700 | `pilot_sdb.so` | `/pilot/modules/pilot_sdb/wifi.conf` |
   | A7 C II | `pilot_sdb_a7c2.so` | `/pilot/modules/pilot_sdb_a7c2/wifi.conf` |

   数据目录始终是 `/pilot/modules/<模块文件名去掉 .so>/`。若重命名产物，
   请同步使用新的文件名 stem。

2. 在 `/pilot/modules.json` 加入该模块；使用 UI provider 时把
   `pilot_menu_ui.so` 放前面：

   ```json
   {"modules": ["pilot_menu_ui.so", "pilot_sdb_a7c2.so"]}
   ```

3. 按下节创建 `wifi.conf`。
4. 完整断电重启（或重新加载模块）。`wpa_supplicant` 报告
   `wpa_state=COMPLETED` 且 DHCP 拿到 IPv4 后，描述变为
   `<SSID> | <IP>:5555 [LOCK]`。

### `wifi.conf`

```ini
ssid=YOUR_WIFI_SSID
psk=YOUR_WIFI_PASSWORD
token=YOUR_LONG_RANDOM_TOKEN
country=CN
allow_shell=0
allow_exec=0
allow_reboot=0
fs_scope=pilot
```

模块通过 `PilotFileApi.read_bytes` 从自己的数据目录读 `wifi.conf`。配置无效、
缺少 `read_bytes`、缺少 token 或文件含 NUL 时，SDB 在创建任何 socket /
worker 线程 / 起网 / discovery 之前直接 inactive。值不要加引号，文件保存为
无 BOM；LF/CRLF 均可。

- `token`（必填）：1–127 字节、非纯空白、无控制字符，且只能有一行
  `token=`；请使用长随机值。认证是 SHA-256 challenge-response，流量不加密。
- `ssid`、`psk`（起网必填）：Wi-Fi 凭据。生成的 wpa 配置会再包一层引号，
  这里不要自己加引号。如果 `wlan0` 已有原厂 DHCP 地址，这两个字段不会用于
  起网。
- `country`（可选，默认 `CN`）：两位大写字母或 `00`；非法值会被忽略并保持
  `CN`；尽力执行 `iw reg set` 并写入 wpa 配置。
- `allow_shell`（默认 `0`）：启用 `SHELL`。
- `allow_exec`（默认 `0`）：启用 `MOD` 和 `RUNSO`。
- `allow_reboot`（未写时跟随 `allow_exec`；显式 `0`/`1` 覆盖）：启用 `REBOOT`。
- `fs_scope`（默认 `pilot`；`all`）：控制 `LS`/`GET`/`PUT`。`pilot` 仅允许
  `sd:/pilot/...`，且拒绝包含 `wifi.conf`（ASCII 大小写不敏感）的路径。

### 安全暴露面

token 是唯一的认证门禁；拿到 token 的客户端可以发所有协议命令。
**`CPMEM` / `APMEM` 写不受 `allow_shell`、`allow_exec`、`allow_reboot` 控制**；
token 泄露等同 AP/CP 内存任意写能力。

`fs_scope=pilot` 只是路径边界，不是只读沙箱：认证客户端可以 `PUT` `/pilot`
下任意文件，包括 `modules.json` 与模块 `.so`。`wifi.conf` 过滤是子串检查；
`fs_scope=all` 可以直接读 `wifi.conf`。`SHELL` 黑名单只是尽力而为，不是安全
边界；`allow_shell=1` 等于 root shell。UDP discovery 会向局域网泄露 SSID、IP
与能力位，所有流量明文。请使用长随机 token、隔离开发网络，首次调试保持
`allow_*=0`。

## 客户端（`tools/sdb.py`）

```bash
python tools/sdb.py discover
python tools/sdb.py -t "$SDB_TOKEN" <camera_ip> ping
python tools/sdb.py -t "$SDB_TOKEN" <camera_ip> ls sd:/pilot
python tools/sdb.py -t "$SDB_TOKEN" <camera_ip> shell "df -h"
python tools/sdb.py -t "$SDB_TOKEN" <camera_ip> pull sd:/pilot/log.txt log.txt
python tools/sdb.py -t "$SDB_TOKEN" <camera_ip> push local.so sd:/pilot/local.so
python tools/sdb.py -t "$SDB_TOKEN" <camera_ip> cpmem read 0x011C6964 64
python tools/sdb.py -t "$SDB_TOKEN" <camera_ip> apmem base
python tools/sdb.py -t "$SDB_TOKEN" <camera_ip> apmem read 0x165CFC4 32
python tools/sdb.py -t "$SDB_TOKEN" <camera_ip> mod list
python tools/sdb.py -t "$SDB_TOKEN" <camera_ip> mod load probe local_probe.so
python tools/sdb.py -t "$SDB_TOKEN" <camera_ip> mod call probe status
python tools/sdb.py -t "$SDB_TOKEN" <camera_ip> runso local_probe.so
python tools/sdb.py -t "$SDB_TOKEN" <camera_ip> reboot
```

token 也可以放在 `SDB_TOKEN` 环境变量。`discover` 会打印相机上报的
`model=ILCE-6700` / `ILCE-7CM2`。

### 交互式 shell

`shell` 后面不跟命令即进入交互提示符：

```text
python tools/sdb.py -t "$SDB_TOKEN" <camera_ip> shell
sdb> pwd
/usr/share/app
sdb:/usr/share/app> cd /tmp
sdb:/tmp> ls
...
sdb:/tmp> exit
```

每一行都是一次独立认证的 SDB 请求（相机端每条连接处理一条 `SHELL`）。
客户端会跨行跟踪当前目录并显示在提示符；环境变量、shell 函数与后台任务
不会跨行保留。`exit`/`quit`/Ctrl-D 退出，Ctrl-C 清当前行；也支持管道输入。

交互 shell 看到的是相机内部根文件系统；SD 卡文件通过 Fsys 的 `sd:/pilot`
暴露，请用客户端 `ls`/`pull`/`push`，在 shell 里 `cd /pilot` 不存在。

## A7 C II 硬件适配层

A7 C II 2.01 的 `libWlanResource.so` 是 PIE，hook 点运行时用 `dlsym()` 取。
IDA Pro 对 2.01 镜像的结果：

| 符号 | IDA VA | 入口 word / 作用 |
| --- | ---: | --- |
| `_Z9startWlanbhh` | `0x005c4c` | `a9bb7bfd 910003fd a9025bf5 53001c16` — `startWlan(0,0,0)` |
| `wlanResource_sus` | `0x004320` | `a9bc7bfd 910003fd a90153f3` — 重放 3 条序言 |
| `wlanResource_res` | `0x003ea4` | `7100201f 54000481 a9be7bfd` — `cmp w0,#8; b.ne 0x3f38; stp …` |
| `wlanResource_init` | `0x003d20` | 库/OSAL 初始化，参考用 |
| `_Z8stopWlanb` | `0x006018` | 原厂 stop，SDB 不调用 |

`pilot_wifi_install_sus_res_hooks()` 校验入口字节（以及 `res` 的 `b.ne`
目标）后，只覆盖入口首 word。它用 `pilot_ap_hook.h` 共享池在 ±112 MB 内分配
RX trampoline，保存/恢复 `x0`–`x7`、`x29`、`x30`，调用 SDB 回调，再重放被覆盖
的指令：

- `sus`：重放 `stp x29,x30,[sp,#-0x40]!; mov x29,sp; stp x19,x20,[sp,#0x10]`，
  跳到 `site+0x0c`。
- `res`：重放 `cmp w0,#8`；事件 `8` 跳到 `site+0x08`，其余事件跳到原
  `b.ne` 目标 `0x3f38`（`site+0x94`）。条件分支只在本地下一条 `B` 上，
  长跳用无条件 `B`（`B.cond` 只有 ±1 MB 范围）。

A7 C II 2.01 的 IDA 结果与旧 A6700 SDB inline hook（`06c8e02`）常量一致；
A7 C II 仍使用自己的实测指纹门槛；A6700 的 `startWlan` 保持旧 dlsym+调用
行为。详细证据见 [`a7c2/A7C2_PORT.md`](a7c2/A7C2_PORT.md)。

## 验证状态

- **离线**：a6700 / a7c2 两个产物交叉构建；启动门禁 12/12；adapter host
  checks；qemu trampoline + mock hook 安装；`test_sdb_client` 5/5；
  A7 C II `libWlanResource.so` 字节指纹。
- **A7 C II 2.01 实机（2026-12-22，部分）**：模块加载 status=0、
  `SDB_HOOK sus=1 res=1`、`SDB_WIFI_UP start_wlan=0`、discovery 上报
  `model=ILCE-7CM2`、认证 `ping`、`ls sd:/pilot`、`pull sd:/pilot/log.txt`、
  单次 `shell` 与交互式客户端实测通过。实机用的是同源码构建的
  `pilot_sdb.so`；本次提交的 A7 C II 产物名为 `pilot_sdb_a7c2.so`。
- **未验证**：完整 suspend/resume 重连（`SDB_STOP rc=7`、`SDB_RESUME`）、
  关机/重启稳定性、`CPMEM`/`APMEM` 写、A6700 2.00 新构建实机。详见
  [`a7c2/A7C2_PORT.md`](a7c2/A7C2_PORT.md) §5。

## 已知问题

- **沿用自 A6700 的关机注意项**：启用 `pilot_sdb.so` 后关机，旧版本可能在
  10–15 秒后崩溃重启一次，原因是独立拉起的 `wpa_supplicant`/`dhcpcd` 不在
  原厂关机流程内。0.2.1 的 suspend/resume 处理意图缓解，但 A7 C II 未验证。
  不调试时请从 `modules.json` 停用。
- **CPMEM** 需要目标机身的 CP UIPC v4 补丁；没有时返回
  `status=-7 (UNSUPPORTED)`。
- A7 C II DSO 绑定 2.01 `libWlanResource.so`；其他固件/机型不在声明范围。
