# SDB A7 C II（ILCE-7CM2 2.01）适配与 IDA 证据

最后更新：2026-12-22

## 0. 结论摘要

| 项 | 结果 |
| --- | --- |
| 目标 | Sony ILCE-7CM2（A7 C II），固件 2.01；Pilot 模块 ABI 2 |
| 关键逆向 | `libWlanResource.so`（43,864 B，SHA-256 `aff1a6cd…2a9e1c`）的 5 个导出函数；见 §2 |
| 硬件适配层 | [`sdk/hardware/pilot_wifi.h`](../../../sdk/hardware/pilot_wifi.h)（header-only；同时支持 A6700 2.00 / A7 C II 2.01） |
| A7 C II 产物 | `build/pilot_sdb_a7c2.so`，76,736 B；构建时 SHA-256 见 §4.1 |
| A6700 产物 | `build/pilot_sdb.so`，76,704 B；仅离线构建/测试，未用新构建上机 |
| 离线验证 | 12/12 启动门禁；adapter host checks；qemu trampoline + mock hook 安装；`test_sdb_client` 5/5；真实库指纹 |
| A7 C II 实机 | **部分验证**：模块加载、`SDB_HOOK sus=1 res=1`、`SDB_WIFI_UP start_wlan=0`、discovery、认证 ping、Fsys、one-shot/interactive shell 通过；未完成项见 §5 |

## 1. 范围

- 将 SDB 扩展到 0.2.1 设计：强制 token 认证、启动门禁、APMEM、MOD/RUNSO、
  REBOOT、对称的 suspend/resume 处理、交互式客户端 shell。
- 在保持 A6700 2.00 支持的前提下加入 A7 C II 2.01：
  - `build.sh` 支持 `PILOT_MODEL=a6700|a7c2|all`；
  - `module.json` 的 `devices=["a6700","a7c2"]`，产物分别为
    `pilot_sdb.so` / `pilot_sdb_a7c2.so`；
  - 模块通过 `dladdr()` 读取自身文件名，数据目录 stem 与 UI 描述名随产物名
    变化，不把 `pilot_sdb.so` 写死；
  - A7 C II 启动门禁与 `startWlan` 指纹、suspend/resume trampoline。
- **不改 `sdk/`**：SDB 的硬件适配头放在模块内；`PILOT_MODULE_META` 使用
  上游 `sdk/pilot_mod_util.h` 已有定义。
- A6700 2.00 沿用既有 inline-hook 入口常量（`06c8e02`）；A7 C II 2.01 在 IDA
  中重新核对。A7 C II 的 `startWlan` 在调用前额外校验 4 个入口 word；A6700
  保持原 dlsym+调用行为。

## 2. IDA 逆向证据

### 2.1 方法

用 IDA Pro（经 MCP / idalib）打开 A7 C II 2.01 `nflasha15` 的
`/lib/libWlanResource.so`：

- 函数列表与 `.dynsym` 确认导出名、VA、大小；
- `ida_hexrays.decompile` / `idc.generate_disasm_line` / `ida_bytes.get_bytes`
  读取伪代码与入口指令；
- [`verify_libwlanresource.py`](verify_libwlanresource.py) 离线复验字节指纹与
  `b.ne` 目标（传入你自己的 `libWlanResource.so` 路径）。

文件身份：大小 **43,864 B**；SHA-256
**AFF1A6CDD736E65F8557372376D425C6E95266F7BEDF97C9B24331F4212A9E1C**。
它是 PIE，运行时地址必须由 `dlsym()` 取；下表为 ELF VA（也等于第一 PT_LOAD
的文件偏移）。

### 2.2 导出函数

| 符号 | VA | 大小 | 入口字节（小端 word） | 说明 |
| --- | ---: | ---: | --- | --- |
| `wlanResource_init` | `0x003d20` | 388 | — | OSAL/线程/驱动初始化 |
| `wlanResource_res` | `0x003ea4` | 168 | `7100201f 54000481 a9be7bfd` | `cmp w0,#8; b.ne 0x3f38; stp x29,x30,[sp,#-0x20]!` |
| `wlanResource_sus` | `0x004320` | 460 | `a9bc7bfd 910003fd a90153f3` | `stp x29,x30,[sp,#-0x40]!; mov x29,sp; stp x19,x20,[sp,#0x10]` |
| `_Z9startWlanbhh` | `0x005c4c` | 616 | `a9bb7bfd 910003fd a9025bf5 53001c16` | `startWlan(bool,uint8_t,uint8_t)` |
| `_Z8stopWlanb` | `0x006018` | 420 | — | 原厂 stop 入口；SDB 不调用 |

