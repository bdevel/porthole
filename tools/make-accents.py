#!/usr/bin/env python3
"""Makes the Watcher's accented letters and curly punctuation, as LVGL fonts.

LVGL's built-in Montserrat only has plain letters. This draws the others from
the same font file, and fonts.c uses them when the built-in font does not have
a letter. The list is letters() in make_book.py. Needs ImageMagick. You only
need it to change the letters:

  tools/make-accents.py
"""
import os
import re
import struct
import subprocess
import sys

sys.dont_write_bytecode = True
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from make_book import letters  # noqa: E402

ROOT = os.path.join(os.path.dirname(os.path.abspath(__file__)), "..")
TTF = os.path.join(ROOT, "components/lvgl/scripts/built_in_font/Montserrat-Medium.ttf")
BUILT_IN = os.path.join(ROOT, "components/lvgl/src/font/lv_font_montserrat_%d.c")
OUT = os.path.join(ROOT, "examples/speech_recognize/main/font_accents_%d.c")
SIZES = (20, 28, 36, 48)
LINE = {20: (22, 4), 28: (30, 5), 36: (40, 7), 48: (52, 9)}  # line height and base line, the same as the built-in fonts


class Widths:
    """How far each letter moves the pen, from the font file."""

    def __init__(self, path):
        d = open(path, "rb").read()
        tables = {}
        for i in range(struct.unpack(">H", d[4:6])[0]):
            tag, _, offset, _ = struct.unpack(">4sIII", d[12 + 16 * i:28 + 16 * i])
            tables[tag] = offset
        self.units = struct.unpack(">H", d[tables[b"head"] + 18:tables[b"head"] + 20])[0]
        self.count = struct.unpack(">H", d[tables[b"hhea"] + 34:tables[b"hhea"] + 36])[0]
        self.d, self.hmtx, self.glyph = d, tables[b"hmtx"], {}
        cmap = tables[b"cmap"]
        for i in range(struct.unpack(">H", d[cmap + 2:cmap + 4])[0]):
            table = cmap + struct.unpack(">HHI", d[cmap + 4 + 8 * i:cmap + 12 + 8 * i])[2]
            if struct.unpack(">H", d[table:table + 2])[0] != 4:
                continue
            n = struct.unpack(">H", d[table + 6:table + 8])[0] // 2
            read = lambda at: struct.unpack(f">{n}H", d[at:at + 2 * n])  # noqa: E731
            start = table + 16 + 2 * n
            ends, starts, deltas, offsets = read(table + 14), read(start), read(start + 2 * n), read(start + 4 * n)
            for j in range(n):
                for c in range(starts[j], min(ends[j], 0xFFFE) + 1):
                    g = c
                    if offsets[j]:
                        at = start + 4 * n + 2 * j + offsets[j] + 2 * (c - starts[j])
                        g = struct.unpack(">H", d[at:at + 2])[0]
                    if g or not offsets[j]:
                        self.glyph[c] = (g + deltas[j]) & 0xFFFF

    def advance(self, letter, size):
        """In sixteenths of a pixel, as LVGL wants it."""
        at = self.hmtx + 4 * min(self.glyph[ord(letter)], self.count - 1)
        return round(struct.unpack(">H", self.d[at:at + 2])[0] * size * 16 / self.units)


def draw(letter, size):
    """Draws a letter. Returns its rows (0 to 255), and its left and bottom edges from the pen."""
    box, x0, y0 = size * 4, size, size * 2
    text = "\\\\" if letter == "\\" else letter
    raw = subprocess.run(["magick", "-size", f"{box}x{box}", "xc:black", "-fill", "white", "-font", TTF,
                          "-pointsize", str(size), "-density", "72", "-annotate", f"+{x0}+{y0}", text,
                          "-colorspace", "Gray", "-depth", "8", "gray:-"], capture_output=True, check=True).stdout
    rows = [raw[i * box:(i + 1) * box] for i in range(box)]
    ys = [y for y in range(box) if any(v > 7 for v in rows[y])]
    xs = [x for x in range(box) if any(rows[y][x] > 7 for y in ys)]
    if not ys:
        sys.exit(f"Nothing was drawn for {letter}")
    cut = [rows[y][xs[0]:xs[-1] + 1] for y in range(ys[0], ys[-1] + 1)]
    return cut, xs[0] - x0, y0 - ys[-1] - 1


