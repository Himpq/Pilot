# 2K OpenGate container height fix

This branch attempts to fix the 2K OpenGate MP4 container dimensions on the
camera, instead of repairing every clip after offload. The change moves one
already known `libmpr.so` instruction patch from the optional 320M patch into
the plain 2K OpenGate path.

> [!WARNING]
> This is an untested hypothesis, not a verified fix. The module builds and
> its unmodified baseline matches the official release closely, but nobody
> has loaded this exact change on a camera yet. A short test clip is what
> decides whether the offset is really the container writer site.

[`tools/fix_opengate_container.py`](../../tools/fix_opengate_container.py)
(from PR #56) is still the right tool for clips that already exist. Even if
this branch works, it can only change what the camera writes from now on.

## The bug

2K OpenGate on the ILCE-6700 records a genuine 1920x1280 H.264 stream. The
SPS says 1920x1280, the encoded picture really is 3:2, and the camera and
mpv-based players such as IINA display it correctly.

The MP4 container disagrees. Sony's writer stamps 1920x1080 into both the
`tkhd` track dimensions and the `avc1` sample entry, so Finder, QuickTime,
and VLC trust the container and show a squeezed or cropped 16:9 picture.

What the evidence rules out:

- It is not a frame rate quirk. Clips at both 24p and 60p carry the same
  wrong container height.
- It is not a failed mode switch. The module log is clean, the stream itself
  has the full 1280 rows, and 4K OpenGate clips from the same camera have
  correct containers.
- It is not one stray field. Both `tkhd` and `avc1` say 1080, which points
  at a shared height value in the writer rather than a single missed table
  row. That last step is inference, and the test clip is what confirms it.

## Why 4K and 6K do not have this problem

Sony's writer does not read the height from a dimension table. It has the
number compiled into the code as an instruction immediate, with a branch per
resolution class. Pilot already patches those instructions for the larger
modes:

| Mode | Writer sites in `libmpr.so` | Change |
|---|---|---|
| 4K OpenGate (`AL6K_4K_LIBMPR` in `al6k_tables.h`) | `0x1EC1B8`, `0x1EC2E8` | `mov w5, #2160` becomes `#2560`, in two near-duplicate functions |
| 6K (`apply_6k_ap()`) | The same two sites, plus seven more | Reuses what the code calls "the nine verified writer sites," setting the height sites to `#3240` |
| Plain 2K OpenGate, before this branch | None | Table rows and encoder settings only |

That gap explains the symptom exactly. `apply_og2k_ap()` flipped four
`libmpr.so` table rows (`0x27E5AC`, `0x27E5DC`, `0x27E624`, `0x27E684`) and a
proxy row, while `apply_og2k_avcam()` rewrote the encoder rows, which is why
the stream is genuinely 1920x1280. Nothing told the container writer.

### Where the HD immediate was hiding

The HD version of the instruction was already identified. It sat in the
optional PAL 100p 320M 4:2:2 10-bit patch in `apply_og2k_320m_raw()`:

```c
{ 0x1EC180ULL, 0x52808705u, 0x5280A005u }, /* mov w5, #1080 -> #1280 */
```

`0x1EC180` sits right next to the 4K site at `0x1EC1B8`, in what is clearly
the same dispatch function. Its neighbours set the bit depth (`mov w3, #8`
to `#10` at `0x1EC178`) and chroma (`mov w4, #1` to `#2` at `0x1EC17C`), so
the height immediate belongs to the same per-class descriptor. Plain NTSC
XAVC S HD clips simply never received it, because they never enable 320M.

## The change

The branch makes one source change in `pilot_video_modes.c`:

1. `apply_og2k_ap()` now patches `libmpr.so+0x1EC180` unconditionally,
   through `apply_libmpr_item()`. Enabling 2K OpenGate writes
   `mov w5, #1280`; disabling it restores `mov w5, #1080`. Routing it through
   the shared helper means the patch gets the existing mismatch logging
   (`VMOD_LIBMPR_MISMATCH`), the transition journal, and the correct
   executable page protection, since the helper already treats offsets below
   `0x270000` as code.
2. The 320M table no longer contains the site. A comment marks where it went.

Moving the site matters more than it looks. Duplicating it in both places
would work right up until someone toggled 320M off while 2K OpenGate stayed
active, at which point `apply_og2k_320m_raw(0, ...)` would revert the writer
to 1080 and quietly undo the fix. With one owner, the lifecycle stays simple:
320M can only run inside 2K OpenGate (`service_og2k_320m()` requires
`VMODE_OG2K`), and `run_og2k()` tears 320M down before it restores the plain
2K patches, so the writer height follows the mode and nothing else.

## Branch base and test binary provenance

This branch sits on current upstream `main` (`89b8a6f`), because that is
where a pull request would have to land.

The first test binary was built earlier from the `video-modes-v0.1.5` tag
(`cb6459f`), since that is the release that was installed on the test camera.
Those two bases do not actually differ for this module. Between the tag and
`89b8a6f`, `modules/video_modes/`, `sdk/`, `modules/menu_ui/`, the `patch/`
headers, and `tools/verify_module_release.py` are all unchanged, so every
input to `modules/video_modes/build.sh` is identical. The intervening commits
touched the A7C II port, the flashers, and the container repair tool itself.
The patch also applies to `main` with no adaptation.

That is worth stating plainly rather than glossing over: the binary was not
built from this branch, but it was built from identical module source plus
the same one change.

## Building without Sony's sysroot

`modules/video_modes/build.sh` defaults to a sysroot on the maintainer's
machine, an extracted a6700 root filesystem that is not in the repository.
Contributors do not need it. Reading the official release module first shows
why: `readelf` reports that it needs only `GLIBC_2.17` symbol versions, which
is the AArch64 baseline. Sony's exact rootfs is not required, but the library
split is.

The combination that worked:

- **Compiler:** Arm GNU Toolchain 10.3-2021.07
  (`aarch64-none-linux-gnu-gcc` 10.3.1). The official module's `.comment`
  says Ubuntu GCC 11.4, so this is one major version older. Add
  `-D_FORTIFY_SOURCE=2`, because Ubuntu's GCC enables it by default at `-O2`,
  and that is why the official module references the `__*_chk` functions.
  `build.sh` invokes `"$CC"` as a single word, so use a small wrapper script
  rather than putting a flag in `AARCH64_CC`:

  ```sh
  #!/bin/sh
  exec /path/to/aarch64-none-linux-gnu-gcc -D_FORTIFY_SOURCE=2 "$@"
  ```

- **Sysroot:** Debian buster arm64 glibc 2.28, from `libc6`, `libc6-dev`, and
  `linux-libc-dev` on archive.debian.org, unpacked with `dpkg-deb -x` and
  flattened from the multiarch layout. The script links with
  `-L"$SYSROOT/lib"` and expects headers under the sysroot, so `libc.so.6`,
  `libpthread.so.0`, and `libdl.so.2` need to land in `$SYSROOT/lib/`, with
  the `aarch64-linux-gnu` include directory merged into `$SYSROOT/usr/include/`.

  Do not reach for a newer glibc. Versions 2.31 and 2.33 were both tried
  first, and both had already moved several pthread symbols into libc. That
  bakes in version references the camera's older libc may not satisfy, and
  the module would simply fail to load. Buster's 2.28 keeps the same split
  the camera has.

Then run the repository's own script, which also performs the AArch64, init
symbol, no-TEXTREL, and module meta checks:

```sh
PILOT_A6700_SYSROOT=/path/to/buster-sysroot \
AARCH64_CC=/path/to/gcc-wrapper \
bash modules/video_modes/build.sh build/pilot_video_modes.so
```

### Checking the toolchain before trusting it

Build the unmodified source first and compare it against the official release
binary, after verifying that binary against its `SHA256SUMS.txt`. If the
unmodified build does not match, a patched build proves nothing.

For the v0.1.5 tag, the comparison came out like this:

- Same ELF class, machine, SONAME, and needed libraries in the same order:
  `libpthread.so.0`, `libdl.so.2`, `libc.so.6`.
- `GLIBC_2.17` symbol versions only, with nothing newer sneaking in.
- Symbol for symbol, the imported names, their libraries, and their versions
  match, with one exception: this build imports `sscanf` where the official
  imports `__isoc99_sscanf`. Both are `GLIBC_2.17` symbols in libc, and the
  difference is only which name the headers redirect to.
- Exports match: `pilot_module_init`, `pilot_module_meta`, and the same
  `@PILOT_META@id=video_modes;ver=0.1.5;caps=pm_hub=1@` string.
- `.rodata` is the same size, and `.text` differs by about 0.5%, which is
  what GCC 10.3 versus 11.4 would lead you to expect.

The patched build's symbols are identical to the unmodified build, and the
disassembly shows `0x1EC180` being patched inside the inlined 2K apply path.
The first test binary was 349,808 bytes against the official 346,568, with
SHA-256 `2d766e91c477b19377547e61b0225a635438005370c5dfc7ba82679b18f80c38`.
Your own build will differ if your toolchain does, and that is fine as long
as the symbol comparison holds.

## Testing it on the camera

Modules are ordinary files on the card, and the loader has no signature
check or hash allowlist. It reads `/pilot/modules.json`, enforces a 2 MiB
per-module limit, and calls `dlopen`. A locally built module is not rejected
for being unofficial; it only fails if it genuinely cannot load.

1. Copy the current `pilot_video_modes.so` off the card and keep it somewhere
   safe. That file is the way back.
2. Put the test build in its place under the same name. `modules.json` does
   not change, and load order stays intact.
3. Boot the camera and read `/pilot/log.txt` if anything looks off. The log
   records each module's load result, and a failed `dlopen` names the missing
   symbol, which makes a toolchain mistake informative instead of mysterious.
4. Switch to 2K OpenGate and shoot a short clip at a normal bitrate, XAVC S
   HD rather than 320M. A low bitrate clip is the whole point of the
   experiment, since it tests the writer patch without asking the card to
   sustain 320 Mbps. Check the container with `ffprobe` or QuickTime.
   1920x1280 means the fix works. 1920x1080 means the immediate is not the
   container stamp, or something else also writes the height.
5. Shoot one more clip after switching back to Stock, and confirm normal HD
   still says 1920x1080. A fix that breaks Stock is not a fix.

Worth covering before anyone calls this done:

- XAVC S HD at 24p and 60p, since both frame rates showed the bug.
- A 320M toggle on and off while 2K OpenGate stays active, on a card that
  can actually sustain it. This is the case the move is designed to protect.
- S-I HD, which may have its own writer site (see below).
- Playback on the camera, since `og_playback.c` already patches
  `CompareResolution` and the two changes should not fight each other.

### Backing out

Restore the original `pilot_video_modes.so` and restart the camera. If it
misbehaves at boot, an empty file named `disable` in `/pilot/` pauses all
module loading, and pulling the card works too, since only the CP patch lives
on the camera itself.

One quirk is worth knowing before you need it. The loader hashes the whole
module package, and if a boot dies partway through loading, that exact
package gets quarantined and will not be retried. That is protective rather
than annoying, because changing any file changes the hash.

## What is not proven

- **Nobody has run this module on a camera.** Symbol parity makes a load
  failure unlikely, but unlikely is not verified.
- **The offset is still a hypothesis.** `0x1EC180` is the HD twin of the 4K
  and 6K writer sites, and the 4K precedent says one descriptor immediate
  plausibly feeds both `tkhd` and `avc1`. Nobody has demonstrated that for
  HD. The firmware binary is not in this repository, so this branch rests on
  reading Pilot's code and on clip evidence, not on disassembling Sony's
  writer.
- **S-I HD may need a second site.** The 4K path needed two immediates,
  `0x1EC1B8` and `0x1EC2E8`, roughly `0x130` apart. The 320M patch only ever
  touched one HD immediate, which makes sense if that option only affects the
  XAVC S HD slot. An S-I counterpart in the second function may exist and
  nobody has located it, because nobody needed it. With the binary in hand,
  searching that function for the same `mov w5, #1080` pattern should be
  mechanical.
- **The `cmp w0, #1080` at `0x1EBDA4` stays in the 320M patch.** It travels
  with bit depth, chroma, and AVC level validation changes, and the encoder
  already accepts 1280 in plain 2K, so it probably does not matter for the
  container. If the test clip still says 1080, that compare is the next
  suspect.

## If the test clip comes back 1920x1280

The natural next step is a pull request against `main`, separate from PR #56.
That one is merged and closed, and the offload tool should stay regardless,
because it repairs clips people have already shot. A useful pull request
description would include the container readings before and after, the frame
rates and formats covered, the Stock regression clip, and an honest note
about S-I HD if it was not tested.