### 2.3 行为要点

- **`startWlan(a1,a2,a3)`**：`byte_1A454 != 0` 时直接返回 0；读取 Backup 配置；
  按 WifiType 选 `setPortToStartWlan*`；调用
  `loadWlanHostDrivers_bcm4339(a1,a2,a3)` 与
  `initializeWlanTargetBoard_bcm4339(a1)`。SDB 调用 `startWlan(0,0,0)`，
  返回 0 表示成功、负值表示失败。
- **`wlanResource_res(a1,a2)`**：仅 `a1 == 8` 走完整恢复流程
  （`sub_33EC → SetWifiType → SetWifiCh → SetWifiPowerMode → … → sub_3C40`）；
  否则在 `byte_1A369 & 0xF` 时走 `sub_3C40`。`b.ne` 目标 `0x3f38`
  （`site+0x94`）；等于 8 时落到 `0x3eac`（`site+0x08` 的 `stp`）。
- **`wlanResource_sus()`**：更新 MWF InhMgr，再用 OSAL 消息队列同步挂起。
  SDB 进入时停掉自己拉起的 `wpa_supplicant`/`dhcpcd`，原函数继续执行。
- **`wlanResource_init()`**：库初始化/线程创建，SDB 加载前已执行，SDB 不重复调用。

### 2.4 与 A6700 旧 hook 的关系

`wlanResource_sus/res` 的入口 word 与 `b.ne` 偏移（`0x94`）与上游 A6700 SDB
旧 inline hook（`06c8e02`）使用的常量一致。A7 C II 仍以自身 IDA 结果建立门槛；
如果未来固件改动，`SDB_HOOK sus=0 res=0` 而不会错误补丁。

## 3. 适配层设计

`pilot_sdb.c` 只依赖上游 SDK/MenuUI 头；缺失的硬件接口在
[`sdk/hardware/pilot_wifi.h`](../../../sdk/hardware/pilot_wifi.h)：

| SDB 调用 | A7 C II 实现 |
| --- | --- |
| `pilot_wifi_open_wlan_resource()` | `dlopen("libWlanResource.so", RTLD_NOLOAD\|RTLD_NOW)`，失败再普通 `dlopen` |
| `pilot_wifi_start_hw(h)` | dlsym `_Z9startWlanbhh`；A7 C II 比对 4 个入口 word 后调用 `startWlan(0,0,0)`；缺符号 `-999`，指纹不符 `-998`；A6700 跳过指纹 |
| `pilot_wifi_install_sus_res_hooks(...)` | 分别核对 `sus`/`res` prologue（及 `res` 的 `b.ne` 目标），分配 near-RX trampoline、改写入口首 word |
| `pilot_wifi_set_regdom` / `set_power_save` | 校验国家码/接口名后，尝试 `/sbin/iw`、`/usr/sbin/iw`、`/usr/bin/iw`、`iw`（best effort） |
| `pilot_wifi_stop_sta` | wpa ctrl `TERMINATE` → `/proc/<pid>/comm` SIGTERM → 等待/SIGKILL → 清理 ctrl socket → `SIOCSIFFLAGS` 拉下 `wlan0`；返回诊断 bitmask（正常 `7`） |
| `pilot_wifi_wpa_request` | `AF_UNIX/SOCK_DGRAM` + 1 s 超时，wpa control 协议 |
| `pilot_wifi_get_ipv4` | `getifaddrs`；无地址时返回 `wlan0 absent` / `wlan0 down` / `wlan0 no IPv4` |
| `pilot_wifi_tune_tcp_socket` | `SO_RCVBUF`/`SO_SNDBUF`/`TCP_NODELAY` |

### 3.1 Suspend/resume trampoline

入口 stub 保存 `x0`–`x7`、`x29`、`x30`，`movz/movk x16` 装回调地址，`blr x16`，
恢复寄存器后重放被覆盖的入口指令：

