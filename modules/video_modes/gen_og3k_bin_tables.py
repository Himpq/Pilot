#!/usr/bin/env python3
"""Generate modules/video_modes/al3k_bin_tables.h for 3K Bin OpenGate (3072x2048 3:2).

Implements true 2x2 pixel-binned 3072x2048 Open Gate via IMX684 mode 0x5002
(idx=19, COLMAP=6, H-decimator OFF, 11-bit ADC, ~9.58 ms readout) supporting:
  - NTSC: 59.94p / 29.97p (TBL_TNTSC[19]: H=326, V=3680, +1*19/46 -> 59.9401 Hz)
  - PAL:  100.00p (idx=0 0x07e0: TBL_TPAL[21] H=326, V=2208, +1*2/23 -> 100.0000 Hz)
          50.00p / 25.00p (TBL_TPAL[19]: H=326, V=4416, +1*2/23 -> 50.0000 Hz)
  - Codecs: XAVC S 4K (codec=4, incl. PAL 100p) + XAVC S-I 4K (codec=24) (62 CC+ES descriptors)

All CP RO patches are chunked to <= 48 B (al6k_cp_patch_t), AP/AV-CAM patches
to <= 16 B (al6k_ap_patch_t), and DRVREC 6-mode diffs are computed by executing
Sony's exact CP calculator (0x003910E8) in ARM32 Unicorn for both PAL and NTSC.

Reuses AL6K_LCD_CP_RO (10 sites) from al6k_tables.h and emits the 10 extra
3:2 Live-View / RcCalc / Distortion-aspect / ZPD-to-Face rcout_x sites in AL3K_BIN_S16_EXTRA.
"""
from __future__ import annotations

import hashlib
import os
import re
import struct
from pathlib import Path

from capstone import CS_ARCH_ARM, CS_MODE_THUMB, Cs
from unicorn import UC_ARCH_ARM, UC_ARCH_ARM64, UC_HOOK_CODE, UC_MODE_ARM, UC_MODE_THUMB, Uc, UcError
from unicorn import arm64_const as A64
from unicorn import arm_const as A

MOD_DIR = Path(__file__).resolve().parent
WS_ROOT = Path(os.environ.get("FIREHYDRANT_ROOT", r"f:\Code\Debug\FireHydrant"))

CP_BIN = Path(os.environ.get("A6700_CPAPP_BIN", str(WS_ROOT / r"fl2_fl3\backups\cpapp-b.stock.bin")))
AVCAM_BIN = Path(os.environ.get("A6700_AVCAM_BIN", str(WS_ROOT / r"research\cpdex\avcam_phys_probe_v1\current_av-cam.bin")))
LIBMPR_BIN = Path(os.environ.get("A6700_LIBMPR_BIN", str(WS_ROOT / r"research\cpdex\extracted_firmware_transport\libmpr.so")))
OUT_H = MOD_DIR / "al3k_bin_tables.h"

CP_BASE = 0x00108000
CP_EXEC_END = 0x011D8000

SHA256_EXPECTED = {
    "cpapp": "61b7fe5c0ce227ea865d799b81fe77ae359b7c5dcd39d13c9c2241d9cad23559",
    "avcam": "d31bdf03e736da47a1195170e8a72a00a3559ee594ac99799e070d5fa30080ad",
    "libmpr": "95756ae25a7ca0fbf226918cba37409e0b8c619d28fba8a11e3c73c4800eb99d",
}

# Exact A6700 FW 2.00 drvparam calculator constants
DRVPARAM_INIT = (0x9709C0, 0x970AF6)
DRVPARAM_CALC = 0x3910E8
DRVPARAM_STUBS = (0xB287B4,)
DRVPARAM_CFG_OFF = 0x54C
DRVPARAM_MODES = 31
DRVPARAM_FIELDS = {
    0x00: 0x00DC8E6C,
    0x08: 0x00DC7B5C,
    0x10: 0x025DABCC,
    0x14: 0x00DC7BD8,
    0x18: 0x00EB4CBE,
    0x1C: 0x00DC8ADC,
    0x20: 0x00EB55F6,
    0x24: 0x00DC7E44,
    0x28: 0x00DC81A8,
    0x2C: 0x00DC831C,  # NTSC timing table
    0x30: 0x00DC8604,  # PAL timing table
    0x34: 0x00EB4CC2,
    0x38: 0x00EB515C,
    0x3C: 0x00DC88EC,
    0x40: 0x00DC8E40,
    0x44: 0x00EB57A8,
}
RUNTIME_DRVREC_BYTES = {0xAF, 0xD5, 0xE6, 0x102, 0x119, 0x11B, 0x141, 0x152, 0x16E, 0x16F}

OUT_W = 3072
OUT_H_PX = 2048
STRIDE = 4608
VCORE0 = 1024
WH_3072X2048 = (OUT_H_PX << 16) | OUT_W  # 0x08000C00

TARGET_IDXS = (0, 1, 2, 3, 4, 5, 6, 7)
TARGET_MIDS = (0x07E0, 0x07E2, 0x0820, 0x0830, 0x0880, 0x0890, 0x08C0, 0x08D0)
SRC_IDX = 19  # 0x5002 (true 2x2 binned, COLMAP=6)
PAL_100P_TIMING_IDX = 21  # 0x5200 (H=326, V=2208, +1*2/23 -> exact 100.0000 Hz, 92-line VBLANK)

TBL_IDS = 0x00DC7B5C
TBL_CROP = 0x00DC7BD8
TBL_T28 = 0x00DC7E44
TBL_T1C = 0x00DC81A8
TBL_TNTSC = 0x00DC831C
TBL_TPAL = 0x00DC8604
TBL_T24 = 0x00DC88EC
TBL_T3C = 0x00DC8ADC
TBL_S0 = 0x00EB4CC2
TBL_S1 = 0x00EB515C
TBL_LC = 0x00EB55F6
TBL_RO = 0x00EB57A8
GEO_5002_VA = 0x00D77468
TBL_GEO = 0x00D77390
TBL_ZPD = 0x00DCC8E0
ZPD_5002_VA = 0x00DCC978
TBL_COLMAP = 0x010CE250
STP_BLK1_BASE = 0x0119FF90
STP_SLOT_3K = 13
DRVREC_STRIDE = 0x170

# ALL SIX ZPD_sel (0x00793D9A) MOVW redirects -> 0x5002 ZPD structs (0x00D4C89C, 0x00D4CB0C)
# Covers 0x07e0/0x07e2 (idx 0..1) and 0x0820..0x08d0 (idx 2..7).
ZPD_SEL_REDIRECTS = (
    (0x00793F02, bytes.fromhex("4af6cc50"), bytes.fromhex("4cf60c30"), "movw r0, #0xcb0c"),
    (0x00793F8E, bytes.fromhex("4af6ec00"), bytes.fromhex("4cf60c30"), "movw r0, #0xcb0c"),
    (0x00793FE4, bytes.fromhex("4af65c30"), bytes.fromhex("4cf69c00"), "movw r0, #0xc89c"),
    (0x00794034, bytes.fromhex("4af27c60"), bytes.fromhex("4cf69c00"), "movw r0, #0xc89c"),
    (0x0079407E, bytes.fromhex("4bf2ac20"), bytes.fromhex("4cf60c30"), "movw r0, #0xcb0c"),
    (0x007940D4, bytes.fromhex("4bf23c00"), bytes.fromhex("4cf69c00"), "movw r0, #0xc89c"),
)

# Always-on playback ranges (must never overlap)
PB_AV_RANGES = [
    (0x0FC4EC, 4), (0x0FC5E8, 4),
    (0x115D7C, 60), (0x115DE8, 4),
    (0x217578, 4), (0x217584, 4), (0x2175F4, 4), (0x217600, 4),
    (0x236AC4, 4), (0x236B88, 4), (0x236F10, 4), (0x23A3F4, 4),
    (0x23E518, 48), (0xC00350, 56),
]
PB_LM_RANGES = [
    (0x15E4C0, 20), (0x15E4E0, 16), (0x15E4F0, 16), (0x281EB8, 4),
]
# kLargeOgProxyLibmpr sites in pilot_video_modes.c (must never overlap)
PROXY_LM_RANGES = [
    (0x27E5AC, 4), (0x27E624, 4), (0x27E654, 4), (0x27E69C, 4),
    (0x1EBDA4, 4), (0x1EBF0C, 4),
    (0x1EC180, 4), (0x1EC184, 4), (0x1EC198, 4), (0x1EC19C, 4),
    (0x1EC300, 4), (0x1EC304, 4),
    (0x1ED728, 4), (0x1ED768, 4), (0x1ED81C, 4), (0x1ED934, 4), (0x1ED958, 4),
    (0x1EEB9C, 4), (0x1EEBAC, 4), (0x1EEBB8, 4), (0x1EEBC0, 4),
    (0x1EF404, 4), (0x1EF428, 4), (0x1EF88C, 4), (0x1EF9B8, 4), (0x1EF9E4, 4),
]


def load_fw() -> dict[str, bytes]:
    paths = {"cpapp": CP_BIN, "avcam": AVCAM_BIN, "libmpr": LIBMPR_BIN}
    fw = {k: p.read_bytes() for k, p in paths.items()}
    for k, exp in SHA256_EXPECTED.items():
        got = hashlib.sha256(fw[k]).hexdigest()
        assert got == exp, f"{k} SHA-256 mismatch: {got} != {exp}"
    return fw


def u32b(val: int) -> bytes:
    return struct.pack("<I", val & 0xFFFFFFFF)


def enc_b(pc: int, target: int) -> bytes:
    diff = target - pc
    assert (diff & 3) == 0
    imm26 = diff >> 2
    assert -(1 << 25) <= imm26 < (1 << 25)
    return u32b(0x14000000 | (imm26 & 0x3FFFFFF))


def enc_b_cond(pc: int, target: int, cond: int) -> bytes:
    diff = target - pc
    assert (diff & 3) == 0
    imm19 = diff >> 2
    assert -(1 << 18) <= imm19 < (1 << 18)
    return u32b(0x54000000 | ((imm19 & 0x7FFFF) << 5) | (cond & 0xF))


def enc_cmp_w_imm(rn: int, imm12: int, shift12: int = 0) -> bytes:
    assert 0 <= imm12 <= 0xFFF and shift12 in (0, 1)
    return u32b(0x7100001F | (shift12 << 22) | (imm12 << 10) | (rn << 5))


def enc_movz_w(rd: int, imm16: int, hw: int = 0) -> bytes:
    assert 0 <= imm16 <= 0xFFFF and hw in (0, 1)
    return u32b(0x52800000 | (hw << 21) | (imm16 << 5) | rd)


def enc_nop() -> bytes:
    return u32b(0xD503201F)


def enc_ret() -> bytes:
    return u32b(0xD65F03C0)


def cp_rd(cp: bytes, va: int, n: int) -> bytes:
    off = va - CP_BASE
    assert 0 <= off and off + n <= len(cp)
    return cp[off : off + n]


