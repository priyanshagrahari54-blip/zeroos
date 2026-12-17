#!/usr/bin/env python3
"""Generate freestanding font/icon atlases from TTFs (build-time tool).

Reads:
    tools/fonts/DejaVuSans.ttf, tools/fonts/DejaVuSans-Bold.ttf
    tools/fonts/fa-solid-900.ttf + tools/fonts/fa-icons.yml
Writes:
    userspace/desktop/src/font_atlas_data.c
    userspace/desktop/include/zeroos/desktop/font_atlas.h

The generated data is committed, so normal builds never need this tool or
the TTFs.  Re-run after changing the charset or sizes:

    python3 tools/build_font_atlas.py

Glyphs are 8-bit coverage alpha (0..255), rendered with Pillow at the exact
pixel size; the freestanding renderer blits them with zd_color_blend().
Pixel convention: a glyph is blitted at (pen_x + bx, y + ty) where y is the
top of the ascent line (the same 'top-left' convention zd_draw_text uses).
"""
import os
import re

from PIL import ImageFont

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
FONTS = os.path.join(ROOT, "tools", "fonts")
OUT_C = os.path.join(ROOT, "userspace", "desktop", "src", "font_atlas_data.c")
OUT_H = os.path.join(ROOT, "userspace", "desktop", "include", "zeroos",
                     "desktop", "font_atlas.h")

# ASCII + typographic extras used by the UI (degree, dashes, quotes, arrows).
EXTRA = [0xB0, 0x2013, 0x2014, 0x2018, 0x2019, 0x201C, 0x201D, 0x2026,
         0x2190, 0x2191, 0x2192, 0x2193]
CODEPOINTS = list(range(0x20, 0x7F)) + EXTRA

# (name, ttf file, px size, optional charset string)
TEXT_ATLASES = [
    ("reg11",  "DejaVuSans.ttf",      11, None),
    ("reg14",  "DejaVuSans.ttf",      14, None),
    ("bold16", "DejaVuSans-Bold.ttf", 16, None),
    ("bold28", "DejaVuSans-Bold.ttf", 28, None),
    ("digits72", "DejaVuSans.ttf",    72, "0123456789: "),
]

# Brand icons (fa-brands-400.ttf): app launcher identities.
BRANDS = [
    "chrome", "discord", "spotify", "figma", "slack", "google-drive",
    "youtube", "telegram", "whatsapp", "github", "dropbox", "firefox",
    "apple", "windows", "android", "linux", "dribbble", "instagram",
    "twitter", "steam",
]
BRAND_SIZES = [("brands16", 16), ("brands22", 22)]

# Icon names -> (draw.h enum name, FA name candidates)
ICONS = [
    ("ZD_ICON_HOME",        ["house", "home"]),
    ("ZD_ICON_FOLDER",      ["folder"]),
    ("ZD_ICON_SEARCH",      ["magnifying-glass", "search"]),
    ("ZD_ICON_GEAR",        ["gear", "cog"]),
    ("ZD_ICON_WIFI",        ["wifi"]),
    ("ZD_ICON_BATTERY",     ["battery-full", "battery-4", "battery"]),
    ("ZD_ICON_MUSIC",       ["music"]),
    ("ZD_ICON_PLAY",        ["play"]),
    ("ZD_ICON_DOWNLOAD",    ["download"]),
    ("ZD_ICON_LOCK",        ["lock"]),
    ("ZD_ICON_SPARKLE",     ["wand-magic-sparkles", "magic", "star"]),
    ("ZD_ICON_CHECK",       ["check"]),
    ("ZD_ICON_CLOUD_SUN",   ["cloud-sun", "sun-cloud", "cloud"]),
    ("ZD_ICON_CHIP",        ["microchip", "chip"]),
    ("ZD_ICON_CHART",       ["chart-simple", "chart-line", "chart-column"]),
    ("ZD_ICON_CALENDAR",    ["calendar", "calendar-days"]),
    ("ZD_ICON_ENVELOPE",    ["envelope", "mail-bulk", "mail-forward"]),
    ("ZD_ICON_IMAGE",       ["image", "file-image", "photo-film"]),
    ("ZD_ICON_TERMINAL",    ["terminal", "square-terminal"]),
    ("ZD_ICON_FOLDER_OPEN", ["folder-open"]),
]
ICON_SIZES = [("icons16", 16), ("icons22", 22)]


def rasterize(font, ch):
    """Return (alpha_bytes, w, h, bx, ty, advance) for one character.

    bx/ty place the bitmap relative to (pen_x, ascent-top).  advance is the
    pen advance in whole pixels.
    """
    mask, offset = font.getmask2(ch, mode="L")
    if len(mask) == 0 or mask.size[0] == 0 or mask.size[1] == 0:
        return b"", 0, 0, 0, 0, int(round(font.getlength(ch)))
    w, h = mask.size
    data = bytes(mask)
    adv = int(round(font.getlength(ch)))
    return data, w, h, offset[0], offset[1], max(adv, 1)


