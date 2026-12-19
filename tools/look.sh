#!/bin/sh
# look.sh <tag> <preset> <media> [k=v...] -> out/look/<tag>.png (the whole frame) and out/look/<tag>_crop.png
# (600x400 at 1:1, top-left at CX,CY = 660,340). The preset (an id such as living_room or arcade) sets every
# control (PH_PRESET), k=v settings then override it. <media> is a file in tests/media. Env: PH_W/PH_H (1920x1080),
# FR = frames (30), CX/CY = crop corner. Used for the renders in docs/look-log.md.
cd "$(dirname "$0")/.." || exit 2
[ $# -ge 3 ] || { echo "usage: tools/look.sh <tag> <preset> <media> [k=v...]" >&2; exit 2; }
tag=$1 preset=$2 media=$3
shift 3
d=out/look/run_$tag
rm -rf "$d"
mkdir -p "$d"
PH_W=${PH_W:-1920} PH_H=${PH_H:-1080} PH_PRESET=$preset build/ph_host_test build/phosphor.plugin "$d" \
	"tests/media/$media" "${FR:-30}" "$@" >"$d/log" 2>&1
f=$(ls "$d"/*.ppm | grep -v _in | head -1)
ffmpeg -loglevel error -y -i "$f" "out/look/$tag.png"
ffmpeg -loglevel error -y -i "$f" -vf "crop=600:400:${CX:-660}:${CY:-340}" "out/look/${tag}_crop.png"
echo "$preset $*"
tail -1 "$d/log"
