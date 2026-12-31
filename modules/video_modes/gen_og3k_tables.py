#!/usr/bin/env python3
"""Generate Pilot/modules/video_modes/al3k_tables.h for 3K OpenGate (3072x2048).

Reuses the shared full-width 3:2 sensor readout (L5 5952x3876, Q5 5612x3732),
ZPD heights, and LCD/EVF display patches from al6k_tables.h, while targeting
a 128x128-aligned 3072x2048 (0x0C00 x 0x0800) output raster:
  - stride = 3072 * 1.5 = 4608 (512-byte aligned)
  - dual-core rows_first_core = 2048 / 2 = 1024 (128-row aligned)
  - pixel count = 6,291,456 (below 4K 16:9 stock 8,294,400 / threshold 8,847,360)
"""
from __future__ import annotations

import json
import struct
from pathlib import Path

ROOT = Path(r"f:\Code\Debug\FireHydrant")
DESIGN_4K = ROOT / r"scratch\a6700-open-gate-test\windows\tools\modding\designs\ogfile2560_full_a6700_v1.json"
LIBMPR_BIN = ROOT / r"research\cpdex\extracted_firmware_transport\libmpr.so"
AVCAM_BIN = ROOT / r"research\cpdex\avcam_phys_probe_v1\current_av-cam.bin"
OUT_H = Path(__file__).resolve().parent / "al3k_tables.h"

W = 3072
H = 2048
STRIDE = 4608       # 3072 * 1.5
VCORE0 = H // 2     # 1024

WH_OLD = struct.pack("<HH", 3840, 2160)
WH_NEW = struct.pack("<HH", W, H)
WH32_OLD = struct.pack("<II", 3840, 2160)
WH32_NEW = struct.pack("<II", W, H)


def fmt_hex_padded(b: bytes, max_len: int) -> str:
    assert 0 < len(b) <= max_len, f"len={len(b)} > {max_len}"
    padded = b + b"\x00" * (max_len - len(b))
    return ", ".join(f"0x{x:02x}" for x in padded)


def emit_array(lines: list[str], name: str, items: list[tuple[int, bytes, bytes]], use_u64: bool) -> None:
    max_len = 16 if use_u64 else 48
    st = "al6k_ap_patch_t" if use_u64 else "al6k_cp_patch_t"
    suffix = "ull" if use_u64 else "u"
    lines.append(f"#define {name}_COUNT {len(items)}u")
    lines.append(f"static const {st} {name}[{len(items)}] = {{")
    for addr, o, n in items:
        assert len(o) == len(n) and 0 < len(o) <= max_len
        lines.append(
            f"    {{ 0x{addr:x}{suffix}, {len(o)}u, "
            f"{{ {fmt_hex_padded(o, max_len)} }}, {{ {fmt_hex_padded(n, max_len)} }} }},"
        )
    lines.append("};")
    lines.append("")


def movz_w(rd: int, imm16: int) -> bytes:
    return struct.pack("<I", 0x52800000 | (imm16 << 5) | rd)