def build_text_atlas(name, ttf, px, charset=None):
    cps = [ord(c) for c in charset] if charset else CODEPOINTS
    font = ImageFont.truetype(os.path.join(FONTS, ttf), px)
    ascent, descent = font.getmetrics()
    alphas = []
    glyphs = []
    offset = 0
    for cp in cps:
        data, w, h, bx, ty, adv = rasterize(font, chr(cp))
        alphas.append(data)
        glyphs.append((offset, w, h, adv, bx, ty))
        offset += len(data)
    return {
        "name": name, "px": px, "ascent": ascent, "descent": descent,
        "alpha": b"".join(alphas), "glyphs": glyphs, "cps": cps,
    }


def parse_fa_icons(path):
    """Minimal parse of fontawesome metadata/icons.yml: name -> unicode."""
    out = {}
    name = None
    with open(path, "r", encoding="utf-8") as f:
        for line in f:
            m = re.match(r"^([a-z0-9-]+):\s*$", line)
            if m:
                name = m.group(1)
                continue
            m = re.match(r"^\s+unicode:\s*([0-9a-fA-F]+)\s*$", line)
            if m and name:
                out[name] = int(m.group(1), 16)
                name = None
    return out


def build_brand_atlas(name, px, yml_map, fa_path):
    font = ImageFont.truetype(fa_path, px)
    ascent, descent = font.getmetrics()
    alphas = []
    glyphs = []
    offset = 0
    resolved = []
    for cand in BRANDS:
        if cand not in yml_map:
            raise SystemExit("no FA brand glyph for %s" % cand)
        cp = yml_map[cand]
        data, w, h, bx, ty, adv = rasterize(font, chr(cp))
        alphas.append(data)
        glyphs.append((offset, w, h, adv, bx, ty))
        offset += len(data)
        resolved.append((cand, "%04x" % cp))
    return {
        "name": name, "px": px, "ascent": ascent, "descent": descent,
        "alpha": b"".join(alphas), "glyphs": glyphs,
        "cps": [0] * len(glyphs), "resolved": resolved,
    }


def build_icon_atlas(name, px, yml_map, fa_font_path):
    font = ImageFont.truetype(fa_font_path, px)
    ascent, descent = font.getmetrics()
    alphas = []
    glyphs = []
    offset = 0
    resolved = []
    for enum_name, candidates in ICONS:
        cp = None
        used = None
        for cand in candidates:
            if cand in yml_map:
                cp = yml_map[cand]
                used = cand
                break
        if cp is None:
            raise SystemExit("no FA glyph for %s (tried %s)" % (enum_name,
                                                                candidates))
        data, w, h, bx, ty, adv = rasterize(font, chr(cp))
        alphas.append(data)
        glyphs.append((offset, w, h, adv, bx, ty))
        offset += len(data)
        resolved.append((enum_name, used, "%04x" % cp))
    return {
        "name": name, "px": px, "ascent": ascent, "descent": descent,
        "alpha": b"".join(alphas), "glyphs": glyphs,
        "cps": [0] * len(glyphs), "resolved": resolved,
    }


def c_bytes(data, name):
    lines = ["static const uint8_t %s[%d] = {" % (name, max(len(data), 1))]
    row = []
    for b in data:
        row.append("%3d," % b)
        if len(row) == 16:
            lines.append("    " + " ".join(row))
            row = []
    if row:
        lines.append("    " + " ".join(row))
    lines.append("};")
    return "\n".join(lines)


