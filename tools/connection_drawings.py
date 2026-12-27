#!/usr/bin/env python3
"""Draw docs/mkdocs/img/connect-*.png: which cable goes in which socket.

The socket order and position on each panel were read from the manufacturers' own
photos (M5Stack Tab5 product page, QRP Labs QMX, QMX+ and QDX pages). Do not move a
socket without a photo of the panel: a wrong drawing is worse than none.

Both panels are drawn as seen when you look straight at the sockets, screen up.
Needs Chrome or Edge. Run: python tools/connection_drawings.py
"""
import os, subprocess, tempfile, sys
from pathlib import Path

OUT = Path(__file__).resolve().parent.parent / "docs/mkdocs/img"
BLUE, RED, GREEN = "#1769c4", "#c8372d", "#2b7a3a"
W, H = 1600, 800


def text(x, y, s, size=24, fill="#1b2733", anchor="middle", weight=400):
    return (f'<text x="{x}" y="{y}" font-size="{size}" fill="{fill}" text-anchor="{anchor}" '
            f'font-weight="{weight}">{s}</text>')


def rect(x, y, w, h, r, fill, stroke="none", sw=0):
    return f'<rect x="{x}" y="{y}" width="{w}" height="{h}" rx="{r}" fill="{fill}" stroke="{stroke}" stroke-width="{sw}"/>'


def circ(x, y, r, fill, stroke="none", sw=0):
    return f'<circle cx="{x}" cy="{y}" r="{r}" fill="{fill}" stroke="{stroke}" stroke-width="{sw}"/>'


# ---- sockets, each centred on x, y
def usb_a(x, y):
    return rect(x-58, y-27, 116, 54, 4, "url(#metal)", "#777", 2) + rect(x-50, y-20, 100, 40, 2, "#15181b") + \
        rect(x-42, y-14, 84, 14, 1, "#e9e9e6") + "".join(rect(x-34+i*20, y-5, 11, 5, 0, "#c9a13b") for i in range(4))


def usb_c(x, y):
    return rect(x-36, y-13, 72, 26, 13, "url(#metal)", "#777", 2) + rect(x-30, y-8, 60, 16, 8, "#15181b") + \
        rect(x-20, y-2, 40, 4, 2, "#9aa0a6")


def usb_b(x, y):
    return rect(x-38, y-38, 76, 76, 4, "url(#metal)", "#777", 2) + \
        f'<path d="M{x-24} {y+26}V{y-14}L{x-14} {y-26}H{x+14}L{x+24} {y-14}V{y+26}Z" fill="#15181b"/>' + \
        rect(x-13, y-8, 26, 22, 2, "#e9e9e6")


def bnc(x, y):
    return circ(x, y, 46, "url(#metal)", "#6e6e6e", 2) + rect(x-54, y-7, 108, 14, 6, "#b9b9b4", "#777", 1) + \
        circ(x, y, 36, "#dcdcd6", "#777", 2) + circ(x, y, 27, "#f4f4ee", "#999", 1) + circ(x, y, 6, "#c9a13b")


def jack(x, y):
    return circ(x, y, 21, "url(#metal)", "#666", 2) + circ(x, y, 11, "#0b0d0f")


def dc(x, y):
    return circ(x, y, 25, "#050607", "#4a4f55", 3) + circ(x, y, 6, "#c4c4be")


def sma(x, y):
    return circ(x, y, 22, "#d9b34a", "#8c6d1f", 2) + circ(x, y, 14, "#f0dfa8", "#8c6d1f", 1) + circ(x, y, 4, "#8c6d1f")


def screw(x, y):
    return circ(x, y, 12, "#22262a", "#50565c", 2) + rect(x-7, y-1.5, 14, 3, 1, "#6a7076") + rect(x-1.5, y-7, 3, 14, 1, "#6a7076")


