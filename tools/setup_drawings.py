#!/usr/bin/env python3
"""Draw docs/mkdocs/img/usb-hub.png, remote-access.png and gestures.png.

The sockets and helpers come from connection_drawings.py, so the Tab5 looks the
same in every drawing. Needs Chrome or Edge. Run: python tools/setup_drawings.py
"""
from connection_drawings import (BLUE, RED, GREEN, W, text, rect, circ, usb_a, tab5, cable, plug,
                                 usb_c, render)

GREY = "#3d4852"
GOLD = "#b57a00"


def card(x, y, w, h, title, lines, col, fill="#fff"):
    s = rect(x, y, w, h, 12, fill, col, 4) + text(x+w/2, y+40, title, 27, col, weight=700)
    return s + "".join(text(x+w/2, y+74+i*28, t, 20, GREY) for i, t in enumerate(lines))


def arrow(x1, y1, x2, y2, col, both=False):
    import math
    a = math.atan2(y2-y1, x2-x1)
    def head(x, y, a):
        p = [(x, y)] + [(x-22*math.cos(a+d), y-22*math.sin(a+d)) for d in (.42, -.42)]
        return '<polygon points="' + " ".join(f"{u:.1f},{v:.1f}" for u, v in p) + f'" fill="{col}"/>'
    s = f'<line x1="{x1}" y1="{y1}" x2="{x2-14*math.cos(a)}" y2="{y2-14*math.sin(a)}" stroke="{col}" stroke-width="7"/>'
    return s + head(x2, y2, a) + (head(x1, y1, a+math.pi) if both else "")


def hub():
    t, a, c = tab5()
    hx, hy, hw, hh = 860, 330, 620, 120
    s = text(W/2, 62, "Radio, mouse and keyboard on one USB port", 38, weight=700)
    s += text(390, 150, "Tab5, the short side with the sockets", 25, GREY) + t
    s += text(hx+hw/2, 200, "USB hub with a USB-A plug", 25, GREY) + text(hx+hw/2, 232, "powered or unpowered", 21, GREY)
    s += rect(hx, 270, hw, hh, 14, "url(#black)", "#000", 2)
    ports = (hx+110, hx+310, hx+510)
    s += "".join(usb_a(p, 330) for p in ports)
    # the hub's own cable leaves its left end
    s += cable(f"M{a[0]} {a[1]+30}V570Q{a[0]} 620 {a[0]+50} 620H740Q790 620 790 570V380Q790 330 840 330H{hx}", BLUE)
    s += plug(a[0], a[1], 100, BLUE) + text(500, 664, "Hub cable, to the USB-A port of the Tab5", 25, BLUE, weight=700)
    s += cable(f"M{c[0]} {c[1]+30}V440", RED) + plug(c[0], c[1], 62, RED)
    s += rect(c[0]-75, 440, 250, 84, 10, "#fff", RED, 4) + text(c[0]+50, 476, "Tab5 power", 23, RED, weight=700) + \
        text(c[0]+50, 505, "USB-C, 5 V, 2 A or more", 19, GREY)
    for p, name, l1, l2, col in ((ports[0], "Radio", "your usual", "data cable", BLUE), (ports[1], "Mouse", "receiver of a", "wireless mouse", GREEN),
                                 (ports[2], "Keyboard", "receiver of a", "wireless keyboard", GREEN)):
        s += plug(p, 357, 100, col) + cable(f"M{p} 400V500", col)
        s += rect(p-92, 500, 184, 118, 10, "#fff", col, 4) + text(p, 540, name, 25, col, weight=700) + \
            text(p, 572, l1, 19, GREY) + text(p, 598, l2, 19, GREY)
    s += text(hx+hw/2, 664, "One receiver for mouse and keyboard together also works.", 22, GREY)
    s += text(W/2, 745, "Plug everything in with the radio off. Then switch the radio on.", 25, "#1b2733", weight=700)
    return s