def main():
    atlases = []
    for name, ttf, px, cs in TEXT_ATLASES:
        atlases.append(build_text_atlas(name, ttf, px, cs))
        print("text atlas %-7s %-18s px=%d bytes=%d"
              % (name, ttf, px, len(atlases[-1]["alpha"])))

    yml_map = parse_fa_icons(os.path.join(FONTS, "fa-icons.yml"))
    fa_path = os.path.join(FONTS, "fa-solid-900.ttf")
    for name, px in ICON_SIZES:
        a = build_icon_atlas(name, px, yml_map, fa_path)
        atlases.append(a)
        print("icon atlas %-7s px=%d bytes=%d" % (name, px, len(a["alpha"])))
    for enum_name, used, cp in atlases[-1]["resolved"]:
        print("    %-20s %-22s U+%s" % (enum_name, used, cp))

    brand_path = os.path.join(FONTS, "fa-brands-400.ttf")
    for name, px in BRAND_SIZES:
        a = build_brand_atlas(name, px, yml_map, brand_path)
        atlases.append(a)
        print("brand atlas %-7s px=%d bytes=%d" % (name, px, len(a["alpha"])))

    # ---------------- header ----------------
    h = []
    h.append("/* Generated by tools/build_font_atlas.py - do not edit. */")
    h.append("#ifndef ZEROOS_DESKTOP_FONT_ATLAS_H")
    h.append("#define ZEROOS_DESKTOP_FONT_ATLAS_H")
    h.append("")
    h.append("#include <stdint.h>")
    h.append("")
    h.append("struct zd_bitmap;")
    h.append("")
    h.append("/* One rasterized glyph: 8-bit coverage alpha, placed at")
    h.append(" * (pen_x + bx, y + ty) where y is the top of the ascent line. */")
    h.append("struct zd_font_glyph {")
    h.append("    uint16_t off;   /* offset into the atlas alpha array */")
    h.append("    uint8_t w, h;   /* bitmap size (0 = blank glyph) */")
    h.append("    uint8_t adv;    /* pen advance */")
    h.append("    int8_t bx;      /* left bearing (can be negative) */")
    h.append("    int8_t ty;      /* top offset from ascent line */")
    h.append("};")
    h.append("")
    h.append("struct zd_font_atlas {")
    h.append("    const uint8_t *alpha;")
    h.append("    int32_t ascent, descent;")
    h.append("    int32_t nglyphs;")
    h.append("    const uint32_t *cps;              /* codepoint per glyph */")
    h.append("    const struct zd_font_glyph *glyphs;")
    h.append("};")
    h.append("")
    for a in atlases:
        h.append("extern const struct zd_font_atlas zd_font_%s;" % a["name"])
    h.append("")
    h.append("/* Renderer (userspace/desktop/src/font.c). */")
    h.append("const struct zd_font_glyph *zd_font_glyph(")
    h.append("    const struct zd_font_atlas *a, uint32_t cp);")
    h.append("int32_t zd_font_width(const struct zd_font_atlas *a, const char *s);")
    h.append("void zd_font_draw(struct zd_bitmap *bm, int32_t x, int32_t y,")
    h.append("                  const char *s, uint32_t xrgb,")
    h.append("                  const struct zd_font_atlas *a);")
    h.append("void zd_font_draw_c(struct zd_bitmap *bm, int32_t x, int32_t y,")
    h.append("                    const char *s, uint32_t xrgb,")
    h.append("                    const struct zd_font_atlas *a);")
    h.append("")
    h.append("/* Brand glyphs (fa-brands), index = order in tools/build_font_atlas.py. */")
    h.append("enum zd_brand_icon {")
    for i, b in enumerate(BRANDS):
        h.append("    ZD_BRAND_%s = %d," % (b.upper().replace("-", "_"), i))
    h.append("    ZD_BRAND_COUNT")
    h.append("};")
    h.append("void zd_brand_draw(struct zd_bitmap *bm, int32_t cx, int32_t cy,")
    h.append("                   int32_t size, enum zd_brand_icon icon,")
    h.append("                   uint32_t xrgb);")
    h.append("")
    h.append("#endif /* ZEROOS_DESKTOP_FONT_ATLAS_H */")
    with open(OUT_H, "w") as f:
        f.write("\n".join(h) + "\n")

    # ---------------- source ----------------
    src = []
    src.append("/* Generated by tools/build_font_atlas.py - do not edit. */")
    src.append('#include <zeroos/desktop/font_atlas.h>')
    src.append("")
    total = 0
    for a in atlases:
        total += len(a["alpha"])
        src.append(c_bytes(a["alpha"], "alpha_" + a["name"]))
        src.append("")
    for a in atlases:
        src.append("static const uint32_t cps_%s[%d] = {"
                   % (a["name"], max(len(a["cps"]), 1)))
        row = []
        for cp in a["cps"]:
            row.append("%d," % cp)
            if len(row) == 12:
                src.append("    " + " ".join(row))
                row = []
        if row:
            src.append("    " + " ".join(row))
        src.append("};")
        src.append("static const struct zd_font_glyph glyphs_%s[%d] = {"
                   % (a["name"], max(len(a["glyphs"]), 1)))
        for g in a["glyphs"]:
            src.append("    { %d, %d, %d, %d, %d, %d },"
                       % (g[0], g[1], g[2], g[3], g[4], g[5]))
        src.append("};")
        src.append("")
    for a in atlases:
        src.append("const struct zd_font_atlas zd_font_%s = {" % a["name"])
        src.append("    alpha_%s, %d, %d, %d, cps_%s, glyphs_%s };"
                   % (a["name"], a["ascent"], a["descent"],
                      len(a["glyphs"]), a["name"], a["name"]))
    with open(OUT_C, "w") as f:
        f.write("\n".join(src) + "\n")
    print("wrote %s (%d alpha bytes total)" % (OUT_C, total))
    print("wrote %s" % OUT_H)


if __name__ == "__main__":
    main()