def panel(x, y, w, h, items, feet=False):
    s = ""
    if feet:
        s += rect(x+50, y+h-4, 54, 18, 4, "#111") + rect(x+w-104, y+h-4, 54, 18, 4, "#111")
    s += rect(x, y, w, h, 12, "url(#black)", "#000", 2)
    for sx in (x+22, x+w-22):
        for sy in (y+22, y+h-22):
            s += screw(sx, sy)
    for fn, px, py, label, used in items:
        s += fn(px, py) + text(px, py-(62 if fn in (bnc,) else 50 if fn is usb_b else 38), label, 20,
                               "#ffffff" if used else "#9aa3ab", weight=700 if used else 400)
    return s


def tab5():
    x, y, w, h = 40, 200, 700, 116
    k = w/391.0
    px = lambda v: x + (v-120)*k
    s = rect(x-6, y-14, w+12, 20, 6, "#111418") + rect(x, y, w, h, 8, "#f4f5f6", "#b9bec4", 2)
    s += rect(px(159), y+32, 60, 60, 10, "#f4f5f6", "#8a9097", 3)
    cy = y+76
    for v, lab, bw in ((240, "USB-A", 116), (315, "USB-C", 80), (379, "HEADSET", 92)):
        s += rect(px(v)-bw/2, y+8, bw, 30, 5, "#dfe3e6") + text(px(v), y+30, lab, 18 if lab != "HEADSET" else 16, weight=700)
    s += usb_a(px(240), cy) + usb_c(px(315), cy) + jack(px(379), cy)
    s += rect(px(419), y+50, 94, 50, 3, "#c62f38", "#8e1c24", 2) + rect(px(419)+10, y+60, 74, 26, 1, "#7d1720")
    s += "".join(rect(px(419)+19+i*17, y+66, 5, 14, 0, "#e8d9a0") for i in range(4)) + text(px(445), y+36, "PORT.A", 17, "#c62f38", weight=700)
    s += text(px(178), y+h+30, "Power", 19, "#5b6670") + text(px(178), y+h+53, "button", 19, "#5b6670")
    return s, (px(240), cy+27), (px(315), cy+13)


def cable(d, col):
    return f'<path d="{d}" fill="none" stroke="#fff" stroke-width="16" stroke-linecap="round"/>' \
           f'<path d="{d}" fill="none" stroke="{col}" stroke-width="10" stroke-linecap="round"/>'


def plug(x, y, w, col):
    """The plug body that hides the lower half of the socket, so the end is unmistakable."""
    return rect(x-w/2, y, w, 34, 6, col) + rect(x-w/4, y+30, w/2, 16, 4, col)


def box(cx, y, w, a, b, col):
    return rect(cx-w/2, y, w, 84, 10, "#fff", col, 4) + text(cx, y+36, a, 23, col, weight=700) + text(cx, y+65, b, 19, "#3d4852")


def drawing(title, radio_label, radio, usb, usb_w, rf, dcp, cable_name, supply, dc_dx=0):
    t, a, c = tab5()
    bot = 660
    ux, uy = usb
    s = text(W/2, 62, title, 38, weight=700)
    s += text(390, 150, "Tab5, the short side with the sockets", 25, "#3d4852") + radio_label + t + radio
    s += cable(f"M{a[0]} {a[1]+30}V{bot-60}Q{a[0]} {bot} {a[0]+60} {bot}H{ux-60}Q{ux} {bot} {ux} {bot-60}V{uy+30}", BLUE)
    s += plug(a[0], a[1], 100, BLUE) + plug(ux, uy, usb_w, BLUE)
    s += cable(f"M{c[0]} {c[1]+30}V500", RED) + plug(c[0], c[1], 62, RED)
    s += box(c[0]+60, 500, 250, "Tab5 power", "USB-C, 5 V, 2 A or more", RED)
    s += cable(f"M{rf[0]} {rf[1]+30}V{500}", GREEN) + plug(rf[0], rf[1], 60, GREEN) + box(rf[0]+rf[2], 500, 170, "Antenna", "50 ohm coax", GREEN)
    x2 = dcp[0]+dc_dx
    s += cable(f"M{dcp[0]} {dcp[1]+30}V500", RED) + plug(dcp[0], dcp[1], 40, RED) + box(x2, 500, 210, "Radio power", supply, RED)
    s += text((a[0]+ux)/2, bot+44, cable_name, 27, BLUE, weight=700)
    s += text((a[0]+ux)/2, bot+78, "It must be a data cable. It carries the receive audio, the transmit audio and the control.", 21, "#3d4852")
    return s


