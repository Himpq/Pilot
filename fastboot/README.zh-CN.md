# Pilot Fastboot 与串口冷启动工具

[English](README.md) | **简体中文**

面向 Sony ILCE-6700（A6700，固件 2.00）的串口冷启动注入与 USB-C 裸机 Fastboot 工具，基于上游 [`DavidBuchanan314/ILCE-7M4-RE`](https://github.com/DavidBuchanan314/ILCE-7M4-RE)。

> **说明**：Payload 仅加载在相机内存（eSRAM）中运行，本身不会自动修改任何闪存分区；操作完成后断电/扣电池即可恢复正常开机。

## 目录结构

- [`esp32/`](esp32/README.md)：**ESP32-S3 硬件 RMT 开漏**串口冷启动桥接固件（`esp32_uart_boot.ino`）及 Windows/Python 上位机脚本（`push_payload.py`）。
- [`a6700/`](a6700/README.md)：**ILCE-6700（A6700）裸机 Fastboot Payload**，包含单口 USB-C D+/D- 模拟开关切换（`GPIO17 bit 16 = 1`）、`GPIO18` LED 状态指示、eMMC SDM2 分区表读取与 SPACC 硬件 AES-XTS 解密。

---

## 一、前期准备

### 1. 硬件清单
- **ESP32-S3 开发板** × 1（需引出 `5V/VBUS`、`GND`、`GPIO4`）
- **USB-C 24P 公头测试板** × 1（需引出 `VBUS`、`GND`、`A5`、`B5`、`A 侧 D−`）
- **56 kΩ 电阻** × 2（分别用于 `A5/CC1`、`B5/CC2`）
- **470 Ω 电阻** × 1（串联在 `GPIO4` 与 `A 侧 D−` 之间）
- **杜邦线 / 面包板**若干（尽量短）
- **支持数据传输的 USB-A 转 USB-C 数据线** × 1（注入完成后连接电脑与相机；建议使用 A-to-C 线，避免 C-to-C 线受 PD/CC 协商影响）

### 2. 电脑环境
- Python 3 + `pyserial`（`pip install pyserial`）
- Android Platform Tools（`fastboot` 命令在 `PATH` 中可用）
- Windows 驱动工具 [Zadig](https://zadig.akeo.ie/)（备用，若首次连接未自动加载 WinUSB 驱动）
- Linux / WSL 下的 `aarch64-linux-gnu-gcc` 与 `make`（用于自行编译 `a6700/`）
- PlatformIO 或 Arduino IDE（用于烧录 ESP32-S3 固件）

---

## 二、硬件接线与上电前自检

`GPIO4` 在固件中配置为**硬件 RMT 真开漏输出**（内部上下拉关闭），不会向相机 1.8V 逻辑倒灌 3.3V 电平。

| ESP32-S3 引脚 | 串联电阻 | USB-C 24P 测试板引脚 | 说明 |
| :--- | :--- | :--- | :--- |
| `5V`（VBUS） | 直连 | `VBUS` | 来自电脑 USB 的 5V |
| `5V`（VBUS） | `56 kΩ` | `A5`（CC1） | 标准 Type-C Rp 上拉 |
| `5V`（VBUS） | `56 kΩ` | `B5`（CC2） | 标准 Type-C Rp 上拉（独立电阻，勿与 A5 短接） |
| `GND` | 直连 | `GND` | 共地 |
| `GPIO4`（`MULTI_TX`） | `470 Ω` | `A 侧 D−`（A8 旁） | 硬件 RMT 开漏（勿接外部上拉） |

### 上电前万用表检查（不接相机）
1. 断电测通断：确认 `VBUS` 与 `GND` 无短路，`GPIO4` 未直接短接到 `5V` 或 `GND`。
2. 仅把 ESP32-S3 插到电脑（**不要插相机**），用万用表直流电压档测量 24P 测试板：
   - `VBUS` 对 `GND` ≈ `5V`
   - `A5`、`B5` 对 `GND` ≈ `5V`（各自独立经 56 kΩ 上拉）
   - `A 侧 D−` 对 `GND` 为浮空/低电平（非 5V）

---

## 三、烧录 ESP32-S3 固件与编译 Payload

### 1. 烧录 ESP32-S3
将 [`esp32/esp32_uart_boot.ino`](esp32/esp32_uart_boot.ino) 烧录到 ESP32-S3：
- **PlatformIO**：参考 [`esp32/README.md`](esp32/README.md) 中的 `platformio.ini` 配置（`ARDUINO_USB_MODE=1`、`ARDUINO_USB_CDC_ON_BOOT=1`、`f_cpu=240000000L`）。
- **Arduino IDE**：开发板选 **ESP32S3 Dev Module**，开启 **USB CDC On Boot: Enabled**，CPU 频率 **240 MHz**。
- 烧录完成后，在 Windows 设备管理器“端口（COM 和 LPT）”记下 ESP32-S3 的串口号（下文以 `COM16` 为例）。

### 2. 编译 A6700 Fastboot Payload
在 Linux / WSL 中进入 `fastboot/` 目录执行：

```bash
make -C a6700
# 输出：a6700/build/fastboot_a6700.bin（约 38 KB）
```

---

## 四、完整冷启动注入与进入 Fastboot 流程

> **核心顺序**：必须**先让 ESP32-S3 开启 4 kHz 载波 → 相机保持关机插上 24P → 再开相机电源**，否则 BootROM 不会进入串口冷启动接收窗口。

1. **相机准备**：装好有电的电池，确保相机处于**完全关机状态**，USB-C 口空置。
2. **电脑启动等待（ARMED）**：在 `fastboot/` 目录下运行（Windows PowerShell 示例，把 `COM16` 换成设备管理器里的实际端口）：
   ```powershell
   python esp32/push_payload.py --port COM16 --auto-arm --start-delay 0.5 --unlock 0x2CF25621 --payload a6700/build/fastboot_a6700.bin
   ```
   Linux / macOS 下将 `--port COM16` 改为实际设备路径（例如 `--port /dev/ttyACM0`）。常用参数说明：
   - `--port`：ESP32-S3 串口号（Windows 如 `COM16`，Linux 如 `/dev/ttyACM0`）
   - `--auto-arm`：开启 4 kHz 载波并自动检测相机开机拉高 D− 后触发下发
   - `--start-delay 0.5`：检测到触发后延迟 0.5 秒再发送首条记录
   - `--unlock 0x2CF25621`：A6700 BootROM 解锁词
   - `--payload`：待注入的裸机二进制文件路径
   - 可选链路自检（不下发 payload，仅发 3 条测试记录，预期相机 **1 短闪 `0x1001`**）：
     ```powershell
     python esp32/push_payload.py --port COM16 --auto-arm --self-test
     ```
   终端会打开 4 kHz 载波并停在 `ARMED` 状态，等待相机上电拉高 D−。
3. **关机插上 24P**：在相机**仍处于关机状态**时，将 24P 测试板稳稳插进相机 USB-C 口（注意保持接触稳定，此时终端应仍为 `ARMED`）。
4. **相机开机触发传输**：拨动相机电源开关到 **ON**。
   - 相机 BootROM 上电后拉高 D−，上位机立即检测到高电平并打印 `TRIGGERED`；
   - 自动等待 `--start-delay 0.5` 秒后开始下发全部记录（约 70+ 条记录，耗时约 11 秒），终端逐条显示 `ACK`。
5. **观察相机指示灯确认启动**：
   - 传完后指示灯进入 **1 Hz 规律慢闪**（亮 200 ms / 灭 800 ms）→ **Payload 启动成功**，DWC3 正在等待电脑连接。
   - 若出现规律错误闪灯（如 12 短 / 1 长 4 短），见下方排错表。
6. **拔 24P、换数据线连电脑**：
   - 看到 1 Hz 慢闪后，**拔掉整个 24P 测试板**（此时指示灯通常会切换为 **5 Hz 快闪**，表示 DWC3 已收到总线事件）。
   - 用普通的 **USB-A 转 USB-C 数据线**将相机直接连到电脑。
   - 枚举成功后，指示灯会**熄灭不闪**（仅在收发 fastboot 命令时短暂闪烁，空闲 200 ms 后熄灭）。
7. **电脑验证 Fastboot**：
   ```powershell
   fastboot devices
   ```
   正常会输出类似 `ILCE7M4-fastboot	fastboot`（当前仍沿用上游占位序列号）。
   - **如果 `fastboot devices` 为空**：打开 Windows 设备管理器，检查是否出现带黄色感叹号的 `Android` / `USB\VID_18D1&PID_4EE0`；用 **Zadig** 选中该设备并安装 **WinUSB** 驱动，然后重新执行 `fastboot devices`。

---

## 五、常用只读操作与退出方式

### 1. 查看支持的 OEM 命令与分区表
```powershell
fastboot oem help
fastboot oem partition
```

### 2. 只读备份加密分区（以 `/usr` 所在分区 `nflasha15` 为例）
Fastboot 会通过硬件 SPACC AES-XTS 边读边解密：
```powershell
fastboot oem partition dump nflasha15
fastboot get_staged nflasha15.img
```
（715 MB 的 `nflasha15` 实测约 57.5 秒，速率约 12.5 MB/s，导出的 `.img` 为明文 ext2 镜像，可用 `debugfs` / `e2fsck` 直接检查。）

### 3. 退出 Fastboot
直接拔掉 USB 数据线，拨回关机键或扣掉电池重新装回，相机即恢复正常启动。

---

## 六、指示灯状态与排错对照

### 1. Payload 运行期三态 LED
| 相机指示灯 | 含义 |
| :--- | :--- |
| **1 Hz 慢闪**（亮 200 ms / 灭 800 ms） | Payload 已运行，DWC3 尚未收到 USB 总线事件 |
| **5 Hz 快闪**（亮 100 ms / 灭 100 ms） | DWC3 已收到总线事件，尚未完成 `SET_CONFIGURATION` |
| **熄灭（通信时闪烁）** | USB 枚举完成，已进入 `fastboot` 命令循环 |
| **长亮 1.5 s + 2/3/4 短闪循环** | 阶段初始化失败（2=`dwc3_core_init`，3=`usb_gadget_init`，4=`dwc3_connect`） |

### 2. BootROM 冷启动错误闪灯码
格式：`X` 次长闪 = `(code >> 12) - 1`，`Y` 次短闪 = `code & 0xFFF`。

| 闪灯模式 | 错误码 | 含义 | 常见原因 |
| :--- | :--- | :--- | :--- |
| 1 短 | `0x1001` | 记录已接收但无 `SET_ENTRY` | 运行 `--self-test` 时的预期结果 |
| 12 短 | `0x100C` | 帧/位稳定性错误 | 接线接触不良、电阻值错误或信号干扰 |
| 13 短 | `0x100D` | 奇校验错误 | 同上，检查 470 Ω 与共地 |
| 1 长 + 3 短 | `0x2003` | CRC 校验失败 | 传输中途断触或干扰 |
| 1 长 + 4 短 | `0x2004` | 1.44 s 前导码/记录超时 | 开机时载波未就绪，或 `--start-delay` 偏大 |

### 3. 常见问题
- **插上 24P 还没开机就触发 `TRIGGERED`**：检查 `A 侧 D−` 是否接错脚或串到了 5V/3.3V，以及 ESP32-S3 是否烧录了最新版硬件 RMT 固件。
- **开机后一直停在 `ARMED` 不触发**：确认 24P 测试板插紧、`VBUS/A5/B5` 上拉 5V 正常、`GPIO4` 接的是 **A 侧 D−**（不是 B 侧或 D+）。
- **进入 Fastboot 后约 2 分钟相机自动重启**：已知现象（当前尚未适配 A6700 Darwin 看门狗喂狗），单次 dump 请在连上后尽快执行，或重启后重新注入。

---

## 七、A6700 适配要点与当前状态

相较上游 `ILCE-7M4-RE` `payloads/fastboot`，`a6700/` 仅改动了 4 个源文件：

1. `src/usb_phy.c`：配置单口 USB-C D+/D- 模拟开关 `GPIO17 bit 16 = 1`（`0xF102E000`），将 D+/D- 切至 DWC3 USB 2.0 PHY。
2. `src/led.c`：直接通过 MMIO 初始化 `GPIO18 bit 0`（`0xF102F004` / `0xF102F034`）。
3. `src/main.c`：跳过 A7M4 的 `darwin`/`cetus` 启动流程，延迟 `mmc_init()` 至 `oem partition`，增加阶段失败闪码（2/3/4）。
4. `src/usb.c`：增加 1 Hz / 5 Hz / 枚举完成三态 LED 指示。

### 验证状态
- [x] ESP32-S3 硬件 RMT 串口冷启动注入
- [x] USB 2.0 High-Speed 枚举与 `fastboot devices` / `oem help` / `oem partition`
- [x] SPACC 硬件 AES-XTS 只读解密（715 MB `nflasha15` 完整导出验证，~12.5 MB/s）
- [ ] Darwin 看门狗（WDT）喂狗（当前空闲约 2 分钟自动重启）
- [ ] USB 描述符从 `ILCE-7M4` 更新为 `ILCE-6700`
- [ ] 加密写回（`fastboot flash` sparse 镜像）实机验收

## 上游归属

裸机 Fastboot 核心驱动与 `uart_boot 1` 协议来自 [`DavidBuchanan314/ILCE-7M4-RE`](https://github.com/DavidBuchanan314/ILCE-7M4-RE)；ESP32-S3 硬件 RMT 移植与 ILCE-6700 适配由 Himpq 与 Pilot 贡献者维护。许可说明见 [`a6700/LICENSE`](a6700/LICENSE) 与仓库根目录 [`NOTICE.md`](../NOTICE.md)。
