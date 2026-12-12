# Builds src/fontdata.h: glyph atlas for the GUI from Wine's Tahoma (LGPL 2.1+, from the Wine project) - the face Heist draws with.
from PIL import Image, ImageFont
import math
import os
D = os.path.dirname(os.path.abspath(__file__))
W = os.path.join(D, "fonts") + os.sep
FONTS = [  # name, file, px size (UI text sizes)
    ("SMALL", W + "tahoma.ttf", 11),      # track names, strip, layer rows
    ("NORMAL", W + "tahoma.ttf", 12),     # buttons, menus, browser, section titles
    ("BOLD", W + "tahomabd.ttf", 11),     # M / S, pad numbers
    ("TITLE", W + "tahomabd.ttf", 12),
    ("BIG", W + "tahomabd.ttf", 16),
    ("CAP", W + "tahoma.ttf", 10),        # captions under controls, knob labels
    ("TAB", W + "tahomabd.ttf", 10),      # page tabs
]
CHARS = list(range(32, 127)) + list(range(160, 256))
SCALES = [1.0, 1.1, 1.2, 1.25, 1.35, 1.5, 1.75, 2.0, 2.25, 2.5, 3.0]   # 11.10: Preferences > UI scaling, as designed (100 - 300 %)
SS = 4          # supersampling
GAMMA1 = 0.7   # 10.62: the 100 % faces' grey edges a touch heavier, like Windows' text contrast
GAMMA = 0.8     # a touch heavier, like Windows' text contrast   # each UI size: each face is rasterised at its own size for each
AW = 1024
x = y = rowh = 0
img = Image.new("L", (AW, 8192), 0)
meta = []   # (scale index, name, asc, desc, glyphs)
for si, sc in enumerate(SCALES):
    for name, path, px in FONTS:
        f = ImageFont.truetype(path, px * sc)
        asc, desc = f.getmetrics()
        # glyph shapes: drawn 4x larger without the hinter's pixel snapping, then averaged down - smooth edges like
        # Windows' own (Direct2D) text instead of the jagged hinted bitmap
        if sc == 1.0:   # 10.62: the 100 % faces as designed draws its text (seen on Windows): smooth grey edges on a
            import freetype   # shape snapped to the pixel rows (FreeType's light hinting), the font's own fractional widths
                              # (a 47-letter tooltip of the design's: 246 px wide - these 245.9, 10.61's whole-pixel hinted
                              # widths 260). (10.60 had them one-bit - wrong: jagged and thin.) On Windows Heist draws with
                              # Windows' own Tahoma (editor_win.cpp)
            face = freetype.Face(path); face.set_pixel_sizes(0, px)
            gl = []
            for c in CHARS:
                face.load_char(chr(c), freetype.FT_LOAD_RENDER | freetype.FT_LOAD_NO_BITMAP | freetype.FT_LOAD_TARGET_LIGHT)
                gs = face.glyph; bm = gs.bitmap
                adv = gs.linearHoriAdvance / 65536.0   # (the font's own width, not rounded: the design's text measures so)
                if c == 32 or c == 160 or bm.width == 0 or bm.rows == 0:
                    gl.append((0, 0, 0, 0, 0, 0, adv)); continue
                g = Image.new("L", (bm.width, bm.rows), 0)
                for yy in range(bm.rows):
                    row = bm.buffer[yy * bm.pitch:(yy + 1) * bm.pitch]
                    for xx in range(bm.width):
                        g.putpixel((xx, yy), int(round(255 * (row[xx] / 255) ** GAMMA1)))
                if x + bm.width + 1 > AW:
                    x = 0; y += rowh + 1; rowh = 0
                img.paste(g, (x, y))
                gl.append((x, y, bm.width, bm.rows, gs.bitmap_left, asc - gs.bitmap_top, adv))
                x += bm.width + 1; rowh = max(rowh, bm.rows)
            meta.append((si, name, asc, desc, gl))
            continue
        fb = ImageFont.truetype(path, px * sc * SS)
        ascb, _ = fb.getmetrics()
        gl = []
        for c in CHARS:
            ch = chr(c)
            adv = fb.getlength(ch) / SS
            if c == 32 or c == 160:
                gl.append((0, 0, 0, 0, 0, 0, adv)); continue
            mask, (oxb, oyb) = fb.getmask2(ch, mode="L")
            wb, hb = mask.size
            if wb == 0 or hb == 0:
                gl.append((0, 0, 0, 0, 0, 0, adv)); continue
            yb = oyb - ascb + asc * SS   # top of the glyph in big pixels below the line top, on this size's baseline
            x0, y0 = math.floor(oxb / SS), math.floor(yb / SS)
            sx, sy = oxb - x0 * SS, int(round(yb - y0 * SS))
            W4 = ((sx + wb + SS - 1) // SS) * SS; H4 = ((sy + hb + SS - 1) // SS) * SS
            big = Image.new("L", (W4, H4), 0)
            big.paste(Image.frombytes("L", (wb, hb), bytes(mask)), (sx, sy))
            g = big.reduce(SS)
            g = g.point(lambda v: int(round(255 * (v / 255) ** GAMMA)))
            ox, oy = x0, y0
            w, h = g.size
            if x + w + 1 > AW:
                x = 0; y += rowh + 1; rowh = 0
            img.paste(g, (x, y))
            gl.append((x, y, w, h, ox, oy, adv))   # oy measured from the top of the line (ascent at asc)
            x += w + 1; rowh = max(rowh, h)
        meta.append((si, name, asc, desc, gl))
H = y + rowh + 1
img = img.crop((0, 0, AW, H))
data = img.tobytes()
# run-length code the zeros (most of the atlas): 0, n = n zero bytes; anything else is itself
rle = bytearray(); i = 0
while i < len(data):
    if data[i] == 0:
        n = 0
        while i < len(data) and data[i] == 0 and n < 255: n += 1; i += 1
        rle += bytes([0, n])
    else:
        rle.append(data[i]); i += 1
names = [m[0] for m in FONTS]
out = []
out.append("// generated by tools/genfont.py from Wine's Tahoma (GNU LGPL 2.1 or later, see FONT_LICENSE.txt). Do not edit.")
out.append("#pragma once")
out.append(f"static const int kAtlasW = {AW}, kAtlasH = {H};")
out.append("struct GlyphInfo { short x, y, w, h, ox, oy; float adv; };")
out.append("struct FontInfo { int asc, desc; const GlyphInfo* g; };")
out.append(f"enum {{ UI_SCALES = {len(SCALES)} }};")
out.append("static const float kUiScales[UI_SCALES] = {" + ", ".join(f"{s}f" for s in SCALES) + "};")
for si, name, asc, desc, gl in meta:
    out.append(f"static const GlyphInfo kGlyphs_{name}_{si}[{len(gl)}] = {{")
    out.append(",".join("{%d,%d,%d,%d,%d,%d,%.3ff}" % g for g in gl))
    out.append("};")
out.append("enum { " + ", ".join(f"FONT_{n}" for n in names) + ", FONT_COUNT };")
out.append("static const float kFacePx[FONT_COUNT] = {" + ", ".join(f"{m[2]}.f" for m in FONTS) + "};   // each face's size at 100 %")
out.append("static const bool kFaceBold[FONT_COUNT] = {" + ", ".join("true" if "tahomabd" in m[1] else "false" for m in FONTS) + "};")
rows = []
for si in range(len(SCALES)):
    rows.append("{" + ",".join(f"{{{m[2]},{m[3]},kGlyphs_{m[1]}_{si}}}" for m in meta if m[0] == si) + "}")
out.append("static const FontInfo kFontsS[UI_SCALES][FONT_COUNT] = {" + ",".join(rows) + "};")
out.append(f"#define kFonts (kFontsS[{SCALES.index(1.0)}])   // the 100 % faces: layout metrics")
# glyph index: chars 32..126 -> 0..94, 160..255 -> 95..190
out.append("static inline int GlyphIndex(unsigned c) { return c >= 32 && c < 127 ? (int)c - 32 : (c >= 160 && c < 256 ? (int)c - 160 + 95 : '?' - 32); }")
out.append(f"static const unsigned char kAtlasRLE[{len(rle)}] = {{")
for i in range(0, len(rle), 4000):
    out.append(",".join(str(b) for b in rle[i:i+4000]) + ",")
out.append("};")
open(os.path.join(D, "..", "src", "fontdata.h"), "w").write("\n".join(out) + "\n")
img.save(os.path.join(D, "..", "build", "atlas.png"))
print("atlas", AW, "x", H, len(data), "bytes, packed", len(rle))
