#!/usr/bin/env python3
"""Pre-rasterize Swiss Neo-Grotesque + Microsoft YaHei Chinese fonts (3:2 LCD
aspect compensated) and 4x supersampled AA vector icons into `sigma_font_aa.h`
and `sigma_font_aa.c`."""

import re
from pathlib import Path
from PIL import Image, ImageDraw, ImageFont

HERE = Path(__file__).parent
MODULES_ROOT = HERE.parent
OUT_H_PATH = HERE / "sigma_font_aa.h"
OUT_C_PATH = HERE / "sigma_font_aa.c"

# A6700 LCD physical aspect is 3:2 (720x480) mapped onto 640x480 UXEngine coords.
ASPECT_X = 640.0 / 720.0

MENU_STRINGS = [
    "实时工具", "测速", "快捷菜单", "系统概览", "长按", "单按",
    "平均", "最低", "峰值", "写入中", "完成", "稳过",
    "开始测速", "停止测试", "顺序写入", "实时写入",
    "双轨菜单系统", "快捷层", "全局按键", "输入事件日志",
    "未检测到模块", "当前模块无快捷选项", "子菜单", "执行", "选项",
    "关闭", "开启", "关", "开", "呼出方式",
    "前拨轮", "后拨轮", "控制转盘", "调整选中", "切换值", "无",
    "确认执行", "取消",
    # Extra photography / Pilot CJK chars
    "域降噪质帧码率档阈曝焦镜滤缩挤压裁幅轨稳测速峰均启禁默认拨轮盘滑动滚屏触控概览确取返回退出执行设置模块系统工具",
    "·—…‹›«»●○✓×±°（）：，。、？！【】「」％",
]

SCAN_MODULES = [
    "sigma_ui", "menu_ui", "pilot_canvas", "video_modes", "live_nd",
    "desqueeze", "utils", "multi_exp", "shutter_angle", "pplut_still",
    "focus_stack", "handheld_assist", "cp_hdr", "hdr_merge", "6k", "3k_opengate",
    "pixel_shift_poc", "lcd_chart", "af_focus_priority",
]

STR_LITERAL_RE = re.compile(r'"((?:[^"\\]|\\.)*)"')


def collect_extra_codepoints():
    cps = set()

    # Full GB2312 Level-1 Simplified Chinese (3,755 characters)
    for hi in range(0xB0, 0xD8):
        for lo in range(0xA1, 0xFF):
            if hi == 0xD7 and lo > 0xF9:
                continue
            try:
                ch = bytes([hi, lo]).decode("gb2312")
                cps.add(ord(ch))
            except Exception:
                pass

    for s in MENU_STRINGS:
        for ch in s:
            if 0x00A0 <= ord(ch) <= 0xFFFF:
                cps.add(ord(ch))

    for mod in SCAN_MODULES:
        mod_dir = MODULES_ROOT / mod
        if not mod_dir.exists():
            continue
        for p in mod_dir.rglob("*"):
            if p.name in ("sigma_font_aa.h", "sigma_font_aa.c") or not p.is_file():
                continue
            if p.suffix not in (".c", ".h", ".inc", ".json"):
                continue
            txt = p.read_text(encoding="utf-8", errors="ignore")
            for m in STR_LITERAL_RE.finditer(txt):
                for ch in m.group(1):
                    if 0x00A0 <= ord(ch) <= 0xFFFF:
                        cps.add(ord(ch))

    for p in MODULES_ROOT.rglob("config.json"):
        txt = p.read_text(encoding="utf-8", errors="ignore")
        for m in STR_LITERAL_RE.finditer(txt):
            for ch in m.group(1):
                if 0x00A0 <= ord(ch) <= 0xFFFF:
                    cps.add(ord(ch))

    return sorted(cps)


EXTRA_CPS = collect_extra_codepoints()

FONTS = [
    ("g_sigma_font_28",  r"C:\Windows\Fonts\arial.ttf",   28, None,                         0,  False),
    ("g_sigma_font_24",  r"C:\Windows\Fonts\arial.ttf",   24, r"C:\Windows\Fonts\msyh.ttc", 23, True),
    ("g_sigma_font_18",  r"C:\Windows\Fonts\arial.ttf",   18, r"C:\Windows\Fonts\msyh.ttc", 17, True),
    ("g_sigma_font_12b", r"C:\Windows\Fonts\arialbd.ttf", 12, None,                         0,  False),
]


