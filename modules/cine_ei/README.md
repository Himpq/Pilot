# Pilot: Cine EI / Cine EI Quick (`pilot_cine_ei.so`)

English · [中文](README.zh-CN.md)

Applicable body: **Sony ILCE-6700 (FW 2.00)**

Status: **host-tested (91 checks green) · on-device: boot apply, menu toggle, exact revert and the mode 2/3 fallback trigger all confirmed on hardware**

Unlocks the FX30 **Cine EI** and **Cine EI Quick** shooting modes on the
a6700, together with the **Base ISO / Exposure Index** menu group they need.
The a6700 firmware already implements the whole feature set; it is marked
"unsupported on this body", which hides the menu entries and keeps the EI
values out of range.

> **This module is not battery-pull safe, unlike `flex_exposure`.** Read
> [Before you disable this](#before-you-disable-this) before turning it off.

## Safety

- **Runtime RAM patching only**: the in-memory `appFw.so` image is modified
  after boot. `/usr/lib/appFw.so`, `/cp/cpapp-b.bin`, WBI and `/setting/` are
  never written by this module.
- **But the feature itself writes flash.** Once you select Cine EI in the
  camera menu, the stock `set_log_shooting()` setter persists Log mode `2`
  (Cine EI Quick) or `3` (Cine EI) to flash, and it survives power loss. That
  is the camera's own behaviour, not something this module can undo — which is
  exactly why the [fallback](#automatic-fallback) below exists.
- **Nine executable code sites are rewritten**, not just data bytes. Each is
  4-byte aligned and inside a single page, and each is written last — after
  all data layers are in place — so there is no window where patched code
  assumes an unlocked menu that does not exist yet.
- **All-or-nothing with full rollback.** Every site is verified byte-for-byte
  before the first write. If any guard fails, or any write fails mid-way, the
  whole patch is rolled back in reverse order and the body is left stock.
- **Ships disabled, and stays inert on a stock body.** With no `config.txt`, or
  with the toggle `Off`, nothing is written — unless the body is *already* in
  Cine EI, which the fallback detects by reading it (see below).

## Automatic fallback

The stock setter persists Log mode `2`/`3` to flash, so a body can be left
sitting in Cine EI with the EI panel locked, the Layer 3 Base ISO anchor stale
and the menu entry gone. A user who forgot to switch Log Shooting back before
pulling the battery lands exactly there — and previously the only recovery was
reinstalling the module and remembering why.

So the module reads what the body actually holds instead of trusting the toggle:

| Persisted Log mode | Action |
|---|---|
| `0` Off, `1` Flexible ISO | nothing — zero writes, zero `mprotect` calls |
| `2` Cine EI Quick, `3` Cine EI | the patch is applied automatically |

The selection lives at `persist_unit + 0x00` (`0x08D36D5C`), identified on
hardware by diffing two dumps of the same body (Off → `0`, Flexible ISO → `1`);
the neighbouring words move with it while the `+0x0B` / `+0x0C` availability
bytes stay put. The read is checked at boot and again on every PM resume,
because the power switch only suspends: the AP process survives, so the module
is not re-initialised and a boot-time check alone would never see a menu change.

Three properties worth knowing:

1. **It does not depend on the user's memory or on the SD card.** A lost card,
   a swapped card or a toggle the user switched off manually all recover the
   same way, because the decision comes from the body rather than from
   `config.txt`.
2. **It never rewrites `config.txt`.** The toggle stays the user's; the
   fallback only keeps the body consistent with a choice already made in the
   camera menu.
3. **It refuses to revoke a patch the body still needs.** Turning the toggle
   off while the body is in Cine EI logs
   `skip=BODY_STILL_IN_CINE_EI` and keeps the patch: reverting would leave a
   locked EI panel and a stale anchor, which is worse than the state being
   undone. The toggle rolls back to match and the menu description says
   `Auto: body was left in Cine EI` rather than claiming the user turned it on.
   `config.txt` is written only after the RAM side actually changed, so the
   file never claims a state the body is not in — switch `Log Shooting` back to
   `Off` and the toggle then turns the patch off for real.

The one case no RAM module can cover is a body left in Cine EI *without this
module ever being loaded again*. That body shows a locked EI panel reading `—`
but does **not** black out, because the stock Base ISO default is `Auto`
rather than HIGH 2500; switching `Log Shooting` back to `Off` clears it.

## Before you disable this

Switch `Log Shooting` back to `Off` or `Flexible ISO` first. With the fallback
above, forgetting is no longer dangerous — but it is still the clean way to
put the body back to stock, because the persisted Log mode is the camera's own
state, not the module's.

## What is patched

The unlock has three layers. **All three must be complete** — a partial patch
has its own failure symptom, listed below.

| Layer | Group | Count | Location | Action |
|---|---|---|---|---|
| 1 | Menu permission / availability bytes | 58 | RW- data segment | single-byte `0x00 → 0x01`, each guarded by its own expected pre-image |
| 1 | `.rodata` model-availability initializers | 14 | R-X data | single-byte `0x00 → 0x01` |
| 1 | Code sites | 9 | R-X code, 4-byte aligned, single page | 8 × 4-byte + 1 × 20-byte; `mprotect` RWX → compare-and-swap → icache flush → restore RX |
| 2 | PID support bits | 5 + 2 | maps at `0x138BD888` / `0x138BD930` | PIDs `0x506`–`0x50A` set to 1; PID `0x467` values `2` and `3` set in the nested map |
| 2 | Prohibition counters | 114 pairs (58 active) | `.bss` | counter decremented by 1, flag cleared only at zero; 56 inactive pairs are left alone so the ISO dial stays inside FX30 bounds |
| 3 | HIGH Base ISO anchor | 3 | `0x08D915E8` / `EC` / `F0` | `26 → 19` (ISO 2500) |
| 3 | Compiled defaults | 6 | map at `0x138BDA18` | per-PID default rewritten to an FX30-valid value |
| 3 | Shadow defaults | 5 | `*(0x138BD9A0) + 0x14A04…0x14A8C` | value clamped into its FX30 range |
| 3 | Mode profiles | 13 + 3 | `0x138C0948 + k*0x1D44 + 0x590` | same clamp, so a Stills→Movie or M→S switch cannot reload `0x506 = 2` |
| 3 | EI / Latitude records | 8 × 2 | `.bss` `0x08D37994` … `0x08D9178C` | two `u32` copies each, clamped |

Layer 3 also **verifies** two boot-time slots (`0x051BFF40` must still point at
`0x04585258`, `0x051BFF68` must be 0) and deliberately **never writes them**.
Injecting boot-time FX30 exclusion rules mid-boot without their boot-time `+1`
counter increments underflows `exclusion_manager.cpp:1599`. Upstream matches
FireHydrant in verifying only.

### Layer symptoms if something is missing

| Missing layer | What you see |
|---|---|
| Layer 1 (menu permission) | Cine EI is not offered in `Log Shooting` at all |
| Layer 2 (support bits / counters) | The entry appears, but the EI value reads `—` and cannot be changed |
| Layer 3 (defaults / Base ISO anchor) | Selecting **HIGH Base ISO 2500** gives a **black screen** |

## Installation

1. Copy `pilot_cine_ei.so` to `/pilot/` on the SD card.
2. Register it in `/pilot/modules.json` (see `modules.example.json`).

### Recommended load order

`pilot_menu_ui.so` **must** be listed before `pilot_cine_ei.so`, because this
module registers its menu through MenuUI. Place it **last** in the manifest:
every other module has finished loading by then, so a problem in this one
cannot affect them.

> A module that fails to `dlopen` or init makes Pilot clear
> `optional_features_enabled` and **stop loading the remaining manifest
> entries**. That is why this module goes last.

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

`modules.example.json` ships with `"pilot_cine_ei.so": false` on purpose.

## How to turn it on

Bring up the **SigmaUI** overlay with the shortcut you configured — by default
**hold Fn** (SigmaUI also offers hold MENU, tap C1, hold C3, tap Fn and hold
AF-ON, set under its own `呼出方式` / `Trigger` option). The overlay is only
available in photo and movie mode.

**Left column**: the list of loaded Pilot modules. **Right column**: that
module's options and submenus. SigmaUI remembers the last module you opened.
Select this module and set **Cine EI / Cine EI Quick** to `On`. The status line
under the title shows the module description in real time.

`MENU → Setup → Operation Customize → Pilot` only reports which modules loaded;
it is not where the options live.

The toggle state is persisted to `config.txt` and re-applied automatically on
every boot. No other option is exposed; state diagnostics go to the Pilot log
(`CINE_APPLY` / `CINE_REVERT` / `CINE_FALLBACK` / `CINE_MENU_READY`).

> **The banner text is ASCII-only in both languages.** The MenuUI banner renders
> with Sony's native recording-time font (RID `0x0207A018`), which carries
> digits and Latin only, so a CJK character there draws as a tofu box. The
> description shown inside the SigmaUI overlay uses SigmaUI's own pre-rasterised
> YaHei glyphs and is translated normally.

## Where the camera menu is

After enabling the toggle, in **movie mode**:

`MENU → Shooting → Image Quality/Rec → Log Shooting`

should now offer **Cine EI** and **Cine EI Quick** next to `Off` and
`Flexible ISO`. With one of them selected, the Base ISO and Exposure Index
entries become active.

## How to verify

1. Boot the camera. The Pilot load banner should read `N/N` including this
   module, with no error.
2. Bring up the SigmaUI overlay with your configured shortcut (by default
   **hold Fn**) and find the Cine EI entry in the module list. It should be
   present and `Off`. `MENU → Setup → Operation Customize → Pilot` only lists
   which modules loaded — it is not where the option lives.
3. Turn it `On`. A banner confirms `Cine EI: ON`.
4. Switch to movie mode, open `Log Shooting`, and confirm **Cine EI** and
   **Cine EI Quick** are selectable. → Layer 1 is good.
5. Select **Cine EI** and confirm the EI value is a number, not `—`, and that
   it can be changed. → Layer 2 is good.
6. Set Base ISO to **HIGH (ISO 2500)** and confirm the image is **not** black.
   → Layer 3 is good. **If it is black, switch Base ISO back to LOW
   immediately and disable the module.**
7. Optional: put the camera to sleep and wake it. The module re-applies
   idempotently on resume (`CINE_PM_REAPPLY ok=1` in the log).

On a stock body that has never used Cine EI, the log should show
`CINE_FALLBACK trigger=boot mode=0 action=none` and **no** `CINE_APPLY` /
`CINE_REVERT` lines at all — that is the fallback confirming it stays inert.

To switch everything off again: set `Log Shooting` back to `Off` or
`Flexible ISO` **first**, then turn the toggle off. Every patched byte is
restored exactly. If the body is still in Cine EI when you switch the toggle
off, the module keeps the patch on and logs `skip=BODY_STILL_IN_CINE_EI`.

## State machine

| State | Meaning |
|---|---|
| `ORIGINAL` | every site holds its stock value |
| `APPLIED` | unlocked by this module |
| `PREPATCHED` | target bytes were already changed elsewhere (not claimed, never rolled back) |
| `CONFLICT` | a guard failed or only part of the state is patched; nothing is written |
| `UNAVAIL` | appFw is not mapped, or the support maps are not initialised yet |

## Five things worth knowing

1. **The engine must be ready first.** The patch waits for `engine_manager` to
   finish initialising the support maps; until then they are empty and the
   menu stays hidden. The module waits about 15 seconds and otherwise skips,
   logging `CINE_APPLY trigger=boot skip=ENGINE_NOT_READY_TIMEOUT`.
2. **It re-applies after WBI suspend/resume.** A PM hub resume listener
   re-applies idempotently when the body wakes up, and re-checks the fallback
   at the same time.
3. **Code patches are written last, and rolled back first.** Data first, code
   last on apply; code first, data last on rollback. This keeps patched code
   from ever running against an unlocked-but-unprepared menu.
4. **Do not combine with a permanent (flash) variant.** If the same patch is
   already burned into flash, the state is detected as `PREPATCHED` and this
   module neither writes nor rolls back.
5. **The power switch only suspends.** The AP process survives, so the module
   is not re-initialised and a boot-time check alone would never notice a menu
   change — which is why both the re-apply and the fallback run on resume too.

## Build

```sh
bash modules/cine_ei/build.sh
```

The artifact is `build/pilot_cine_ei.so`. Set `AARCH64_CC` and
`PILOT_A6700_SYSROOT` to point at a cross compiler and a camera rootfs.

## Host unit test

The patch logic (offset tables, guards, writes, rollback, idempotency) runs on
the host, no camera required:

```sh
cc -std=c11 -Wall -Wextra -UNDEBUG -DCINE_EI_HOST_TEST \
   -I patch -I sdk -I modules/cine_ei \
   modules/cine_ei/tests/test_cine_ei.c -o /tmp/test_cine -pthread
/tmp/test_cine
```

Eighteen assertion groups, 91 checks, cover offset-table shape, stock
detection, apply, Layer 3 verification-without-write, idempotency, exact
revert, foreign-byte refusal, bad descriptor slot refusal, counter underflow
rollback, out-of-range counter refusal, `mprotect` failure rollback, the
guarantee that neighbouring bytes are never overwritten, `PREPATCHED`
detection, refusal to revert a patch this module does not own, the guarantee
that the 56 inactive pairs are left untouched, Log mode read-back for all four
documented values (plus refusal of out-of-contract ones), the safety case for
the fallback — that reading a mode of `0` or `1` issues **zero** `mprotect` calls
and **zero** icache flushes — and the source-level invariant that `config.txt` is
never written ahead of the RAM state.

> `-UNDEBUG` is required. Without it `assert` is compiled out and the test
> proves nothing.

## Offsets and attribution

The ILCE-6700 FW 2.00 offsets and unlock model come from the following GPL-3.0
projects; this module reuses them under GPL-3.0-only and keeps attribution:

- [xyzhangxin/sony-a6700-powerful](https://github.com/xyzhangxin/sony-a6700-powerful) — upstream `a6700-2.00.json`, the original offset source
- [Mehanna98/Project-Wildcard-a6700](https://github.com/Mehanna98/Project-Wildcard-a6700)
- [Mehanna98/sony-a6700-open-gate](https://github.com/Mehanna98/sony-a6700-open-gate)

`pilot_cine_ei_offsets.h` is auto-generated and round-trip verified against the
upstream spec (0 mismatches). Every offset was additionally checked offline
against the stock `appFw.so` (sha256 `e65fd595…b0ef3`): all 81 byte sites hold
their expected pre-image, all 114 descriptor slots hold the address of their
flag, all 9 code sites sit in an R-X page, are 4-byte aligned and fit inside a
single page, and no address overlaps the `flex_exposure` sites.
