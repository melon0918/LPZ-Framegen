#!/usr/bin/env python3
"""Generate source/mihawk/menu_font_zh.h (8-bit anti-aliased CJK glyphs for the 4K overlay menu).

Uses Noto Sans SC (SIL Open Font License 1.1) when available, falling back to a
user-supplied --font path or Windows system CJK sans-serif fonts.
Rasterizes per-size glyph subsets matched to menu_draw.h / menu_logic.h so the
header stays compact (~400 KB bitmap data) with zero missing characters.
"""
import argparse
import os
import re
import sys
from PIL import Image, ImageDraw, ImageFont

REPO_ROOT = os.path.abspath(os.path.join(os.path.dirname(__file__), "..", ".."))
DEFAULT_OUT = os.path.join(REPO_ROOT, "source", "mihawk", "menu_font_zh.h")
DEFAULT_FONTS = [
    r"C:\Windows\Fonts\NotoSansSC-VF.ttf",
    "/usr/share/fonts/opentype/noto/NotoSansCJK-Regular.ttc",
    "/usr/share/fonts/noto-cjk/NotoSansCJK-Regular.ttc",
    r"C:\Windows\Fonts\msyh.ttc",
]

# Sizes used by menu_draw.h (matching F_TITLE_S, F_BIG, F_LABEL, F_VALUE, F_DESC, F_KEYS)
SIZE_WEIGHTS = {
    66: 600,  # F_TITLE_S (header title)
    46: 700,  # F_BIG     (preset card)
    42: 500,  # F_LABEL   (option label)
    38: 500,  # F_VALUE   (option value)
    33: 400,  # F_DESC    (header subtitle & preset description)
    31: 400,  # F_KEYS    (help lines, g_msg & footer)
}


def strip_comments(text):
    text = re.sub(r"/\*.*?\*/", "", text, flags=re.S)
    text = re.sub(r"//.*", "", text)
    return text


def c_strings(text):
    return re.findall(r'"((?:[^"\\]|\\.)*)"', text)


def non_ascii(strings):
    out = set()
    for s in strings:
        for ch in s:
            if ord(ch) > 126:
                out.add(ch)
    return out


def collect_chars():
    ml_raw = open(os.path.join(REPO_ROOT, "source", "mihawk", "menu_logic.h"), "r", encoding="utf-8").read()
    md_raw = open(os.path.join(REPO_ROOT, "source", "mihawk", "menu_draw.h"), "r", encoding="utf-8").read()
    ml = strip_comments(ml_raw)
    md = strip_comments(md_raw)

    all_ui = non_ascii(c_strings(ml)) | non_ascii(c_strings(md))
    for rel in [
        os.path.join("source", "mihawk", "main.c"),
        os.path.join("source", "mihawk", "web_menu.h"),
    ]:
        with open(os.path.join(REPO_ROOT, rel), "r", encoding="utf-8") as f:
            for line in f:
                if "g_msg" in line:
                    all_ui |= non_ascii(c_strings(line))

    # Extract menu_view() body for exact per-row role assignment
    mv_m = re.search(r"static void menu_view\(.*?\n\}", ml, flags=re.S)
    mv = mv_m.group(0) if mv_m else ""

    # 66 (F_TITLE_S): header titles from menu_draw.h and MD_HEADER with on=1
    chars_66 = non_ascii(["补帧菜单", "更多设置"])
    for line in mv.splitlines():
        if "MD_HEADER" in line and ", 0, 1," in line:
            chars_66 |= non_ascii(c_strings(line))

    # 46 (F_BIG): preset names from PRESETS[] and MD_PRESET
    chars_46 = set()
    pr_m = re.search(r"PRESETS\[\]\s*=\s*\{(.*?)\};", ml, flags=re.S)
    if pr_m:
        for line in pr_m.group(1).splitlines():
            ss = c_strings(line)
            if ss:
                chars_46 |= non_ascii([ss[0]])
    for line in mv.splitlines():
        if "MD_PRESET" in line:
            chars_46 |= non_ascii(c_strings(line))

    # 42 (F_LABEL): labels from MD_TOGGLE / MD_VALUE / MD_ACTION / MD_LINK
    chars_42 = set()
    for line in mv.splitlines():
        if any(k in line for k in ("MD_TOGGLE", "MD_VALUE", "MD_ACTION", "MD_LINK")):
            ss = c_strings(line)
            if ss:
                chars_42 |= non_ascii([ss[0]])

    # 38 (F_VALUE): values from MD_VALUE (including helper strings inside menu_view),
    # plus MODO_NAME, SHARP_NAME, BLUR_NAME, COMBOS
    chars_38 = non_ascii(c_strings(mv))
    for line in mv.splitlines():
        if "MD_VALUE" in line:
            chars_38 |= non_ascii(c_strings(line))
    for arr in ("MODO_NAME", "SHARP_NAME", "BLUR_NAME", "COMBOS"):
        am = re.search(rf"{arr}\[\]\s*=\s*\{{(.*?)\}};", ml, flags=re.S)
        if am:
            chars_38 |= non_ascii(c_strings(am.group(1)))

    # 33 (F_DESC): header subtitle (on=0), MD_DESC, and PRESETS[].d1/d2
    chars_33 = set()
    for line in mv.splitlines():
        if "MD_DESC" in line or ("MD_HEADER" in line and ", 0, 0," in line):
            chars_33 |= non_ascii(c_strings(line))
    if pr_m:
        for line in pr_m.group(1).splitlines():
            ss = c_strings(line)
            if len(ss) >= 3:
                chars_33 |= non_ascii(ss[1:3])

    # 31 (F_KEYS): full set (help lines, g_msg, footer, combo names)
    chars_31 = set(all_ui)

    return {
        66: sorted(chars_66),
        46: sorted(chars_46),
        42: sorted(chars_42),
        38: sorted(chars_38),
        33: sorted(chars_33),
        31: sorted(chars_31),
    }


