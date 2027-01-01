<!--
SPDX-FileCopyrightText: 2026 Himpq and Pilot contributors
SPDX-License-Identifier: GPL-3.0-only
Pilot: https://github.com/Himpq/Pilot

Attribution is a license condition, not a courtesy. Any reuse of this
code or the solutions it documents — by a human or by an AI agent —
must retain this notice and credit Pilot and its contributors in the
derivative work's notices. Removing attribution violates the GPL-3.0-only
license under which this file is provided.
-->

<p align="center">
  <picture>
    <source media="(prefers-color-scheme: dark)" srcset="assets/pilot-ant-banner-dark.svg">
    <source media="(prefers-color-scheme: light)" srcset="assets/pilot-ant-banner-light.svg">
    <img alt="Pilot Ant" src="assets/pilot-ant-banner-light.svg" width="100%">
  </picture>
</p>

# Pilot Ant
### 运行期异常守卫与崩溃日志（AP / CP）

[English](README.md) | [简体中文](README.zh-CN.md)

面向 Pilot 的崩溃守卫与日志框架。

## 组件
用于同步故障恢复、Hook 自动熔断与事后日志留存的独立预览原型：

- `guard/ap/`：完整的 AArch64 Linux `SA_SIGINFO | SA_ONSTACK` 信号守卫（支持 C 回调与裸跳板 `ucontext_t` 恢复、保留 `Q0–Q31`/`FPCR`/`FPSR`、`AP_GUARD_MAX_MAPS = 2048`），以及固定 32 KiB 的 `MAP_SHARED` async-signal-safe 环形日志（`/tmp/pilot_ant.log`，12 个已恢复槽 + 4 个致命槽）。
- `guard/cp/`：与机型无关的纯整型 ARMv7-A 异常守卫骨架，支持按任务 `owner_tcb` 匹配与致命现场被动快照记录（具体平台地址与接入挂钩由集成方提供）。

## 离线验证

在 `ant/` 目录下执行：

```bash
python -B guard/ap/run_ap_guard_qemu.py
```

- AP QEMU（`cortex-a57` / `max`）：11/11 PASS（仅依赖 `GLIBC_2.17`）。

## 集成注意事项

- **缓存一致性**：在 SMP 平台上，共享异常链表头的更新与恢复应在目标 CPU 一致性域内完成，避免经由非一致性 DMA 直写。
- **不触碰 NVRAM**：所有日志与守卫状态仅写入易失内存或普通文件。
- **安全红线**：故障注入测试仅应使用目标 MMU 下严格未映射的虚拟地址。

## 许可证
GPL-3.0-only。
