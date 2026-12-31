# Pilot Manager (GUI)

Desktop companion tool for [Pilot](../README.md) on Windows 10 / 11 (x64), built with Tauri v2, React, Rust, and an embedded Python 3.13 runtime.

<table>
  <tr>
    <td width="50%"><img width="100%" alt="Module Community" src="assets/market.png" /></td>
    <td width="50%"><img width="100%" alt="Local Modules" src="assets/local_modules.jpg" /></td>
  </tr>
</table>

## Features

- **Devices & SD Card**: Fast USB Sony camera (`VID_054C`) detection, removable SD card management, and built-in `054C:0336` WinUSB driver check & one-click installation via `libwdi` (no separate Zadig download required).
- **Module Manager**: Enable/disable modules in `pilot/modules.json`, drag-and-drop `.so` files to install automatically, back up configuration, and inspect main/module logs.
- **Module Community**: Fetches official (`modules/modules.json`) and community (`community.json`) indexes, compares local SD card `.so` SHA-256 digests against latest releases, and supports one-click download + SHA-256 verification + install to SD card.
- **AP Patch & CP UIPC v4**: Wraps the official Pilot flashing toolchain (`tools/pilot.py`) with read-only verification (`prepare-ap` / `cp-check`) required before flashing, plus maintenance tools (`writer-check`, `update-pilot`, `restore`, `clean`).
- **Announcements**: Global announcements (`gui/announcement.json` on `main`) pop up at startup and remain browsable on the Announcements page; see below.
- **Bilingual UI**: Switch between `简体中文` and `English` in **Settings**.

## Portable Release (Windows 10 / 11 x64)

Download `PilotManager-win64.zip` from [Releases](https://github.com/Himpq/Pilot/releases), extract, and run `pilot-gui.exe`.

- No local Python installation required (bundles official Python 3.13 Embeddable + `pyusb`, `pycryptodomex`, `libusb-package`).
- Does **not** bundle any Sony firmware files; all verification and pre-write backups are read directly from your own camera over USB.

## Windows USB setup for AP Verify

AP Verify requires the camera to switch from its normal MSC identity (A6700
054C:0E76) to Sony service mode (054C:0336). USBSTOR permits SD-card access,
but does not provide the initial raw USB handshake. Installing the Manager
WinUSB package for 0336 alone does not prepare 0E76. We verified that libusbK
on 0E76 opens successfully on an A6700. See the
[upstream PMCA-RE service-mode instructions](https://github.com/ma1co/Sony-PMCA-RE#service-mode).
Any normal-mode driver change must be a deliberate user action; restore
USBSTOR afterwards for normal USB storage access. Linux/macOS avoids having
to change Windows bindings.

Both current device bindings and the staged 0336 driver package are shown
separately. A staged package does not guarantee an active connection.

## Announcements

At startup the app fetches [`announcement.json`](announcement.json) from the `main` branch
(`https://raw.githubusercontent.com/Himpq/Pilot/main/gui/announcement.json`). The file is a
JSON array, **newest entry first**. Entries with `enabled: true` pop up one after another at
startup (in file order) until the user acknowledges them; every entry with a non-empty body is
also listed on the **Announcements** page in the left navigation, where pending pop-ups are
counted on the nav item. Each entry looks like this:

```jsonc
{
  "id": "2027-01-15-example",       // unique; "don't show again" is stored per id
  "date": "2027-01-15",             // shown on the Announcements page
  "enabled": true,                  // true = pop up at startup; false = list only (archived)
  "severity": "warning",            // info | warning | critical (border colour + tag)
  "dismissible": true,              // true = "don't show again" button; false = pops up on every launch
  "title":  { "zh-CN": "…", "en": "…", "de": "…" },
  "body":   { "zh-CN": "…", "en": "…", "de": "…" },  // Markdown; images must be http(s) URLs
  "url": "https://github.com/Himpq/Pilot/releases",  // optional "View Details" button
  "linkLabel": { "zh-CN": "查看详情", "en": "View Details", "de": "Details ansehen" }
}
```

- Language keys are `zh-CN` / `en` / `de`, matching the UI language ids (`zh` is accepted as a legacy alias of `zh-CN`).
- An entry whose `body` is empty in every language is treated as a draft and hidden everywhere, so the shipped template stays invisible until filled in.
- To publish, add the entry at the top of the array with `enabled: true` and push to `main` (raw.githubusercontent.com caches for about 5 minutes). To archive it later, set `enabled: false`; it stays on the Announcements page.
- Users who press the dismiss button never see that `id` pop up again, so give the entry a **new** `id` if it has to be re-announced.

## Build from Source

Requirements: Node.js 18+, Rust (MSVC toolchain), Python 3.13 (for portable packaging).

```powershell
cd gui
npm install
npm run tauri build

# Optional: build self-contained portable zip (dist-portable/PilotManager-win64.zip)
powershell -ExecutionPolicy Bypass -File .\package-portable.ps1
```
