#!/bin/sh
# Generate the Phosphor test media into tests/media/ with ffmpeg (committed, so this only reruns on purpose).
set -e
cd "$(dirname "$0")/.."
D=tests/media
mkdir -p "$D"
F="ffmpeg -hide_banner -loglevel error -y"
S=1280x720
$F -f lavfi -i "smptehdbars=size=$S" -frames:v 1 "$D/bars.png"
$F -f lavfi -i "zoneplate=size=$S:xo=640:yo=360:kx2=75:ky2=75,format=gray,format=rgb24" -frames:v 1 "$D/zone.png"
$F -f lavfi -i "color=c=0x808080:size=$S" -frames:v 1 "$D/grey.png"
$F -f lavfi -i "color=c=white:size=$S" -frames:v 1 "$D/white.png"
# white soft-edged disc on a fully transparent background (stands in for white text over nothing)
$F -f lavfi -i "color=c=white:size=$S" -vf "format=rgba,geq=r=255:g=255:b=255:a='clip(255*(260-hypot(X-640,Y-360))/60,0,255)'" -frames:v 1 "$D/alpha.png"
# white at a flat 50% alpha (a semi-transparent overlay): the filtered picture must match OBS's own drawing of it
$F -f lavfi -i "color=c=white:size=$S" -vf "format=rgba,geq=r=255:g=255:b=255:a=128" -frames:v 1 "$D/half.png"
$F -f lavfi -i "testsrc2=size=$S:rate=30" -t 3 -c:v libx264 -pix_fmt yuv420p -crf 20 "$D/motion.mp4"
# 320x240 for the resize case
$F -f lavfi -i "smptebars=size=320x240" -frames:v 1 "$D/small.png"
# photo: a frame from any clip under tools/footage (here or in the weave filter), else a mandelbrot
CLIP=""
for d in tools/footage "$HOME/dev/obs-weave-filter/tools/footage"; do
  [ -d "$d" ] && CLIP=$(find "$d" -type f \( -name '*.mp4' -o -name '*.mov' -o -name '*.mkv' \) 2>/dev/null | head -1)
  [ -n "$CLIP" ] && break
done
if [ -n "$CLIP" ]; then
  $F -ss 1 -i "$CLIP" -frames:v 1 -vf "scale=1280:720:force_original_aspect_ratio=increase,crop=1280:720" "$D/photo.png"
else
  $F -f lavfi -i "mandelbrot=size=$S:rate=30" -ss 20 -frames:v 1 "$D/photo.png"
fi
ls -l "$D"