def diff_chunks(va: int, old_b: bytes, new_b: bytes, max_len: int, merge_gap: int = 16) -> list[tuple[int, bytes, bytes]]:
    """Split (old_b -> new_b) into compact non-overlapping chunks of length <= max_len."""
    assert len(old_b) == len(new_b)
    n = len(old_b)
    raw_spans: list[list[int]] = []
    i = 0
    while i < n:
        if old_b[i] != new_b[i]:
            s = i
            while i < n and old_b[i] != new_b[i]:
                i += 1
            if raw_spans and s - raw_spans[-1][1] <= merge_gap and i - raw_spans[-1][0] <= max_len:
                raw_spans[-1][1] = i
            else:
                raw_spans.append([s, i])
        else:
            i += 1
    out: list[tuple[int, bytes, bytes]] = []
    for s, e in raw_spans:
        pos = s
        while pos < e:
            end = min(pos + max_len, e)
            out.append((va + pos, old_b[pos:end], new_b[pos:end]))
            pos = end
    return out


def build_2stripe_isp_record(
    tmpl: bytes,
    r5002: bytes,
    *,
    is_right: bool,
    ob_l: int, h1: int, dum_l: int, act_w: int, dum_r: int,
    v1: int, ob_t: int, dum_t: int, act_h: int, dum_b: int,
    split: int,
    out_w_l: int, out_w_r: int, out_h: int,
    pad_x: int, pad_outer_l: int, pad_outer_r: int, pad_y: int,
    hstep: int, vstep: int, hst_l: int, hst_r: int, vst: int,
    x_lrc_r: int,
    st6_l: int, st6_r: int, st7_l: int, st7_r: int,
    lrc_in_l: int, lrc_in_r: int,
    copy_5002_s1_pdaf: bool = False,
    w1_l_override: int | None = None,
    x0_r_override: int | None = None,
) -> bytes:
    """Closed-form 2-stripe ISP record builder (bit-exact on stock 07e2/0820/0830 L/R)."""
    assert len(tmpl) == 3000 and len(r5002) == 3000
    buf = bytearray(tmpl)
    def t16(o: int) -> int: return struct.unpack_from("<H", tmpl, o)[0]
    def r5(o: int) -> int: return struct.unpack_from("<H", r5002, o)[0]
    def w16(o: int, v: int) -> None:
        assert 0 <= v <= 0xFFFF, f"ISP +0x{o:03x} out of range: {v}"
        struct.pack_into("<H", buf, o, v)

    W_ob = dum_l + act_w + dum_r
    W_pad = ((W_ob + 63) // 64) * 64
    ex_R = W_pad - W_ob
    H_ob = dum_t + act_h + dum_b
    H_raw = v1 + ob_t + H_ob
    y1 = v1 + ob_t
    y2 = y1 + dum_t

    w1_L = w1_l_override if w1_l_override is not None else (split + 296)
    w0_L = w1_L + ob_l
    x0_R = x0_r_override if x0_r_override is not None else (split - 360 + ob_l)
    w1_R = ob_l + W_ob - x0_R
    w0_R = w1_R + ex_R + ob_l
    st2_L = split
    st2_R = W_ob - split
    st2_R_4c = ((W_ob - split + 7) // 8) * 8
    st4_L = split + 288
    st4_R = W_pad - (split - 352)
    st5_L = split + 256
    st5_R = W_pad - (split - 320)

    out_w = out_w_r if is_right else out_w_l
    lrc_w = out_w + 2 * pad_x + (pad_outer_r if is_right else pad_outer_l)
    lrc_h = out_h + 2 * pad_y
    q_w = out_w // 4
    q_h = out_h // 4
    q_w_l = out_w_l // 4
    q_h_pad = q_h

    w0 = w0_R if is_right else w0_L
    w1 = w1_R if is_right else w1_L
    st2 = st2_R if is_right else st2_L
    st4 = st4_R if is_right else st4_L
    st5 = st5_R if is_right else st5_L
    st6 = st6_r if is_right else st6_l
    st7 = st7_r if is_right else st7_l
    lrc_in = lrc_in_r if is_right else lrc_in_l
    hst = hst_r if is_right else hst_l

    d_h_raw = H_raw - 2202
    d_h_ob = H_ob - 2176
    d_st4 = st4 - 2272
    d_st5 = st5 - 2240
    d_st6 = st6 - 2048
    d_st7 = st7 - 1988
    d_w0 = w0 - 2296
    d_split = split - 1984

    w16(0x000, x0_R if is_right else 0)
    w16(0x004, w0); w16(0x006, H_raw)
    w16(0x008, x0_R if is_right else ob_l); w16(0x00a, y1)
    w16(0x00c, w1); w16(0x00e, H_ob)
    w16(0x010, x0_R if is_right else (ob_l + dum_l)); w16(0x012, y2)
    w16(0x014, w1 - dum_l); w16(0x016, act_h)
    w16(0x01a, ob_l)
    if is_right:
        w16(0x01e, ex_R)
    w16(0x020, split)
    w16(0x022, v1)
    if is_right:
        w16(0x024, x0_R - ob_l)
        w16(0x028, st2_R + ex_R + 8); w16(0x02a, H_ob)
        w16(0x02c, x0_R - ob_l)
        w16(0x030, st2 + 8); w16(0x032, H_ob)
        w16(0x036, dum_t); w16(0x038, st2 + 8 - dum_l); w16(0x03a, act_h)
        w16(0x034, x0_R - ob_l)
        w16(0x040, 0); w16(0x042, ex_R)
        w16(0x044, split)
        w16(0x048, split); w16(0x04c, st2_R_4c); w16(0x04e, H_ob)
        w16(0x050, split); w16(0x054, st2); w16(0x056, H_ob)
        w16(0x058, split); w16(0x05a, dum_t); w16(0x05c, st2 - dum_l); w16(0x05e, act_h)
        w16(0x060, split); w16(0x064, st2 + ex_R); w16(0x066, H_ob)
        w16(0x068, split); w16(0x06c, st2); w16(0x06e, H_ob)
        w16(0x070, split); w16(0x072, dum_t); w16(0x074, st2 - dum_l); w16(0x076, act_h)
        w16(0x07e, ex_R)
        w16(0x080, split); w16(0x084, x0_R)
        w16(0x088, st2_R + ex_R + ob_l); w16(0x08a, H_raw); w16(0x08c, x0_R); w16(0x08e, y1)
        w16(0x090, st2); w16(0x092, H_ob); w16(0x094, x0_R); w16(0x096, y2)
        w16(0x098, st2 - dum_l); w16(0x09a, act_h)
        w16(0x09e, ob_l)
        w16(0x0a2, ex_R); w16(0x0a4, split); w16(0x0a6, v1)
        x_st4_R = W_pad - st4
        x_st5_R = W_pad - st5
        x_st6_R = W_pad - st6
        w16(0x0a8, x_st4_R); w16(0x0ac, st4); w16(0x0ae, H_ob)
        w16(0x0b0, x_st4_R); w16(0x0b4, st4 - ex_R); w16(0x0b6, H_ob)
        w16(0x0b8, x_st4_R); w16(0x0ba, dum_t); w16(0x0bc, st4 - ex_R - dum_l); w16(0x0be, act_h)
        w16(0x0c0, x_st4_R); w16(0x0c4, st4); w16(0x0c6, H_ob)
        w16(0x0c8, x_st4_R); w16(0x0cc, st4 - ex_R); w16(0x0ce, H_ob)
        w16(0x0d0, x_st4_R); w16(0x0d2, dum_t); w16(0x0d4, st4 - ex_R - dum_l); w16(0x0d6, act_h)
        w16(0x0d8, x_st5_R); w16(0x0dc, st5); w16(0x0de, H_ob)
        w16(0x0e0, x_st5_R); w16(0x0e4, st5 - ex_R); w16(0x0e6, H_ob)
        w16(0x0e8, x_st5_R); w16(0x0ea, dum_t); w16(0x0ec, st5 - ex_R - dum_l); w16(0x0ee, act_h)
        w16(0x0f8, x_st5_R); w16(0x0fc, st5); w16(0x0fe, H_ob)
        w16(0x100, x_st5_R); w16(0x104, st5 - ex_R); w16(0x106, H_ob)
        w16(0x108, x_st5_R); w16(0x10a, dum_t); w16(0x10c, st5 - ex_R - dum_l); w16(0x10e, act_h)
        w16(0x110, split); w16(0x114, st2 + ex_R); w16(0x116, H_ob)
        w16(0x118, split); w16(0x11c, st2); w16(0x11e, H_ob)
        w16(0x120, split); w16(0x122, dum_t); w16(0x124, st2 - dum_l); w16(0x126, act_h)
        w16(0x128, x_st6_R); w16(0x12c, st6); w16(0x12e, H_ob)
        w16(0x130, x_st6_R); w16(0x134, st6 - ex_R); w16(0x136, H_ob)
        w16(0x138, x_st6_R); w16(0x13a, dum_t); w16(0x13c, st6 - ex_R - dum_l); w16(0x13e, act_h)
        x_st7_R = W_ob - lrc_in_r
        w16(0x144, x_st7_R)
        w16(0x148, st7); w16(0x14a, H_ob); w16(0x14c, x_st7_R)
        w16(0x150, st7 - 16); w16(0x152, H_ob); w16(0x154, x_st7_R)
        w16(0x156, dum_t); w16(0x158, st7 - 16 - dum_l); w16(0x15a, act_h); w16(0x15c, x_st7_R)
        w16(0x160, lrc_in); w16(0x162, H_ob); w16(0x164, x_st7_R)
        w16(0x168, lrc_in); w16(0x16a, H_ob); w16(0x16c, x_st7_R)
        w16(0x16e, dum_t); w16(0x170, lrc_in - dum_l); w16(0x172, act_h); w16(0x174, x_lrc_r)
    else:
        w16(0x028, st2 + 8); w16(0x02a, H_ob)
        w16(0x030, st2 + 8); w16(0x032, H_ob); w16(0x034, dum_l); w16(0x036, dum_t)
        w16(0x038, st2 + 8 - dum_l); w16(0x03a, act_h)
        w16(0x044, st2)
        w16(0x04c, st2); w16(0x04e, H_ob)
        w16(0x054, st2); w16(0x056, H_ob)
        w16(0x058, dum_l); w16(0x05a, dum_t); w16(0x05c, st2 - dum_l); w16(0x05e, act_h)
        w16(0x064, st2); w16(0x066, H_ob)
        w16(0x06c, st2); w16(0x06e, H_ob)
        w16(0x070, dum_l); w16(0x072, dum_t); w16(0x074, st2 - dum_l); w16(0x076, act_h)
        w16(0x080, st2)
        w16(0x088, st2 + ob_l); w16(0x08a, H_raw); w16(0x08c, ob_l); w16(0x08e, y1)
        w16(0x090, st2); w16(0x092, H_ob); w16(0x094, ob_l + dum_l); w16(0x096, y2)
        w16(0x098, st2 - dum_l); w16(0x09a, act_h)
        w16(0x09e, ob_l)
        w16(0x0a4, st2); w16(0x0a6, v1)
        w16(0x0ac, st4); w16(0x0ae, H_ob)
        w16(0x0b4, st4); w16(0x0b6, H_ob)
        w16(0x0b8, dum_l); w16(0x0ba, dum_t); w16(0x0bc, st4 - dum_l); w16(0x0be, act_h)
        w16(0x0c4, st4); w16(0x0c6, H_ob)
        w16(0x0cc, st4); w16(0x0ce, H_ob)
        w16(0x0d0, dum_l); w16(0x0d2, dum_t); w16(0x0d4, st4 - dum_l); w16(0x0d6, act_h)
        w16(0x0dc, st5); w16(0x0de, H_ob)
        w16(0x0e4, st5); w16(0x0e6, H_ob)
        w16(0x0e8, dum_l); w16(0x0ea, dum_t); w16(0x0ec, st5 - dum_l); w16(0x0ee, act_h)
        w16(0x0fc, st5); w16(0x0fe, H_ob)
        w16(0x104, st5); w16(0x106, H_ob)
        w16(0x108, dum_l); w16(0x10a, dum_t); w16(0x10c, st5 - dum_l); w16(0x10e, act_h)
        w16(0x114, st2); w16(0x116, H_ob)
        w16(0x11c, st2); w16(0x11e, H_ob)
        w16(0x120, dum_l); w16(0x122, dum_t); w16(0x124, st2 - dum_l); w16(0x126, act_h)
        w16(0x12c, st6); w16(0x12e, H_ob)
        w16(0x134, st6); w16(0x136, H_ob)
        w16(0x138, dum_l); w16(0x13a, dum_t); w16(0x13c, st6 - dum_l); w16(0x13e, act_h)
        w16(0x148, st7); w16(0x14a, H_ob); w16(0x14c, 16)
        w16(0x150, st7 - 16); w16(0x152, H_ob); w16(0x154, 16 + dum_l)
        w16(0x156, dum_t); w16(0x158, st7 - 16 - dum_l); w16(0x15a, act_h)
        w16(0x160, lrc_in); w16(0x162, H_ob)
        w16(0x168, lrc_in); w16(0x16a, H_ob); w16(0x16c, dum_l)
        w16(0x16e, dum_t); w16(0x170, lrc_in - dum_l); w16(0x172, act_h)

    w16(0x178, lrc_w); w16(0x17a, lrc_h)
    w16(0x180, lrc_w); w16(0x182, lrc_h)
    if is_right:
        w16(0x174, x_lrc_r); w16(0x17c, x_lrc_r); w16(0x184, x_lrc_r); w16(0x186, pad_y)
    else:
        w16(0x184, pad_x); w16(0x186, pad_y)
    w16(0x188, lrc_w - pad_x); w16(0x18a, out_h)
    w16(0x18c, 0 if is_right else pad_outer_l)
    w16(0x18e, pad_outer_r if is_right else 0)
    w16(0x190, out_w_l if is_right else 0); w16(0x194, out_w); w16(0x196, out_h)
    w16(0x198, out_w_l if is_right else 0); w16(0x19c, out_w); w16(0x19e, out_h)
    w16(0x1a0, out_w_l if is_right else 0); w16(0x1a4, out_w); w16(0x1a6, out_h)
    for base_q in (0x1a8, 0x1b0, 0x1b8):
        w16(base_q, q_w_l if is_right else 0)
        w16(base_q + 4, ((out_w_r + 63) // 64) * 16 if (is_right and base_q == 0x1a8) else q_w)
        w16(base_q + 6, q_h_pad)
    if is_right:
        q_w_l_aligned = ((out_w_r + 63) // 64) * 16
        w16(0x1c0, q_w_l - 16); w16(0x1c4, q_w_l_aligned + 16); w16(0x1c6, q_h_pad)
        w16(0x1c8, q_w_l - 12); w16(0x1cc, q_w + 12); w16(0x1ce, q_h_pad)
        w16(0x1d0, q_w_l - 6);  w16(0x1d4, q_w + 6);  w16(0x1d6, q_h_pad)
    else:
        w16(0x1c0, 0); w16(0x1c4, q_w + 16); w16(0x1c6, q_h_pad)
        w16(0x1c8, 0); w16(0x1cc, q_w + 12); w16(0x1ce, q_h_pad)
        w16(0x1d0, 0); w16(0x1d4, q_w + 6);  w16(0x1d6, q_h_pad)

    if copy_5002_s1_pdaf:
        # Keep Movie-mode dual-channel S0+S1 fields 0x260=256, 0x264=1, 0x26c=257, 0x270=1
        # (matching all 13 stock Movie ISP records and 0x248=4 / 0x24c=0) rather than LV 0x5002.
        for o in (0x1dc, 0x1de, 0x1e4, 0x1e6, 0x1e8, 0x1ec, 0x1ee,
                  0x206, 0x208, 0x20e, 0x210, 0x212, 0x216, 0x218,
                  0x274, 0x278, 0x27a, 0x27c, 0x27e, 0x280, 0x282, 0x284,
                  0x290, 0x294, 0x2a0, 0x2a8, 0x2b4, 0x2b6,
                  0x300, 0x302, 0x30c, 0x30e, 0x310, 0x314, 0x316, 0x318, 0x31c, 0x31e, 0x320, 0x32e):
            w16(o, r5(o))
        w16(0x248, 4); w16(0x24c, 0); w16(0x36a, 0); w16(0x370, 0); w16(0x372, 0); w16(0x378, 0)
    w16(0x232, ex_R if is_right else 0)
    w16(0x238, H_raw)
    w16(0x23a, x0_R if is_right else ob_l)
    w16(0x23e, w1)
    w16(0x240, v1)
    w16(0x33a, ob_l - 1)

    if is_right:
        w16(0x33c, x0_R + h1)
        w16(0x33e, x0_R + h1 + w1 - 1)
        w16(0x34a, 16383)
    else:
        w16(0x33c, ob_l + h1)
        w16(0x33e, ob_l + h1 + w1 - 1)
        w16(0x34a, ob_l + h1)
    s_lo = ob_l + h1
    s_hi = ob_l + h1 + W_ob - 1
    w350 = (s_lo + s_hi - split + 1) // 2
    w352 = w350 + split - 1
    w16(0x350, w350)
    w16(0x352, w352)
    w16(0x360, w350)

    raw_h_offs = {0x384, 0x394, 0x39c, 0x3a0, 0x3fc, 0x404, 0x40c, 0x414, 0x41c, 0x424,
                  0x42c, 0x430, 0x434, 0x438, 0x43c, 0x440, 0x448, 0x44c, 0x450}
    ob_h_offs = {0x550, 0x558, 0x560, 0x564, 0x568, 0x56c, 0x570, 0x582, 0x6c8, 0x6d0,
                 0x6d8, 0x6dc, 0x6e0, 0x6e4, 0x724, 0x72c, 0x734, 0x738, 0x73c}
    for o in sorted(raw_h_offs | ob_h_offs | {0x49c, 0x4ac, 0x4bc, 0x590, 0x594}):
        w16(o, t16(o) + (d_h_raw if o in raw_h_offs else (d_h_ob if o in ob_h_offs else d_h_raw // 2)))
    for o in (0x48e, 0x4c0, 0x4c8, 0x4d0, 0x4d8, 0x4e0, 0x4e8, 0x4f8, 0x4fc,
              0x63c, 0x644, 0x64c, 0x650, 0x658, 0x660, 0x668, 0x70a, 0x71a, 0x752, 0x75e, 0x77c):
        w16(o, t16(o) + d_h_ob)

    dw0_q = d_w0 // 4
    for o in (0x386, 0x38e, 0x396, 0x39e, 0x3a2, 0x3fe, 0x406, 0x40e, 0x416, 0x41e,
              0x426, 0x42e, 0x432, 0x436, 0x43a, 0x43e, 0x442, 0x44a):
        w16(o, t16(o) + dw0_q)
    w16(0x38c, y1 - 1)
    w16(0x390, y1)
    w16(0x3c6, ob_l)
    for o in (0x408, 0x410, 0x418, 0x420, 0x444):
        w16(o, y1)
    w16(0x458, (y1 - 1) if is_right else y1)
    for o in (0x498, 0x4a8, 0x4b8):
        w16(o, y1 // 2)

    if is_right:
        v3e8 = (split - x0_R) + ob_l
        w16(0x3a4, 1 if ex_R > 0 else 0)
        w16(0x3a8, (w1 // 4) if ex_R > 0 else 0)
        w16(0x3aa, ((w0 - ob_l) // 4 - 1) if ex_R > 0 else 0)
        w16(0x3cc, w0 - ob_l)
        w16(0x3ce, w0 - 1)
        w16(0x3d2, w1 - 1)
        w16(0x3e6, v3e8 - 1)
        w16(0x3e8, v3e8)
        w16(0x3ea, v3e8 + split - 1)
        for o in (0x40e, 0x416, 0x41e, 0x44a):
            w16(o, (w0 - ob_l) // 4 - 1)
        w16(0x412, v3e8 // 4)
        w16(0x422, v3e8 // 4)
        w16(0x426, w1 // 4 - (1 if (w1 % 8 == 0) else 0))
        w16(0x454, t16(0x454) + dw0_q)
    else:
        w16(0x3ce, ob_l - 1)
        w16(0x3d0, ob_l)
        w16(0x3d2, w0 - 1)
        w16(0x3e6, ob_l - 1)
        w16(0x3e8, ob_l)
        w16(0x3ea, ob_l + split - 1)
        for o in (0x40a, 0x412, 0x41a, 0x422, 0x446):
            w16(o, ob_l // 4)
        w16(0x416, (ob_l + split) // 4 - 1)
        w16(0x426, (ob_l + split) // 4 - 1)
        w16(0x456, x0_R // 4 - 3)
        for o in (0x490, 0x4a0, 0x4b0):
            w16(o, ob_l // 2)

    for o in (0x494, 0x4a4, 0x4b4):
        w16(o, ((w0 - ob_l) // 2) if is_right else (w0 // 2))
    for o in (0x4c2, 0x4ca, 0x4d2):
        w16(o, t16(o) + d_st4 // 4)
    for o in (0x4da, 0x4e2, 0x4ea):
        w16(o, t16(o) + d_st4 // 2)
    for o in (0x4fa, 0x4fe, 0x59e):
        w16(o, st4)
    for o in (0x552, 0x55a, 0x562, 0x56a, 0x56e, 0x572):
        w16(o, t16(o) + d_st4 // 2)
    if is_right:
        w16(0x57c, t16(0x57c) + d_split // 2)
    w16(0x590, H_ob // 4)
    w16(0x594, H_ob // 4)
    w16(0x592, W_ob // 4)
    w16(0x596, W_ob // 4)
    w16(0x59c, st4 * 7 // 2)
    if copy_5002_s1_pdaf:
        struct.pack_into("<I", buf, 0x5a4, 2 * 89391)
    w16(0x5a8, (W_pad // 2) if is_right else (W_ob // 2))
    w16(0x5ac, 4096)

    w16(0x62c, H_ob); w16(0x634, H_ob - 1)
    w16(0x62e, st5 // 2 - 1); w16(0x636, st5 // 2 - 1)
    for o in (0x63e, 0x646, 0x64e, 0x652, 0x65a, 0x662, 0x66a, 0x66e, 0x6b0, 0x6b8, 0x6c0):
        w16(o, t16(o) + d_st5 // 2)
    h_blk = ((H_ob + 15) // 16) * 8
    h_blk_sub = h_blk if H_ob <= 2176 else (h_blk - 2)
    w16(0x698, h_blk); w16(0x6b4, h_blk_sub); w16(0x6bc, h_blk_sub)
    if st5 <= 2240:
        w16(0x6a0, st5 // 2); w16(0x6a4, st5 // 2); w16(0x6a8, 0)
    else:
        w16(0x6a0, st5 // 4); w16(0x6a4, st5 // 4); w16(0x6a8, st5 // 4)
    for o in (0x6ca, 0x6d2, 0x6de, 0x6e2, 0x6e6, 0x6f2):
        w16(o, t16(o) + d_st6 // 2)
    if is_right:
        d6d6 = (st6 - ex_R - st7) // 2 + 8
        w16(0x6d6, d6d6)
        w16(0x6da, st7 // 2 + d6d6 - 1)
    else:
        w16(0x6da, st7 // 2 + 7)
        w16(0x768, (W_ob - lrc_in_r) // 2)
    w16(0x704, t16(0x704) + d_st6)
    for o in (0x726, 0x72e, 0x736, 0x73a, 0x73e, 0x74a):
        w16(o, t16(o) + d_st7 // 2)
    w16(0x74c, st7)
    w16(0x77e, lrc_in)

    w16(0x780, lrc_h); w16(0x782, lrc_w)
    w16(0x784, vstep); w16(0x786, hstep)
    w16(0x788, hst); w16(0x78c, vst)
    v792 = lrc_w // 2 + (9 - pad_x // 2)
    v7ce = 2 * v792 - 1449
    assert v7ce > 100
    pad_out = pad_outer_r if is_right else pad_outer_l
    for base in (0x00, 0xB4):
        w16(0x790 + base, lrc_h + 5)
        w16(0x792 + base, v792); w16(0x79a + base, v792)
        w16(0x798 + base, lrc_h - 1)
        for o in (0x79c, 0x7a4, 0x7b4, 0x836):
            w16(o + base, pad_y)
        for o in (0x7a0, 0x7a8, 0x7b8, 0x83a):
            w16(o + base, out_h + pad_y - 1)
        w16(0x7a2 + base, v792 if not is_right else (v792 - 10))
        w16(0x7aa + base, v792 - 10); w16(0x7ba + base, v792 - 10)
        w16(0x7cc + base, lrc_h + 4); w16(0x7ce + base, v7ce)
        w16(0x7d4 + base, lrc_h + 4); w16(0x7d6 + base, v7ce - 43)
        w16(0x7d8 + base, lrc_h + 4); w16(0x7da + base, v7ce - 83)
        w16(0x7dc + base, lrc_h + 2); w16(0x7de + base, v7ce - 100)
        w16(0x7ec + base, (pad_outer_l // 2 - 1) if not is_right else 16383)
        w16(0x7ee + base, v792 if not is_right else (v792 - pad_outer_r // 2))
        w16(0x7f0 + base, lrc_h + 5)
        w16(0x7fc + base, lrc_w + pad_out)
        v804 = (16384 - pad_outer_l // 2) if not is_right else (out_w_l // 2 - pad_outer_r // 2)
        v808 = (16384 - pad_outer_l // 2) if not is_right else 0
        w16(0x804 + base, v804); w16(0x80c + base, v804); w16(0x810 + base, v804)
        w16(0x808 + base, v808); w16(0x814 + base, v808)
        w16(0x81a + base, lrc_h - 2)
        w16(0x824 + base, (pad_outer_l // 2) if not is_right else 0)
        w16(0x826 + base, (out_w_l // 2) if not is_right else 8191)
        if is_right:
            w16(0x834 + base, pad_x + out_w_l)
            w16(0x838 + base, pad_x + out_w_l + out_w_r - 1)
        else:
            w16(0x834 + base, pad_x)
            w16(0x838 + base, pad_x + out_w_l - 1)

    w16(0x8f8, q_h + 6); w16(0x900, q_h - 1); w16(0x908, q_h - 1)
    w16(0x90c, q_h + 1); w16(0x910, q_h); w16(0x91a, q_h - 6); w16(0x92e, q_h)
    w16(0x8fa, q_w + 11); w16(0x902, q_w + 11); w16(0x90a, q_w + 11 if is_right else q_w + 5); w16(0x912, q_w + 2)
    w16(0x928, (q_w_l - 12) if is_right else 0)
    w16(0x92c, q_w + 6); w16(0x930, lrc_w - pad_x); w16(0x932, out_h); w16(0x93c, q_w + 12)

    if copy_5002_s1_pdaf:
        buf[0x948:0x960] = r5002[0x948:0x960]
        for o in (0x9ac, 0x9b0, 0x9b4, 0x9b8, 0x9bc, 0x9c4):
            w16(o, r5(o))
    for rep in (0x00, 0xa0, 0x140):
        for o_rel in (0x9dc, 0x9e4, 0x9ec, 0x9f4, 0x9fc, 0xa00, 0xa08, 0xa10, 0xa18):
            w16(o_rel + rep, t16(o_rel + rep) + d_h_ob)
        for o_rel in (0x9de, 0x9e6, 0x9ee, 0x9f6, 0x9fe, 0xa02, 0xa0a, 0xa12, 0xa1a, 0xa50, 0xa54, 0xa60, 0xa68, 0xa70):
            w16(o_rel + rep, t16(o_rel + rep) + d_st5 // 2)
        w16(0xa48 + rep, h_blk); w16(0xa64 + rep, h_blk_sub); w16(0xa6c + rep, h_blk_sub)
        if st5 <= 2240:
            w16(0xa50 + rep, st5 // 2); w16(0xa54 + rep, st5 // 2); w16(0xa58 + rep, 0)
        else:
            w16(0xa50 + rep, st5 // 4); w16(0xa54 + rep, st5 // 4); w16(0xa58 + rep, st5 // 4)
    w16(0xb44, t16(0xb44) + d_h_ob)
    return bytes(buf)


def verify_isp_solver_on_stock(cp: bytes) -> None:
    tmpl_l = cp_rd(cp, 0x00D370EC, 3000)
    tmpl_r = cp_rd(cp, 0x00D37CA4, 3000)
    r5002 = cp_rd(cp, 0x00D3FD8C, 3000)
    def u16(b: bytes, o: int) -> int: return struct.unpack_from("<H", b, o)[0]
    s1_pdaf = set(range(0x1dc, 0x21a, 2)) | set(range(0x260, 0x33a, 2)) | set(range(0x948, 0x9c8, 2))
    for name, va_l, va_r, idx in (
        ("07e2", 0x00D370EC, 0x00D37CA4, 1),
        ("0820", 0x00D3885C, 0x00D39414, 2),
        ("0830", 0x00D39FCC, 0x00D3AB84, 3),
    ):
        s0 = struct.unpack("<19H", cp_rd(cp, TBL_S0 + idx * 38, 38))
        real_l = cp_rd(cp, va_l, 3000)
        real_r = cp_rd(cp, va_r, 3000)
        for is_right, real in ((False, real_l), (True, real_r)):
            gen = build_2stripe_isp_record(
                tmpl_r if is_right else tmpl_l, r5002, is_right=is_right,
                ob_l=s0[1], h1=s0[2], dum_l=s0[3], act_w=s0[4], dum_r=s0[5],
                v1=s0[10], ob_t=s0[11], dum_t=s0[12], act_h=s0[13], dum_b=s0[14],
                split=u16(real_l, 0x20),
                out_w_l=u16(real_l, 0x194), out_w_r=u16(real_r, 0x194),
                out_h=u16(real_l, 0x18a), pad_x=u16(real_l, 0x184),
                pad_outer_l=u16(real_l, 0x18c), pad_outer_r=u16(real_r, 0x18e),
                pad_y=u16(real_l, 0x186), hstep=u16(real_l, 0x786), vstep=u16(real_l, 0x784),
                hst_l=u16(real_l, 0x788), hst_r=u16(real_r, 0x788), vst=u16(real_l, 0x78c),
                x_lrc_r=u16(real_r, 0x174), st6_l=u16(real_l, 0x12c), st6_r=u16(real_r, 0x12c),
                st7_l=u16(real_l, 0x148), st7_r=u16(real_r, 0x148),
                lrc_in_l=u16(real_l, 0x160), lrc_in_r=u16(real_r, 0x160),
                copy_5002_s1_pdaf=False,
            )
            bad = [(hex(o), u16(gen, o), u16(real, o)) for o in range(0, 3000, 2)
                   if o not in s1_pdaf and u16(gen, o) != u16(real, o)]
            assert not bad, f"ISP solver mismatch on {name}{'R' if is_right else 'L'}: {bad}"
    print("  [ISP] Closed-form 2-stripe solver 0-diff BIT-EXACT on 07e2/0820/0830 L/R")


def verify_zpd_redirects(cp: bytes) -> None:
    md = Cs(CS_ARCH_ARM, CS_MODE_THUMB)
    for va, exp_old, new_b, exp_asm in ZPD_SEL_REDIRECTS:
        got = cp_rd(cp, va, 4)
        assert got == exp_old, f"ZPD_sel @ {va:#x}: {got.hex()} != {exp_old.hex()}"
        ins = next(md.disasm(new_b, va))
        got_asm = f"{ins.mnemonic} {ins.op_str}"
        assert got_asm == exp_asm, f"ZPD_sel new asm @ {va:#x}: {got_asm!r} != {exp_asm!r}"


def build_rom_sites(cp: bytes) -> tuple[list[tuple[int, bytes, bytes]], bytes, bytes]:
    """Build IMX684 ROM patches for idx=2..7 from idx=19 (0x5002), returning (sites, cp_pal, cp_ntsc)."""
    cp_pal = bytearray(cp)
    cp_ntsc = bytearray(cp)
    sites: list[tuple[int, bytes, bytes]] = []

    def add_rom(va: int, new_bytes: bytes) -> None:
        off = va - CP_BASE
        old_bytes = cp[off : off + len(new_bytes)]
        assert len(old_bytes) == len(new_bytes)
        if old_bytes != new_bytes:
            sites.extend(diff_chunks(va, old_bytes, new_bytes, max_len=48, merge_gap=16))
            cp_pal[off : off + len(new_bytes)] = new_bytes
            cp_ntsc[off : off + len(new_bytes)] = new_bytes

    def add_rom_timing(va: int, new_pal: bytes, new_ntsc: bytes) -> None:
        """Apply both TPAL and TNTSC separately (only PAL goes into cp_pal, only NTSC into cp_ntsc)."""
        off = va - CP_BASE
        old_bytes = cp[off : off + len(new_pal)]
        assert len(old_bytes) == len(new_pal) == len(new_ntsc)
        cp_pal[off : off + len(new_pal)] = new_pal
        cp_ntsc[off : off + len(new_ntsc)] = new_ntsc

    # 1. Verify exact PAL 50.000000 Hz, PAL 100.000000 Hz & NTSC 59.940060 Hz timings
    tpal19 = cp_rd(cp, TBL_TPAL + SRC_IDX * 24, 24)
    hp, vp, ap, dp, np_ = struct.unpack_from("<IIBBB", tpal19, 0)
    assert (hp, vp, ap, dp, np_) == (326, 4416, 1, 23, 2)
    assert abs((hp + ap * (np_ / dp)) * vp - 1440000.0) < 1e-6

    tpal100 = cp_rd(cp, TBL_TPAL + PAL_100P_TIMING_IDX * 24, 24)
    hp1, vp1, ap1, dp1, np1 = struct.unpack_from("<IIBBB", tpal100, 0)
    assert (hp1, vp1, ap1, dp1, np1) == (326, 2208, 1, 23, 2)
    assert abs((hp1 + ap1 * (np1 / dp1)) * vp1 - 720000.0) < 1e-6

    tntsc19 = cp_rd(cp, TBL_TNTSC + SRC_IDX * 24, 24)
    hn, vn, an, dn, nn = struct.unpack_from("<IIBBB", tntsc19, 0)
    assert (hn, vn, an, dn, nn) == (326, 3680, 1, 46, 19)
    assert abs((hn + an * (nn / dn)) * vn - 1201200.0) < 1e-4

    # 2. COLMAP[0..7] = 6 (true 2x2 binning)
    for idx in TARGET_IDXS:
        add_rom(TBL_COLMAP + idx * 4, struct.pack("<I", 6))

    # 3. Copy idx=19 tables to idx=0..7 (keeping original mode IDs in GEO & ZPD, T28[0]=0 Movie, t24[0]=0)
    crop19 = cp_rd(cp, TBL_CROP + SRC_IDX * 20, 20)
    t28_19 = bytearray(cp_rd(cp, TBL_T28 + SRC_IDX * 28, 28))
    assert t28_19[0] == 2
    t28_19[0] = 0
    t28_19_b = bytes(t28_19)
    t1c_19 = cp_rd(cp, TBL_T1C + SRC_IDX * 12, 12)
    t24_19 = bytearray(cp_rd(cp, TBL_T24 + SRC_IDX * 16, 16))
    t24_19[0] = 0
    t24_19_b = bytes(t24_19)
    t3c_19 = cp_rd(cp, TBL_T3C + SRC_IDX * 28, 28)
    t3c_100 = bytearray(t3c_19)
    assert struct.unpack_from("<H", t3c_100, 0x0A)[0] == 1
    struct.pack_into("<H", t3c_100, 0x0A, 2)  # 100p frame-rate multiplier (matches stock 0x07e0/0x5200)
    t3c_100_b = bytes(t3c_100)
    s0_19 = cp_rd(cp, TBL_S0 + SRC_IDX * 38, 38)
    s1_19 = cp_rd(cp, TBL_S1 + SRC_IDX * 38, 38)
    lc_19 = cp_rd(cp, TBL_LC + SRC_IDX * 14, 14)
    ro_19 = cp_rd(cp, TBL_RO + SRC_IDX * 14, 14)
    geo_5002 = cp_rd(cp, GEO_5002_VA, 12)
    zpd_5002 = cp_rd(cp, ZPD_5002_VA, 8)
    assert struct.unpack_from("<IH", geo_5002, 0) == (0x5002, 257)
    assert struct.unpack("<II", zpd_5002) == (0x5002, 5)
    assert struct.unpack_from("<H", s0_19, 8)[0] == 3096
    assert struct.unpack_from("<H", s0_19, 26)[0] == 2064
    assert struct.unpack_from("<H", s1_19, 26)[0] == 688
    assert struct.unpack_from("<H", ro_19, 12)[0] == 1058

    for idx, mid in zip(TARGET_IDXS, TARGET_MIDS):
        assert struct.unpack_from("<I", cp_rd(cp, TBL_IDS + idx * 4, 4), 0)[0] == mid
        assert struct.unpack_from("<I", cp_rd(cp, TBL_GEO + idx * 12, 4), 0)[0] == mid
        assert struct.unpack_from("<I", cp_rd(cp, TBL_ZPD + idx * 8, 4), 0)[0] == mid
        add_rom(TBL_CROP + idx * 20, crop19)
        add_rom(TBL_T28 + idx * 28, t28_19_b)
        add_rom(TBL_T1C + idx * 12, t1c_19)
        # Emit BOTH TPAL and TNTSC ROM patches (idx=0 gets PAL 100p V=2208 + t3c[+10]=2)
        add_rom(TBL_TPAL + idx * 24, tpal100 if idx == 0 else tpal19)
        add_rom(TBL_TNTSC + idx * 24, tntsc19)
        add_rom(TBL_T24 + idx * 16, t24_19_b)
        add_rom(TBL_T3C + idx * 28, t3c_100_b if idx == 0 else t3c_19)
        add_rom(TBL_S0 + idx * 38, s0_19)
        add_rom(TBL_S1 + idx * 38, s1_19)
        add_rom(TBL_LC + idx * 14, lc_19)
        add_rom(TBL_RO + idx * 14, ro_19)
        add_rom(TBL_GEO + idx * 12, struct.pack("<I", mid) + geo_5002[4:])
        add_rom(TBL_ZPD + idx * 8, struct.pack("<II", mid, 5))

    # 4. All four ZPD_sel MOVW redirects
    verify_zpd_redirects(cp)
    for va, _old, new_b, _asm in ZPD_SEL_REDIRECTS:
        add_rom(va, new_b)

    # 5. Exact 2-stripe 3096x2064 -> 3072x2048 1:1 L/R ISP records (0.0000-px center seam +8px R apron)
    verify_isp_solver_on_stock(cp)
    tmpl_l = cp_rd(cp, 0x00D370EC, 3000)
    tmpl_r = cp_rd(cp, 0x00D37CA4, 3000)
    r5002 = cp_rd(cp, 0x00D3FD8C, 3000)
    common = dict(
        ob_l=8, h1=10, dum_l=8, act_w=3096, dum_r=8,
        v1=10, ob_t=8, dum_t=6, act_h=2064, dum_b=6,
        split=1600, out_w_l=1536, out_w_r=1536, out_h=2048,
        pad_x=12, pad_outer_l=8, pad_outer_r=8, pad_y=8,
        hstep=4096, vstep=4096, hst_l=24576, hst_r=24576, vst=24576,
        x_lrc_r=1528, st6_l=1664, st6_r=1664, st7_l=1616, st7_r=1616,
        lrc_in_l=1584, lrc_in_r=1584, copy_5002_s1_pdaf=True,
    )
    isp_l_new = build_2stripe_isp_record(tmpl_l, r5002, is_right=False, **common)
    isp_r_new = build_2stripe_isp_record(tmpl_r, r5002, is_right=True, **common)
    assert (24576 + (12 + 1536) * 4096) / 4096.0 == 1528 + (24576 + (12 + 8) * 4096) / 4096.0 == 1554.0

    for va_l, va_r in ((0x00D370EC, 0x00D37CA4), (0x00D3885C, 0x00D39414), (0x00D39FCC, 0x00D3AB84)):
        add_rom(va_l, isp_l_new)
        add_rom(va_r, isp_r_new)

    # 6. Register (3072, 2048) in STP blk=1 progressive table (0x0119FF90, sub=0..6, empty slot[13])
    for sub in range(7):
        sbase = STP_BLK1_BASE + sub * 0x300
        slot6 = struct.unpack_from("<12I", cp, sbase + 6 * 0x30 - CP_BASE)
        assert slot6[0] == 0x08700F00
        for es in (STP_SLOT_3K, STP_SLOT_3K + 1):
            ew = struct.unpack_from("<12I", cp, sbase + es * 0x30 - CP_BASE)
            assert ew[:2] == (0xFFFFFFFF, 0xFFFFFFFF) and all(x == 0 for x in ew[2:])
        entry_3k = struct.pack(
            "<12I",
            WH_3072X2048, WH_3072X2048,
            0x00010001, 0x00010000,
            0x00000005, 0x008000C0,
            0x000000B4, 0x00082030,
            0x007F0004, slot6[9], slot6[10], slot6[11],
        )
        add_rom(sbase + STP_SLOT_3K * 0x30, entry_3k)

    # Assert all CP RO sites stay strictly below PCIDMA start & non-overlapping
    sites.sort(key=lambda x: x[0])
    for va, o, n in sites:
        assert CP_BASE <= va and va + len(o) <= CP_EXEC_END, f"CP RO out of range: {va:#x}"
        assert len(o) == len(n) and 0 < len(o) <= 48
        assert cp_rd(cp, va, len(o)) == o
    for (v0, o0, _), (v1, _, _) in zip(sites, sites[1:]):
        assert v0 + len(o0) <= v1, f"CP RO overlap: {v0:#x}/{v1:#x}"

    return sites, bytes(cp_pal), bytes(cp_ntsc)


def build_s16_extra_sites(cp: bytes) -> list[tuple[int, bytes, bytes]]:
    """10 extra 3:2 Live-View + RcCalc + Distortion-aspect + ZPD-Face rcout_x sites NOT in AL6K_LCD_CP_RO."""
    al6k_text = (MOD_DIR / "al6k_tables.h").read_text(encoding="utf-8")
    m = re.search(r"AL6K_LCD_CP_RO\[\d+\]\s*=\s*\{(.*?)\};", al6k_text, re.S)
    assert m, "AL6K_LCD_CP_RO not found"
    lcd_covered: set[int] = set()
    for mm in re.finditer(r"\{\s*(0x[0-9a-fA-F]+)u,\s*(\d+)u,", m.group(1)):
        a, ln = int(mm.group(1), 16), int(mm.group(2))
        lcd_covered.update(range(a, a + ln))

    extra = [
        (0x00128600, bytes.fromhex("0020"), bytes.fromhex("0120")),
        (0x00129472, bytes.fromhex("0020"), bytes.fromhex("0120")),
        (0x004C8738, bytes.fromhex("09000000"), bytes.fromhex("02000000")),
        (0x004C8758, bytes.fromhex("10000000"), bytes.fromhex("03000000")),
        (0x004C8778, bytes.fromhex("09000000"), bytes.fromhex("02000000")),
        (0x004C8794, bytes.fromhex("10000000"), bytes.fromhex("03000000")),
        (0x004C8B82, bytes.fromhex("092010210122"), bytes.fromhex("022003210222")),
        (0x004C94A4, bytes.fromhex("0000000001000000"), bytes.fromhex("0000000000000000")),
        (0x004C9684, bytes.fromhex("06"), bytes.fromhex("07")),
        # DefocusInfoTranslator cb2 (0x007DABC4): zero rcout_x (ldrh r6,[r1,#0xe] -> movs r6,#0).
        # Under 0x5002 2x2 binning, FCTop passes an oversized/wrapped rcout_x to cb1/cb2, causing
        # `px < off_x` (0x007DAC54) to reject all valid ZPD points (rc=0) and triggering Movie
        # Lock-On ngr=8 Face<->Eye AF flicker. Full-width 3K Bin OG has true rcout_x ~8/3096 (~0px).
        (0x007DAC22, bytes.fromhex("ce89"), bytes.fromhex("0026")),
    ]
    for a, o, n in extra:
        assert cp_rd(cp, a, len(o)) == o, f"S16 extra mismatch @ {a:#x}"
        assert o != n and len(o) <= 48
        assert not any(b in lcd_covered for b in range(a, a + len(o))), f"S16 extra overlaps AL6K_LCD_CP_RO @ {a:#x}"
    # Also verify every AL6K_LCD_CP_RO site matches stock cpapp-b
    for mm in re.finditer(r"\{\s*(0x[0-9a-fA-F]+)u,\s*(\d+)u,\s*\{([^}]+)\},\s*\{([^}]+)\}", m.group(1)):
        a, ln = int(mm.group(1), 16), int(mm.group(2))
        old_b = bytes(int(x, 16) for x in mm.group(3).split(","))[:ln]
        assert cp_rd(cp, a, ln) == old_b, f"AL6K_LCD_CP_RO mismatch @ {a:#x}"
    return extra


def run_drvparam_exact(cp_img: bytes, idx: int, is_ntsc: bool) -> bytes:
    """Run Sony's CP drvparam calculator (0x003910E8) for mode `idx` (PAL or NTSC)."""
    map_lo, map_hi = 0x100000, 0x2600000
    ctrl, stack_top, scratch, ret = 0x2300000, 0x2200000, 0x2320000, 0x2400000
    uc = Uc(UC_ARCH_ARM, UC_MODE_THUMB)
    uc.mem_map(map_lo, map_hi - map_lo)
    uc.mem_write(CP_BASE, cp_img)
    uc.reg_write(A.UC_ARM_REG_C1_C0_2, uc.reg_read(A.UC_ARM_REG_C1_C0_2) | (0xF << 20))
    uc.reg_write(A.UC_ARM_REG_FPEXC, 0x40000000)

    stubs: list[int] = []
    def on_code(u: Uc, addr: int, _sz: int, _ud: object) -> None:
        if addr in DRVPARAM_STUBS:
            stubs.append(addr)
            u.reg_write(A.UC_ARM_REG_R0, 0)
            u.reg_write(A.UC_ARM_REG_PC, u.reg_read(A.UC_ARM_REG_LR))
        elif addr == ret:
            u.emu_stop()
    uc.hook_add(UC_HOOK_CODE, on_code)

    def run(start: int, end: int, regs: dict[int, int], stack_args: tuple[int, ...] = ()) -> None:
        sp = stack_top - 0x400
        for i, v in enumerate(stack_args):
            uc.mem_write(sp + 4 * i, struct.pack("<I", v))
        uc.reg_write(A.UC_ARM_REG_SP, sp)
        uc.reg_write(A.UC_ARM_REG_LR, ret | 1)
        for r, v in regs.items():
            uc.reg_write(r, v)
        uc.emu_start(start | 1, end, count=2_000_000)

    run(*DRVPARAM_INIT, {A.UC_ARM_REG_R4: ctrl, A.UC_ARM_REG_R5: 1})
    cfg = ctrl + DRVPARAM_CFG_OFF
    pobj = ctrl + 0x10000
    for off, v in DRVPARAM_FIELDS.items():
        uc.mem_write(pobj + off, struct.pack("<I", v))
    uc.mem_write(pobj + 4, struct.pack("<I", DRVPARAM_MODES))
    uc.mem_write(pobj + 0xC, bytes([1 if is_ntsc else 0]))
    timing_tbl = DRVPARAM_FIELDS[0x2C if is_ntsc else 0x30]
    rec = DRVPARAM_FIELDS[0x10] + idx * DRVREC_STRIDE
    uc.mem_write(scratch, bytes(uc.mem_read(timing_tbl + idx * 24, 24)))
    uc.mem_write(rec, bytes(DRVREC_STRIDE))
    run(DRVPARAM_CALC, ret, {
        A.UC_ARM_REG_R0: pobj, A.UC_ARM_REG_R1: cfg,
        A.UC_ARM_REG_R2: scratch, A.UC_ARM_REG_R3: idx,
    }, stack_args=(rec, scratch + 0x100))
    assert not stubs, f"Unexpected DRVREC stubs idx={idx} ntsc={is_ntsc}: {stubs}"
    return bytes(uc.mem_read(rec, DRVREC_STRIDE))


def build_drvrec_tables(cp_stock: bytes, cp_pal: bytes, cp_ntsc: bytes) -> tuple[list[int], list[bytes], list[bytes], list[bytes], list[bytes]]:
    pal_old = [run_drvparam_exact(cp_stock, i, False) for i in TARGET_IDXS]
    pal_new = [run_drvparam_exact(cp_pal, i, False) for i in TARGET_IDXS]
    ntsc_old = [run_drvparam_exact(cp_stock, i, True) for i in TARGET_IDXS]
    ntsc_new = [run_drvparam_exact(cp_ntsc, i, True) for i in TARGET_IDXS]

    # Verify exact timing words written to DRVREC
    for k, idx in enumerate(TARGET_IDXS):
        assert struct.unpack_from("<H", pal_new[k], 0x28)[0] == 326
        assert struct.unpack_from("<H", pal_new[k], 0x2C)[0] == (2208 if idx == 0 else 4416)
        assert struct.unpack_from("<H", ntsc_new[k], 0x28)[0] == 326
        assert struct.unpack_from("<H", ntsc_new[k], 0x2C)[0] == 3680
        assert struct.unpack_from("<I", pal_old[k], 0x24)[0] == TARGET_MIDS[k]
        assert struct.unpack_from("<I", pal_new[k], 0x24)[0] == TARGET_MIDS[k]
        assert struct.unpack_from("<I", ntsc_old[k], 0x24)[0] == TARGET_MIDS[k]
        assert struct.unpack_from("<I", ntsc_new[k], 0x24)[0] == TARGET_MIDS[k]

    diff_set: set[int] = set()
    for o, n in zip(pal_old + ntsc_old, pal_new + ntsc_new):
        for off in range(DRVREC_STRIDE):
            if off not in RUNTIME_DRVREC_BYTES and o[off] != n[off]:
                diff_set.add(off)
    offs = sorted(diff_set)
    print(f"  [DRVREC] diff offsets={len(offs)} (PAL 0xbc={pal_new[0][0xbc]:#x}, NTSC 0xbc={ntsc_new[0][0xbc]:#x})")
    po = [bytes(r[j] for j in offs) for r in pal_old]
    pn = [bytes(r[j] for j in offs) for r in pal_new]
    no = [bytes(r[j] for j in offs) for r in ntsc_old]
    nn = [bytes(r[j] for j in offs) for r in ntsc_new]
    return offs, po, pn, no, nn


def build_avcam_sites(av: bytes) -> tuple[list[tuple[int, bytes, bytes]], list[tuple[int, int]]]:
    """ALL 56 codec=4 (XAVC S) + codec=24 (XAVC S-I) 3840x2160 cr=0,1,2,3 (60/50/30/25p) CC+ES + CLIP_OFF."""
    sites: list[tuple[int, bytes, bytes]] = []
    cc_es_pairs: list[tuple[int, int]] = []

    def add(off: int, target: bytes, expected_stock: bytes) -> None:
        stock = av[off : off + len(target)]
        assert stock == expected_stock, f"av-cam {off:#x} stock mismatch: {stock.hex()} != {expected_stock.hex()}"
        assert stock != target and len(target) <= 16
        sites.append((off, stock, target))

    cc_base = 0x3936E8
    a_base = 0x3ABA78
    key_to_a: dict[int, int] = {}
    for ai in range(374):
        off = a_base + ai * 0x100
        if struct.unpack_from("<I", av, off + 4)[0] == 0x08700F00:
            key_to_a[struct.unpack_from("<I", av, off + 0x20)[0]] = ai

    counts: dict[tuple[int, int], int] = {}
    for idx in range(689):
        off = cc_base + idx * 0x90
        codec = struct.unpack_from("<I", av, off)[0]
        w, h = struct.unpack_from("<HH", av, off + 0x7E)
        cr = struct.unpack_from("<I", av, off + 0x08)[0]
        if (w, h) != (3840, 2160):
            continue
        if not ((codec == 4 and cr in (0, 1, 2, 3, 8)) or (codec == 24 and cr in (0, 1, 2, 3))):
            continue
        counts[(codec, cr)] = counts.get((codec, cr), 0) + 1
        key = struct.unpack_from("<I", av, off + 0x28)[0]
        add(off + 0x7E, struct.pack("<HH", OUT_W, OUT_H_PX), struct.pack("<HH", 3840, 2160))

        ai = key_to_a[key]
        aoff = a_base + ai * 0x100
        assert struct.unpack_from("<I", av, aoff + 4)[0] == 0x08700F00
        add(aoff + 0x04, struct.pack("<HH", OUT_W, OUT_H_PX), struct.pack("<HH", 3840, 2160))
        add(aoff + 0x34, struct.pack("<I", OUT_W), struct.pack("<I", 3840))
        add(aoff + 0x38, struct.pack("<I", OUT_H_PX), struct.pack("<I", 2160))
        add(aoff + 0x4C, struct.pack("<I", STRIDE), struct.pack("<I", 5760))
        vc0 = struct.unpack_from("<H", av, aoff + 0x56)[0]
        assert vc0 in (0, 1072), f"unexpected vc0={vc0} at {aoff+0x56:#x}"
        if vc0 != 0:
            add(aoff + 0x56, struct.pack("<H", VCORE0), struct.pack("<H", 1072))
        add(aoff + 0x8E, struct.pack("<HH", OUT_W, OUT_H_PX), struct.pack("<HH", 3840, 2160))
        cc_es_pairs.append((idx, ai))

    assert counts == {
        (4, 0): 9, (4, 1): 9, (4, 2): 11, (4, 3): 11, (4, 8): 6,
        (24, 0): 3, (24, 1): 3, (24, 2): 5, (24, 3): 5,
    }, f"unexpected CC counts: {counts}"

    # Repurpose unused 8K CLIP_OFF row @ 0x391580 -> (3072, 2048, 0x17)
    assert struct.unpack_from("<I", av, 0x39157C)[0] == 1
    add(0x391580, struct.pack("<3I", OUT_W, OUT_H_PX, 0x17), struct.pack("<3I", 8192, 4320, 3))

    sites.sort(key=lambda x: x[0])
    for (o0, s0, _), (o1, _, _) in zip(sites, sites[1:]):
        assert o0 + len(s0) <= o1, f"av-cam overlap {o0:#x}/{o1:#x}"
    for o, s, _ in sites:
        for po, pn in PB_AV_RANGES:
            assert not (o < po + pn and po < o + len(s)), f"av-cam overlaps Playback_Fix @ {o:#x}"
    return sites, cc_es_pairs


def build_libmpr_sites(lm: bytes) -> list[tuple[int, bytes, bytes]]:
    """libmpr.so sites for 3072x2048 3:2 AVC (60/50/30/25p), zero overlap with proxy or playback."""
    sites: list[tuple[int, bytes, bytes]] = []

    def add(off: int, target: bytes, expected_stock: bytes) -> None:
        stock = lm[off : off + len(target)]
        assert stock == expected_stock, f"libmpr {off:#x} mismatch: {stock.hex()} != {expected_stock.hex()}"
        assert stock != target and len(target) <= 16
        sites.append((off, stock, target))

    # 1. avc1 4:2:2 10b 4K -> 3072x2048
    add(0x1EC1B8, enc_movz_w(5, OUT_H_PX) + enc_movz_w(6, OUT_W),
        enc_movz_w(5, 0x870) + enc_movz_w(6, 0xF00))

    # 2. AVC COMB rows 0 (0x27E594), 2 (0x27E5C4), 9 (0x27E66C)
    for row in (0, 2, 9):
        add(0x27E590 + row * 0x18 + 4,
            struct.pack("<HH", OUT_W, OUT_H_PX),
            struct.pack("<HH", 3840, 2160))

    # 3. PROF AVC: unused w=1440 slot -> cmp w0, #0xC00; b.eq 0x1EF67C; mov w0,#3; ret
    #    (keeps 0x1EF400 intact so 1152/1536 proxy widths keep working!)
    add(0x1EF438,
        enc_cmp_w_imm(0, OUT_W) + enc_b_cond(0x1EF43C, 0x1EF67C, 0) + enc_movz_w(0, 3) + enc_ret(),
        bytes.fromhex("1f801671e1fdff540005805209000014"))

    # 4. AVC_lvl: dead 8K stub -> checks h == 2048 -> 0x1EBE34 (L5.2 for 50/59.94p, L5.1 for 25/29.97p)
    add(0x1EBDB4, enc_b(0x1EBDB4, 0x1EBF58), bytes.fromhex("00058052"))
    add(0x1EBF58,
        enc_cmp_w_imm(0, OUT_H_PX) + enc_b_cond(0x1EBF5C, 0x1EBE34, 0) + enc_movz_w(0, 0x28) + enc_ret(),
        bytes.fromhex("211040b900508352c000a0723f00006b"))

    # 5. SAR 1:1 validator @ 0x1EFA00 -> cmp w1, #0xC00; nop
    add(0x1EFA00, enc_cmp_w_imm(1, OUT_W) + enc_nop(), u32b(0x5283C000) + u32b(0x6B00003F))

    # 6. 72x72 thumbnail size @ 0x1ED78C -> cmp w0, #0xC00; b.eq 0x1ED750; b 0x1ED77C
    add(0x1ED78C,
        enc_cmp_w_imm(0, OUT_W) + enc_b_cond(0x1ED790, 0x1ED750, 0) + enc_b(0x1ED794, 0x1ED77C),
        u32b(0x5283C001) + u32b(0x6B01001F) + u32b(0x17FFFFEE))

    sites.sort(key=lambda x: x[0])
    for (o0, s0, _), (o1, _, _) in zip(sites, sites[1:]):
        assert o0 + len(s0) <= o1, f"libmpr overlap {o0:#x}/{o1:#x}"
    for o, s, _ in sites:
        for po, pn in PB_LM_RANGES + PROXY_LM_RANGES:
            assert not (o < po + pn and po < o + len(s)), f"libmpr overlaps PB/proxy @ {o:#x}"
    return sites


def verify_cp_unicorn(cp_pal: bytes, cp_ntsc: bytes) -> None:
    """Verify ZpdOpb::GetMode, ZPD_sel, ISP_REC_sel, STP 0x0053CD90, and ResizeFitCalc on patched CP."""
    for label, cp_patched in (("PAL", cp_pal), ("NTSC", cp_ntsc)):
        cp_map_sz = ((CP_BASE + len(cp_patched) - 0x00100000) + 0xFFFFF) & ~0xFFFFF
        uc = Uc(UC_ARCH_ARM, UC_MODE_THUMB)
        uc.mem_map(0x00100000, cp_map_sz)
        uc.mem_write(CP_BASE, cp_patched)
        uc.mem_map(0x02000000, 0x00100000)
        ARG, RET = 0x02010000, 0x02090000

        for mid, exp_zpd in [(0x0AE0, 11), (0x5002, 5)] + [(m, 5) for m in TARGET_MIDS]:
            uc.reg_write(A.UC_ARM_REG_SP, 0x020F0000)
            uc.reg_write(A.UC_ARM_REG_R6, mid)
            uc.emu_start(0x003D2320 | 1, 0x003D235A, count=5000)
            assert uc.reg_read(A.UC_ARM_REG_R6) == exp_zpd

        for mid in TARGET_MIDS:
            for flag, exp_va in ((0, 0x00D4C89C), (1, 0x00D4CB0C)):
                uc.mem_write(ARG, struct.pack("<IIBBB", mid, 0, 0, 0, flag) + b"\x00")
                uc.reg_write(A.UC_ARM_REG_SP, 0x020F0000)
                uc.reg_write(A.UC_ARM_REG_LR, RET | 1)
                uc.reg_write(A.UC_ARM_REG_R0, ARG)
                uc.emu_start(0x00793D9A | 1, RET, count=5000)
                assert uc.reg_read(A.UC_ARM_REG_R0) == exp_va

        for mid, exp_l, exp_r in (
            (0x07E0, 0x00D370EC, 0x00D37CA4),
            (0x07E2, 0x00D370EC, 0x00D37CA4),
            (0x0820, 0x00D3885C, 0x00D39414),
            (0x0830, 0x00D39FCC, 0x00D3AB84),
        ):
            for pipe_id, exp_va, is_r in ((0x0E, exp_l, False), (0x1A, exp_r, True)):
                uc.mem_write(ARG, struct.pack("<IIIBB", mid, 0, pipe_id, 0, 0) + b"\x00\x00")
                uc.reg_write(A.UC_ARM_REG_SP, 0x020F0000)
                uc.reg_write(A.UC_ARM_REG_LR, RET | 1)
                uc.reg_write(A.UC_ARM_REG_R0, ARG)
                uc.emu_start(0x007938F4 | 1, RET, count=5000)
                got = uc.reg_read(A.UC_ARM_REG_R0)
                assert got == exp_va
                rec = bytes(uc.mem_read(got, 3000))
                def u16(o: int) -> int: return struct.unpack_from("<H", rec, o)[0]
                assert u16(0x194) == 1536 and u16(0x196) == 2048
                assert u16(0x23a) == (1248 if is_r else 8)
                assert u16(0x23e) == (1872 if is_r else 1896)
                assert (u16(0x41e) - u16(0x41a) + 1) * 4 == u16(0x0ac) == 1888
                assert struct.unpack_from("<I", rec, 0x5a4)[0] == 2 * 89391
                assert u16(0x23a) + u16(0x23e) <= 3120

        stp_writes: list[int] = []
        hw_setters = {0x00B8DA32, 0x00B8DA46, 0x00B8DA5A, 0x00B8DA6E, 0x00B8DA82, 0x00B8DA96, 0x00B8DAAA, 0x00B8DABE}
        def _stp_hook(u: Uc, addr: int, _sz: int, _ud: object) -> None:
            if addr in (0x00B8F340, 0x00B8D816, 0x00B8F36A, 0x00B8F4C0, 0x0053DF50):
                u.reg_write(A.UC_ARM_REG_R0, 0)
                u.reg_write(A.UC_ARM_REG_PC, u.reg_read(A.UC_ARM_REG_LR))
            elif addr == 0x00B8DAD2:
                u.reg_write(A.UC_ARM_REG_R0, 1)
                u.reg_write(A.UC_ARM_REG_PC, u.reg_read(A.UC_ARM_REG_LR))
            elif addr in hw_setters:
                stp_writes.append(u.reg_read(A.UC_ARM_REG_R1))
                u.reg_write(A.UC_ARM_REG_PC, u.reg_read(A.UC_ARM_REG_LR))
        h = uc.hook_add(UC_HOOK_CODE, _stp_hook)
        for fmt_b, gam_b in ((0x53, 1), (0x57, 1), (0x00, 1), (0x47, 1), (0x53, 3), (0x53, 4)):
            for mask in (1, 3):
                stp_writes.clear()
                st = bytearray(0x44)
                st[1] = 1; st[5] = 1; st[6] = fmt_b; st[7] = gam_b
                struct.pack_into("<II", st, 8, OUT_W, OUT_H_PX)
                uc.mem_write(ARG, bytes(st))
                uc.reg_write(A.UC_ARM_REG_SP, 0x020F0000)
                uc.reg_write(A.UC_ARM_REG_LR, RET | 1)
                uc.reg_write(A.UC_ARM_REG_R0, mask)
                uc.reg_write(A.UC_ARM_REG_R1, ARG)
                uc.emu_start(0x0053CD90 | 1, RET, count=50000)
                assert uc.reg_read(A.UC_ARM_REG_R0) == 0
                assert stp_writes[:5] == [0x00000005, 0x008000C0, 0x000000B4, 0x00082030, 0x007F0004]
        uc.hook_del(h)
        print(f"  [CP-emu] {label} ZpdOpb::GetMode + ZPD_sel + ISP_REC_sel + STP 0x0053CD90 PASS")


def verify_avcam_clip_off_unicorn(av_orig: bytes, av_sites: list[tuple[int, bytes, bytes]]) -> None:
    av_buf = bytearray(av_orig)
    for off, _st, tgt in av_sites:
        av_buf[off : off + len(tgt)] = tgt
    uc = Uc(UC_ARCH_ARM64, UC_MODE_ARM)
    av_sz = (len(av_buf) + 0xFFFFF) & ~0xFFFFF
    uc.mem_map(0, av_sz)
    uc.mem_write(0, bytes(av_buf))
    uc.mem_map(0x10000000, 0x00100000)
    for w, h, exp_code in ((OUT_W, OUT_H_PX, 0x17), (3840, 2160, 0x17), (1920, 1080, 0x1A)):
        obj = bytearray(0x100)
        struct.pack_into("<HH", obj, 0xA0, w, h)
        obj[0xB9] = 1
        uc.mem_write(0x10010000, bytes(obj))
        uc.reg_write(A64.UC_ARM64_REG_SP, 0x100F0000)
        uc.reg_write(A64.UC_ARM64_REG_X0, 0x10010000)
        uc.emu_start(0x1956AC, 0x195770, count=2000)
        assert uc.reg_read(A64.UC_ARM64_REG_PC) == 0x195770
        x9 = uc.reg_read(A64.UC_ARM64_REG_X9)
        assert struct.unpack("<I", bytes(uc.mem_read(x9 + 4, 4)))[0] == exp_code
    print("  [AV-emu] CLIP_OFF (0x1956AC) PASS")


def verify_libmpr_writer_unicorn(lm_stock: bytes, lm_sites: list[tuple[int, bytes, bytes]]) -> None:
    """Verify libmpr config/stsd/PROF/AVC_lvl/SAR 1:1 on ALL AVC COMB rows (0,2,9) incl. 59.94/50/29.97/25p."""
    lm_new = bytearray(lm_stock)
    for off, _st, tgt in lm_sites:
        lm_new[off : off + len(tgt)] = tgt

    OBJ, REQ, OUT, SP, RET = 0x10000000, 0x10001000, 0x10002000, 0x10100000, 0x10200000
    def make_emu(image: bytes):
        u = Uc(UC_ARCH_ARM64, UC_MODE_ARM)
        u.mem_map(0, 0x292000)
        u.mem_write(0, bytes(image[:0x292000]))
        u.mem_map(OBJ, 0x10000)
        u.mem_map(SP - 0x10000, 0x20000)
        u.mem_map(RET, 4096)
        u.reg_write(A64.UC_ARM64_REG_CPACR_EL1, 3 << 20)
        def call(pc: int, *args: int) -> int:
            for i, arg in enumerate(args):
                u.reg_write(getattr(A64, f"UC_ARM64_REG_X{i}"), arg)
            u.reg_write(A64.UC_ARM64_REG_SP, SP)
            u.reg_write(A64.UC_ARM64_REG_LR, RET)
            u.emu_start(pc, RET, count=20000)
            assert u.reg_read(A64.UC_ARM64_REG_PC) == RET
            return u.reg_read(A64.UC_ARM64_REG_W0)
        def replay(comb: int, code: int, index: int):
            u.mem_write(OBJ, bytes(512))
            u.mem_write(REQ, bytes(12) + struct.pack("<6I", comb, 1, index, code, 1, 2) + bytes(28))
            rc = call(0x1EC14C, OBJ, REQ)
            cfg = OBJ + 24
            h, w = struct.unpack("<HH", bytes(u.mem_read(cfg + 40, 4)))
            u.mem_write(OUT, bytes(64))
            st = call(0x1ED6E0, 0, 0, cfg, 0, 0, OUT)
            sz = struct.unpack("<HH", bytes(u.mem_read(OUT + 8, 4)))
            u.mem_write(OUT, bytes(64))
            prof = call(0x1EFA30, 0, cfg, OUT)
            return rc, (w, h), st, sz, prof, bytes(u.mem_read(OUT + 8, 4)), struct.unpack("<4H", bytes(u.mem_read(OUT + 32, 8)))
        return replay

    ref, fix = make_emu(lm_stock), make_emu(bytes(lm_new))
    for comb in (0, 2, 9):
        ok = 0
        for code in (0, 2):
            for idx in range(2, 54):
                try:
                    r = ref(comb, code, idx)
                except UcError:
                    continue
                if r[1] != (3840, 2160) or r[2] != 0 or r[4] != 0:
                    continue
                b = fix(comb, code, idx)
                assert b == (r[0], (OUT_W, OUT_H_PX), 0, (OUT_W, OUT_H_PX), 0, r[5], (OUT_W, OUT_H_PX, 1, 1)), (
                    f"libmpr writer mismatch comb={comb} code={code} idx={idx}: ref={r} fix={b}"
                )
                ok += 1
        assert ok > 0, f"no valid stock cases for comb={comb}"
        print(f"  [MPR-emu] comb={comb} valid={ok} PASS (3072x2048 SAR=1:1 stsd=0 prof=0)")

    # Verify AVC_lvl (0x1ebd90 -> 0x1ebda0) for 2048p @ 59.94p / 50p / 29.97p / 25p
    u = Uc(UC_ARCH_ARM64, UC_MODE_ARM)
    u.mem_map(0, 0x292000)
    u.mem_write(0, bytes(lm_new[:0x292000]))
    u.mem_map(OBJ, 0x10000)
    u.mem_map(SP - 0x10000, 0x20000)
    u.mem_map(RET, 4096)
    for fps_q, exp_lvl in ((0x640000, 0x3C), (0x3BF0A6, 0x34), (0x320000, 0x34), (0x1DF853, 0x33), (0x190000, 0x33)):
        cfg = bytearray(64)
        struct.pack_into("<I", cfg, 0x20, fps_q)
        struct.pack_into("<HH", cfg, 0x28, OUT_H_PX, OUT_W)
        u.mem_write(OBJ, bytes(cfg))
        u.reg_write(A64.UC_ARM64_REG_X0, 0)
        u.reg_write(A64.UC_ARM64_REG_X1, OBJ)
        u.reg_write(A64.UC_ARM64_REG_SP, SP)
        u.reg_write(A64.UC_ARM64_REG_LR, RET)
        u.emu_start(0x1EBDA0, RET, count=1000)
        got = u.reg_read(A64.UC_ARM64_REG_W0)
        assert got == exp_lvl, f"AVC_lvl fps={fps_q:#x}: got {got:#x} != {exp_lvl:#x}"
    print("  [MPR-emu] AVC_lvl (0x1EBDA0) PASS (59.94p/50p -> L5.2, 29.97p/25p -> L5.1)")


def fmt_hex_padded(b: bytes, max_len: int) -> str:
    assert 0 < len(b) <= max_len
    padded = b + b"\x00" * (max_len - len(b))
    return ", ".join(f"0x{x:02x}" for x in padded)


def emit_patch_array(lines: list[str], name: str, items: list[tuple[int, bytes, bytes]], use_u64: bool) -> None:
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


def emit_drv_matrix(lines: list[str], name: str, rows: list[bytes]) -> None:
    lines.append(f"static const uint8_t {name}[AL3K_BIN_DRV_COUNT][AL3K_BIN_DRV_DIFF_COUNT] = {{")
    for r in rows:
        lines.append("    { " + ", ".join(f"0x{x:02x}" for x in r) + " },")
    lines.append("};")
    lines.append("")


def main() -> None:
    fw = load_fw()
    cp, av, lm = fw["cpapp"], fw["avcam"], fw["libmpr"]

    cp_ro, cp_pal, cp_ntsc = build_rom_sites(cp)
    s16_extra = build_s16_extra_sites(cp)
    drv_offs, drv_po, drv_pn, drv_no, drv_nn = build_drvrec_tables(cp, cp_pal, cp_ntsc)
    av_sites, cc_es_pairs = build_avcam_sites(av)
    lm_sites = build_libmpr_sites(lm)

    # Check CP RO and S16 extra don't overlap each other
    all_cp = sorted([(a, len(o)) for a, o, _ in cp_ro + s16_extra])
    for (a0, n0), (a1, _) in zip(all_cp, all_cp[1:]):
        assert a0 + n0 <= a1, f"CP RO / S16 extra overlap @ {a0:#x}/{a1:#x}"

    verify_cp_unicorn(cp_pal, cp_ntsc)
    verify_avcam_clip_off_unicorn(av, av_sites)
    verify_libmpr_writer_unicorn(lm, lm_sites)

    lines = [
        "/* SPDX-License-Identifier: MIT */",
        "/* Auto-generated by gen_og3k_bin_tables.py for 3K Bin OpenGate (3072x2048 3:2, IMX684 0x5002). Do not edit. */",
        "#ifndef AL3K_BIN_TABLES_H",
        "#define AL3K_BIN_TABLES_H",
        "",
        "#include <stdint.h>",
        "",
        "#define AL3K_BIN_DRVREC_BASE      0x025DABCCu",
        "#define AL3K_BIN_DRVREC_STRIDE    0x170u",
        f"#define AL3K_BIN_DRV_COUNT        {len(TARGET_IDXS)}u",
        f"#define AL3K_BIN_DRV_DIFF_COUNT   {len(drv_offs)}u",
        "",
        "static const uint8_t AL3K_BIN_DRV_IDXS[AL3K_BIN_DRV_COUNT] = { "
        + ", ".join(str(i) for i in TARGET_IDXS) + " };",
        "static const uint32_t AL3K_BIN_DRV_MIDS[AL3K_BIN_DRV_COUNT] = { "
        + ", ".join(f"0x{m:04x}u" for m in TARGET_MIDS) + " };",
        "static const uint16_t AL3K_BIN_DRV_OFFS[AL3K_BIN_DRV_DIFF_COUNT] = {",
        "    " + ", ".join(f"0x{o:03x}u" for o in drv_offs),
        "};",
        "",
    ]
    emit_drv_matrix(lines, "AL3K_BIN_DRV_PAL_OLD", drv_po)
    emit_drv_matrix(lines, "AL3K_BIN_DRV_PAL_NEW", drv_pn)
    emit_drv_matrix(lines, "AL3K_BIN_DRV_NTSC_OLD", drv_no)
    emit_drv_matrix(lines, "AL3K_BIN_DRV_NTSC_NEW", drv_nn)
    emit_patch_array(lines, "AL3K_BIN_CP_RO", cp_ro, use_u64=False)
    emit_patch_array(lines, "AL3K_BIN_S16_EXTRA", s16_extra, use_u64=False)
    emit_patch_array(lines, "AL3K_BIN_LIBMPR", lm_sites, use_u64=True)
    emit_patch_array(lines, "AL3K_BIN_AVCAM", av_sites, use_u64=True)
    lines.append("#endif /* AL3K_BIN_TABLES_H */")
    lines.append("")

    OUT_H.write_text("\n".join(lines), encoding="utf-8")
    print(f"Wrote {OUT_H}")
    print(f"  AL3K_BIN_CP_RO:     {len(cp_ro)} chunks")
    print(f"  AL3K_BIN_S16_EXTRA: {len(s16_extra)} items (reuses AL6K_LCD_CP_RO[10])")
    print(f"  AL3K_BIN_DRVREC:    {len(TARGET_IDXS)} modes x {len(drv_offs)} bytes (PAL + NTSC)")
    print(f"  AL3K_BIN_LIBMPR:    {len(lm_sites)} items")
    print(f"  AL3K_BIN_AVCAM:     {len(av_sites)} items ({len(cc_es_pairs)} CC+ES pairs + CLIP_OFF)")


if __name__ == "__main__":
    main()
