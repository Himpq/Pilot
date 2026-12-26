"""Offline verification for og2k_375m_si.h (2K OG PAL 100p 375M S-I + Row 2 100M).

Checks:
  1. Parses kOg2k375mMpr and kOg2k375mAvcam directly from og2k_375m_si.h.
  2. Verifies zero duplicate/overlapping entries and zero overlap with
     apply_og2k_ap (kOg2kMainLibmpr), apply_og_proxy_ap (kOgProxyLibmpr),
     and og_playback.c libmpr sites.
  3. When local firmware dumps (libmpr.so, current_av-cam.bin) are present:
     - Checks every stock word/byte against firmware (and base 2K OG AV-CAM).
     - Runs Unicorn ARM64 emulation covering:
         * AV-CAM Row 1 (375M S-I) mode=0 & mode=240
         * AV-CAM Row 2 (60M -> 100M 4:2:0 8-bit) identical to stock 100M 1920x1280
         * libmpr SetEnterRecInfo & SetRecStartInfo VQ==0x0C gating
         * libmpr track_cfg / AVC_lvl / PROF for Row 1 & Row 2
         * libmpr RecAttribute, pconv::GetVideoBitrate, GetBitrateFromPQ
         * libmpr PAL 4K/HD S-I untouched
"""
from __future__ import annotations

import pathlib
import re
import struct
import sys

ROOT = pathlib.Path(__file__).resolve().parents[1]
REPO = ROOT.parents[2]
HDR = ROOT / "og2k_375m_si.h"
VMOD = ROOT / "pilot_video_modes.c"
PB_C = ROOT / "og_playback.c"
LM_PATH = REPO / "research" / "cpdex" / "extracted_firmware_transport" / "libmpr.so"
AV_PATH = REPO / "research" / "cpdex" / "avcam_phys_probe_v1" / "current_av-cam.bin"


def parse_mpr_table(txt: str) -> list[tuple[int, int, int]]:
    m = re.search(r"kOg2k375mMpr\[\]\s*=\s*\{(.*?)\n\};", txt, re.S)
    assert m, "kOg2k375mMpr not found"
    rows = []
    for mm in re.finditer(r"\{\s*0x([0-9a-fA-F]+)ULL,\s*0x([0-9a-fA-F]+)u,\s*0x([0-9a-fA-F]+)u\s*\}", m.group(1)):
        rows.append((int(mm.group(1), 16), int(mm.group(2), 16), int(mm.group(3), 16)))
    assert len(rows) == 45, f"expected 45 libmpr words, got {len(rows)}"
    return rows


def parse_avcam_table(txt: str) -> list[tuple[int, int, bytes, bytes]]:
    m = re.search(r"kOg2k375mAvcam\[\]\s*=\s*\{(.*?)\n\};", txt, re.S)
    assert m, "kOg2k375mAvcam not found"
    rows = []
    for mm in re.finditer(
        r"\{\s*0x([0-9a-fA-F]+)u,\s*(\d+)u,\s*\{([^}]*)\},\s*\{([^}]*)\}\s*\}",
        m.group(1),
    ):
        off = int(mm.group(1), 16)
        ln = int(mm.group(2))
        old = bytes(int(x, 16) for x in re.findall(r"0x[0-9a-fA-F]+", mm.group(3)))
        new = bytes(int(x, 16) for x in re.findall(r"0x[0-9a-fA-F]+", mm.group(4)))
        assert len(old) == ln and len(new) == ln and ln <= 24
        rows.append((off, ln, old, new))
    assert rows, "empty kOg2k375mAvcam"
    return rows


def parse_u32_list(txt: str, name: str) -> set[int]:
    m = re.search(rf"{name}\[\]\s*=\s*\{{(.*?)\n\s*\}};", txt, re.S)
    assert m, f"{name} not found"
    return {int(x, 16) for x in re.findall(r"0x([0-9a-fA-F]+)ULL", m.group(1))}


