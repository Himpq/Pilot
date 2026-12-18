#!/usr/bin/env python3
"""Align MP4 container dimensions with the actual H.264 stream.

2K OpenGate on the ILCE-6700 records a real 1920x1280 stream, but the
container writer still stamps 1920x1080 into tkhd and avc1. The camera
and mpv-based players (IINA) read the stream and show 3:2, while Finder,
QuickTime and VLC trust the container and show a 16:9 crop. 4K OpenGate
clips don't have this problem.

This tool patches the two container fields in place to match the SPS.
It seeks past mdat without loading video payloads into memory and writes
only the changed bytes in place, so the rtmd metadata track (gyro,
timecode) survives and multi-GB clips are handled safely and quickly.

Files whose container already matches the stream are left alone, so it's
safe to point this at a whole card folder with stock and 4K clips mixed
in. Standard library only; the SPS is parsed directly.

Usage:
  python3 tools/fix_opengate_container.py clip.MP4 [more.MP4 ...]
  python3 tools/fix_opengate_container.py /path/to/PRIVATE/M4ROOT/CLIP
  python3 tools/fix_opengate_container.py --dry-run /path/to/CLIP
"""
import argparse
import struct
import sys
from pathlib import Path


class Bits:
    def __init__(self, data):
        # Strip emulation-prevention bytes.
        self.data = data.replace(b"\x00\x00\x03", b"\x00\x00")
        self.pos = 0
        self.nbits = len(self.data) * 8

    def u(self, n=1):
        if self.pos + n > self.nbits:
            raise ValueError("unexpected end of SPS bitstream")
        v = 0
        for _ in range(n):
            v = (v << 1) | ((self.data[self.pos >> 3] >> (7 - (self.pos & 7))) & 1)
            self.pos += 1
        return v

    def ue(self):
        zeros = 0
        while self.u() == 0:
            zeros += 1
            if zeros > 31:
                raise ValueError("exp-Golomb overflow in SPS")
        return (1 << zeros) - 1 + (self.u(zeros) if zeros else 0)

    def se(self):
        k = self.ue()
        return (k + 1) // 2 if k % 2 else -(k // 2)


def sps_dimensions(sps):
    """Display dimensions from an H.264 SPS NAL unit (header included)."""
    if len(sps) < 4:
        raise ValueError("SPS too short")
    b = Bits(sps[1:])
    profile = b.u(8)
    b.u(16)  # constraint flags + level
    b.ue()  # sps id
    chroma = 1
    if profile in (100, 110, 122, 244, 44, 83, 86, 118, 128, 138, 139, 134, 135):
        chroma = b.ue()
        if chroma not in (0, 1, 2, 3):
            raise ValueError(f"unsupported chroma_format_idc {chroma}")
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
        b.u()
        b.se()
        b.se()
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
    if width <= 0 or height <= 0:
        raise ValueError(f"invalid SPS dimensions {width}x{height}")
    return width, height


def iter_boxes(data, start, end):
    """Yield direct child MP4 boxes (offset, size, type, header_size) in [start, end)."""
    p = start
    while p + 8 <= end:
        size, typ = struct.unpack(">I4s", data[p:p + 8])
        typ = typ.decode("latin1")
        hdr = 8
        if size == 1:
            if p + 16 > end:
                return
            size = struct.unpack(">Q", data[p + 8:p + 16])[0]
            hdr = 16
        elif size == 0:
            size = end - p
        if size < hdr or p + size > end:
            return
        yield p, size, typ, hdr
        p += size


def iter_file_boxes(fp, file_size):
    """Yield top-level MP4 boxes by seeking past payloads like mdat."""
    p = 0
    while p + 8 <= file_size:
        fp.seek(p)
        head = fp.read(8)
        if len(head) < 8:
            return
        size, typ = struct.unpack(">I4s", head)
        typ = typ.decode("latin1")
        hdr = 8
        if size == 1:
            if p + 16 > file_size:
                return
            ext = fp.read(8)
            if len(ext) < 8:
                return
            size = struct.unpack(">Q", ext)[0]
            hdr = 16
        elif size == 0:
            size = file_size - p
        if size < hdr or p + size > file_size:
            return
        yield p, size, typ, hdr
        p += size


def walk_trak_boxes(data, start, end):
    """Yield boxes within a single trak, descending into sample table containers."""
    for p, size, typ, hdr in iter_boxes(data, start, end):
        yield p, size, typ, hdr
        box_end = p + size
        if typ in ("mdia", "minf", "stbl"):
            yield from walk_trak_boxes(data, p + hdr, box_end)
        elif typ == "stsd":
            if p + hdr + 8 <= box_end:
                yield from walk_trak_boxes(data, p + hdr + 8, box_end)
        elif typ == "avc1":
            if p + hdr + 78 <= box_end:
                yield from walk_trak_boxes(data, p + hdr + 78, box_end)


