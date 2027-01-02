<p align="center">
  <img src="docs/assets/pilot-hero-flight.jpg" alt="Pilot" width="100%" />
</p>

<p align="center">
  <a href="LICENSE"><img src="https://img.shields.io/badge/GPLv3-52788A?label=license&labelColor=26292b&style=flat" alt="License: GPL v3" /></a>
  &nbsp;
  <a href="docs/USAGE.md"><img src="https://img.shields.io/badge/BIONZ_XR-986D50?label=platform&labelColor=26292b&style=flat" alt="Platform: BIONZ XR" /></a>
  &nbsp;
  <a href="https://github.com/Himpq/Pilot/releases"><img src="https://img.shields.io/github/downloads/Himpq/Pilot/total?label=downloads&labelColor=26292b&color=527E70&style=flat" alt="Downloads" /></a>
  &nbsp;
  <a href="https://github.com/Himpq/Pilot/stargazers"><img src="https://img.shields.io/github/stars/Himpq/Pilot?label=stars&labelColor=26292b&color=94835B&style=flat" alt="GitHub stars" /></a>
</p>

<p align="center">
  <strong>A modular extension framework for Sony cameras.</strong>
</p>

<p align="center">
  Pilot supports runtime access to AP / CP memory, writing to code regions, and loading feature modules from the SD card.
</p>

<p align="center">
  <strong><a href="docs/USAGE.md">Usage</a> · <a href="docs/DEVELOPMENT.md">Development</a> · <a href="docs/PORTING.md">Porting</a> · <a href="NOTICE.md">Research Credits</a></strong>
  &nbsp; | &nbsp;
  English · <a href="README.zh-CN.md">中文</a>
</p>

---

## Features

<table>
  <tr>
    <td colspan="2">
      <img src="docs/assets/pilot-features-osd.jpg" alt="Pilot OSD feature showcase" width="100%" />
    </td>
  </tr>
  <tr>
    <td width="50%">
      <strong>Video</strong><br />
      <sub><a href="modules/video_modes/">OpenGate &amp; 6K recording</a> · <a href="modules/shutter_angle/">Shutter angle</a></sub>
    </td>
    <td width="50%">
      <strong>Monitoring</strong><br />
      <sub><a href="modules/desqueeze/">De-squeeze</a> · <a href="modules/pilot_canvas/">Live waveform</a> · <a href="modules/handheld_assist/">IBIS assist</a></sub>
    </td>
  </tr>
  <tr>
    <td width="50%">
      <strong>Photo &amp; Utils</strong><br />
      <sub><a href="modules/comp_photo/">Comp Photo</a> · <a href="modules/auto_recog/">Auto Subject Recognition</a> · <a href="https://github.com/zhuorantiancheng/a6700-precapture">Pre-Capture (Community)</a> · <a href="modules/pplut_still/">Still PPLUT</a> · <a href="modules/utils/">FL2/FL3 &amp; SD bypass</a> · <a href="filters/">Filters</a></sub>
    </td>
    <td width="50%">
      <strong>System</strong><br />
      <sub><a href="modules/menu_ui/">MenuUI</a> · <a href="modules/sigma_ui/">SigmaUI</a> · <a href="modules/sdb/">Wireless debug</a></sub>
    </td>
  </tr>
</table>

<p align="center">
  <a href="modules/README.md">All modules</a> · <a href="community.json">Community modules</a> · <a href="https://github.com/Himpq/Pilot/releases">Downloads</a>
</p>

## Discussion
Feel free to open an issue to report bugs, suggest new ideas, or share your success stories. See [docs/CONTRIBUTING.md](docs/CONTRIBUTING.md) for PRs and adding your plugin to [community.json](community.json).

## Develop

<table>
  <tr>
    <td width="50%">
      <strong>AP / CP Runtime &amp; Memory</strong><br />
      <sub><a href="sdk/pilot_ap_hook.h">AP/CP runtime memory patching</a> · <a href="sdk/pilot_cpmem_alloc.h">CP alloc</a> · <a href="sdk/pilot_pm_hook.h">Wake recovery</a></sub>
    </td>
    <td width="50%">
      <strong>Camera Pipeline &amp; Hardware</strong><br />
      <sub><a href="sdk/pilot_general_hook.h">Still capture hooks</a> · <a href="sdk/pilot_adam_hub.h">Adam NPU</a> · <a href="sdk/hardware/">Wi-Fi / P2P / BLE</a> · <a href="sdk/pilot_media_db.h">Media DB</a></sub>
    </td>
  </tr>
  <tr>
    <td width="50%">
      <strong>UI &amp; Modules</strong><br />
      <sub><a href="modules/menu_ui/">MenuUI</a> · <a href="sdk/pilot_sigma_ui.h">SigmaUI</a> · <a href="sdk/pilot_ux_layer.h">UX overlay</a> · <a href="sdk/pilot_sdk.h">Config &amp; manifest loading</a></sub>
    </td>
    <td width="50%">
      <strong>Wireless Debugging &amp; Safety</strong><br />
      <sub><a href="modules/sdb/">SDB wireless debug (Wi-Fi shell, file push/pull, logs &amp; AP/CP mem)</a> · RAM-only · SD-card crash-safe</sub>
    </td>
  </tr>
</table>

<p align="center">
  <a href="sdk/README.md">SDK Overview</a> · <a href="docs/DEVELOPMENT.md">Development Guide</a> · <a href="docs/PORTING.md">Porting Guide</a> · <a href="modules/sdb/">SDB</a>
</p>

## Camera Porting Status

| Camera | FW | AP / CP | SDK Target | Modules |
|---|---|---|---|---|
| **α6700** | 2.00 | Verified | Ready | All official modules |
| **α7C II** | 2.01 | Merged | Pending | Debugging the ported module |
| **FX30** | 6.01 | Merged | Pending | `menu_ui` ported |

We welcome all potential porting targets, as well as experienced enthusiasts, to join us in the process of porting modules to these devices.

See [docs/PORTING.md](docs/PORTING.md) and [models.json](models.json) for target configs and porting details.

## Sponsors

Thank you to our supporters — see [SPONSORS.md](SPONSORS.md).
