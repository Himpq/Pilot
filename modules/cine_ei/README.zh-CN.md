# Pilot：Cine EI / Cine EI 快速（`pilot_cine_ei.so`）

[English](README.md) · 中文

适用机身：**Sony ILCE-6700（固件 2.00）**

状态：**主机测试通过（91 项检查全绿）· 真机：开机应用、菜单开关、精确撤销与 mode 2/3 兜底触发均已实机确认**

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
  不了 —— 这正是下面[自动兜底](#自动兜底)存在的原因。
- **会改写 9 处正在执行的代码**，不只是数据字节。每处都是 4 字节对齐、落在
  单个页内，并且**放在最后写**（所有数据层就绪之后），因此不存在"代码已经
  假设菜单解锁、但数据还没准备好"的窗口。
- **全或无 + 完整回滚。** 第一笔写入之前会逐字节校验每一个站点。任一守卫
  失败、或中途任一写入失败，整套补丁按逆序回滚，机身回到原厂状态。
- **默认关闭，且在原厂机身上完全惰性。** 没有 `config.txt`、或开关为 `关`
  时不写入任何东西 —— 除非机身**已经**停在 Cine EI 里，那由兜底读出来
  （见下）。

## 自动兜底

原厂 setter 会把 Log 模式 `2`/`3` 持久化到 flash，所以机身可能被留在
Cine EI 里：EI 面板锁死、第 3 层 Base ISO 锚点失效、菜单入口消失。换电池前
忘了把 Log 拍摄切回去的人，正好落在这个状态 —— 而以前唯一的出路是重装模块
并想起来为什么。

所以模块不再信任开关，而是读机身**实际**存的值：

| 持久化的 Log 模式 | 动作 |
|---|---|
| `0` 关、`1` 灵活 ISO | 什么都不做 —— 零写入、零 `mprotect` 调用 |
| `2` Cine EI 快速、`3` Cine EI | 自动打上补丁 |

当前值存在 `persist_unit + 0x00`（**`0x08D36D5C`**），由同一台机身两次 dump
对比锁定（关 → `0`，灵活 ISO → `1`）；相邻字段随之变化，而 `+0x0B` /
`+0x0C` 可用性字节保持不变。开机时读一次，**每次 PM resume 再读一次** ——
因为电源开关只是待机，AP 进程存活、模块不会重新初始化，只靠开机检查永远
看不到菜单变化。

三个值得知道的性质：

1. **不依赖用户的记忆，也不依赖 SD 卡。** 卡丢了、换卡了、或者用户手动把
   开关关过，都一样能救回来，因为判断来自机身而不是 `config.txt`。
2. **绝不改写 `config.txt`。** 开关是用户的；兜底只让机身与用户在相机菜单里
   已经做出的选择保持一致。
3. **拒绝撤销机身仍然需要的补丁。** 机身在 Cine EI 时把开关关掉，会记录
   `skip=BODY_STILL_IN_CINE_EI` 并保留补丁：撤销会让 EI 面板锁死 + 锚点失效，
   比原状态更糟。开关会回滚成一致的状态，菜单描述显示「自动：机身停在 Cine EI
   未归位」，不会谎称是用户开的。`config.txt` 只在 RAM 侧真正改变之后才写，
   所以文件永远不会声称一个机身并不处于的状态 —— 把 `Log 拍摄` 切回 `关闭`
   之后，开关就能真正把补丁关掉。

任何 RAM 模块都无法覆盖的唯一一种情况是：机身停在 Cine EI，**且这个模块再也
不会被加载**。那种机身表现为 EI 面板锁死显示 `—`，但**不会黑屏**（原厂
Base ISO 默认是 `Auto` 而非 HIGH 2500）；把 `Log 拍摄` 切回 `关闭` 即可清除。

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

有了上面的兜底，忘了归位已经不危险了 —— 但这仍然是让机身回到原厂最干净
的做法，因为持久化的 Log 模式是相机自己的状态，不是模块的。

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

用你设置的快捷键呼出 **SigmaUI** 浮层（默认是**长按 Fn**；SigmaUI 还提供长按
MENU、单按 C1、长按 C3、单按 Fn、长按 AF-ON，在它自己的 `呼出方式` / `Trigger`
选项里改）。浮层只在照相与摄像模式下可用。

**左栏**是已加载的 Pilot 模块列表，**右栏**是该模块的选项与子菜单，SigmaUI 会记住
上次打开的模块。在左栏找到本模块，把 **Cine EI / Cine EI 快速** 设为 `开`。标题
下方的状态条会实时显示本模块的描述。

`MENU → 设置 → 操作自定义 → Pilot` 只显示哪些模块加载了，选项不在那里。

开关状态会持久化到 `config.txt`，每次开机自动重新应用。菜单里没有其他选项；
状态诊断写进 Pilot 日志（`CINE_APPLY` / `CINE_REVERT` / `CINE_FALLBACK` /
`CINE_PM_REAPPLY` / `CINE_MENU_READY`）。

> **横幅文字在中英文下都是纯 ASCII。** MenuUI 横幅用的是索尼原厂「录制时间」小字
> 字体（RID `0x0207A018`），只有数字与拉丁字母，汉字在那里会画成方框。SigmaUI
> 浮层里的描述用的是它自己预栅格化的微软雅黑字形，中文显示正常，所以 `desc_*`
> 仍然照常翻译。

## 相机菜单在哪

打开开关后，在**摄像模式**下：

`MENU → 拍摄 → 影像质量/记录 → Log 拍摄`

除了 `关闭` 和 `灵活 ISO`，应该多出 **Cine EI** 与 **Cine EI 快速**。选中
其中之一后，Base ISO 与曝光指数条目就变成可用的。

## 怎么验证

1. 开机。Pilot 加载横幅应显示 `N/N`（含本模块），无报错。
2. 用你设置的快捷键呼出 SigmaUI 浮层（默认**长按 Fn**），在模块列表里找到
   Cine EI 条目，应该存在且为 `关`。`MENU → 设置 → 操作自定义 → Pilot` 只列
   哪些模块加载了，选项不在那里。
3. 设为 `开`，横幅提示 `Cine EI: ON`。
4. 切到摄像模式，打开 `Log 拍摄`，确认 **Cine EI** 和 **Cine EI 快速** 可选。
   → 第 1 层正常。
5. 选 **Cine EI**，确认 EI 数值是数字而不是 `—`，并且能改。→ 第 2 层正常。
6. 把 Base ISO 设为 **HIGH（ISO 2500）**，确认画面**不是黑的**。→ 第 3 层
   正常。**如果黑了，立刻把 Base ISO 切回 LOW 并关闭本模块。**
7. 可选：让相机休眠再唤醒。模块会幂等地重新应用（日志里
   `CINE_PM_REAPPLY ok=1`）。

在从未用过 Cine EI 的原厂机身上，日志应该是
`CINE_FALLBACK trigger=boot mode=0 action=none`，并且**完全没有**
`CINE_APPLY` / `CINE_REVERT` 行 —— 这就是兜底在确认自己保持惰性。

想全部关掉：**先**把 `Log 拍摄` 切回 `关闭` 或 `灵活 ISO`，再把开关关掉。
所有被改的字节都会精确还原。如果关开关时机身仍在 Cine EI 里，模块会保留
补丁并记录 `skip=BODY_STILL_IN_CINE_EI`。

## 状态机

| 状态 | 含义 |
|---|---|
| `ORIGINAL` | 所有站点都是原厂值 |
| `APPLIED` | 由本模块解锁 |
| `PREPATCHED` | 目标字节已被别处改过（不认领、也不回滚） |
| `CONFLICT` | 某个守卫失败，或只有部分状态被改；不写入任何东西 |
| `UNAVAIL` | appFw 未映射，或支持 map 还没初始化完 |

## 五件值得知道的事

1. **引擎必须先就绪。** 补丁要等 `engine_manager` 把支持 map 初始化完；在此
   之前 map 是空的，菜单不会出现。模块最多等约 15 秒，超时则跳过并记录
   `CINE_APPLY trigger=boot skip=ENGINE_NOT_READY_TIMEOUT`。
2. **WBI 挂起/恢复后会自动重新应用。** PM hub 的 resume 监听器在机身唤醒时
   幂等地重新打补丁，同时会再检查一次兜底。
3. **代码补丁最后写、最先回滚。** 应用时先数据后代码，回滚时先代码后数据。
   这样被改过的代码永远不会跑在"已解锁但没准备好"的菜单上。
4. **不要和固化版（flash）混用。** 如果同样的补丁已经烧进 flash，状态会被
   判为 `PREPATCHED`，本模块既不写也不回滚。
5. **电源开关只是待机。** AP 进程存活，模块不会重新初始化，只靠开机检查
   永远发现不了菜单变化 —— 所以重新应用和兜底都在 resume 时也跑一遍。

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

18 组断言、91 项检查，覆盖：偏移表形状、原厂检测、应用、第 3 层只校验不
写入、幂等、精确还原、外来字节拒绝、错误描述符槽拒绝、counter 下溢回滚、
counter 超界拒绝、`mprotect` 失败回滚、保证相邻字节不被覆盖、`PREPATCHED`
检测、拒绝还原不属于自己的补丁、保证 56 对无效 pair 不被触碰、Log 模式四种
取值的往返读取（外加拒绝越界值），兜底的安全依据 —— 读到模式 `0` 或 `1` 时
**零** `mprotect` 调用、**零** icache flush，以及 `config.txt` 绝不领先于 RAM
状态落盘这一源码级不变量。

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