def check_overlaps(mpr_rows: list[tuple[int, int, int]], av_rows: list[tuple[int, int, bytes, bytes]]) -> None:
    vmod_txt = VMOD.read_text(encoding="utf-8")
    pb_txt = PB_C.read_text(encoding="utf-8")

    # Self-overlap
    offs = sorted(o for o, _, _ in mpr_rows)
    for a, b in zip(offs, offs[1:]):
        assert a + 4 <= b, f"libmpr self-overlap @ {a:#x} / {b:#x}"
    av_sorted = sorted(av_rows, key=lambda r: r[0])
    for (a, ln, _, _), (b, _, _, _) in zip(av_sorted, av_sorted[1:]):
        assert a + ln <= b, f"avcam self-overlap @ {a:#x} / {b:#x}"
        assert 0x393000 <= a and a + ln <= 0x3B3000, f"avcam out of mmap window @ {a:#x}"

    main_offs = parse_u32_list(vmod_txt, "kOg2kMainLibmpr")
    proxy_offs = parse_u32_list(vmod_txt, "kOgProxyLibmpr")
    pb_offs = {int(x, 16) for x in re.findall(r"0x(15[eE]4[0-9a-fA-F]{2}|2[aA][aAbB][0-9a-fA-F]{3})", pb_txt)}

    for o, _, _ in mpr_rows:
        assert o not in main_offs, f"overlap with kOg2kMainLibmpr @ {o:#x}"
        assert o not in proxy_offs, f"overlap with kOgProxyLibmpr @ {o:#x}"
        assert all(not (o < p + 4 and p < o + 4) for p in pb_offs), f"overlap with og_playback.c @ {o:#x}"
        assert o + 4 <= 0x291484, f"libmpr offset exceeds R-X/data bound @ {o:#x}"

    print(f"[OVERLAP] PASS: {len(mpr_rows)} libmpr words, {len(av_rows)} avcam chunks, 0 collisions")


