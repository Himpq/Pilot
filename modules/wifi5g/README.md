# Pilot: 5 GHz Wi-Fi (`pilot_wifi5g.so`)

[中文](README.zh-CN.md) · English

Applicable body: **Sony ILCE-6700 (firmware 2.00)**

Status: **host-tested (139 checks green) · cross-compiled, `-Werror` clean, release verifier passing · verified on hardware (ILCE-6700 firmware 2.00)**
⚠️ **A no-op on mainland-China bodies**: hardware probing shows that firmware
does not lock 5 GHz out of the box — see "Hardware verification" below.

A regional a6700 is locked to 2.4 GHz Wi-Fi: the region table the radio stack
consults lists 2.4 GHz channels only, and the `Wi-Fi Frequency Band` menu entry
is hidden. This module unlocks both, with a reversible RAM-only patch of three
sites:

| # | Site | What changes |
|---|---|---|
| 1 | `libWlanResource.so` @ file `0x0758C`, 8 B of R-X | Forces the region lookup to table 03 (XR/77): 2.4 GHz ch 1..13 **plus** 5 GHz ch 36..140 and 149..165 |
| 2 | `libNetService.so` @ file `0x7B118`, 8 B of R-X | `isValidWifi5GHz()` becomes `mov w0, #1; ret` |
| 3 | `appFw.so` `.bss` `0x08D7EB00` / `0x08D7EB04`, two u32 | `wi_fi_frequency_band_dst = 1`, which makes `Network → Wi-Fi → Wi-Fi Frequency Band` appear without a reboot |

**After turning it on, toggle `Network → Wi-Fi → Wi-Fi Connect` OFF → ON once.**
The running Wi-Fi stack was built with the old answers; the toggle rebuilds it.
Without that step you will not see 5 GHz networks even though the patch is live.

## Safety

- **RAM only, and battery-pull safe.** Nothing is written to flash — not
  `/usr/lib/`, not `/cp/`, not WBI, not `/setting/`. The two library mappings
  are re-created from disk on the next boot and the `.bss` words are
  re-initialised by the firmware, so pulling the battery leaves the body stock
  with no residue. This is the opposite of `cine_ei`.
- **Ships disabled.** With no `config.txt`, or the toggle `Off`, nothing is
  written and no page is ever made writable.
- **All-or-nothing with full rollback.** Every site is verified before the first
  write. A failure at any step rolls the earlier writes back in reverse order.
  The `.bss` pair is undone **word by word** — a failure on the second word must
  not leave a torn `1/0` pair behind, because the probe's "both words must
  agree" guard would then refuse to touch the body ever again.
- **Refuses a body it does not recognise.** The two libraries on disk must match
  the exact SHA-256 the offsets were derived from. A size mismatch (different
  firmware build) and a hash mismatch (same-sized but different image) are
  reported separately in the log, because they mean different things.
- **Refuses foreign bytes.** If a site holds neither the stock nor the patched
  pattern, something else wrote there and the module will not guess.

## The `.bss` stock value is not a constant

Site 3's stock value is whatever the body holds at boot — `0` on a 2.4 GHz-locked
body. The module records it the first time it probes a body whose code sites are
stock, and writes it back on revert.

If the first thing the module ever sees is an already-patched body, the original
value is unknowable: reading it now would record our own `1` as "stock", and
revert would then leave the menu entry visible forever. In that case the band is
left alone and the log says `band=left_alone`. Harmless — the next boot
re-initialises it from the firmware's own region setting.

## Requirements

`pilot_menu_ui.so` (menu entry). List it **before** `pilot_wifi5g.so`:

```json
{
  "modules": {
    "pilot_menu_ui.so": true,
    "pilot_wifi5g.so": false
  }
}
```

## Layout

