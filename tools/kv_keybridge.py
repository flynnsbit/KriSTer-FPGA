#!/usr/bin/env python3
# Reads AI key events "cab k down" from stdin, emits vjpad commands (Linux input codes) to stdout.
# k: 0 left, 1 right, 2 accel, 3 brake, 4 up(gear up), 5 down(gear down), 6 coin
import sys
hat = {0: [0, 0], 1: [0, 0]}
btn = {2: 304, 3: 305, 4: 307, 5: 308, 6: 314}  # BTN_A accel, BTN_B brake, BTN_X gear up, BTN_Y gear down, BTN_SELECT coin
for line in sys.stdin:
    p = line.split()
    if len(p) != 3:
        continue
    cab, k, d = int(p[0]), int(p[1]), int(p[2])
    if k == 0 or k == 1:
        hat[cab][k] = d
        v = hat[cab][1] - hat[cab][0]
        print(f"{cab} a 16 {v}", flush=True)
    elif k in btn:
        print(f"{cab} b {btn[k]} {d}", flush=True)