- `sus`：重放 3 条 prologue，`B` 回 `site+0x0c`（原函数自己建立 `0x40` 栈帧）。
- `res`：重放 `cmp w0,#8`，局部 `b.ne` 后两条 `B` 分别跳 `site+0x08`（事件 8）
  或 `site+0x94`（`0x3f38`）。`B.cond` 只有 ±1 MB，而 trampoline 可在 ±112 MB，
  所以长跳用无条件 `B`。
- 只覆盖首 word（4 B）；`pilot_ap_patch_code_u32` 做 expected/CAS、I-cache flush
  和页权限恢复。任何指纹/目标不符都在写入前放弃。
- 回调为 `sdb_on_suspend`/`sdb_on_resume`；前者停 STA，后者置
  `g_resume_pending`，由 monitor 在唤醒后重新 bring-up。

### 3.2 其他适配

- **动态模块名**：`pilot_sdb.c` 用 `dladdr()` 取自身加载文件名，得到
  `g_module_filename` 与 `g_module_stem`；`init_fsys()` 用 stem 取盘符，UI 描述
  用真实文件名。这样 `pilot_sdb.so` 与 `pilot_sdb_a7c2.so` 都能正确匹配自己的
  `modules.json` 条目、数据目录与描述。
- **国家码**：`country=` 仅接受两位大写 ISO 码或 `00`；非法值被忽略并保持 `CN`。
- **路径过滤**：`fs_scope=pilot` 的 `wifi.conf` 过滤为 ASCII 大小写不敏感
  （`WIFI.CONF` 也拒绝）。
- **临时文件**：`/tmp_network/sdb_wpa.conf` 写后 `chmod 0600`。
- **电源生命周期**：若 `wlan0` 已有 IPv4，SDB 复用原厂网络，不创建自己的
  Wi-Fi helper 进程。若必须自行起网，SDB 记录自己 fork 的 `wpa_supplicant` /
  `dhcpcd` PID，停止时只终止这些 PID，不再按全局进程名误杀原厂进程。
- **stop_sta 诊断**：`sdb_on_suspend` 记录 `SDB_STOP rc=<bitmask>`；复用原厂
  Wi-Fi 时跳过停止，自行起网时按 SDB 持有的 PID 清理。

## 4. 构建与离线验证

### 4.1 交叉构建（上游 main 基线）

```sh
cd <Pilot checkout>
PILOT_SYSROOT=/path/to/a7c2-sysroot PILOT_MODEL=all bash modules/sdb/build.sh
```

构建输出（2026-12-22，aarch64-linux-gnu-gcc 15.2.0 + A7 C II 2.01 sysroot）：

```text
model a6700: build/pilot_sdb.so        76,704 B
  sha256 83b5c86be731712c69d12165bf9b6f80a5ca32e9d526ac9e91c0333448ab3f79
model a7c2:  build/pilot_sdb_a7c2.so   76,736 B
  sha256 e61e4fc4e4ececd457780fd246c4546822da5316984f7184e45147f6f9a93918
```

两者都通过脚本硬检查：AArch64、无 `TEXTREL`、`pilot_module_init` +
`pilot_module_model_a6700/a7c2`、无 `__isoc23_*`、`GLIBC_2.17`（≤ 2.25）、
  恰好一条 `@PILOT_META@id=pilot_sdb;ver=0.2.1;…@`。

构建注意：当前 Debian 交叉 GCC 15 会把
`/usr/aarch64-linux-gnu/include` 排在 `--sysroot` 前，导致 `sscanf/strtol`
重定向到 `__isoc23_*`（相机没有）。`modules/sdb/build.sh` 因此用显式
`-I"$sysroot/usr/include"`、`-L"$sysroot/lib" -L"$sysroot/usr/lib"` 和精确
soname 链接（`-l:libpthread.so.0 -l:libdl.so.2 -l:libc.so.6 -lgcc`）。

### 4.2 主机与 qemu 测试

```sh
bash modules/sdb/tests/run_host_tests.sh
bash modules/sdb/tests/run_qemu_trampoline_test.sh
python3 -m unittest tools.tests.test_sdb_client
```

- 启动门禁 12 个场景全过；`valid` 仅做 3 次 mock worker 派发，
  失败场景断言 0 worker / 0 socket / 未启动。
