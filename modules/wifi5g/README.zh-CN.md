# Pilot：5 GHz Wi-Fi（`pilot_wifi5g.so`）

[English](README.md) · 中文

适用机身：**Sony ILCE-6700（固件 2.00）**

状态：**主机测试通过（152 项检查全绿）· 交叉编译 `-Werror` 零警告、发布校验通过 · 实机验证通过（ILCE-6700 固件 2.00）**
⚠️ **对国行机身是空转**：实机探测表明国行固件出厂就不锁 5 GHz，见下方「实机验证」。

区域版 a6700 的 Wi-Fi 被锁在 2.4 GHz：射频栈查询的区域表只有 2.4 GHz 信道，
`Wi-Fi 频段` 菜单项也被隐藏。本模块用可逆的纯 RAM 补丁解开这两处，共三个站点：

| # | 站点 | 改动内容 |
|---|---|---|
| 1 | `libWlanResource.so` 文件偏移 `0x0758C`，8 字节 R-X | 强制区域查询走 03 号表（XR/77）：2.4 GHz ch 1..13 **加上** 5 GHz ch 36..140 与 149..165 |
| 2 | `libNetService.so` 文件偏移 `0x7B118`，8 字节 R-X | `isValidWifi5GHz()` 变成 `mov w0, #1; ret` |
| 3 | `appFw.so` `.bss` `0x08D7EB00` / `0x08D7EB04`，两个 u32 | `wi_fi_frequency_band_dst = 1`，让 `网络 → Wi-Fi → Wi-Fi 频段` 免重启直接出现 |

**开启之后，请把 `网络 → Wi-Fi → Wi-Fi 连接` 关→开 切换一次。**
正在运行的 Wi-Fi 栈是用旧答案构建的，这一步会重建它。不做这一步，即使补丁已生效
你也看不到 5 GHz 网络。

## 安全性

- **纯 RAM，拔电池安全。** 不写任何 flash —— 不写 `/usr/lib/`、不写 `/cp/`、
  不写 WBI、不写 `/setting/`。两个库的映射在下次开机时由磁盘重建，`.bss` 的两个
  字由固件重新初始化，所以拔电池后机身回到原厂、无残留。这一点与 `cine_ei` 相反。
- **出厂即关闭。** 没有 `config.txt`、或开关为「关」时不写任何字节，也从不让任何
  页变成可写。
- **全或无 + 完整回滚。** 第一笔写入之前逐字节校验每一个站点；任一步失败，按逆序
  回滚已写入的部分。`.bss` 那一对是**逐字**回滚的 —— 第二个字写失败时绝不能留下
  撕裂的 `1/0`，因为探测守卫里的「两个字必须一致」会因此**永久拒绝**再碰机身。
- **拒绝不认识的机身。** 磁盘上的两个库必须与偏移所依据的 SHA-256 完全一致。
  大小不符（不同固件版本）与哈希不符（大小相同但镜像不同）在日志里**分开报告**，
  因为两者含义不同。
- **拒绝外来字节。** 站点内容既不是原厂也不是补丁图案时，说明别的东西写过那里，
  模块不猜。

## `.bss` 的原厂值不是常量

站点 3 的原厂值是机身开机时实际持有的值 —— 2.4 GHz 锁定机身上是 `0`。模块在
**代码站点为原厂**的机身上首次探测时把它记下来，撤销时写回。

如果模块第一次看到的就已经是「已打补丁」的机身，原厂值无从得知：此时读出来会把
我们自己写的 `1` 记成「原厂」，撤销后菜单项就永远留在那里。所以这种情况模块
**不动 band**，日志里写 `band=left_alone`。这是无害的 —— 下次开机固件会用自己的
区域设置重新初始化它。

## 依赖

`pilot_menu_ui.so`（菜单入口）。在 `/pilot/modules.json` 里把它排在
`pilot_wifi5g.so` **前面**：

```json
{
  "modules": {
    "pilot_menu_ui.so": true,
    "pilot_wifi5g.so": false
  }
}
```

## 文件结构

