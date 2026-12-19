#!/bin/sh
# Contact sheet of every preset: bars + photo thumbnails and a 1:1 200x200 centre crop of the photo.
#   tools/contact.sh out/suite docs/contact.png
# Reads <suite>/measure_{bars,photo}/preset_<id>_full.ppm written by tools/suite.sh. ffmpeg has no drawtext
# here and ImageMagick/PIL are not assumed, so labels are drawn by a tiny 5x7 bitmap font in plain python3.
set -e
SUITE=${1:-out/suite}
DEST=${2:-docs/contact.png}
cd "$(dirname "$0")/.."
command -v ffmpeg >/dev/null || { echo "contact: ffmpeg not found" >&2; exit 2; }
[ -f "$SUITE/measure_photo/report.jsonl" ] || { echo "contact: run tools/suite.sh first ($SUITE/measure_photo missing)" >&2; exit 2; }
mkdir -p "$(dirname "$DEST")"
python3 -I - "$SUITE" "$DEST" <<'PY'
import json, os, subprocess, sys, tempfile
suite, dest = sys.argv[1:3]
CW = 240  # column width
F = {  # 5x7 font, rows top to bottom, 5 bits each
 'A':"01110 10001 10001 11111 10001 10001 10001", 'B':"11110 10001 10001 11110 10001 10001 11110",
 'C':"01110 10001 10000 10000 10000 10001 01110", 'D':"11110 10001 10001 10001 10001 10001 11110",
 'E':"11111 10000 10000 11110 10000 10000 11111", 'F':"11111 10000 10000 11110 10000 10000 10000",
 'G':"01110 10001 10000 10111 10001 10001 01111", 'H':"10001 10001 10001 11111 10001 10001 10001",
 'I':"01110 00100 00100 00100 00100 00100 01110", 'J':"00111 00010 00010 00010 00010 10010 01100",
 'K':"10001 10010 10100 11000 10100 10010 10001", 'L':"10000 10000 10000 10000 10000 10000 11111",
 'M':"10001 11011 10101 10101 10001 10001 10001", 'N':"10001 11001 10101 10011 10001 10001 10001",
 'O':"01110 10001 10001 10001 10001 10001 01110", 'P':"11110 10001 10001 11110 10000 10000 10000",
 'Q':"01110 10001 10001 10001 10101 10010 01101", 'R':"11110 10001 10001 11110 10100 10010 10001",
 'S':"01111 10000 10000 01110 00001 00001 11110", 'T':"11111 00100 00100 00100 00100 00100 00100",
 'U':"10001 10001 10001 10001 10001 10001 01110", 'V':"10001 10001 10001 10001 10001 01010 00100",
 'W':"10001 10001 10001 10101 10101 11011 10001", 'X':"10001 10001 01010 00100 01010 10001 10001",
 'Y':"10001 10001 01010 00100 00100 00100 00100", 'Z':"11111 00001 00010 00100 01000 10000 11111",
 '0':"01110 10001 10011 10101 11001 10001 01110", '1':"00100 01100 00100 00100 00100 00100 01110",
 '2':"01110 10001 00001 00010 00100 01000 11111", '3':"11110 00001 00001 01110 00001 00001 11110",
 '4':"00010 00110 01010 10010 11111 00010 00010", '5':"11111 10000 11110 00001 00001 10001 01110",
 '6':"00110 01000 10000 11110 10001 10001 01110", '7':"11111 00001 00010 00100 01000 01000 01000",
 '8':"01110 10001 10001 01110 10001 10001 01110", '9':"01110 10001 10001 01111 00001 00010 01100",
 '_':"00000 00000 00000 00000 00000 00000 11111", '-':"00000 00000 00000 11111 00000 00000 00000",
 '.':"00000 00000 00000 00000 00000 01100 01100", ' ':"00000 00000 00000 00000 00000 00000 00000",
}
def label(text, w, h, path, s=2):
    text = text.upper()
    rows = [bytearray(b"\x18\x18\x18" * w) for _ in range(h)]
    x0, y0 = 6, (h - 7 * s) // 2
    for i, ch in enumerate(text):
        g = F.get(ch, F[' ']).split()
        for r in range(7):
            for c in range(5):
                if g[r][c] == '1':
                    for dy in range(s):
                        for dx in range(s):
                            x = x0 + i * 6 * s + c * s + dx
                            if x < w:
                                p = x * 3
                                rows[y0 + r * s + dy][p:p + 3] = b"\xe6\xdc\xb4"
    with open(path, "wb") as f:
        f.write(b"P6\n%d %d\n255\n" % (w, h))
        for r in rows:
            f.write(r)
ids = []
for line in open(os.path.join(suite, "measure_photo", "report.jsonl")):
    c = json.loads(line)["case"]
    if c.endswith("_full") and c.startswith("preset_"):
        ids.append(c[7:-5])
tmp = tempfile.mkdtemp(prefix="contact_")
def ff(*a):
    subprocess.run(["ffmpeg", "-hide_banner", "-loglevel", "error", "-y", *a], check=True)
cols = []
for pid in ids:
    b = os.path.join(suite, "measure_bars", "preset_%s_full.ppm" % pid)
    p = os.path.join(suite, "measure_photo", "preset_%s_full.ppm" % pid)
    if not (os.path.exists(b) and os.path.exists(p)):
        print("contact: missing image for", pid, file=sys.stderr)
        sys.exit(1)
    lab = os.path.join(tmp, pid + "_l.ppm")
    label(pid, CW, 24, lab)
    col = os.path.join(tmp, pid + "_c.png")
    # label / bars thumb / photo thumb / 1:1 centre crop 200x200 of the photo, each cell CW wide with a 4 px gap below
    ff("-i", lab, "-i", b, "-i", p, "-i", p, "-filter_complex",
       "[1]scale=%d:-2,pad=%d:ih+4:0:0:0x181818[b];[2]scale=%d:-2,pad=%d:ih+4:0:0:0x181818[p];"
       "[3]crop=200:200,pad=%d:204:20:0:0x181818[k];[0][b][p][k]vstack=inputs=4" % (CW, CW, CW, CW, CW),
       "-frames:v", "1", col)
    cols.append(col)
args = []
for c in cols:
    args += ["-i", c]
ff(*args, "-filter_complex", "hstack=inputs=%d" % len(cols), "-frames:v", "1", dest)
print("contact: %s  columns left to right: %s" % (dest, ", ".join(ids)))
print("rows top to bottom: label, bars, photo, 1:1 200x200 centre crop of photo")
PY