def check(widths, size):
    """Draws plain letters and compares them with the built-in font. Returns the worst differences."""
    source = open(BUILT_IN % size).read()
    glyphs = re.findall(r"\{\.bitmap_index = (\d+), \.adv_w = (\d+), \.box_w = (\d+), \.box_h = (\d+), "
                        r"\.ofs_x = (-?\d+), \.ofs_y = (-?\d+)\}", source)
    worst_width = worst_edge = 0
    for letter in "AEOUaeouydnHgp":
        _, adv, w, h, x, y = map(int, glyphs[ord(letter) - 32 + 1])
        rows, ofs_x, ofs_y = draw(letter, size)
        worst_width = max(worst_width, abs(widths.advance(letter, size) - adv))
        worst_edge = max(worst_edge, abs(len(rows[0]) - w), abs(len(rows) - h), abs(ofs_x - x), abs(ofs_y - y))
    return worst_width, worst_edge


def make(widths, size):
    bitmap, glyphs, points = [], [], []
    for letter in sorted(letters()):
        rows, x, y = draw(letter, size)
        glyphs.append(f"    {{.bitmap_index = {len(bitmap)}, .adv_w = {widths.advance(letter, size)}, "
                      f".box_w = {len(rows[0])}, .box_h = {len(rows)}, .ofs_x = {x}, .ofs_y = {y}}},  // {letter}")
        points.append(ord(letter))
        levels = [round(v * 15 / 255) for row in rows for v in row]  # 4 bits for each pixel
        levels += [0] * (len(levels) % 2)
        bitmap += [levels[i] << 4 | levels[i + 1] for i in range(0, len(levels), 2)]
    first = points[0]
    name = f"font_accents_{size}"
    data = "\n".join("".join(f"{b}," for b in bitmap[i:i + 32]) for i in range(0, len(bitmap), 32))
    offsets = "\n".join("".join(f"{p - first}," for p in points[i:i + 32]) for i in range(0, len(points), 32))
    height, base = LINE[size]
    nl = "\n"
    with open(OUT % size, "w") as f:
        f.write(f"""// Made by tools/make-accents.py from Montserrat Medium (SIL Open Font License).
// Accented letters and curly punctuation at {size} px. Do not edit.

#include "lvgl.h"

static const uint8_t bitmap[] = {{
{data}
}};

static const lv_font_fmt_txt_glyph_dsc_t glyphs[] = {{
    {{0}},  // not used
{nl.join(glyphs)}
}};

static const uint16_t offsets[] = {{
{offsets}
}};

static const lv_font_fmt_txt_cmap_t cmaps[] = {{
    {{ .range_start = {first}, .range_length = {points[-1] - first + 1}, .glyph_id_start = 1, .unicode_list = offsets,
      .glyph_id_ofs_list = NULL, .list_length = {len(points)}, .type = LV_FONT_FMT_TXT_CMAP_SPARSE_TINY }},
}};

static lv_font_fmt_txt_glyph_cache_t cache;

static const lv_font_fmt_txt_dsc_t dsc = {{
    .glyph_bitmap = bitmap, .glyph_dsc = glyphs, .cmaps = cmaps, .cmap_num = 1, .bpp = 4, .cache = &cache,
}};

const lv_font_t {name} = {{
    .get_glyph_dsc = lv_font_get_glyph_dsc_fmt_txt,
    .get_glyph_bitmap = lv_font_get_bitmap_fmt_txt,
    .line_height = {height},
    .base_line = {base},
    .dsc = &dsc,
}};
""")
    print(f"{name}: {len(points)} letters, {len(bitmap)} bytes of pictures")


def main():
    widths = Widths(TTF)
    absent = [c for c in sorted(letters()) if not widths.glyph.get(ord(c))]
    if absent:
        sys.exit("Montserrat does not have: " + " ".join(f"{c} (U+{ord(c):04X})" for c in absent))
    for size in SIZES:
        width, edge = check(widths, size)
        print(f"{size} px, plain letters against the built-in font: widths differ by at most {width}/16 of a pixel, "
              f"edges by at most {edge}")
        if width > 8 or edge > 2:
            sys.exit("That is too different, so something is wrong with how letters are drawn. Nothing was changed.")
        make(widths, size)


if __name__ == "__main__":
    main()
