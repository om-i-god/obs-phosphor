#!/usr/bin/env python3
"""prof.py <frame.ppm> <x0> <y0> <n>: per-row means (sRGB 0-255, R G B) over a 12 px column from (x0, y0), for
n rows. The gap measurements in docs/look-log.md (scanline gaps, mask depth) are read this way."""
import sys

if len(sys.argv) != 5:
    sys.exit(__doc__)
with open(sys.argv[1], "rb") as f:
    f.readline()  # P6
    line = f.readline()
    while line.startswith(b"#"):
        line = f.readline()
    w, h = map(int, line.split())
    f.readline()  # maxval
    d = f.read()
x0, y0, n = int(sys.argv[2]), int(sys.argv[3]), int(sys.argv[4])
for y in range(y0, min(y0 + n, h)):
    r = [sum(d[(y * w + x) * 3 + c] for x in range(x0, min(x0 + 12, w))) / 12 for c in range(3)]
    print(y, *[round(v) for v in r])