| 文件 | 职责 |
|---|---|
| `pilot_wifi5g_common.c/.h` | 保留**文件偏移与路径**的 `/proc/self/maps` 解析器 + SHA-256。零 SDK 依赖，可链进主机测试。 |
| `pilot_wifi5g_tool.c/.h` | 补丁引擎：解析、守卫、写入、校验、回滚。只通过 `PilotWifi5gHal` 接缝访问相机。 |
| `pilot_wifi5g_hal.c` | 五个真实的相机操作（libc + `mprotect`）。 |
| `pilot_wifi5g_main.c` | 模块入口、MenuUI 注册、配置、worker 线程。 |
| `pilot_wifi5g_offsets.h` | 三个站点、原厂/补丁字节、两个 SHA-256 常量。 |
| `localization.h` | 中英文字符串。`toast_*` 在**两种语言下都是纯 ASCII** —— banner 字体没有 CJK 字形。 |
| `tests/test_wifi5g.c` | 主机单元测试，链真实引擎与公共代码。 |

### 为什么不用 SDK 的 maps 解析

`pilot_ap_load_maps()` 有意丢弃文件偏移列与映射路径，因为它服务的每个偏移都是
相对加载基址的链接期 VA。本模块的两个代码站点是**文件偏移**，且位于 SDK 根本没
提到的两个库里，所以这个换算必须自己做。站点 3 又不一样：那些是链接期 VA，因为
appFw 的 LOAD #2 带文件偏移差。

## 构建

```bash
bash build.sh                 # 原生交叉工具链
bash ../../toolchain/build_module.sh wifi5g pilot_wifi5g.so \
     pilot_wifi5g_common.c pilot_wifi5g_tool.c \
     pilot_wifi5g_hal.c pilot_wifi5g_main.c      # zig cc 包装器
```

主机测试（不需要相机）：

```bash
cc -std=c11 -O1 -Wall -Wextra -UNDEBUG -I patch -I sdk -I modules/wifi5g \
   modules/wifi5g/tests/test_wifi5g.c -o test_wifi5g && ./test_wifi5g
# 152 passed, 0 failed
```

`-UNDEBUG` 是必需的：不加它 `assert()` 会被编译掉，测试会在什么都没检查的情况下
「通过」。

## 实机验证

在 ILCE-6700（固件 2.00，**中国大陆版**）上跑过。补丁链路**完全正常**：
`WIFI5G_APPLY` / `WIFI5G_REVERT` / `WIFI5G_PM_REAPPLY` 全部 `ok=1`，
挂起恢复后零写入重新生效（`wrote=000`），关闭时逐字节还原。

```
WIFI5G_PROBE trigger=boot state=stock why=none detail=wlan=stock nets=stock band=1/1 band_stock=known
WIFI5G_APPLY trigger=menu ok=1 why=none detail=wrote=110 band=ok state=applied
WIFI5G_PM_REAPPLY ok=1 why=none detail=wrote=000 band=ok state=applied
WIFI5G_REVERT trigger=menu ok=1 why=none detail=wrote=110 band=ok state=stock
```

### 关键发现：国行固件不锁 5 GHz

`WIFI5G_PROBE` 报 **`band=1/1`** —— 两个 `.bss` 频段字在**开机时、补丁未应用**的
状态下就已经是 1（= 5 GHz）。按代码设计，2.4 GHz 被锁的机身这两个字应为 0。
实测确认：**该机身出厂即可用 5 GHz，本模块对它没有可解的锁**。

用户侧实测佐证：关掉本模块后菜单里仍然能选 5 GHz；且在装本模块之前，
直接连 Wi-Fi 就已经能看到 5 GHz 网络。

### 结论

- **补丁本身工作正常**，可安全用于真正锁 2.4 GHz 的区域版机身。
- **对国行 a6700 是空转**：没有锁可解。保留它只为给其他区域的用户用，
  以及给上游 PR 用；不需要的用户应保持 `enabled=0`。
- 三个站点全部是纯 RAM、可逆、拔电池无残留 —— 即使空转也没有代价。

## 已知限制

- 偏移与两个 SHA-256 常量只对应固件 2.00。换固件会触发磁盘镜像守卫，模块会报告
  不可用，**而不是**去写一个猜出来的地址。
- 5 GHz 的覆盖范围与吞吐仍取决于机身天线与当地法规环境；本模块只解除软件锁。
