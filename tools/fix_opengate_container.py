#!/usr/bin/env python3
"""Align MP4 container dimensions with the actual H.264 stream.

2K OpenGate on the ILCE-6700 records a real 1920x1280 stream, but the
container writer still stamps 1920x1080 into tkhd and avc1. The camera
and mpv-based players (IINA) read the stream and show 3:2, while Finder,
QuickTime and VLC trust the container and show a 16:9 crop. 4K OpenGate
clips don't have this problem.

This tool patches the two container fields in place to match the SPS.
There is no re-encode and no remux, so the rtmd metadata track (gyro,
timecode) survives, which an ffmpeg remux would drop. On a verified
67 MB clip exactly four bytes changed.

Files whose container already matches the stream are left alone, so it's
safe to point this at a whole card folder with stock and 4K clips mixed
in. Standard library only; the SPS is parsed directly.

Usage:
  python3 tools/fix_opengate_container.py clip.MP4 [more.MP4 ...]
  python3 tools/fix_opengate_container.py /path/to/PRIVATE/M4ROOT/CLIP
  python3 tools/fix_opengate_container.py --dry-run /path/to/CLIP
"""
import struct
import sys
from pathlib import Path


class Bits:
    def __init__(self, data):
        # Strip emulation-prevention bytes.
        self.data = data.replace(b"\x00\x00\x03", b"\x00\x00")
        self.pos = 0

    def u(self, n=1):
        v = 0
        for _ in range(n):
            v = (v << 1) | ((self.data[self.pos >> 3] >> (7 - (self.pos & 7))) & 1)
            self.pos += 1
        return v

    def ue(self):
        zeros = 0
        while self.u() == 0:
            zeros += 1
        return (1 << zeros) - 1 + (self.u(zeros) if zeros else 0)

    def se(self):
        k = self.ue()
        return (k + 1) // 2 if k % 2 else -(k // 2)


def sps_dimensions(sps):
    """Display dimensions from an H.264 SPS NAL unit (header included)."""
    b = Bits(sps[1:])
    profile = b.u(8)
    b.u(16)  # constraint flags + level
    b.ue()  # sps id
    chroma = 1
    if profile in (100, 110, 122, 244, 44, 83, 86, 118, 128, 138, 139, 134, 135):
        chroma = b.ue()
        if chroma == 3:
            b.u()  # separate colour plane
        b.ue()  # bit depth luma
        b.ue()  # bit depth chroma
        b.u()  # qpprime y zero transform bypass
        if b.u():  # seq scaling matrix present
            for i in range(12 if chroma == 3 else 8):
                if b.u():
                    size = 16 if i < 6 else 64
                    last = nxt = 8
                    for _ in range(size):
                        if nxt:
                            nxt = (last + b.se()) & 0xFF
                        last = nxt or last
    b.ue()  # log2 max frame num
    order_type = b.ue()
    if order_type == 0:
        b.ue()
    elif order_type == 1:
        b.u(); b.se(); b.se()
        for _ in range(b.ue()):
            b.se()
    b.ue()  # max num ref frames
    b.u()  # gaps in frame num allowed
    width = (b.ue() + 1) * 16
    height = (b.ue() + 1) * 16
    frame_mbs_only = b.u()
    if not frame_mbs_only:
        b.u()  # mb adaptive frame field
    height *= 2 - frame_mbs_only
    b.u()  # direct 8x8 inference
    if b.u():  # frame cropping
        left, right, top, bottom = b.ue(), b.ue(), b.ue(), b.ue()
        sub_w = {0: 1, 1: 2, 2: 2, 3: 1}[chroma]
        sub_h = {0: 1, 1: 2, 2: 1, 3: 1}[chroma]
        width -= (left + right) * sub_w
        height -= (top + bottom) * sub_h * (2 - frame_mbs_only)
    return width, height


def boxes(data, start, end):
    p = start
    while p + 8 <= end:
        size, typ = struct.unpack(">I4s", data[p:p + 8])
        typ = typ.decode("latin1")
        hdr = 8
        if size == 1:
            size = struct.unpack(">Q", data[p + 8:p + 16])[0]
            hdr = 16
        if size == 0:
            size = end - p
        if size < hdr:
            return
        yield p, size, typ, hdr
        if typ in ("moov", "trak", "mdia", "minf", "stbl"):
            yield from boxes(data, p + hdr, p + size)
        elif typ == "stsd":
            yield from boxes(data, p + hdr + 8, p + size)
        elif typ in ("avc1", "hvc1", "hev1", "mp4v"):
            yield from boxes(data, p + hdr + 78, p + size)
        p += size


def stream_dimensions(data, found):
    for p, size, typ, hdr in found:
        if typ != "avcC":
            continue
        q = p + hdr + 5  # version, profile, compat, level, length size
        count = data[q] & 0x1F
        q += 1
        for _ in range(count):
            n = struct.unpack(">H", data[q:q + 2])[0]
            return sps_dimensions(bytes(data[q + 2:q + 2 + n]))
    return None


def fix(path, dry_run=False):
    data = bytearray(path.read_bytes())
    found = list(boxes(data, 0, len(data)))
    dims = stream_dimensions(data, found)
    if not dims:
        print(f"skip (no H.264 stream)  {path.name}")
        return False
    w, h = dims
    changed = []
    for p, size, typ, hdr in found:
        if typ == "tkhd":
            off = p + size - 8  # width, height as 16.16 fixed point
            cw, ch = struct.unpack(">II", data[off:off + 8])
            if cw and (cw >> 16, ch >> 16) != (w, h):
                struct.pack_into(">II", data, off, w << 16, h << 16)
                changed.append(f"tkhd {cw >> 16}x{ch >> 16}")
        elif typ in ("avc1", "hvc1", "hev1", "mp4v"):
            off = p + hdr + 24  # visual sample entry width/height
            cw, ch = struct.unpack(">HH", data[off:off + 4])
            if (cw, ch) != (w, h):
                struct.pack_into(">HH", data, off, w, h)
                changed.append(f"{typ} {cw}x{ch}")
    if not changed:
        print(f"ok already {w}x{h}  {path.name}")
        return False
    if not dry_run:
        path.write_bytes(data)
    verb = "would fix" if dry_run else "fixed"
    print(f"{verb} {', '.join(changed)} -> {w}x{h}  {path.name}")
    return True


def main(argv):
    dry_run = "--dry-run" in argv
    args = [a for a in argv if a != "--dry-run"]
    if not args:
        print(__doc__)
        return 1
    for arg in args:
        p = Path(arg)
        files = sorted(set(p.glob("*.MP4")) | set(p.glob("*.mp4"))) if p.is_dir() else [p]
        for f in files:
            fix(f, dry_run)
    return 0


if __name__ == "__main__":
    sys.exit(main(sys.argv[1:]))
