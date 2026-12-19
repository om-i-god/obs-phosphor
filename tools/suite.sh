#!/bin/sh
# Full host-test suite at 1920x1080 plus per-preset Full/Light timings.
#   tools/suite.sh [outdir=out/suite] [--quick]
# --quick skips the long moire sweeps. Exit 1 if any case is not ok or any Light time exceeds 6.0 ms.
# Run with OBS closed: timings are not valid otherwise. Cases run serially (8 GB Macs have been OOM-killed).
cd "$(dirname "$0")/.." || exit 2
OUT=out/suite
QUICK=0
for a in "$@"; do
	case "$a" in
	--quick) QUICK=1 ;;
	*) OUT=$a ;;
	esac
done
BIN=build/ph_host_test
PLUGIN=build/phosphor.plugin
M=tests/media
[ -x "$BIN" ] || { echo "suite: $BIN missing, build first" >&2; exit 2; }
if pgrep -xi obs >/dev/null 2>&1; then
	echo "WARNING: OBS is running; timings are invalid (the pass/fail checks still apply)" >&2
fi
# OUT is deleted: it must be a non-empty path under out/
case "$OUT" in
out/?*) ;;
*) echo "suite: outdir '$OUT' must be under out/" >&2; exit 2 ;;
esac
case "$OUT" in
*..*) echo "suite: outdir '$OUT' must not contain .." >&2; exit 2 ;;
esac
rm -rf "$OUT"
mkdir -p "$OUT"
export PH_W=1920 PH_H=1080
BAD=0

# run <name> <media> [env assignments...] -- runs one case in its own out dir
run() {
	name=$1 media=$2
	shift 2
	dir=$OUT/$name
	mkdir -p "$dir"
	printf '%-22s ' "$name"
	if env "$@" "$BIN" "$PLUGIN" "$dir" "$media" >"$dir/log.txt" 2>&1; then
		echo ok
	else
		echo FAILED
		echo "$name" >>"$OUT/failed.txt"
		BAD=1
	fi
}

# 60 fps cases
for c in signal_bench signal_rgb_identity composite_dotcrawl tape_motion_smooth alpha alpha_half signal_looks signal_perf \
	props resize presets_all settings_stress beam_lines roll_mask top_rows roll_hold_switch brightness_kept beam_fattens screen_ms return_to_air render_twice thin_beam_4k; do
	case $c in
	tape_motion_smooth | render_twice) media=$M/motion.mp4 ;;
	*) media=$M/photo.png ;;
	esac
	run "$c" "$media" PH_CASE="$c" PH_FPS=60
done
run render "$M/photo.png" PH_CASE=render PH_FPS=60
run preset_env "$M/photo.png" PH_CASE=preset_env PH_PRESET=arcade PH_FPS=60
# these need PH_FPS=30 (no field mix)
for c in fps30 flat_field; do
	run "$c" "$M/bars.png" PH_CASE="$c" PH_FPS=30
done
run moire_plock "$M/grey.png" PH_CASE=moire_plock PH_FPS=30
if [ "$QUICK" = 0 ]; then
	run moire "$M/grey.png" PH_CASE=moire PH_FPS=30
	run moire_4k "$M/grey.png" PH_CASE=moire PH_FPS=30 PH_BIG=1 PH_MOIRE_CANVAS=3840x2160
	run moire_240p "$M/grey.png" PH_CASE=moire_240p PH_FPS=30
	run moire_bright "$M/grey.png" PH_CASE=moire_bright PH_FPS=30
	run moire_scaled "$M/grey.png" PH_CASE=moire_scaled PH_FPS=30
	run moire_60i "$M/grey.png" PH_CASE=moire_60i PH_FPS=60
	run tiny_canvas "$M/grey.png" PH_CASE=tiny_canvas PH_FPS=30
fi
# per-preset Full / Light timing and images, on both stills
run measure_photo "$M/photo.png" PH_CASE=presets_all PH_FPS=60 PH_MEASURE=1
run measure_bars "$M/bars.png" PH_CASE=presets_all PH_FPS=60 PH_MEASURE=1

python3 -I - "$OUT" <<'PY'
import json, glob, os, sys
out = sys.argv[1]
bad = 0
cases = {}
for f in sorted(glob.glob(out + "/*/report.jsonl")):
    d = os.path.basename(os.path.dirname(f))
    for line in open(f):
        line = line.strip()
        if not line.startswith("{"):
            continue
        r = json.loads(line)
        cases.setdefault(d, []).append(r)
print("\ncase results")
failed = set(open(out + "/failed.txt").read().split()) if os.path.exists(out + "/failed.txt") else set()
for d in sorted(cases):
    # measure_* (the timing runs) count too: a Light-only NaN, blank frame or failed effect fails the suite
    nok = sum(1 for r in cases[d] if not r["ok"])
    print("  %-22s %3d report lines, %d not ok%s" % (d, len(cases[d]), nok, "  (exit non-zero)" if d in failed else ""))
    if nok:
        bad = 1
for d in failed:
    bad = 1  # every non-zero exit fails the suite, with or without a failing report line (see log.txt)
    if d not in cases:
        print("  %-22s no report (exit non-zero, see %s/%s/log.txt)" % (d, out, d))
# timing table
def tab(d):
    t = {}
    for r in cases.get(d, []):
        c = r["case"]
        if c.startswith("preset_") and (c.endswith("_full") or c.endswith("_light")):
            q = "light" if c.endswith("_light") else "full"
            pid = c[7:c.rindex("_")]
            t.setdefault(pid, {})[q] = (r["ms_full"] - r["ms_base"], r["ok"])
    return t
ph, br = tab("measure_photo"), tab("measure_bars")
print("\nms (filtered - bare) at 1920x1080, Light limit 6.0")
print("  %-22s %9s %9s   %9s %9s" % ("preset", "full", "light", "full", "light"))
print("  %-22s %19s   %19s" % ("", "photo.png", "bars.png"))
over = []
for pid in sorted(set(ph) | set(br)):
    row = []
    for t in (ph, br):
        for q in ("full", "light"):
            v = t.get(pid, {}).get(q)
            row.append(v)
    def f(v):
        return "%9s" % ("n/a" if v is None else "%.2f%s" % (v[0], "" if v[1] else "!"))
    mark = ""
    for v in (row[1], row[3]):
        if v is not None and v[0] > 6.0:
            mark = "  LIGHT OVER 6.0"
    if mark:
        over.append(pid)
    print("  %-22s %s %s   %s %s%s" % (pid, f(row[0]), f(row[1]), f(row[2]), f(row[3]), mark))
if not ph or not br:
    print("timing run missing")
    bad = 1
if over:
    print("Light over 6.0 ms: " + ", ".join(over))
    bad = 1
print("\nSUITE " + ("FAILED" if bad else "PASSED"))
sys.exit(bad)
PY
