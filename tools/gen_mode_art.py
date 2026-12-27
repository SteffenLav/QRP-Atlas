#!/usr/bin/env python3
"""Mode board icons for WEFAX, FT8/FT4 and SSTV (operator, 2026-12-27).

Drawn once here, 148x44, one colour: the tile's group colour in two or three
strengths. Writes main/ui/mode_art_img.c (A8 masks for the Tab5) and the
pictures in main/net/www/index.html (SVG).
They are icons, not copies: cropped screenshots were tried first and the
operator refused them.
"""
import math, re, sys
from PIL import Image, ImageChops, ImageDraw

W, H, S = 148, 44, 8

# A shape is (kind, data, strength). Strength 0 cuts a hole in what is below.
def rect(x, y, w, h, o=1, r=0): return ("rect", (x, y, w, h, r), o)
def circle(cx, cy, r, o=1):     return ("circle", (cx, cy, r), o)
def poly(pts, o=1):             return ("poly", pts, o)
def line(pts, w, o=1):          return ("line", (pts, w), o)

def bez(p, n=24):
    """One cubic curve as points."""
    return [tuple(sum(c * q[k] for c, q in zip(((1-t)**3, 3*t*(1-t)**2, 3*t*t*(1-t), t**3), p)) for k in (0, 1))
            for t in (i / n for i in range(n + 1))]

def wefax():
    """A front with its half circles and triangles, isobars and the low."""
    f = lambda x: 9 + 19 * math.sin(math.pi * min(x, 105) / 210) ** 1.0 - max(0, x - 105) ** 2 / 130
    front = [(x, f(x)) for x in range(0, W + 1, 4)]
    out = [line(bez([(38, 0), (52, 16), (48, 32), (34, 44)]), 2, .45),
           line(bez([(88, 0), (102, 16), (98, 32), (80, 44)]), 2, .45),
           line(front, 3)]
    for i, cx in enumerate((26, 60, 94, 126)):
        a = math.atan2(f(cx + 4) - f(cx - 4), 8)
        at = lambda u, v: (cx + u * math.cos(a) + v * math.sin(a), f(cx) + u * math.sin(a) - v * math.cos(a))
        if i % 2 == 0: out.append(poly([at(9 * math.cos(t * math.pi / 16), 9 * math.sin(t * math.pi / 16)) for t in range(17)]))
        else:          out.append(poly([at(-9, 0), at(9, 0), at(0, -12)]))
    return out + [rect(4, 26, 5, 18), rect(4, 39, 14, 5)]          # L

def ft8():
    """Three slots of a waterfall: the same stations come back, or skip one."""
    out = [rect(0, 0, W, H, .14, 4)]
    ST = [(8, 11, 1, 7), (26, 11, .45, 5), (52, 11, 1, 5), (68, 11, 1, 1), (92, 11, .45, 6), (110, 11, 1, 2), (129, 11, .45, 7)]
    for s in range(3):
        y = 1 + s * 15
        out += [rect(x, y, w, 12, o, 1.5) for x, w, o, slots in ST if slots >> s & 1]
        if s < 2: out.append(rect(0, y + 13, W, 1, .7))
    return out

def sstv():
    """The test card: grid, circle, colour bars, centre cross, stripes."""
    cx, cy, r = 74, 22, 21
    def inside(x0, x1, y0, y1, o):
        half = lambda x: math.sqrt(max(0, r * r - (x - cx) ** 2))
        xs = [x0 + (x1 - x0) * i / 8 for i in range(9)]
        return poly([(x, max(y0, cy - half(x))) for x in xs] + [(x, min(y1, cy + half(x))) for x in reversed(xs)], o)
    out = [rect(x, 0, 1.5, H, .4) for x in (8, 23, 38, 108.5, 123.5, 138.5)]
    out += [rect(0, y, W, 1.5, .4) for y in (6, 21, 36)]
    out += [circle(cx, cy, r + 2.5, 0), circle(cx, cy, r, .16)]
    out += [inside(60, 88, 0, 9, 1)]
    out += [inside(53 + i * 7, 60 + i * 7, 12, 26, o) for i, o in enumerate((.95, .7, .45, .6, .35, .85))]
    out += [inside(57 + i * 5, 59.5 + i * 5, 29, 44, .9) for i in range(7)]
    return out