def verify_with_firmware(mpr_rows: list[tuple[int, int, int]], av_rows: list[tuple[int, int, bytes, bytes]]) -> None:
    from capstone import CS_ARCH_ARM64, CS_MODE_ARM, Cs
    from unicorn import UC_ARCH_ARM64, UC_HOOK_CODE, UC_MODE_ARM, Uc
    from unicorn import arm64_const as A64

    lm_orig = LM_PATH.read_bytes()
    av_orig = AV_PATH.read_bytes()

    # Check stock libmpr words
    for off, stock, patch in mpr_rows:
        got = struct.unpack_from("<I", lm_orig, off)[0]
        assert got == stock, f"libmpr stock mismatch @ {off:#x}: {got:#010x} != {stock:#010x}"
        assert stock != patch

    # Build base 2K OG av-cam image (apply_og_avcam_ex(1, 1))
    av_base2k = bytearray(av_orig)
    for i in range(689):
        off = 0x3936E8 + i * 0x90
        w, h = struct.unpack_from("<HH", av_base2k, off + 0x7E)
        if w == 1920 and h == 1080:
            struct.pack_into("<H", av_base2k, off + 0x80, 1280)
    for idx in range(374):
        off = 0x3ABA78 + idx * 0x100
        w, h = struct.unpack_from("<HH", av_base2k, off + 4)
        if w == 1920 and h == 1080:
            struct.pack_into("<H", av_base2k, off + 6, 1280)
            struct.pack_into("<I", av_base2k, off + 0x38, 1280)
            struct.pack_into("<H", av_base2k, off + 0x90, 1280)
            if struct.unpack_from("<H", av_base2k, off + 0x56)[0] == 0x0210:
                struct.pack_into("<H", av_base2k, off + 0x56, 0x0280)
            if av_base2k[off + 0xA7] < 52:
                av_base2k[off + 0xA7] = 52

    av_si = bytearray(av_base2k)
    for off, ln, old, new in av_rows:
        assert av_base2k[off : off + ln] == old, f"avcam stock mismatch @ {off:#x}"
        av_si[off : off + ln] = new

    # AV-CAM emulation
    def emu_avcam(img: bytes, id0: int, mode_v: int, brc: int, c422: int, b10: int, exp_cc: int, exp_es_id: int, exp_es_off: int) -> bytes:
        av_va = 0xFFFFFFC001000000
        uc = Uc(UC_ARCH_ARM64, UC_MODE_ARM)
        uc.reg_write(A64.UC_ARM64_REG_CPACR_EL1, 3 << 20)
        uc.mem_map(av_va, 0xE00000)
        uc.mem_write(av_va, img)
        uc.mem_map(0x20000000, 0x20000)
        uc.mem_map(0x30000000, 0x40000)
        av_ret = av_va + 0xDFFF00
        for stb in (0x27B850, 0x27B890):
            uc.mem_write(av_va + stb, struct.pack("<I", 0xD65F03C0))
        for stb in (0x279CF0, 0x246AB0, 0x246B08):
            uc.mem_write(av_va + stb, struct.pack("<II", 0x52800000, 0xD65F03C0))

        def _libc(u: Uc, addr: int, _sz: int, _ud: object) -> None:
            rel = addr - av_va
            if rel == 0x27BDC4:
                u.mem_write(u.reg_read(A64.UC_ARM64_REG_X0), bytes([u.reg_read(A64.UC_ARM64_REG_W1) & 0xFF]) * u.reg_read(A64.UC_ARM64_REG_X2))
                u.reg_write(A64.UC_ARM64_REG_PC, u.reg_read(A64.UC_ARM64_REG_LR))
            elif rel == 0x27BDAC:
                u.mem_write(u.reg_read(A64.UC_ARM64_REG_X0), bytes(u.mem_read(u.reg_read(A64.UC_ARM64_REG_X1), u.reg_read(A64.UC_ARM64_REG_X2))))
                u.reg_write(A64.UC_ARM64_REG_PC, u.reg_read(A64.UC_ARM64_REG_LR))

        uc.hook_add(UC_HOOK_CODE, _libc, begin=av_va + 0x27BDAC, end=av_va + 0x27BDC8)

        req_b = bytearray(0x100)
        struct.pack_into("<HH", req_b, 0x08, 1920, 1280)
        struct.pack_into("<II", req_b, 0x18, id0, mode_v)
        struct.pack_into("<II", req_b, 0x20, 0, 0x08)
        struct.pack_into("<I", req_b, 0x38, brc)
        struct.pack_into("<III", req_b, 0x74, 0, c422, b10)
        struct.pack_into("<II", req_b, 0x88, 1, 0xA)
        uc.mem_write(0x30000000, b"\x00" * 0x1200)
        uc.mem_write(0x30002000, bytes(req_b))
        uc.reg_write(A64.UC_ARM64_REG_SP, 0x20010000)
        uc.reg_write(A64.UC_ARM64_REG_LR, av_ret)
        uc.reg_write(A64.UC_ARM64_REG_X0, 0x30000000)
        uc.reg_write(A64.UC_ARM64_REG_X1, 0x30002000)
        uc.emu_start(av_va + 0x2248C0, av_ret, count=50000)
        assert uc.reg_read(A64.UC_ARM64_REG_W0) == exp_cc

        uc.mem_write(0x30000000, b"\x00" * 0x10000)
        uc.reg_write(A64.UC_ARM64_REG_SP, 0x20010000)
        uc.reg_write(A64.UC_ARM64_REG_LR, av_ret)
        uc.reg_write(A64.UC_ARM64_REG_X0, 0x30000000)
        uc.reg_write(A64.UC_ARM64_REG_X1, exp_es_id)
        uc.reg_write(A64.UC_ARM64_REG_X2, 1)
        uc.emu_start(av_va + 0x224BAC, av_ret, count=50000)
        assert struct.unpack_from("<Q", uc.mem_read(0x3000DFF8, 8), 0)[0] == av_va + exp_es_off

        in_b = bytearray(0x200)
        struct.pack_into("<I", in_b, 0xCC, 1)
        struct.pack_into("<H", in_b, 0xE0, 1920)
        struct.pack_into("<HH", in_b, 0xE8, 1920, 1280)
        struct.pack_into("<III", in_b, 0xF4, 1, 0, 1)
        uc.mem_write(0x30000000, b"\x00" * 0x10000)
        uc.mem_write(0x3000E128, struct.pack("<I", id0))
        uc.mem_write(0x3000DFF8, struct.pack("<Q", av_va + exp_es_off))
        uc.mem_write(0x30018000, bytes(in_b))
        uc.mem_write(0x30019000, b"\x00" * 0x100)
        uc.mem_write(0x3001A000, b"\x00" * 0x200)
        uc.reg_write(A64.UC_ARM64_REG_SP, 0x20010000)
        uc.reg_write(A64.UC_ARM64_REG_LR, av_ret)
        uc.reg_write(A64.UC_ARM64_REG_X0, 0x30000000)
        uc.reg_write(A64.UC_ARM64_REG_X1, 0x30018000)
        uc.reg_write(A64.UC_ARM64_REG_X2, 0x30019000)
        uc.reg_write(A64.UC_ARM64_REG_X3, 0x3001A000)
        uc.emu_start(av_va + 0x220604, av_ret, count=50000)
        assert uc.reg_read(A64.UC_ARM64_REG_W0) == 1
        return bytes(uc.mem_read(0x3001A000, 0x1A0))

    e0 = emu_avcam(bytes(av_si), 0x18, 0, 0x09, 1, 1, 11, 51, 0x3AC478)
    e1 = emu_avcam(bytes(av_si), 0x18, 240, 0x09, 1, 1, 95, 104401, 0x3B1878)
    assert e0 == e1
    assert struct.unpack_from("<H", e0, 0x0C)[0] == 640
    assert struct.unpack_from("<I", e0, 0x14)[0] == 0x0039B000
    for mode_v, cc2, id2, es2, cc1, id1, es1 in (
        (0, 13, 53, 0x3AC678, 11, 51, 0x3AC478),
        (240, 97, 104403, 0x3B1A78, 95, 104401, 0x3B1878),
    ):
        assert emu_avcam(bytes(av_si), 0x04, mode_v, 0x21, 0, 0, cc2, id2, es2) == emu_avcam(
            bytes(av_base2k), 0x04, mode_v, 0x1A, 0, 0, cc1, id1, es1
        )
    print("[AVCAM EMU] PASS: Row1 375M S-I + Row2 100M identical to stock 100M")

    # libmpr emulation (base 2K OG + kOg2k375mMpr)
    e_phoff = struct.unpack_from("<Q", lm_orig, 32)[0]
    e_phentsize, e_phnum = struct.unpack_from("<HH", lm_orig, 54)
    mem = bytearray(0x400000)
    for i in range(e_phnum):
        p_type, _pf, p_off, p_va, _pp, p_fsz, _pmsz, _pa = struct.unpack_from("<IIQQQQQQ", lm_orig, e_phoff + i * e_phentsize)
        if p_type == 1:
            mem[p_va : p_va + p_fsz] = lm_orig[p_off : p_off + p_fsz]
    for off, val in [
        (0x27E5AC, 0x05000780), (0x27E5DC, 0x05000780), (0x27E624, 0x05000780),
        (0x27E684, 0x05000780), (0x1EC180, 0x5280A005), (0x1EBDA4, 0x7114001F),
    ]:
        struct.pack_into("<I", mem, off, val)
    for off, _stock, patch in mpr_rows:
        struct.pack_into("<I", mem, off, patch)

    md = Cs(CS_ARCH_ARM64, CS_MODE_ARM)
    for off, _stock, patch in mpr_rows:
        if off < 0x270000:
            assert list(md.disasm(struct.pack("<I", patch), off)), f"invalid insn @ {off:#x}"

    def run_lm(pc: int, regs: dict[int, int], mem_init: dict[int, bytes] | None = None, stop: int = 0x3000000) -> Uc:
        uc = Uc(UC_ARCH_ARM64, UC_MODE_ARM)
        uc.mem_map(0, len(mem))
        uc.mem_write(0, bytes(mem))
        uc.mem_map(0x1000000, 0x100000)
        uc.mem_map(0x2000000, 0x10000)
        uc.mem_map(0x3000000, 0x1000)
        if mem_init:
            for a, d in mem_init.items():
                uc.mem_write(a, d)
        uc.reg_write(A64.UC_ARM64_REG_SP, 0x10FF000)
        uc.reg_write(A64.UC_ARM64_REG_X30, 0x3000000)
        for r, v in regs.items():
            uc.reg_write(r, v)
        uc.emu_start(pc, stop, count=500)
        return uc

    for fn_pc in (0x0B9E04, 0x0BA010):
        for vpc_in, vq_in, fr_in, exp_vpc, exp_vq in (
            (1, 0x0C, 8, 10, 0x11),
            (1, 0x0A, 8, 1, 0x0A),
            (1, 0x0C, 4, 1, 0x0C),
            (10, 0x14, 4, 10, 0x14),
        ):
            mri = bytearray(0x200)
            struct.pack_into("<III", mri, 0x1CC, vpc_in, vq_in, fr_in)
            stk = bytearray(0x200)
            struct.pack_into("<Q", stk, 0x08, 0x3000000)
            u = run_lm(
                fn_pc,
                {A64.UC_ARM64_REG_SP: 0x10FF000, A64.UC_ARM64_REG_X19: 0x2000000, A64.UC_ARM64_REG_X22: 0, A64.UC_ARM64_REG_X23: 0},
                {0x2000000: bytes(mri), 0x10FF000: bytes(stk)},
            )
            assert struct.unpack_from("<II", bytes(u.mem_read(0x20001CC, 8))) == (exp_vpc, exp_vq)

    for typ, vq, exp_br, exp_ch, exp_dp, exp_si, exp_prof in (
        (10, 0x11, 375000, 2, 10, 1, 0x007A1034),
        (1, 0x0A, 100000, 1, 8, 0, 0x01640033),
    ):
        inp = bytearray(0x40)
        struct.pack_into("<I", inp, 0x0C, typ)
        struct.pack_into("<I", inp, 0x14, vq)
        struct.pack_into("<I", inp, 0x18, 8)
        out = bytes(run_lm(0x1EC14C, {A64.UC_ARM64_REG_X0: 0x2000000, A64.UC_ARM64_REG_X1: 0x2000100}, {0x2000100: bytes(inp)}).mem_read(0x2000000, 0x60))
        br0, br1 = struct.unpack_from("<II", out, 0x28)
        ch, dp = struct.unpack_from("<II", out, 0x30)
        fps_fx = struct.unpack_from("<I", out, 0x38)[0]
        h, w = struct.unpack_from("<HH", out, 0x40)
        si = struct.unpack_from("<I", out, 0x4C)[0]
        assert (w, h, br0, br1, ch, dp, fps_fx, si) == (1920, 1280, exp_br, exp_br, exp_ch, exp_dp, 0x640000, exp_si)

        st_p = bytearray(0x40)
        struct.pack_into("<I", st_p, 0x0C, 0x61766331)
        struct.pack_into("<I", st_p, 0x14, br0)
        struct.pack_into("<I", st_p, 0x18, ch)
        struct.pack_into("<I", st_p, 0x1C, dp)
        struct.pack_into("<I", st_p, 0x24, fps_fx)
        struct.pack_into("<H", st_p, 0x28, h)
        struct.pack_into("<H", st_p, 0x2A, w)
        struct.pack_into("<I", st_p, 0x34, si)
        up = run_lm(0x1EF3D4, {A64.UC_ARM64_REG_X1: 0x2000100, A64.UC_ARM64_REG_X2: 0x2000200}, {0x2000100: bytes(st_p)})
        assert (up.reg_read(A64.UC_ARM64_REG_X0) & 0xFFFFFFFF) == 0
        assert struct.unpack("<I", bytes(up.mem_read(0x2000200, 4)))[0] == exp_prof

    assert (run_lm(0x0F4A1C, {}, stop=0x0F4920).reg_read(A64.UC_ARM64_REG_W0) & 0xFFFFFFFF) == 100000
    assert (run_lm(0x0F4A64, {}, stop=0x0F4A6C).reg_read(A64.UC_ARM64_REG_W0) & 0xFFFFFFFF) == 375000
    assert (run_lm(0x27649C, {A64.UC_ARM64_REG_W0: 0x0A}).reg_read(A64.UC_ARM64_REG_W0) & 0xFFFFFFFF) == 100000
    assert (run_lm(0x27649C, {A64.UC_ARM64_REG_W0: 0x11}).reg_read(A64.UC_ARM64_REG_W0) & 0xFFFFFFFF) == 375000
    assert (run_lm(0x1624EC, {A64.UC_ARM64_REG_X0: 0x2000000, A64.UC_ARM64_REG_W1: 0x33}).reg_read(A64.UC_ARM64_REG_W0) & 0xFFFF) == 100
    assert (run_lm(0x1624EC, {A64.UC_ARM64_REG_X0: 0x2000000, A64.UC_ARM64_REG_W1: 0x32}).reg_read(A64.UC_ARM64_REG_W0) & 0xFFFF) == 90
    assert (run_lm(0x1624EC, {A64.UC_ARM64_REG_X0: 0x2000000, A64.UC_ARM64_REG_W1: 0x59}).reg_read(A64.UC_ARM64_REG_W0) & 0xFFFF) == 375
    assert (run_lm(0x1624EC, {A64.UC_ARM64_REG_X0: 0x2000000, A64.UC_ARM64_REG_W1: 0x58}).reg_read(A64.UC_ARM64_REG_W0) & 0xFFFF) == 520
    for br_k, exp_l in ((500000, 0x34), (250000, 0x33), (300000, 0x33), (185000, 0x2A)):
        st = bytearray(0x40)
        struct.pack_into("<I", st, 0x0C, 0x61766331)
        struct.pack_into("<I", st, 0x10, br_k)
        struct.pack_into("<I", st, 0x34, 1)
        assert (run_lm(0x1EBD74, {A64.UC_ARM64_REG_X1: 0x2000100}, {0x2000100: bytes(st)}).reg_read(A64.UC_ARM64_REG_X0) & 0xFFFFFFFF) == exp_l
    print("[LIBMPR EMU] PASS: VQ==0x0C gate, Row1 375M S-I, Row2 100M, PAL S-I untouched")


def main() -> int:
    txt = HDR.read_text(encoding="utf-8")
    mpr_rows = parse_mpr_table(txt)
    av_rows = parse_avcam_table(txt)
    check_overlaps(mpr_rows, av_rows)
    if LM_PATH.exists() and AV_PATH.exists():
        verify_with_firmware(mpr_rows, av_rows)
    else:
        print("[WARN] local firmware dumps not found; skipped Unicorn emulation")
    print("ALL OG2K 375M S-I TESTS PASSED")
    return 0


if __name__ == "__main__":
    sys.exit(main())
