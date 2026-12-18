# 2K OpenGate container height fix

This branch fixes the 2K OpenGate MP4 container dimensions on the camera,
instead of repairing every clip after offload. The change moves one already
known `libmpr.so` instruction patch from the optional 320M patch into the
plain 2K OpenGate path.

The fix is hardware-verified for XAVC S HD on the ILCE-6700. Clips at
23.976p, 29.97p, and 59.94p now carry 1920x1280 in the stream and in both
container fields, and a normal HD clip shot after switching OpenGate off
still says 1920x1080. See [the results](#hardware-results) below. S-I HD,
PAL, and 320M itself were not tested.

One tradeoff is worth stating up front, because a reviewer should not have
to discover it. A 2K OpenGate clip with a correct container now plays
squeezed to 16:9 in the camera's own player, where the old lying container
accidentally played as correct 3:2. The files themselves are correct in
Finder, QuickTime, VLC, and editors, which is the point of the fix, and 4K
OpenGate already shows that correct files are what this project intends to
write. The squeeze also loses nothing: the full frame is on screen in the
wrong shape, so checking focus and exposure still works. The difference sits
in Sony's HD playback path rather than in Pilot's patches, and
[in-camera playback](#in-camera-playback-the-tradeoff) below gives the four
cases and the test that ruled out the XML metadata.

[`tools/fix_opengate_container.py`](../../tools/fix_opengate_container.py)
(from PR #56) is still the right tool for clips that already exist. This
branch only changes what the camera writes from now on.

## The bug

2K OpenGate on the ILCE-6700 records a genuine 1920x1280 H.264 stream. The
SPS says 1920x1280, the encoded picture really is 3:2, and mpv-based
players such as IINA display it correctly. The camera's own player shows it
as 3:2 too, though that turns out to depend on the container being wrong,
which is the tradeoff described later.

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
  row. The test clips confirmed that reading: patching the one immediate
  below corrected both fields at once.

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

## Hardware results

Tested on an ILCE-6700 running the test module described in
[Branch base and test binary provenance](#branch-base-and-test-binary-provenance).
Every clip is NTSC XAVC S HD, H.264. The readings come from `ffprobe` for the
stream, plus the raw `tkhd` and `avc1` boxes read directly out of each file,
since those two fields are the ones that used to be wrong.

| Clip | Stream | `tkhd` | `avc1` | Result |
|---|---|---|---|---|
| 2K OpenGate 23.976p | 1920x1280, 3:2 | 1920x1280 | 1920x1280 | Correct |
| 2K OpenGate 29.97p | 1920x1280, 3:2 | 1920x1280 | 1920x1280 | Correct |
| 2K OpenGate 59.94p | 1920x1280, 3:2 | 1920x1280 | 1920x1280 | Correct |
| Normal HD 59.94p, OpenGate off | 1920x1080, 16:9 | 1920x1080 | 1920x1080 | No regression |

Before the change, the same camera wrote 1920x1080 into both container
fields for 2K OpenGate at 24p and 60p, while the stream inside was already
1920x1280. That before and after pair is the whole claim: one instruction
was the container stamp for this slot, and plain 2K never applied it.

The normal HD clip matters as much as the other three. It shows the writer
height restores cleanly when 2K OpenGate is disabled, so the fix does not
leak into Stock HD.

## In-camera playback: the tradeoff

Playing these clips back on the camera produced the one result that goes the
other way, so it belongs here rather than in a footnote.

| Clip | Container | On a Mac and in editors | In camera playback |
|---|---|---|---|
| 4K OpenGate | Correct from birth | Correct 3:2 | Correct 3:2 |
| 2K OpenGate, before this branch | Lies, 1920x1080 | Cropped 16:9 | Correct 3:2 |
| 2K OpenGate, shot with this branch or repaired by the #56 tool | Correct 1920x1280 | Correct 3:2 | Squeezed to 16:9 |
| The same corrected 2K clip, with the XML metadata also fixed | Correct 1920x1280 | Correct 3:2 | Still squeezed to 16:9 |

The 4K row is not new testing done for this branch. Unmodified 4K OpenGate
files have always played as 3:2 both on the camera and on the Mac; 2K was
the only mode that played cropped on the Mac. That long-standing fact is what
makes the split informative, because it rules out any explanation where a
correct tall container is inherently something the camera cannot show.

### The XML test, and what it ruled out

Sony's metadata has its own 1080. Even clips shot with this branch still
carry `numOfVerticalLine="1080" aspectRatio="16:9"` in the NRT XML, since
the writer immediate fixed `tkhd` and `avc1` and nothing else. That made the
XML the obvious suspect for where the player gets its 16:9 assumption, and
it was cheap to test without writing any code.

One container-corrected clip was edited by hand so that both copies of the
metadata told the truth: the embedded NRT XML and the `CxxxxM01.XML` sidecar
on the card both became `numOfVerticalLine="1280" aspectRatio="3:2"`. The
codec string (`AVC_1920_1080_HP@L41`) was left alone, since an invented enum
might make the reader reject the file outright. The clip went back onto the
card under its exact original filename, and it still plays squeezed.

So the XML is not the cause. A metadata writer patch would make the file more
truthful, and it may be worth doing on those grounds alone, but it would not
fix playback. That is worth knowing before anyone spends an afternoon hunting
the metadata writer's 1080 in the hope of fixing the player.

### Where the difference lives

Pilot's playback code treats HD and 4K symmetrically at every site that could
plausibly diverge. `CompareResolution` relaxes both classes the same way, the
aspect classifier folds 1280 into 1080 exactly as it folds 2560 into 2160,
the format-ID function and decoder maximum dimensions follow the same pattern,
the buffer pools are shared, and the VDF fit patches are identical bytes in
both mode tables. Those fit patches are mode-active recording state in any
case, not playback code.

That symmetry is the argument. The container bug was a site Pilot patched for
4K and missed for HD; here Pilot patches both formats or neither, and the
camera still behaves differently. Whatever decides playback geometry, Sony
wrote it. The UHD path has real reasons to fit by actual frame dimensions,
since DCI widths and the anamorphic pipeline live up there, while HD playback
is broadcast territory where 16:9 is a safe assumption everywhere Sony ships
it. A container that says exactly 1920x1080 apparently lets the decoded
1280-tall frame through with its real shape, and a container that says 1280
falls into a branch that trusts the format class instead.

One detail was not recorded during these tests: which mode the camera was in
while each clip played, Stock or 2K OpenGate. The VDF fit patches are only
resident while an OpenGate mode is selected, so anyone reproducing this
should note the mode. The four cases above do not depend on guessing it.

### What a playback fix would need

This is a step up from the container fix. That patch moved an instruction
someone had already identified; here nobody has mapped where Sony's HD player
decides its layout, and this repository contains no binary and no offset for
that branch. Fixing it means reverse engineering the HD playback layout code
in the AP player.

The scaffolding is good, at least. The `PbStart` hook in `og_playback.c`
already reads the clip's real dimensions before playback begins, which makes
it the natural place to apply a playback-only fit conditionally. What it
would patch is the unknown part.

I would treat that as separate work with its own pull request. Holding a
verified container fix hostage to unmapped reverse engineering in Sony's
player helps nobody, and the files are the product. A correct container works
in every editor, while the lie broke Finder, QuickTime, and VLC, which is why
#56 exists in the first place.

### Not tested

Three cases remain open, and none of them is covered by the clips above.

- **S-I HD may need a second site.** The 4K path needed two immediates,
  `0x1EC1B8` and `0x1EC2E8`, roughly `0x130` apart. The 320M patch only ever
  touched one HD immediate, which makes sense if that option only affects the
  XAVC S HD slot. An S-I counterpart in the second function may exist and
  nobody has located it, because nobody needed it. With the firmware binary
  in hand, searching that function for the same `mov w5, #1080` pattern should
  be mechanical. The firmware binary is not in this repository, so this branch
  rests on reading Pilot's code and on clip evidence, not on disassembling
  Sony's writer.
- **PAL was not tested.** The test camera runs NTSC, so 25p, 50p, and 100p
  have no clips behind them here. The patch sits in the plain 2K path rather
  than a frame rate branch, so there is no obvious reason for PAL to behave
  differently, but that is reasoning rather than a test.
- **320M itself was not tested,** because the test card is V30 and cannot
  sustain 320 Mbps; it freezes the camera. 320M should be unaffected by
  construction, since the site it used to own now applies unconditionally
  whenever 2K OpenGate is active, and 320M can only run inside 2K OpenGate.
  Mark that as reasoning rather than a test. Someone with a faster card could
  settle it by toggling 320M on and off while 2K OpenGate stays active, which
  is exactly the case the move is designed to protect.

In-camera playback has now been checked, and it is the one place the fix
costs something. That result has its own section above rather than sitting in
this list, since it is a known tradeoff and not an open question.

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
   HD rather than 320M. A low bitrate clip tests the writer patch without
   asking the card to sustain 320 Mbps. Check the container with `ffprobe`,
   and read the raw `tkhd` and `avc1` boxes if you want to be sure, since a
   player may trust the SPS and hide a bad container. Expect 1920x1280
   everywhere, which is what the test camera produced at 23.976p, 29.97p,
   and 59.94p.
5. Shoot one more clip after switching back to Stock, and confirm normal HD
   still says 1920x1080. A fix that breaks Stock is not a fix. The test
   camera passed this too.

Still worth covering, because the clips above do not: S-I HD, PAL frame
rates, and a 320M toggle on a card that can sustain it. See
[Not tested](#not-tested). Expect a corrected 2K clip to play squeezed in
camera; that is the known tradeoff described above, not a sign that your
build is wrong.

### Backing out

Restore the original `pilot_video_modes.so` and restart the camera. If it
misbehaves at boot, an empty file named `disable` in `/pilot/` pauses all
module loading, and pulling the card works too, since only the CP patch lives
on the camera itself.

One quirk is worth knowing before you need it. The loader hashes the whole
module package, and if a boot dies partway through loading, that exact
package gets quarantined and will not be retried. That is protective rather
than annoying, because changing any file changes the hash.

## Relationship to PR #56

PR #56 added the offload repair tool, and its description predicted that the
HD path probably misses a table. Close: it missed an instruction. Both pieces
should stay. The tool repairs clips people have already shot, while this
change stops the camera writing bad containers in the first place.

The `cmp w0, #1080` at `0x1EBDA4` stays in the 320M patch, untouched. It
travels with bit depth, chroma, and AVC level validation changes, and the
test clips show it does not matter for the container, since plain 2K writes
1280 without it.