def main() -> None:
    d = json.loads(DESIGN_4K.read_text(encoding="utf-8"))
    libmpr = LIBMPR_BIN.read_bytes()
    avcam = AVCAM_BIN.read_bytes()

    # 1. CP RAM: single movie size table word (0x199ecc4: 3840x2160 -> 3072x2048)
    cp_ram: list[tuple[int, bytes, bytes]] = [
        (0x199ecc4, WH_OLD, WH_NEW),
    ]

    # 2. libmpr.so: 5x g_videoParamComb + 9x writer/header movz sites
    mpr_patches: list[tuple[int, bytes, bytes]] = []
    for off in (0x27e594, 0x27e5c4, 0x27e60c, 0x27e63c, 0x27e66c):
        assert libmpr[off : off + 4] == WH_OLD, f"libmpr comb mismatch at {off:#x}"
        mpr_patches.append((off, WH_OLD, WH_NEW))

    # A6700 mp4_meta_sites.py: stsd and pixel aspect compare exact widths.
    # Reuse the unused 7680 case for 3072 and keep UHD profile IDs for both codecs.
    writer_specs = [
        (0x1ec1b8, movz_w(5, 2160), movz_w(5, H)),
        (0x1ec1bc, movz_w(6, 3840), movz_w(6, W)),
        (0x1ec2e8, movz_w(5, 2160), movz_w(5, H)),
        (0x1ec2ec, movz_w(6, 3840), movz_w(6, W)),
        (0x1ed78c, movz_w(1, 7680), movz_w(1, W)),
        (0x1efa00, movz_w(0, 7680), movz_w(0, W)),
        *[(off, bytes.fromhex("20544079"), movz_w(0, 3840))
          for off in (0x1ef400, 0x1ef828, 0x1ef874)],
    ]
    for off, old_b, new_b in writer_specs:
        assert libmpr[off : off + 4] == old_b, f"libmpr writer mismatch at {off:#x}: {libmpr[off:off+4].hex()}"
        mpr_patches.append((off, old_b, new_b))

    # 3. AV-CAM: retain the existing A0 mapping while isolating writer changes.
    av_patches: list[tuple[int, bytes, bytes]] = []
    seen_addrs: set[int] = set()

    def add_av(off: int, old_b: bytes, new_b: bytes) -> None:
        actual = avcam[off : off + len(old_b)]
        assert actual == old_b, f"av-cam mismatch at {off:#x}: got {actual.hex()} want {old_b.hex()}"
        for b in range(off, off + len(old_b)):
            assert b not in seen_addrs, f"overlapping av-cam patch at {b:#x}"
            seen_addrs.add(b)
        av_patches.append((off, old_b, new_b))

    # A3-clip row 1: 8192x4320 code 3 -> 3072x2048 code 23
    add_av(
        0x391580,
        struct.pack("<III", 8192, 4320, 3),
        struct.pack("<III", W, H, 23),
    )

    # A0-unit row 3 is shared with the other OG modes. Codec 14 with a
    # 3072x2048 declaration at 24/25/50p normally selects row 2.
    add_av(
        0x393678,
        bytes.fromhex("00000000730400007604000079040000"),
        bytes.fromhex("7704000086040000740400007a040000"),
    )

    # A1-desc rows
    for p in d["patches"]:
        if p["kind"] != "A1-desc":
            continue
        off = int(p["file_off"], 16)
        old_b = bytes.fromhex(p["old"])
        new_b = bytes.fromhex(p["new"])
        if len(old_b) == 2 and old_b == bytes.fromhex("7008"):
            # Expand height-only patch to (W, H) at off - 2
            add_av(off - 2, WH_OLD, WH_NEW)
        elif len(old_b) == 10 and old_b.endswith(WH_OLD):
            add_av(off, old_b, new_b[:6] + WH_NEW)
        elif len(old_b) == 8:
            add_av(off, old_b, new_b)
        else:
            raise AssertionError(f"unexpected A1-desc patch: {p}")

    # A2-profile rows
    for p in d["patches"]:
        if p["kind"] != "A2-profile":
            continue
        off = int(p["file_off"], 16)
        note = p["note"]
        if "+0x06" in note:
            base = off - 0x06
            add_av(base + 0x04, WH_OLD, WH_NEW)
            old_stride = avcam[base + 0x4c : base + 0x50]
            assert old_stride == struct.pack("<I", 5760), f"unexpected stride at {base+0x4c:#x}"
            add_av(base + 0x4c, old_stride, struct.pack("<I", STRIDE))
        elif "+0x38" in note:
            add_av(off - 0x04, WH32_OLD, WH32_NEW)
        elif "+0x56" in note:
            old_vc = avcam[off : off + 2]
            vc_val = struct.unpack("<H", old_vc)[0]
            assert vc_val in (0, 1072, 1088), f"unexpected vcore0={vc_val} at {off:#x}"
            assert old_vc == bytes.fromhex(p["old"]), f"vcore0 json mismatch at {off:#x}"
            add_av(off, old_vc, struct.pack("<H", VCORE0))
        elif "+0x90" in note:
            add_av(off - 2, WH_OLD, WH_NEW)
        elif "+0x8c" in note:
            add_av(off - 2, WH_OLD, WH_NEW)
        else:
            raise AssertionError(f"unexpected A2-profile patch: {p}")

    # NTSC 29.97p (cr=2): 31 descriptors (11 XAVC S + 15 XAVC HS + 5 XAVC S-I)
    desc_base = 0x3936E8
    desc_stride = 0x90
    ndesc = (0x3ABA78 - desc_base) // desc_stride
    es_avc: dict[int, int] = {}
    es_hevc: dict[int, int] = {}
    for eb in range(0x3ABA78, 0x3D6D78, 0x100):
        k = struct.unpack_from("<I", avcam, eb + 0x20)[0]
        if eb < 0x3C3078:
            es_avc[k] = eb
        else:
            es_hevc[k] = eb
    key_users: dict[tuple[bool, int], list[int]] = {}
    for idx in range(ndesc):
        b = desc_base + idx * desc_stride
        c = struct.unpack_from("<I", avcam, b)[0]
        k = struct.unpack_from("<I", avcam, b + 0x28)[0]
        key_users.setdefault((c == 14, k), []).append(idx)

    cr2_count = 0
    for idx in range(ndesc):
        b = desc_base + idx * desc_stride
        codec, _in_r, cr, _f0c = struct.unpack_from("<4I", avcam, b)
        w_d, h_d = struct.unpack_from("<HH", avcam, b + 0x7E)
        if codec not in (4, 14, 24) or cr != 2 or (w_d, h_d) != (3840, 2160):
            continue
        key = struct.unpack_from("<I", avcam, b + 0x28)[0]
        is_hevc = codec == 14
        assert len(key_users[(is_hevc, key)]) == 1, f"shared 30p profile key={key}"
        eb = es_hevc[key] if is_hevc else es_avc[key]
        add_av(b + 0x7E, WH_OLD, WH_NEW)
        add_av(eb + 0x04, WH_OLD, WH_NEW)
        add_av(eb + 0x4C, struct.pack("<I", 5760), struct.pack("<I", STRIDE))
        add_av(eb + 0x34, WH32_OLD, WH32_NEW)
        vc0 = struct.unpack_from("<H", avcam, eb + 0x56)[0]
        if vc0 != 0:
            assert vc0 in (1072, 1088), f"unexpected 30p vcore0={vc0} at {eb+0x56:#x}"
            add_av(eb + 0x56, struct.pack("<H", vc0), struct.pack("<H", VCORE0))
        add_av(eb + (0x8A if is_hevc else 0x8E), WH_OLD, WH_NEW)
        cr2_count += 1
    assert cr2_count == 31, f"expected 31 NTSC 29.97p descriptors, got {cr2_count}"

    lines = [
        "/* Auto-generated by gen_og3k_tables.py for 3K OpenGate (3072x2048). Do not edit. */",
        "#ifndef AL3K_TABLES_H",
        "#define AL3K_TABLES_H",
        "",
    ]
    emit_array(lines, "AL3K_CP_RAM", cp_ram, use_u64=False)
    emit_array(lines, "AL3K_LIBMPR", mpr_patches, use_u64=True)
    emit_array(lines, "AL3K_AVCAM", av_patches, use_u64=True)
    lines.append("#endif /* AL3K_TABLES_H */")
    lines.append("")

    OUT_H.write_text("\n".join(lines), encoding="utf-8")
    print(f"Wrote {OUT_H}")
    print(f"  AL3K_CP_RAM: {len(cp_ram)} entries")
    print(f"  AL3K_LIBMPR: {len(mpr_patches)} entries")
    print(f"  AL3K_AVCAM:  {len(av_patches)} entries (verified non-overlapping against current_av-cam.bin)")


if __name__ == "__main__":
    main()
