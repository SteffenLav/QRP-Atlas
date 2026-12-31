#!/usr/bin/env python3
"""Wait until the radio is back after a Tab5 flash or reboot. Run it in the
background right after every flash, so nobody has to ask the operator whether
the power cycle is done (operator, 2026-12-30).

    python tools/wait_radio_back.py [bench1] [--timeout-min 120]

It reads only the serial capture. In the part after the last boot it needs, in
this order:
  1. the radio left the USB bus        ("radio disconnected" / "UAC disconnected"),
     or was not there after the boot   (a 10 s audio window of 0 before any stream
     or CAT link: a wedged radio that fails enumeration, 2026-12-31)
  2. CAT linked up again               ("cat: link-up: VN")
  3. three audio windows at 48 kHz with a signal in them, and no new disconnect

Step 1 is what makes this a power cycle and not a survival claim: a radio that
only kept streaming through the flash never satisfies it. What this can NOT
tell is WHO took the radio off the bus. A wedged radio can stream at full rate
with no signal, so the peaks must be above zero.

Exit 0 = back, 1 = timeout, 2 = the capture is dead, 3 = the capture missed the
boot (2 and 3 say nothing about the radio).
"""
import argparse, os, re, sys, time

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
TAIL = 8 * 1024 * 1024
ANSI = re.compile(r"\x1b\[[0-9;]*m")
AUDIO = re.compile(r"audio: RX (\d+) pairs/s peak L=(\d+) R=(\d+)\s+(?:clip=\d+\s+)?\(mean (\d+) over (\d+) s\)")


def evaluate(text):
    """-> (state, detail) from capture text; state is 'back' or what is missing."""
    lines = ANSI.sub("", text).splitlines()
    boot = max((i for i, l in enumerate(lines) if "App version:" in l), default=None)
    start = max((i for i, l in enumerate(lines) if "[capture] port opened" in l and "reconnect #0" in l), default=-1)
    # A capture that was started after the boot has only OLDER boots in it, and
    # an old power cycle would read as this one (2026-12-31, after a dead night).
    if boot is None or start > boot:
        return "boot missed", ""
    gone = linked = seen = False
    good, vn = 0, ""
    for l in lines[boot:]:
        if "cat: radio disconnected" in l or "audio: UAC disconnected" in l:
            gone, linked, good = True, False, 0
        elif "audio: UAC stream started" in l or "cat: radio CDC opened" in l:
            seen = True
        elif not seen and not gone and (m := AUDIO.search(l)) and int(m.group(4)) == 0:
            gone = True   # nothing on the bus at boot: the next link-up is a return
        elif gone and "cat: link-up: VN" in l:
            linked, vn = True, l.split("link-up:", 1)[1].strip()
        elif linked and (m := AUDIO.search(l)):
            _, left, right, mean, secs = map(int, m.groups())
            # The first window after the link-up spans the gap: not a fault.
            ok = 47000 <= mean <= 49000 and secs >= 5 and max(left, right) > 0
            good = good + 1 if ok else 0
    if not gone:
        return "radio has not left the USB bus since the boot", ""
    if not linked:
        return "radio is off the bus, no CAT link yet", ""
    if good < 3:
        return "CAT is back, audio not steady yet", vn
    return "back", vn


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("bench", nargs="?", default="bench1")
    ap.add_argument("--timeout-min", type=float, default=120)
    a = ap.parse_args()
    path = os.path.join(ROOT, "scratchpad", f"capture-{a.bench}.txt")
    end, last = time.time() + a.timeout_min * 60, None
    while True:
        if time.time() - os.path.getmtime(path) > 120:
            print(f"CAPTURE DEAD: nothing written to {path} for 2 minutes")
            return 2
        with open(path, "rb") as f:
            f.seek(max(0, os.path.getsize(path) - TAIL))
            state, detail = evaluate(f.read().decode("utf-8", "replace"))
        if state != last:
            print(time.strftime("%H:%M:%S"), state, detail, flush=True)
            last = state
        if state == "back":
            return 0
        if state == "boot missed":
            print("The capture started after the boot. Read /api/log/saved instead: "
                  "no audio at first and a late CAT link-up = the radio came back later.")
            return 3
        if time.time() > end:
            print("TIMEOUT:", state)
            return 1
        time.sleep(5)


if __name__ == "__main__":
    sys.exit(main())