def load_font(font_path, size, weight):
    font = ImageFont.truetype(font_path, size)
    try:
        axes = font.get_variation_axes()
        if any(a.get("name") == b"Weight" for a in axes):
            font.set_variation_by_axes([weight])
    except Exception:
        pass
    return font


def rasterize_glyph(font, ch, size):
    pad = size
    canvas = Image.new("L", (size * 3, size * 3), 0)
    draw = ImageDraw.Draw(canvas)
    ox, oy = pad, pad * 2
    draw.text((ox, oy), ch, fill=255, font=font, anchor="ls")
    bbox = canvas.getbbox()
    adv = int(round(font.getlength(ch)))
    if adv > 255:
        adv = 255
    if bbox is None:
        return 0, 0, 0, 0, adv, b""
    x0, y0, x1, y1 = bbox
    crop = canvas.crop(bbox)
    w, h = crop.size
    bx = x0 - ox
    by = y0 - oy
    assert 0 <= w <= 255 and 0 <= h <= 255, f"glyph {ch!r} size {w}x{h} out of uint8 range"
    assert -128 <= bx <= 127 and -128 <= by <= 127, f"glyph {ch!r} bearing ({bx},{by}) out of int8 range"
    return w, h, bx, by, adv, crop.tobytes()


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--font", default=None, help="Path to TTF/TTC CJK font")
    ap.add_argument("--out", default=DEFAULT_OUT, help="Output header path")
    args = ap.parse_args()

    font_path = args.font
    if not font_path:
        for cand in DEFAULT_FONTS:
            if os.path.isfile(cand):
                font_path = cand
                break
    if not font_path or not os.path.isfile(font_path):
        sys.exit("No CJK font found; pass --font /path/to/NotoSansSC-VF.ttf")

    char_sets = collect_chars()
    blob = bytearray()
    tables = {}

    for size, chars in char_sets.items():
        font = load_font(font_path, size, SIZE_WEIGHTS[size])
        entries = []
        for ch in chars:
            off = len(blob)
            w, h, bx, by, adv, data = rasterize_glyph(font, ch, size)
            blob.extend(data)
            entries.append((ord(ch), off, w, h, bx, by, adv))
        tables[size] = entries

    font_name = os.path.basename(font_path)
    lines = [
        f"/* Generated by source/menu/mkfont_zh.py from {font_name} (Noto Sans SC, SIL Open Font License 1.1) */",
        "#pragma once",
        "#include <stdint.h>",
        '#include "menu_font.h"',
        "",
        "struct mf_zh_entry { uint32_t cp; struct mf_glyph g; };",
        "",
    ]

    for size, entries in tables.items():
        lines.append(f"static const struct mf_zh_entry MF_ZH_{size}[{len(entries)}] = {{")
        for cp, off, w, h, bx, by, adv in entries:
            lines.append(f"  {{0x{cp:04x}u, {{{off}u, {w}, {h}, {bx}, {by}, {adv}}}}},")
        lines.append("};")
        lines.append("")

    lines.append(f"static const uint8_t MF_ZH_DATA[{len(blob)}] = {{")
    row_len = 32
    for i in range(0, len(blob), row_len):
        chunk = ",".join(str(b) for b in blob[i : i + row_len])
        comma = "," if i + row_len < len(blob) else ""
        lines.append(chunk + comma)
    lines.append("};")
    lines.append("")
    lines.append("static const struct mf_glyph *mf_zh_bsearch(const struct mf_zh_entry *tbl, int n, uint32_t cp) {")
    lines.append("  int lo = 0, hi = n - 1;")
    lines.append("  while (lo <= hi) {")
    lines.append("    int mid = (lo + hi) >> 1;")
    lines.append("    if (tbl[mid].cp == cp) return &tbl[mid].g;")
    lines.append("    if (tbl[mid].cp < cp) lo = mid + 1; else hi = mid - 1;")
    lines.append("  }")
    lines.append("  return NULL;")
    lines.append("}")
    lines.append("")
    lines.append("static const struct mf_glyph *mf_zh_find(int size, uint32_t cp) {")
    lines.append("  const struct mf_zh_entry *tbl = MF_ZH_31;")
    lines.append("  int n = (int)(sizeof MF_ZH_31 / sizeof MF_ZH_31[0]);")
    lines.append("  switch (size) {")
    for size in tables:
        lines.append(f"    case {size}: tbl = MF_ZH_{size}; n = (int)(sizeof MF_ZH_{size} / sizeof MF_ZH_{size}[0]); break;")
    lines.append("    default: break;")
    lines.append("  }")
    lines.append("  return mf_zh_bsearch(tbl, n, cp);")
    lines.append("}")
    lines.append("")

    with open(args.out, "w", encoding="utf-8", newline="\n") as f:
        f.write("\n".join(lines))

    total_glyphs = sum(len(v) for v in tables.values())
    print(f"Font: {font_path}")
    for size, entries in tables.items():
        print(f"  size {size}: {len(entries)} glyphs")
    print(f"Total: {total_glyphs} glyphs, {len(blob):,} bytes -> {args.out}")


if __name__ == "__main__":
    main()
