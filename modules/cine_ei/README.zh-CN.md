# Pilot：Cine EI / Cine EI 快速（`pilot_cine_ei.so`）

[English](README.md) · 中文

适用机身：**Sony ILCE-6700（固件 2.00）**

状态：**主机测试通过（57 项检查全绿）· 真机验证待做**

在 a6700 上解锁 FX30 的 **Cine EI** 与 **Cine EI 快速** 拍摄模式，以及它们
需要的 **Base ISO / 曝光指数（Exposure Index）** 菜单组。a6700 固件里整套
功能是完整实现的，只是被标记为"本机身不支持"，于是菜单入口被隐藏、EI 取值
也被限制在范围外。

> **本模块不是"拔电池就安全"的，和 `flex_exposure` 不一样。** 关闭之前请先
> 读 [关闭前必读](#关闭前必读)。

## 安全性

- **只改运行期 RAM**：改的是开机后内存里的 `appFw.so` 镜像。本模块从不写入
  `/usr/lib/appFw.so`、`/cp/cpapp-b.bin`、WBI 和 `/setting/`。
- **但功能本身会写 flash。** 一旦你在相机菜单里选了 Cine EI，原厂
  `set_log_shooting()` setter 就会把 Log 模式 `2`（Cine EI 快速）或 `3`
  （Cine EI）持久化到 flash，掉电也不会丢。这是相机自己的行为，本模块撤销
  不了。
- **会改写 9 处正在执行的代码**，不只是数据字节。每处都是 4 字节对齐、落在
  单个页内，并且**放在最后写**（所有数据层就绪之后），因此不存在"代码已经
  假设菜单解锁、但数据还没准备好"的窗口。
- **全或无 + 完整回滚。** 第一笔写入之前会逐字节校验每一个站点。任一守卫
  失败、或中途任一写入失败，整套补丁按逆序回滚，机身回到原厂状态。
- **默认关闭。** 没有 `config.txt`、或开关为 `关` 时，机身完全不被触碰。
  开启必须由你主动选择。

## 改了什么

解锁分三层。**三层必须全部完整** —— 缺任何一层都有各自独立的故障症状，
见下表。

| 层 | 分组 | 数量 | 位置 | 动作 |
|---|---|---|---|---|
| 1 | 菜单权限 / 可用性字节 | 58 | RW- 数据段 | 单字节 `0x00 → 0x01`，每处都校验自己的预期前像 |
| 1 | `.rodata` 机型可用性初值 | 14 | R-X 数据 | 单字节 `0x00 → 0x01` |
| 1 | 代码站点 | 9 | R-X 代码，4 字节对齐，单页内 | 8 × 4 字节 + 1 × 20 字节；`mprotect` RWX → 比较交换 → 刷 icache → 还原 RX |
| 2 | PID 支持位 | 5 + 2 | map `0x138BD888` / `0x138BD930` | PID `0x506`–`0x50A` 置 1；嵌套 map 里 PID `0x467` 的值 `2` 与 `3` 置位 |
| 2 | 禁止计数器 | 114 对（58 对有效） | `.bss` | counter 递减 1，降到 0 才清 flag；56 对无效的不动，保证 ISO 拨盘留在 FX30 合法范围内 |
| 3 | HIGH Base ISO 锚点 | 3 | `0x08D915E8` / `EC` / `F0` | `26 → 19`（ISO 2500） |
| 3 | 编译期默认值 | 6 | map `0x138BDA18` | 每个 PID 的默认值改写成 FX30 合法值 |
| 3 | 影子默认值 | 5 | `*(0x138BD9A0) + 0x14A04…0x14A8C` | 数值夹到各自 FX30 范围内 |
| 3 | 模式 profile | 13 + 3 | `0x138C0948 + k*0x1D44 + 0x590` | 同样的夹取，避免 照片→视频 或 M→S 切换时重新载入 `0x506 = 2` |
| 3 | EI / Latitude 记录 | 8 × 2 | `.bss` `0x08D37994` … `0x08D9178C` | 每条两个 `u32` 副本，做夹取 |

第 3 层还会**校验**两个 boot-time 槽位（`0x051BFF40` 必须仍指向
`0x04585258`，`0x051BFF68` 必须为 0），并且**刻意永不写入**它们。在开机
中途注入 boot-time 的 FX30 排除规则、却不同步补上它们 boot-time 的 `+1`
计数，会让 `exclusion_manager.cpp:1599` 下溢。上游与 FireHydrant 一致，只
校验不写。

### 缺层时的症状

| 缺的层 | 你会看到 |
|---|---|
| 第 1 层（菜单权限） | `Log 拍摄` 里根本不出现 Cine EI |
| 第 2 层（支持位 / 计数器） | 入口出现了，但 EI 数值显示 `—`，改不了 |
| 第 3 层（默认值 / Base ISO 锚点） | 选 **HIGH Base ISO 2500** 会**黑屏** |

## 关闭前必读

**先把 `Log 拍摄` 切回 `关闭` 或 `灵活 ISO`。**

如果你在 `Log 拍摄` 还停在 Cine EI 时就把模块关掉，RAM 侧会回到原厂，但
flash 里仍然存着 Log 模式 `2` / `3`。这时机身开机就是 Cine EI，而 EI 面板
被锁、菜单入口也没了，第 3 层的 Base ISO 锚点也不再生效 —— 于是选 HIGH
Base ISO 2500 就会黑屏。

把开关关掉时会提示 `请先把 Log 拍摄切回关闭`。这只是提醒，不是拦截：模块
没法在引擎初始化之前读出持久化的 Log 模式。

## 安装

1. 把 `pilot_cine_ei.so` 拷到 SD 卡的 `/pilot/`。
2. 在 `/pilot/modules.json` 里登记（参考 `modules.example.json`）。

### 建议的加载顺序

`pilot_menu_ui.so` **必须**排在 `pilot_cine_ei.so` 前面，因为本模块通过
MenuUI 注册菜单。把它放在清单**最后一行**最安全：那时其他模块都已加载完，
本模块出任何问题都不会影响它们。

> 任何模块 `dlopen` 或 init 失败，Pilot 都会清掉
> `optional_features_enabled` 并**中止后续清单项的加载**。这就是本模块必须
> 放最后的原因。

```json
{
  "modules": {
    "pilot_menu_ui.so": true,
    "pilot_canvas.so": true,
    "pilot_video_modes.so": true,
    "pilot_utils.so": true,
    "pilot_shutter_angle_ap.so": true,
    "pilot_sigma_ui.so": true,
    "pilot_flex_exposure.so": true,
    "pilot_cine_ei.so": true
  }
}
```

`modules.example.json` 里刻意写的是 `"pilot_cine_ei.so": false`。

## 怎么打开

`MENU → 设置 → 操作自定义 → Pilot → Cine EI / Cine EI 快速`，然后设为 `开`。

开关状态会持久化到 `config.txt`，每次开机自动重新应用。菜单里没有其他选项；
状态诊断写进 Pilot 日志（`CINE_APPLY` / `CINE_REVERT` / `CINE_PM_REAPPLY` /
`CINE_MENU_READY`）。

## 相机菜单在哪

打开开关后，在**摄像模式**下：

`MENU → 拍摄 → 影像质量/记录 → Log 拍摄`

除了 `关闭` 和 `灵活 ISO`，应该多出 **Cine EI** 与 **Cine EI 快速**。选中
其中之一后，Base ISO 与曝光指数条目就变成可用的。

## 怎么验证

1. 开机。Pilot 加载横幅应显示 `N/N`（含本模块），无报错。
2. `MENU → 设置 → 操作自定义 → Pilot` —— 应该有 **Cine EI / Cine EI 快速**，
   且为 `关`。
3. 设为 `开`，横幅提示 `Cine EI：已开启`。
4. 切到摄像模式，打开 `Log 拍摄`，确认 **Cine EI** 和 **Cine EI 快速** 可选。
   → 第 1 层正常。
5. 选 **Cine EI**，确认 EI 数值是数字而不是 `—`，并且能改。→ 第 2 层正常。
6. 把 Base ISO 设为 **HIGH（ISO 2500）**，确认画面**不是黑的**。→ 第 3 层
   正常。**如果黑了，立刻把 Base ISO 切回 LOW 并关闭本模块。**
7. 可选：让相机休眠再唤醒。模块会幂等地重新应用（日志里
   `CINE_PM_REAPPLY ok=1`）。

想全部关掉：**先**把 `Log 拍摄` 切回 `关闭` 或 `灵活 ISO`，再把开关关掉。
所有被改的字节都会精确还原。

## 状态机

| 状态 | 含义 |
|---|---|
| `ORIGINAL` | 所有站点都是原厂值 |
| `APPLIED` | 由本模块解锁 |
| `PREPATCHED` | 目标字节已被别处改过（不认领、也不回滚） |
| `CONFLICT` | 某个守卫失败，或只有部分状态被改；不写入任何东西 |
| `UNAVAIL` | appFw 未映射，或支持 map 还没初始化完 |

## 四件值得知道的事

1. **引擎必须先就绪。** 补丁要等 `engine_manager` 把支持 map 初始化完；在此
   之前 map 是空的，菜单不会出现。模块最多等约 15 秒，超时则跳过并记录
   `CINE_APPLY trigger=boot skip=ENGINE_NOT_READY_TIMEOUT`。
2. **WBI 挂起/恢复后会自动重新应用。** PM hub 的 resume 监听器在机身唤醒时
   幂等地重新打补丁。
3. **代码补丁最后写、最先回滚。** 应用时先数据后代码，回滚时先代码后数据。
   这样被改过的代码永远不会跑在"已解锁但没准备好"的菜单上。
4. **不要和固化版（flash）混用。** 如果同样的补丁已经烧进 flash，状态会被
   判为 `PREPATCHED`，本模块既不写也不回滚。

## 构建

```sh
bash modules/cine_ei/build.sh
```

产物是 `build/pilot_cine_ei.so`。用 `AARCH64_CC` 和 `PILOT_A6700_SYSROOT`
指定交叉编译器与相机 rootfs。

## 主机单元测试

补丁逻辑（偏移表、守卫、写入、回滚、幂等）可以在主机上跑，不需要相机：

```sh
cc -std=c11 -Wall -Wextra -UNDEBUG -DCINE_EI_HOST_TEST \
   -I patch -I sdk -I modules/cine_ei \
   modules/cine_ei/tests/test_cine_ei.c -o /tmp/test_cine -pthread
/tmp/test_cine
```

15 组断言、57 项检查，覆盖：偏移表形状、原厂检测、应用、第 3 层只校验不
写入、幂等、精确还原、外来字节拒绝、错误描述符槽拒绝、counter 下溢回滚、
counter 超界拒绝、`mprotect` 失败回滚、保证相邻字节不被覆盖、`PREPATCHED`
检测、拒绝还原不属于自己的补丁、保证 56 对无效 pair 不被触碰。

> 必须加 `-UNDEBUG`。不加的话 `assert` 会被编译掉，测试什么都证明不了。

## 偏移与署名

ILCE-6700 固件 2.00 的偏移与解锁模型来自以下 GPL-3.0 项目；本模块在
GPL-3.0-only 下复用并保留署名：

- [xyzhangxin/sony-a6700-powerful](https://github.com/xyzhangxin/sony-a6700-powerful) —— 上游 `a6700-2.00.json`，偏移的原始出处
- [Mehanna98/Project-Wildcard-a6700](https://github.com/Mehanna98/Project-Wildcard-a6700)
- [Mehanna98/sony-a6700-open-gate](https://github.com/Mehanna98/sony-a6700-open-gate)

`pilot_cine_ei_offsets.h` 是自动生成的，并已与上游规格做过往返校验（0 处
不一致）。每个偏移另外对原厂 `appFw.so`（sha256 `e65fd595…b0ef3`）离线核对
过：81 处字节站点全部是预期前像、114 个描述符槽全部指向各自的 flag、9 处
代码站点全在 R-X 页内且 4 字节对齐、单个页内，并且没有任何地址与
`flex_exposure` 的站点重叠。