ART = {"wefax": wefax(), "ft8": ft8(), "sstv": sstv()}

def mask(shapes):
    im = Image.new("L", (W * S, H * S), 0)
    for kind, d, o in shapes:
        m = Image.new("L", im.size, 0); g = ImageDraw.Draw(m)
        k = lambda pts: [(x * S, y * S) for x, y in pts]
        if kind == "rect":
            x, y, w, h, r = d; g.rounded_rectangle((x * S, y * S, (x + w) * S - 1, (y + h) * S - 1), r * S, fill=255)
        elif kind == "circle":
            x, y, r = d; g.ellipse(((x - r) * S, (y - r) * S, (x + r) * S, (y + r) * S), fill=255)
        elif kind == "poly": g.polygon(k(d), fill=255)
        else: g.line(k(d[0]), fill=255, width=round(d[1] * S), joint="curve")
        if o == 0: im = ImageChops.multiply(im, ImageChops.invert(m))
        else: im = ImageChops.screen(im, m.point(lambda v: round(v * o)))
    return im.resize((W, H), Image.LANCZOS)

def svg(shapes):
    n = lambda v: ("%.1f" % v).rstrip("0").rstrip(".")
    out = []
    for kind, d, o in shapes:
        a = ' fill="#0b121a"' if o == 0 else "" if o == 1 else ' opacity="%s"' % str(o).lstrip("0")
        if kind == "rect": out.append('<rect x="%s" y="%s" width="%s" height="%s" rx="%s"%s/>' % (*map(n, d), a))
        elif kind == "circle": out.append('<circle cx="%s" cy="%s" r="%s"%s/>' % (*map(n, d), a))
        elif kind == "poly": out.append('<polygon points="%s"%s/>' % (" ".join(n(x) + "," + n(y) for x, y in d), a))
        else: out.append('<polyline points="%s" fill="none" stroke="currentColor" stroke-width="%s"%s/>' % (" ".join(n(x) + "," + n(y) for x, y in d[0]), n(d[1]), a))
    return "".join(out)

if "--preview" in sys.argv:
    sh = Image.new("RGB", (3 * 460, 160), (0x0b, 0x12, 0x1a))
    for i, (k, c) in enumerate((("wefax", (79, 209, 161)), ("ft8", (180, 140, 255)), ("sstv", (79, 209, 161)))):
        m = mask(ART[k]).resize((W * 3, H * 3), Image.NEAREST)
        sh.paste(Image.new("RGB", m.size, c), (8 + i * 460, 14), m)
    sh.save(sys.argv[-1]); sys.exit()

c = ["// Generated by tools/gen_mode_art.py - do not hand-edit.\n// A8 masks, drawn in the tile's group colour.\n#include \"lvgl.h\"\n"]
for name, shapes in ART.items():
    d = mask(shapes).tobytes()
    c.append("\nstatic const uint8_t s_%s[] = {\n" % name +
             "".join("    " + "".join("0x%02x," % b for b in d[i:i + 16]) + "\n" for i in range(0, len(d), 16)) +
             "};\n\nconst lv_image_dsc_t g_mode_art_%s = {\n    .header = {\n"
             "        .magic = LV_IMAGE_HEADER_MAGIC,\n        .cf = LV_COLOR_FORMAT_A8,\n"
             "        .w = %d,\n        .h = %d,\n        .stride = %d,\n    },\n"
             "    .data_size = sizeof(s_%s),\n    .data = s_%s,\n};\n" % (name, W, H, W, name, name))
open("main/ui/mode_art_img.c", "w", newline="\n").write("".join(c))
P = "main/net/www/index.html"
t = open(P, "rb").read()
for screen, name in (("ft8", "ft8"), ("ft4", "ft8"), ("wefax", "wefax"), ("sstv", "sstv")):
    t, n = re.subn(rb'(data-screen="' + screen.encode() + rb'"(?:(?!</button>).)*?class="mb-art"[^>]*>).*?(</svg>)',
                   lambda m: m[1] + svg(ART[name]).encode() + m[2], t, flags=re.S)
    assert n == 1, screen
open(P, "wb").write(t)