def svg(body):
    return (f'<svg xmlns="http://www.w3.org/2000/svg" width="{W}" height="{H}" viewBox="0 0 {W} {H}" font-family="Segoe UI,Arial,sans-serif">'
            '<defs><linearGradient id="metal" x1="0" y1="0" x2="0" y2="1"><stop offset="0" stop-color="#f1f1ee"/><stop offset=".5" stop-color="#b4b6b6"/><stop offset="1" stop-color="#84888b"/></linearGradient>'
            '<linearGradient id="black" x1="0" y1="0" x2="0" y2="1"><stop offset="0" stop-color="#33383d"/><stop offset="1" stop-color="#16191c"/></linearGradient></defs>'
            + rect(0, 0, W, H, 0, "#ffffff") + body + '</svg>')


def qmx():
    y = 180
    r = panel(800, y, 390, 168, [(bnc, 866, y+92, "RF", 1), (jack, 978, y+104, "PTT", 0), (usb_c, 1072, y+112, "USB", 1)])
    r += panel(1215, y, 350, 168, [(jack, 1280, y+104, "Paddle", 0), (jack, 1385, y+104, "Audio", 0), (dc, 1492, y+104, "DC", 1)])
    lab = text(995, 150, "QMX, right side", 25, "#3d4852") + text(1390, 150, "QMX, left side", 25, "#3d4852")
    return drawing("Connect a QMX", lab, r, (1072, y+125), 62, (866, y+138, 60), (1492, y+129), "USB-A to USB-C cable", "9 V or 12 V, as built", -35)


def qmxp():
    x, y, k = 830, 172, 700/580.0
    f = lambda v: x+(v-625)*k
    cy = y+150
    r = panel(x, y, 700, 210, [(bnc, f(697), cy-6, "RF", 1), (sma, f(790), cy, "GPS", 0), (jack, f(880), cy, "AUX", 0),
                               (usb_c, f(968), cy+4, "USB", 1), (jack, f(1056), cy, "PTT", 0), (dc, f(1140), cy-10, "DC", 1)], True)
    return drawing("Connect a QMX+", text(1180, 150, "QMX+, rear panel", 25, "#3d4852"), r, (f(968), cy+17), 62,
                   (f(697), cy+40, 40), (f(1140), cy+15), "USB-A to USB-C cable", "9 V or 12 V, as built", -10)


def qdx():
    x, y, w = 900, 172, 580
    r = panel(x, y, w, 210, [(bnc, x+100, y+118, "RF", 1), (dc, x+288, y+112, "DC", 1), (usb_b, x+470, y+122, "USB", 1)], True)
    return drawing("Connect a QDX", text(1190, 150, "QDX, rear panel", 25, "#3d4852"), r, (x+470, y+160), 66,
                   (x+100, y+164, -20), (x+288, y+137), "USB-A to USB-B cable", "9 V or 12 V, as built")


def render(jobs):
    exe = next((p for p in (r"C:\Program Files\Google\Chrome\Application\chrome.exe",
                            r"C:\Program Files (x86)\Microsoft\Edge\Application\msedge.exe") if os.path.exists(p)), None)
    if not exe:
        sys.exit("no Chrome or Edge")
    OUT.mkdir(exist_ok=True)
    for name, fn in jobs:
        with tempfile.TemporaryDirectory() as d:
            f = Path(d) / "a.html"
            f.write_text("<style>body{margin:0}</style>" + svg(fn()), encoding="utf-8")
            png = OUT / (name + ".png")
            subprocess.run([exe, "--headless=new", "--disable-gpu", "--hide-scrollbars", f"--user-data-dir={d}/p",
                            f"--window-size={W},{H}", f"--screenshot={png}", f.as_uri()],
                           check=True, stderr=subprocess.DEVNULL, stdout=subprocess.DEVNULL)
            print(png, png.stat().st_size)


if __name__ == "__main__":
    render((("connect-qmx", qmx), ("connect-qmx-plus", qmxp), ("connect-qdx", qdx)))