def avcc_dimensions(data, p, size, hdr):
    """Extract display dimensions from the first SPS in an avcC box."""
    box_end = p + size
    q = p + hdr + 5  # version, profile, compat, level, length size
    if q >= box_end:
        raise ValueError("truncated avcC box")
    count = data[q] & 0x1F
    q += 1
    for _ in range(count):
        if q + 2 > box_end:
            raise ValueError("truncated avcC SPS length")
        n = struct.unpack(">H", data[q:q + 2])[0]
        q += 2
        if q + n > box_end:
            raise ValueError("truncated avcC SPS payload")
        return sps_dimensions(bytes(data[q:q + n]))
    return None


def collect_trak_patches(moov_data, moov_payload_off, trak_start, trak_end):
    """Return (dims, patches) for one trak, or (None, []) if not an H.264 track."""
    trak_boxes = list(walk_trak_boxes(moov_data, trak_start, trak_end))
    dims = None
    for p, size, typ, hdr in trak_boxes:
        if typ == "avcC":
            dims = avcc_dimensions(moov_data, p, size, hdr)
            if dims:
                break
    if not dims:
        return None, []

    w, h = dims
    patches = []
    for p, size, typ, hdr in trak_boxes:
        box_end = p + size
        if typ == "tkhd":
            if p + hdr >= box_end:
                continue
            version = moov_data[p + hdr]
            off = p + hdr + (88 if version == 1 else 76)
            if off + 8 > box_end:
                continue
            cw, ch = struct.unpack(">II", moov_data[off:off + 8])
            if cw and (cw >> 16, ch >> 16) != (w, h):
                patches.append((
                    moov_payload_off + off,
                    struct.pack(">II", w << 16, h << 16),
                    f"tkhd {cw >> 16}x{ch >> 16}",
                    dims,
                ))
        elif typ == "avc1":
            off = p + hdr + 24  # visual sample entry width/height
            if off + 4 > box_end:
                continue
            cw, ch = struct.unpack(">HH", moov_data[off:off + 4])
            if (cw, ch) != (w, h):
                patches.append((
                    moov_payload_off + off,
                    struct.pack(">HH", w, h),
                    f"avc1 {cw}x{ch}",
                    dims,
                ))
    return dims, patches


def fix(path, dry_run=False):
    path = Path(path)
    file_size = path.stat().st_size
    all_patches = []
    seen_dims = []

    try:
        with path.open("rb") as fp:
            for p, size, typ, hdr in iter_file_boxes(fp, file_size):
                if typ != "moov":
                    continue
                moov_payload_off = p + hdr
                fp.seek(moov_payload_off)
                moov_data = fp.read(size - hdr)
                if len(moov_data) != size - hdr:
                    raise ValueError("truncated moov box")
                for tp, tsize, ttyp, thdr in iter_boxes(moov_data, 0, len(moov_data)):
                    if ttyp != "trak":
                        continue
                    dims, patches = collect_trak_patches(
                        moov_data, moov_payload_off, tp + thdr, tp + tsize
                    )
                    if dims:
                        seen_dims.append(dims)
                        all_patches.extend(patches)
    except (OSError, struct.error, ValueError) as exc:
        print(f"skip ({exc})  {path.name}")
        return False

    if not seen_dims:
        print(f"skip (no H.264 stream)  {path.name}")
        return False

    if not all_patches:
        dims_str = ", ".join(f"{w}x{h}" for w, h in seen_dims)
        print(f"ok already {dims_str}  {path.name}")
        return False

    if not dry_run:
        with path.open("r+b") as fp:
            for file_off, payload, _, _ in all_patches:
                fp.seek(file_off)
                fp.write(payload)

    verb = "would fix" if dry_run else "fixed"
    changed = ", ".join(desc for _, _, desc, _ in all_patches)
    target_w, target_h = all_patches[0][3]
    print(f"{verb} {changed} -> {target_w}x{target_h}  {path.name}")
    return True


def build_parser():
    parser = argparse.ArgumentParser(
        description="Align MP4 container dimensions (tkhd/avc1) with the H.264 SPS in place."
    )
    parser.add_argument(
        "--dry-run",
        action="store_true",
        help="Report what would change without modifying any files.",
    )
    parser.add_argument(
        "paths",
        nargs="+",
        help="MP4 file(s) or directory/directories containing MP4 clips.",
    )
    return parser


def main(argv):
    parser = build_parser()
    ns = parser.parse_args(argv)
    exit_code = 0
    for arg in ns.paths:
        p = Path(arg)
        if not p.exists():
            print(f"error: path not found: {arg}", file=sys.stderr)
            exit_code = 1
            continue
        if p.is_dir():
            files = sorted(
                f for f in (set(p.glob("*.MP4")) | set(p.glob("*.mp4")))
                if not f.name.startswith("._")
            )
        else:
            files = [p]
        for f in files:
            fix(f, ns.dry_run)
    return exit_code


if __name__ == "__main__":
    sys.exit(main(sys.argv[1:]))