| File | Role |
|---|---|
| `pilot_wifi5g_common.c/.h` | `/proc/self/maps` parser that keeps the **file offset and path**, plus SHA-256. No SDK dependency; links into the host test. |
| `pilot_wifi5g_tool.c/.h` | Patch engine: resolve, guard, write, verify, roll back. Reaches the camera only through the `PilotWifi5gHal` seam. |
| `pilot_wifi5g_hal.c` | The five real camera operations (libc + `mprotect`). |
| `pilot_wifi5g_main.c` | Module entry, MenuUI registration, config, worker thread. |
| `pilot_wifi5g_offsets.h` | The three sites, their stock/patched bytes and the two SHA-256 constants. |
| `localization.h` | EN/ZH strings. `toast_*` stays ASCII in **both** languages — the banner font has no CJK glyphs. |
| `tests/test_wifi5g.c` | Host unit test; links the real engine and common code. |

### Why the maps parser is not the SDK's

`pilot_ap_load_maps()` deliberately drops the file-offset column and the mapped
path, because every offset it serves is a link-time VA relative to a load base.
This module's two code sites are **file offsets** inside two libraries the SDK
does not even name, so the translation has to happen here. Site 3 is different
again: those are link-time VAs, because appFw's LOAD #2 carries a file delta.

## Build

```bash
bash build.sh                 # native cross toolchain
bash ../../toolchain/build_module.sh wifi5g pilot_wifi5g.so \
     pilot_wifi5g_common.c pilot_wifi5g_tool.c \
     pilot_wifi5g_hal.c pilot_wifi5g_main.c      # zig cc wrapper
```

Host test (no camera needed):

```bash
cc -std=c11 -O1 -Wall -Wextra -UNDEBUG -I patch -I sdk -I modules/wifi5g \
   modules/wifi5g/tests/test_wifi5g.c -o test_wifi5g && ./test_wifi5g
# 139 passed, 0 failed
```

`-UNDEBUG` is mandatory: without it `assert()` is compiled away and the test
passes while checking nothing.

## Hardware verification

Run on an ILCE-6700 (firmware 2.00, **mainland-China unit**). The patch path
itself is **fully functional**: `WIFI5G_APPLY` / `WIFI5G_REVERT` /
`WIFI5G_PM_REAPPLY` all `ok=1`, it re-arms with zero writes after a suspend
(`wrote=000`), and reverting restores the stock bytes exactly.

```
WIFI5G_PROBE trigger=boot state=stock why=none detail=wlan=stock nets=stock band=1/1 band_stock=known
WIFI5G_APPLY trigger=menu ok=1 why=none detail=wrote=110 band=ok state=applied
WIFI5G_PM_REAPPLY ok=1 why=none detail=wrote=000 band=ok state=applied
WIFI5G_REVERT trigger=menu ok=1 why=none detail=wrote=110 band=ok state=stock
```

### Key finding: the CN firmware does not lock 5 GHz

`WIFI5G_PROBE` reports **`band=1/1`** — both `.bss` band words already hold 1
(= 5 GHz) at boot, *before* any patch is applied. By design a 2.4 GHz-locked
body would report 0 in both. Confirmed on hardware: **this body ships with
5 GHz available, so there is no lock for this module to remove.**

Corroborated by the user: 5 GHz remains selectable in the menu with the module
switched off, and 5 GHz networks were visible on a plain Wi-Fi connect with
the module not installed at all.

### Conclusion

- **The patch works correctly** and is safe to use on a genuinely
  2.4 GHz-locked regional body.
- **It is a no-op on a mainland-China a6700**: there is no lock to remove.
  It is kept for users in other regions and for the upstream PR; users who
  do not need it should leave `enabled=0`.
- All three sites are pure RAM, reversible and battery-pull safe, so leaving
  it enabled costs nothing either.

## Known limits

- The offsets and the two SHA-256 constants are specific to firmware 2.00. A
  different firmware will fail the disk-image guard and the module will report
  itself unavailable rather than patching a guessed address.
- 5 GHz range and throughput still depend on the body's antenna and the local
  regulatory environment; this module removes the software lock, nothing more.
