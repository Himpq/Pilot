# 2K OpenGate container height

2K OpenGate records a genuine `1920×1280` stream, but the MP4 container
used to say `1920×1080`. This change moves one already-known `libmpr.so`
instruction patch from the optional 320M patch into the plain 2K OpenGate
path, so the camera writes the correct container in the first place.

Verified on an ILCE-6700 for XAVC S HD at 23.976p, 29.97p, and 59.94p, with
normal HD unchanged after switching OpenGate off. Playback on the camera
behaves exactly as 4K OpenGate always has; see
[In-camera playback](#in-camera-playback). S-I HD, PAL, and 320M itself were
not tested.

[`tools/fix_opengate_container.py`](../../tools/fix_opengate_container.py)
(PR #56) still handles clips that already exist.

## The bug

The SPS and the encoded picture are really 3:2, so mpv-based players such as
IINA show the clip correctly. Sony's writer, though, stamped `1920×1080` into
both `tkhd` and `avc1`, and Finder, QuickTime, and VLC trust the container.

- Not a frame-rate quirk: 24p and 60p clips carried the same wrong height.
- Not a failed mode switch: the module log was clean, the stream had all
  1280 rows, and 4K OpenGate clips from the same camera were correct.
- Not one stray field: both `tkhd` and `avc1` said 1080, which pointed at a
  shared height in the writer. Patching the one immediate below fixed both.

## Why 4K and 6K were already correct

The writer doesn't read height from a dimension table. It has the number
compiled in as an instruction immediate, one branch per resolution class,
and Pilot already patches those sites for the larger modes:

| Mode | Writer sites in `libmpr.so` | Change |
|---|---|---|
| 4K OpenGate (`AL6K_4K_LIBMPR`) | `0x1EC1B8`, `0x1EC2E8` | `mov w5, #2160` → `#2560`, in two near-duplicate functions |
| 6K (`apply_6k_ap()`) | Same two sites, plus seven more | The "nine verified writer sites," heights set to `#3240` |
| Plain 2K, before this change | None | Table rows and encoder settings only |

The HD twin was already identified, but it only lived in the optional PAL
100p 320M patch in `apply_og2k_320m_raw()`:

```c
{ 0x1EC180ULL, 0x52808705u, 0x5280A005u }, /* mov w5, #1080 -> #1280 */
```

`0x1EC180` sits next to the 4K site in the same dispatch function, between
neighbours that set bit depth (`0x1EC178`) and chroma (`0x1EC17C`). Plain
NTSC XAVC S HD never enables 320M, so it never got the patch.

## The change

`apply_og2k_ap()` now patches `libmpr.so+0x1EC180` unconditionally through
`apply_libmpr_item()`, so it keeps the mismatch logging, transition journal,
and executable page protection. The 320M table no longer owns the site.

Moving it matters more than duplicating it would. A copy in both places would
break the moment someone toggled 320M off while 2K stayed active, because
the 320M teardown would revert the writer to 1080. 320M can only run inside
2K OpenGate anyway, so with one owner the height simply follows the mode.

The `cmp w0, #1080` at `0x1EBDA4` stays in the 320M patch, untouched. It
travels with bit-depth, chroma, and AVC level validation, and the test clips
show plain 2K writes 1280 without it.

## Hardware results

NTSC XAVC S HD, H.264, on an ILCE-6700. Stream readings are from `ffprobe`;
`tkhd` and `avc1` were read raw out of each file, since those are the fields
that were wrong.

| Clip | Stream | `tkhd` | `avc1` |
|---|---|---|---|
| 2K OpenGate 23.976p | `1920×1280`, 3:2 | `1920×1280` | `1920×1280` |
| 2K OpenGate 29.97p | `1920×1280`, 3:2 | `1920×1280` | `1920×1280` |
| 2K OpenGate 59.94p | `1920×1280`, 3:2 | `1920×1280` | `1920×1280` |
| Normal HD 59.94p, OpenGate off | `1920×1080`, 16:9 | `1920×1080` | `1920×1080` |

Before the change, the same camera wrote 1080 into both container fields at
24p and 60p. The normal HD clip shows the writer restores cleanly, so the fix
doesn't leak into Stock.

## In-camera playback

Playback geometry follows the selected mode, not the file. The same clips,
with only the camera mode changed between plays:

| Clip | Container | Played in an OpenGate mode | Played in normal video |
|---|---|---|---|
| 2K OpenGate 59.94p, shot with this change | Correct `1920×1280` | Correct 3:2 | Squeezed to 16:9 |
| 2K OpenGate, container and XML both corrected by hand | Correct `1920×1280` | Correct 3:2 | Squeezed to 16:9 |
| 4K OpenGate | Correct `3840×2560` | Correct 3:2 | Squeezed to 16:9 |

The VDF fit patches are mode-active state, and playback borrows them while an
OpenGate mode is resident. In normal video, everything tall squeezes,
whatever format it is. 4K OpenGate has always behaved this way, so corrected
2K clips now match 4K in both modes, and this change doesn't introduce a
playback regression. Reviewing clips while you're still in the mode you shot
in, which is the natural thing to do, looks correct.

This is the behavior Himpq already identified in
[#42](https://github.com/Himpq/Pilot/issues/42#issuecomment-7709871537). After
closing that issue with the v0.1.4 decode fix on December 14, 2026, he noted
(in Chinese): "We've released a new VideoModes version that fixes 4K OpenGate
playback, but if the camera is in Stock state, playback may stretch the picture
to 16:9. We may try to solve that in a future version." The testing above just
confirms corrected 2K now matches 4K in each mode. The doc spells the mode
dependence out because the v0.1.3 release notes still describe "always-on 3:2
in-camera playback for 2K and 4K OpenGate across all modes," and nothing since
has walked that back, so users may otherwise read a squeezed Stock-mode clip as
a bad build.

The lying container was the odd one out. It happened to play as 3:2 in camera
while Finder, QuickTime, and VLC cropped it, which is why #56 exists.

### The XML isn't in the loop

Sony's metadata still says `numOfVerticalLine="1080" aspectRatio="16:9"` in
patched 2K clips, because the immediate fixed `tkhd` and `avc1` only. Editing
both the embedded NRT XML and the `CxxxxM01.XML` sidecar to 1280 / 3:2 changed
nothing in either mode. 4K OpenGate's XML lies the same way
(`numOfVerticalLine="2160"`, `AVC_3840_2160_HP@L51`) and always has.

So nobody needs to chase a metadata writer patch for playback. It would make
files more truthful, and that may be worth doing on its own, but geometry
comes from the resident fit patches.

## Not tested

- **S-I HD may need a second site.** 4K needed two immediates about `0x130`
  apart, and the 320M patch only ever touched one HD immediate. An S-I
  counterpart in the second function may exist. With the firmware binary in
  hand, searching that function for `mov w5, #1080` should be mechanical; the
  binary isn't in this repository, so this rests on Pilot's code plus clip
  evidence.
- **PAL.** The test camera runs NTSC. The patch sits in the plain 2K path
  rather than a frame-rate branch, so there's no obvious reason for 25p, 50p,
  or 100p to differ, but that's reasoning rather than a test.
- **320M itself.** The test card is V30 and freezes at 320 Mbps. 320M should
  be unaffected by construction, since the site it used to own now applies
  whenever 2K is active and 320M only runs inside 2K. A faster card could
  settle the toggle case directly.

## Building and testing

The branch sits on upstream `main` (`89b8a6f`). The first test binary was
built from the `video-modes-v0.1.5` tag (`cb6459f`), because that release was
on the test camera. Between the tag and `89b8a6f`, `modules/video_modes/`,
`sdk/`, `modules/menu_ui/`, the `patch/` headers, and
`tools/verify_module_release.py` didn't change, so every input to `build.sh`
is identical and the patch applies to `main` unadapted.

### Without Sony's sysroot

`build.sh` defaults to an extracted a6700 root filesystem that isn't in the
repository. Contributors don't need it: `readelf` on the official release
module shows only `GLIBC_2.17` symbol versions, the AArch64 baseline. The
library split matters more than the exact rootfs.

- **Compiler:** Arm GNU Toolchain 10.3-2021.07, with `-D_FORTIFY_SOURCE=2`
  added, since Ubuntu's GCC 11.4 (what built the official module) enables it
  by default at `-O2`. `build.sh` invokes `"$CC"` as one word, so use a small
  wrapper script instead of putting a flag in `AARCH64_CC`.
- **Sysroot:** Debian buster arm64 glibc 2.28 (`libc6`, `libc6-dev`,
  `linux-libc-dev` from archive.debian.org), flattened from the multiarch
  layout so `libc.so.6`, `libpthread.so.0`, and `libdl.so.2` sit in
  `$SYSROOT/lib/`. Newer glibc won't do: 2.31 and 2.33 moved several pthread
  symbols into libc, which bakes in version references the camera's older libc
  may not satisfy.

```sh
PILOT_A6700_SYSROOT=/path/to/buster-sysroot \
AARCH64_CC=/path/to/gcc-wrapper \
bash modules/video_modes/build.sh build/pilot_video_modes.so
```

Build the unmodified source first and compare it against the official release
(after checking `SHA256SUMS.txt`). For v0.1.5 that gave the same needed
libraries in the same order, `GLIBC_2.17` only, matching exports and module
meta, and symbol-for-symbol import parity apart from `sscanf` versus
`__isoc99_sscanf`, both `GLIBC_2.17` in libc. `.text` differed by about 0.5%,
which is GCC 10.3 versus 11.4. The patched build's symbols matched the
unmodified one, and the disassembly shows `0x1EC180` patched in the inlined
2K apply path.

### On the camera

The loader has no signature check or hash allowlist, so a local build isn't
rejected for being unofficial.

1. Copy the current `pilot_video_modes.so` off the card. That's the way back.
2. Put the test build in its place under the same name. `modules.json`
   doesn't change.
3. Boot, and read `/pilot/log.txt` if anything looks off. A failed `dlopen`
   names the missing symbol.
4. Shoot a short XAVC S HD clip in 2K OpenGate at a normal bitrate, then check
   the container with `ffprobe` and the raw `tkhd` / `avc1` boxes. A player
   may trust the SPS and hide a bad container.
5. Shoot one more clip in Stock and confirm normal HD still says `1920×1080`.
6. When you check playback, note which mode the camera is in. Geometry follows
   the mode, so a squeezed clip in normal video is expected, not a bad build.

To back out, restore the original module and restart. An empty `disable` file
in `/pilot/` pauses all module loading, and pulling the card works too, since
only the CP patch lives on the camera. Note that the loader quarantines a
package hash that dies partway through loading; changing any file changes the
hash.

## Relationship to PR #56

#56 added the offload repair tool and guessed the HD path probably misses a
table. Close: it missed an instruction. Both pieces should stay, since the
tool repairs clips people already shot and this stops the camera writing bad
containers at all.

[返回模块说明](README.md)