def remote():
    s = text(W/2, 62, "Reach the Tab5 from outside your home", 38, weight=700)
    s += rect(830, 120, 720, 560, 20, "#f3f7f4", GREEN, 3) + text(1190, 160, "Your home network", 27, GREEN, weight=700)
    s += card(50, 300, 300, 170, "You, away", ["phone or laptop", "with the same tunnel", "program"], BLUE)
    s += card(890, 300, 290, 170, "Tunnel computer", ["Raspberry Pi, NAS, PC", "or router, always on:", "Tailscale or WireGuard"], GREEN)
    s += card(1270, 300, 230, 170, "Tab5", ["its normal", "home address", "in the browser"], GREEN)
    s += rect(350, 352, 540, 66, 0, "#dbe8f8", BLUE, 3) + text(590, 393, "Encrypted tunnel through the internet", 25, BLUE, weight=700)
    s += arrow(1186, 385, 1264, 385, GREEN)
    s += card(50, 545, 300, 110, "Anybody else", ["on the internet"], RED)
    s += arrow(356, 600, 800, 600, RED)
    s += f'<path d="M782 560l80 80M862 560l-80 80" stroke="{RED}" stroke-width="14" stroke-linecap="round"/>'
    s += text(590, 700, "No port of the Tab5 is open to the internet", 23, RED, weight=700)
    s += text(W/2, 745, "The tunnel is the login. The Tab5 itself has no password.", 25, "#1b2733", weight=700)
    return s


def gestures():
    x, y, w, h = 330, 130, 940, 529
    s = text(W/2, 62, "Where to touch the Tab5 screen", 38, weight=700)
    s += rect(x-18, y-18, w+36, h+36, 22, "#111418") + rect(x, y, w, h, 4, "#0a0d10")
    s += rect(x, y, w, 44, 0, "#232a31")
    for px, t in ((.055, "Band"), (.18, "Mode"), (.29, "BW"), (.5, "Frequency"), (.76, "S-meter"), (.93, "Zoom")):
        s += text(x+w*px, y+30, t, 21, "#ffd34d", weight=700)
    # spectrum trace and waterfall
    import math
    pts = []
    for i in range(0, w+1, 4):
        v = 14+5*math.sin(i*.9)*math.sin(i*.23)
        for c, a, b in ((180, 90, 7), (430, 120, 9), (610, 60, 6), (800, 84, 8)):
            v += a*math.exp(-((i-c)/b)**2)
        pts.append(f"{x+i},{y+214-v:.0f}")
    s += f'<polyline points="{" ".join(pts)}" fill="none" stroke="#3fbf3f" stroke-width="3"/>'
    s += rect(x, y+218, w, 30, 0, "#1a2026") + "".join(text(x+w*p, y+240, t, 18, "#c9d1d9") for p, t in ((.2, "14.060"), (.45, "14.070"), (.7, "14.080")))
    s += rect(x, y+248, w, h-248, 0, "#04081c")
    for c, o in ((180, .7), (430, 1), (610, .5), (800, .7)):
        s += f'<rect x="{x+c-5}" y="{y+248}" width="10" height="{h-248}" fill="#2f8fe0" opacity="{o}"/>'
    # grips
    s += rect(x+2, y+215, 8, 110, 4, "#aab2ba") + rect(x+w-10, y+215, 8, 110, 4, "#aab2ba") + rect(x+w/2-65, y+h-10, 130, 8, 4, "#aab2ba")
    s += arrow(x+14, y+270, x+150, y+270, "#ffb52e") + arrow(x+w-14, y+270, x+w-150, y+270, "#ffb52e") + arrow(x+w/2, y+h-14, x+w/2, y+h-110, "#ffb52e")
    s += text(x+w/2, y+330, "Tap: tune.  Drag: pan.  Two fingers: zoom.", 26, "#fff", weight=700)
    s += text(x+w/2, y+366, "Hold, then drag: tune exactly.", 26, "#fff", weight=700)

    def side(cx, t, lines):
        return text(cx, y+230, t, 26, GOLD, weight=700) + "".join(text(cx, y+266+i*28, l, 21, GREY) for i, l in enumerate(lines))
    s += side(155, "Modes page", ["swipe right", "from the left edge,", "or tap the grip"])
    s += side(1440, "Settings", ["swipe left", "from the right edge,", "or tap the grip"])
    s += text(W/2, 712, "Memory channels", 26, GOLD, weight=700) + text(W/2, 744, "swipe up from the bottom edge, or tap the grip", 21, GREY)
    s += text(W/2, 102, "Tap a field in the top bar to change it", 23, GREY)
    return s


if __name__ == "__main__":
    render((("usb-hub", hub), ("remote-access", remote), ("gestures", gestures)))