- adapter host checks：token/country/iface 校验、本地 DGRAM wpa server、
  IPv4、TCP 选项、进程清理、trampoline 编码与 `b.ne` 解码、路径策略。
- qemu：`AArch64 SDB trampoline execution: pass`；mock
  `libWlanResource.so` 上 `AArch64 SDB hook installation: pass`（dlsym、指纹、
  共享池、入口改写、回调与原函数重放、sticky flags）。
- `tools.tests.test_sdb_client`：5/5。
- 真实 `libWlanResource.so` 指纹：
  `verify_libwlanresource.py <path>` → `PASS`。

## 5. 实机验证进展与仍需确认项

### 5.1 已确认（2026-12-22，A7 C II 2.01）

这次实机使用端口开发过程中构建的 `pilot_sdb.so`（75,848 B，SHA-256
`5c3909d96557ebc217db347687c0ff3dc0cd2ed747f925c16085c19ae11b13b8`）。
提交版在相同源码上增加了动态文件名与 A7 C II 产物名，二进制因此不同：

- `discover`：`192.168.31.124:5555 model=ILCE-7CM2 ssid=MiWiFi_BE3600 auth=True shell=True exec=True reboot=True scope=pilot`。
- 在机 `/pilot/pilot_sdb.so`：75,848 B，SHA-256
  `5c3909d96557ebc217db347687c0ff3dc0cd2ed747f925c16085c19ae11b13b8`，与本地
  构建一致（Fsys `pull` 回读后计算）。
- `/pilot/log.txt`：`name=pilot_sdb.so Pilot module initialized ... status=0`、
  `SDB_HOOK sus=1 res=1`、`SDB_WIFI_UP start_wlan=0`、`SDB_REBOOT`。
- 桌面客户端：`ping -> OK`、`ls sd:/pilot`、`pull sd:/pilot/log.txt`、
  `pull sd:/pilot/pilot_sdb.so`、`shell "pwd" -> /usr/share/app`、
  `shell "ls /"`、交互式 shell（piped REPL、`cd /tmp` 后 cwd 跟踪）通过。
- 日志里出现过 `SDB_SUSPEND wifi=0`：当时 SDB 未标记 Wi-Fi 已启动，未进入
  `SDB_STOP`，**不能**当作完整 suspend/resume 验证。

### 5.2 仍需确认

1. **完整 suspend/resume**：需要 `SDB_SUSPEND wifi=1` → `SDB_STOP rc=7` →
   `SDB_RESUME`，以及唤醒后重新 bring-up、端口恢复和原厂功能正常。
2. **真实 hook 回调**：`SDB_HOOK sus=1 res=1` 只证明安装；尚未在 A7 C II 上
   观察 `wlanResource_sus/res` 真正被调用时的进入/退出。最高风险项。
3. **`pilot_wifi_stop_sta`**：SIGTERM/等待/SIGKILL、stale ctrl socket、`iw`
   等逻辑尚未在实机走通；仍按同名进程清理（没有 PID 白名单），若原厂 Wi-Fi
   同时运行同名 `wpa_supplicant`/`dhcpcd` 可能被一并清掉。
4. **CPMEM / APMEM / 关机稳定性**：本次只验证 Fsys 与 shell；CPMEM 需 CP UIPC
   v4（否则 `status=-7`），APMEM 读写未测；旧 A6700 的关机崩溃重启问题在
   A7 C II 上仍未确认。
5. **动态文件名与 A7 C II 产物名**：`dladdr()` 取名与
   `pilot_sdb_a7c2.so` 的 UI/数据目录映射只在离线测试；实机用的是
   `pilot_sdb.so`。

### 实机日志关键词

```text
SDB_HOOK sus=1 res=1
SDB_WIFI_UP start_wlan=0
SDB_RESUME
SDB_SUSPEND wifi=1
SDB_STOP rc=7
SDB_DISABLED: wifi.conf needs valid ssid, psk and token
```

`start_wlan=-998` 表示 A7 C II `libWlanResource.so` 指纹不匹配；`-999` 表示
`_Z9startWlanbhh` 缺失。`SDB_HOOK sus=0` 或 `res=0` 表示对应入口未通过，
原函数未被修改。
