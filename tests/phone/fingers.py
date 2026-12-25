#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
"""fingers.py W H STEP...: touch the emulator's screen with several fingers.

`adb shell input` has only one. A step is "x,y x,y ..." (where each finger is),
"up", or a number (milliseconds to wait). Needs `adb root`."""
import base64, re, struct, subprocess, sys

SYN, ABS = 0, 3
SLOT, X, Y, TRACK, PRESSURE = 0x2f, 0x35, 0x36, 0x39, 0x3a

def adb(*a):
    return subprocess.run(("adb",) + a, check=True, capture_output=True, text=True).stdout

w, h = int(sys.argv[1]), int(sys.argv[2])
listed = adb("shell", "getevent", "-pl")
dev = re.search(r"(/dev/input/event\d+)\s+name:\s+\"virtio_input_multi_touch_1\"", listed).group(1)

def ev(*rows):
    return b"".join(struct.pack("<qqHHi", 0, 0, *r) for r in rows)

script, down = [], 0
for step in sys.argv[3:]:
    if step.isdigit():
        script.append(f"sleep {int(step) / 1000}")
        continue
    at = [] if step == "up" else [tuple(map(float, p.split(","))) for p in step.split()]
    rows = []
    for i, (x, y) in enumerate(at):
        rows.append((ABS, SLOT, i))
        if i >= down:
            rows.append((ABS, TRACK, 100 + i))
        rows += [(ABS, X, int(x * 32767 / w)), (ABS, Y, int(y * 32767 / h)), (ABS, PRESSURE, 1024)]
    for i in range(len(at), down):
        rows += [(ABS, SLOT, i), (ABS, PRESSURE, 0), (ABS, TRACK, -1)]
    down = len(at)
    rows.append((SYN, 0, 0))
    script.append(f"echo {base64.b64encode(ev(*rows)).decode()} | base64 -d > {dev}")
adb("shell", "\n".join(script))