def pack_4bit_alpha(img: Image.Image) -> bytes:
    w, h = img.size
    raw = img.tobytes()
    out = bytearray((w * h + 1) // 2)
    idx = 0
    n = len(raw)
    while idx < n:
        lo = (raw[idx] + 8) // 17
        if lo > 15:
            lo = 15
        if idx + 1 < n:
            hi = (raw[idx + 1] + 8) // 17
            if hi > 15:
                hi = 15
        else:
            hi = 0
        out[idx >> 1] = (hi << 4) | lo
        idx += 2
    return bytes(out)


def rasterize_font(sym_name: str, ascii_ttf: str, ascii_sz: int,
                   cjk_ttf: str | None, cjk_sz: int, include_cjk: bool):
    f_ascii = ImageFont.truetype(ascii_ttf, ascii_sz)
    f_cjk = ImageFont.truetype(cjk_ttf, cjk_sz) if (include_cjk and cjk_ttf) else None
    ascent, descent = f_ascii.getmetrics()

    cps = list(range(32, 127))
    if include_cjk and f_cjk is not None:
        cps.extend(EXTRA_CPS)
    cps = sorted(set(cps))

    glyphs = []
    nibble_bytes = bytearray()

    for cp in cps:
        ch = chr(cp)
        font = f_ascii if cp < 127 else f_cjk
        adv = max(1, int(round(font.getlength(ch) * ASPECT_X)))
        bbox = font.getbbox(ch, anchor="ls")
        if bbox is None or ch == " ":
            glyphs.append((cp, 0, 0, 0, 0, adv, 0))
            continue

        x0, y0, x1, y1 = bbox
        gw = x1 - x0
        gh = y1 - y0
        if gw <= 0 or gh <= 0:
            glyphs.append((cp, 0, 0, 0, 0, adv, 0))
            continue

        pad = 2
        img = Image.new("L", (gw + pad * 2, gh), 0)
        draw = ImageDraw.Draw(img)
        draw.text((pad - x0, -y0), ch, fill=255, font=font, anchor="ls")

        new_w = max(1, int(round((gw + pad * 2) * ASPECT_X)))
        comp = img.resize((new_w, gh), Image.Resampling.LANCZOS)
        cb = comp.getbbox()
        if cb is None:
            glyphs.append((cp, 0, 0, 0, 0, adv, 0))
            continue
        cx0, cy0, cx1, cy1 = cb
        crop = comp.crop((cx0, cy0, cx1, cy1))
        cw, ch_h = crop.size
        final_xoff = int(round((x0 - pad) * ASPECT_X)) + cx0
        final_yoff = y0 + cy0

        offset = len(nibble_bytes)
        nibble_bytes.extend(pack_4bit_alpha(crop))
        glyphs.append((cp, cw, ch_h, final_xoff, final_yoff, adv, offset))

    return sym_name, ascii_sz, ascent, descent, glyphs, bytes(nibble_bytes)


def downsample_icon(name: str, im: Image.Image):
    w, h = im.size
    out_w = max(1, int(round((w / 4.0) * ASPECT_X)))
    out_h = h // 4
    ss = im.resize((out_w, out_h), Image.Resampling.LANCZOS)
    return (name, out_w, out_h, pack_4bit_alpha(ss))


def build_icons():
    icons = []

    im = Image.new("L", (88, 72), 0)
    d = ImageDraw.Draw(im)
    d.rounded_rectangle((8, 18, 80, 64), radius=9, fill=255)
    d.polygon([(28, 18), (35, 7), (53, 7), (60, 18)], fill=255)
    d.ellipse((28, 25, 60, 57), fill=0)
    d.ellipse((34, 31, 54, 51), fill=255)
    icons.append(downsample_icon("g_sigma_icon_shoot", im))

    im = Image.new("L", (96, 72), 0)
    d = ImageDraw.Draw(im)
    d.ellipse((14, 6, 42, 34), fill=255)
    d.ellipse((44, 6, 72, 34), fill=255)
    d.ellipse((24, 16, 32, 24), fill=0)
    d.ellipse((54, 16, 62, 24), fill=0)
    d.rounded_rectangle((12, 34, 68, 66), radius=5, fill=255)
    d.polygon([(68, 43), (88, 35), (88, 65), (68, 57)], fill=255)
    icons.append(downsample_icon("g_sigma_icon_record", im))

    im = Image.new("L", (88, 72), 0)
    d = ImageDraw.Draw(im)
    d.ellipse((26, 6, 62, 42), outline=255, width=7)
    d.ellipse((10, 28, 46, 64), outline=255, width=7)
    d.ellipse((42, 28, 78, 64), outline=255, width=7)
    icons.append(downsample_icon("g_sigma_icon_color", im))

    im = Image.new("L", (80, 72), 0)
    d = ImageDraw.Draw(im)
    d.rounded_rectangle((8, 6, 36, 32), radius=5, fill=255)
    d.rounded_rectangle((44, 6, 72, 32), radius=5, outline=255, width=6)
    d.rounded_rectangle((8, 40, 36, 66), radius=5, outline=255, width=6)
    d.rounded_rectangle((44, 40, 72, 66), radius=5, fill=255)
    icons.append(downsample_icon("g_sigma_icon_pilot", im))

    im = Image.new("L", (80, 72), 0)
    d = ImageDraw.Draw(im)
    d.line([(26, 22), (62, 58)], fill=255, width=10)
    d.ellipse((55, 51, 69, 65), fill=255)
    d.ellipse((10, 6, 42, 38), fill=255)
    d.polygon([(6, 12), (20, 26), (26, 20), (12, 6)], fill=0)
    d.polygon([(8, 10), (18, 2), (30, 14), (20, 24)], fill=0)
    icons.append(downsample_icon("g_sigma_icon_system", im))

    return icons


def main():
    rendered = [rasterize_font(*cfg) for cfg in FONTS]
    icons = build_icons()

    h_lines = [
        "#ifndef SIGMA_FONT_AA_H",
        "#define SIGMA_FONT_AA_H",
        "",
        "#include <stdint.h>",
        "",
        "typedef struct {",
        "    uint32_t cp;",
        "    uint8_t  w;",
        "    uint8_t  h;",
        "    int8_t   xoff;",
        "    int8_t   yoff;",
        "    uint8_t  adv;",
        "    uint32_t offset;",
        "} SigmaAaGlyph;",
        "",
        "typedef struct {",
        "    uint8_t             size;",
        "    uint8_t             ascent;",
        "    uint8_t             descent;",
        "    uint16_t            glyph_count;",
        "    const SigmaAaGlyph *glyphs; /* sorted ascending by cp */",
        "    const uint8_t      *data;",
        "} SigmaAaFont;",
        "",
        "typedef struct {",
        "    uint8_t        w;",
        "    uint8_t        h;",
        "    const uint8_t *data;",
        "} SigmaAaIcon;",
        "",
    ]
    for sym, *_ in rendered:
        h_lines.append(f"extern const SigmaAaFont {sym};")
    h_lines.append("")
    for sym, *_ in icons:
        h_lines.append(f"extern const SigmaAaIcon {sym};")
    h_lines.append("")
    h_lines.append("#endif /* SIGMA_FONT_AA_H */")
    OUT_H_PATH.write_text("\n".join(h_lines) + "\n", encoding="utf-8")

    c_lines = [
        '#include "sigma_font_aa.h"',
        "",
    ]
    for sym, size, ascent, descent, glyphs, data in rendered:
        c_lines.append(f"static const uint8_t k_{sym}_data[{len(data)}] = {{")
        for i in range(0, len(data), 16):
            chunk = ", ".join(f"0x{b:02X}" for b in data[i : i + 16])
            c_lines.append(f"    {chunk},")
        c_lines.append("};")
        c_lines.append("")
        c_lines.append(f"static const SigmaAaGlyph k_{sym}_glyphs[{len(glyphs)}] = {{")
        for cp, gw, gh, x0, y0, adv, off in glyphs:
            c_lines.append(
                f"    {{ 0x{cp:04X}u, {gw:2d}, {gh:2d}, {x0:3d}, {y0:3d}, {adv:2d}, {off:6d}u }},"
            )
        c_lines.append("};")
        c_lines.append("")
        c_lines.append(f"const SigmaAaFont {sym} = {{")
        c_lines.append(f"    .size        = {size},")
        c_lines.append(f"    .ascent      = {ascent},")
        c_lines.append(f"    .descent     = {descent},")
        c_lines.append(f"    .glyph_count = {len(glyphs)}u,")
        c_lines.append(f"    .glyphs      = k_{sym}_glyphs,")
        c_lines.append(f"    .data        = k_{sym}_data,")
        c_lines.append("};")
        c_lines.append("")

    for sym, iw, ih, data in icons:
        c_lines.append(f"static const uint8_t k_{sym}_data[{len(data)}] = {{")
        for i in range(0, len(data), 16):
            chunk = ", ".join(f"0x{b:02X}" for b in data[i : i + 16])
            c_lines.append(f"    {chunk},")
        c_lines.append("};")
        c_lines.append("")
        c_lines.append(f"const SigmaAaIcon {sym} = {{")
        c_lines.append(f"    .w    = {iw},")
        c_lines.append(f"    .h    = {ih},")
        c_lines.append(f"    .data = k_{sym}_data,")
        c_lines.append("};")
        c_lines.append("")

    OUT_C_PATH.write_text("\n".join(c_lines) + "\n", encoding="utf-8")
    total_bytes = sum(len(r[5]) for r in rendered) + sum(len(ic[3]) for ic in icons)
    print(f"Generated {OUT_H_PATH.name} + {OUT_C_PATH.name} ({total_bytes} bytes packed atlas, {len(EXTRA_CPS)} extra CJK/sym glyphs)")


if __name__ == "__main__":
    main()
