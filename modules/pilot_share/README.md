# Pilot Share (`pilot_share.so`)

面向 Sony ILCE-6700（FW 2.00）的相机直传手机模块，基于 **互传联盟（Mutual Transfer Alliance / CatShare）** 协议，在回放界面即可将当前照片通过 **BLE 发现 + 5 GHz Wi-Fi Direct P2P** 直传至支持互传联盟的手机（小米 / OPPO / vivo / 一加 / realme / 荣耀 / 联想等，或安装 [CatShare](https://github.com/kmod-midori/CatShare) 的任意 Android 设备）。

![Pilot Share Preview](assets/pilot_share.jpg)

## 核心特性

- **原生互传体验**：手机端无需安装索尼官方 App，直接打开系统互传开关即可被发现并弹窗接收。
- **SigmaUI 回放工具集成**：基于 `sigma_playback_v1`（`libObj.so` 全局 `"DDD"` 图层）渲染，不干扰原厂回放与触屏操作。
- **高速 5 GHz P2P 直传**：启用 5 GHz `HT40 / VHT`、Broadcom `mchan` 时分优化、AES-128-GCM 与双缓冲流式 ZIP 打包，实测 16 MB 原图传输约 **1.2–2.5 秒（6.6–13.1 MB/s）**。
- **离线可用**：支持在已连 STA 路由器或无外网的户外纯离网环境（默认回退 5745 MHz / ch 149）下直接发起传输。

## 依赖与加载顺序

依赖 `pilot_sigma_ui.so`（需包含回放工具宿主 `sigma_playback_v1`）、`pilot_menu_ui.so` 与 `pilot_canvas.so`。

在 SD 卡 `/pilot/modules.json` 中确保加载顺序：

```json
{
  "modules": {
    "pilot_menu_ui.so": true,
    "pilot_canvas.so": true,
    "pilot_sigma_ui.so": true,
    "pilot_share.so": true
  }
}
```

## 使用方法

1. 在手机上打开系统**互传**（如小米互传 / OPPO 互传 / vivo 互传，或 CatShare 接收开关）。
2. 在相机回放界面选中任意照片，**长按录制键旁的 C2 键（约 350 ms）** 呼出 SigmaUI 回放工具菜单。
3. 进入 **Pilot Share**，等待自动扫描出附近设备；使用上下键、拨轮或触屏选中目标设备，按**中心键**发起发送。
4. 手机弹出接收提示后点击接收即可；传输在后台继续，完成后可按中心键直接返回照片。

## 构建

```sh
bash modules/pilot_share/build.sh build/pilot_share.so
```

## 其他机身移植要点（如 A7C II）

协议栈（`catshare/*`）、BLE 扫描（`sdk/hardware/pilot_bluetooth.h`）、5 GHz P2P（`sdk/hardware/pilot_wifi_d*.h`）和全局 `"DDD"` 浮层（`sdk/pilot_ux_layer.h`）均为机身无关设计；移植到其他 BIONZ XR 机型时主要只需适配以下 4 处：

1. **`appFw.so` 状态偏移**（`sdk/targets/<model>.json`）：补充 `sysmode_off`、`pb_cur_uid_off`、`pb_play_uid_off`（用于判断回放态与读取当前照片 `unique_id`）。
2. **`bsa_server` GATT Trampoline 地址**（`sdk/hardware/pilot_bt_gatt.h`）：适配对应机型的 `bsa_sv_ble_cl_cback` 读截断与 `BTA_GATTC_WriteCharValue` 长写/MTU 地址，以支持 MTU=512 与 600B 长写。
3. **Broadcom 国家码**：默认 `XR` 国家码下 5 GHz P2P GO 可能出现 `wpa_state=COMPLETED` 但底层 `wl bss=down` 的假成功，需在 STA 关联前通过 `pilot_wifi_set_regdom("CN")`（含 `/usr/bin/wl -i wlan0 country CN`）设置正确国家码。
4. **SigmaUI 回放开关**：在 `modules/sigma_ui/sigma_playback.c` 中放开对应机型的启用条件并配置回放长按触发键。

## 致谢

互传联盟（Mutual Transfer Alliance）BLE 发现、ECDH/HKDF/AES-GCM 密钥协商与 HTTPS/WebSocket 传输协议实现参考了开源项目 [CatShare](https://github.com/kmod-midori/CatShare)（by [kmod-midori](https://github.com/kmod-midori)）。
