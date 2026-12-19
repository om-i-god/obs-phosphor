# Phosphor

Phosphor is an OBS Studio video filter that turns any source into a picture on a real CRT. It follows
the path a picture takes to the glass: tape, signal, circuit bends, tube and glass, all live.
Add it from a source's Filters list as **Phosphor**.

![Phosphor presets on one reference clip](docs/contact.png)

## What it does

The picture goes through the same stages a real set applies, in the same order.

1. **Tape (VHS tape).** Optional. A VCR playback path with a Tape speed of SP, LP or EP, and a Copy
   generation from 1 to 5. Each copy adds softness, noise and ringing. Jitter and Wobble shake the
   timebase. Tracking error and Tracking drift roll noise bands through the frame. Dropouts, Luma noise,
   Chroma noise, Ringing and Head-switching noise complete the deck.
2. **Signal.** Pick a Video standard (NTSC 480 lines, PAL 576 lines, or VGA, SVGA and XGA monitor
   rasters) and a Scan (Interlaced, Progressive 240p style, or Line-doubled). The Input is RGB, S-Video,
   Composite or RF antenna. Composite is truly encoded and decoded, so fine detail produces dot crawl and
   rainbow cross-colour. The Colour decoder is a Notch filter, a 2-line comb or a 3-line comb, and PAL phase
   error brings Hanover bars. RF adds snow (RF signal strength), Ghosting, Ghost distance, Fine tuning
   and Interference. Monochrome gives a black-and-white set. The front-panel knobs (Brightness, Picture
   (contrast), Color, Tint and Sharpness) sit at neutral in the middle.
3. **Circuit bending.** Seven bend points, each with its own depth: Roll, Tear, Colour burst, Invert,
   Line freeze, Chroma feedback and Deflection. Turn one on to hold it, or fire it live from a hotkey.
   Auto bends fires them on its own at Bends per minute. Bend amount scales every bend: the depths of the
   bends turned on, the auto bursts, and the hotkey holds (a held bend goes to Bend amount; at 0 a hold
   goes to full depth). Bends ease in and out. Ticking Hard glitches lets them cut instead.
4. **Tube and beam.** Each scanline is a Gaussian beam that fattens with brightness, from Beam width
   (dark) to Beam width (bright), so bright lines close their gaps. Spot softness softens along the line.
   Phosphor persistence leaves the soft trail and field blending of a real tube. Tube shape is Flat,
   Trinitron (cylinder) or Spherical, with Curvature, Overscan, Corner radius and Pincushion.
5. **Mask.** Aperture grille, Slot mask, Shadow mask or None. Mask fineness is in TV lines across the
   picture height, and the mask is filtered per output pixel so it never moires. When OBS scales its
   canvas down to a smaller output resolution (Settings > Video), the mask and scanlines are filtered for
   that output's pixels, so the downscale does not moire either. Previews and projectors share that filtering, so a
   projector fed at full canvas size looks slightly softer than the canvas would allow. Mask strength is
   compensated so the picture is not darkened. Damper wires adds the two faint wires of a Trinitron.
6. **Glass.** Halation and Diffusion scatter light inside the faceplate. Convergence (horizontal),
   Convergence (vertical) and Convergence (corners) pull red and blue apart. Vignette darkens the edges.
   Hum bars and Colour purity drift add a rolling mains bar and magnetised-tube blotches.
7. **TV events.** Power (off / on) collapses the picture to a line, then a dot, and warms it back up.
   Degauss rainbows and shudders the picture for about a second and a half. Channel change throws a
   burst of snow and a sync roll. Each is a button in the filter properties and a hotkey.

The tape and signal stages work on the gamma-encoded video signal, where a real set's electronics act on
it; the tube, mask and glass work in linear light. The picture is drawn at the pixels the audience sees.

## Presets

The Preset dropdown at the top of the properties sets every control. Edit from there, and Reapply
preset restores the look. Living room TV is the default.

| Preset | Imitates | Key settings |
| --- | --- | --- |
| Living room TV | A family set on a composite cable | Composite, slot mask, interlaced NTSC, nothing bent |
| Trinitron monitor | A grille-tube monitor on RGB | RGB, aperture grille at 350 TVL, Trinitron (cylinder) tube, curvature 0.3, damper wires, progressive |
| Broadcast PVM | A studio monitor | RGB, fine grille at 400 TVL, Flat tube, curvature 0.05, tight spot, light halation, progressive |
| Arcade cabinet | A cabinet monitor | RGB, progressive 240p, coarse slot mask at 330 TVL, Spherical tube, curvature 0.55, strong vignette and corner convergence |
| Portable B&W | A small black-and-white portable | RF, Monochrome, no mask, Spherical tube, persistence 0.8, heavy halation, notch decoder |
| Rabbit ears | A weak antenna signal | RF at 0.45 strength, Ghosting 0.5, Interference 0.25, Fine tuning 0.2, notch decoder |
| VHS SP | A first-generation tape at standard play | Composite, tape on, SP, generation 1, light jitter, wobble, dropouts and noise |
| VHS EP 3rd gen | A worn third-generation extended-play copy | Composite, tape on, EP, generation 3, strong jitter, wobble, noise and ringing, Tracking error 0.15, Tracking drift 0.3, notch decoder |
| PAL living room | A European family set | PAL, Composite, 2-line comb decoder, PAL phase error 0.1 |
| Bent TV | A set with its wires crossed | Roll and Chroma feedback bends on at low depth, Bend amount 0.4, Composite |
| Late-90s PC monitor | A desktop monitor at 640x480 | VGA 640x480, progressive, RGB, shadow mask at 360 TVL, Flat tube, persistence 0.25 |

## Hotkeys

Open OBS Settings > Hotkeys and look for the entries named after the filter, for example
`Phosphor: Power`. They are saved with the source the filter sits on.

| Hotkey | Action |
| --- | --- |
| Power | Switch the set off or on (press) |
| Degauss | Fire a degauss (press) |
| Channel change | Fire a channel change (press) |
| Bend: Roll | Hold to bend |
| Bend: Tear | Hold to bend |
| Bend: Colour burst | Hold to bend |
| Bend: Invert | Hold to bend |
| Bend: Line freeze | Hold to bend |
| Bend: Chroma feedback | Hold to bend |
| Bend: Deflection | Hold to bend |

The Power (off / on), Degauss and Channel change buttons in the properties do the same as the hotkeys.

## Quality and Render size

**Quality: Full** (the default) runs every stage at full fidelity. It can cost 8 to 12 ms per instance
at 1080p, so it suits a single feature source. **Quality: Light** keeps every stage but trims each:
half the filter taps in the tape, composite and decode passes, a 2-line comb in place of the 3-line one,
a halation pyramid 3 levels deep instead of 5, and a beam drawn from the 3 nearest scanlines instead of 4.
It aims for 6 ms at 1080p. Use it for busy sets and when several things share the GPU. Both live in the
Performance group.

**Render size: Canvas size** (the default) draws the tube at the canvas resolution, so the mask and beam
are made of the pixels your audience sees instead of being scaled up by OBS afterward. Use it when the
source is smaller than the canvas. It changes the size the source reports to OBS: a smaller source grows
to fit the canvas (keeping its aspect), so its scene item gets bigger, and you may want to refit it
(Edit Transform > Fit to screen). **Source size** renders at the source's own resolution, which is
cheaper and good for a source that already fills the frame.

## Install

Phosphor is built against the OBS Studio 32.x headers (32.2.2) and tested on OBS Studio 33.

### macOS

```
sh tools/install.sh
```

Then quit OBS with Cmd-Q and reopen it. Right-click a source, choose Filters, press +, then Phosphor.

### Windows

```powershell
gh release download -R om-i-god/obs-phosphor -p phosphor-windows-x64.zip
Expand-Archive phosphor-windows-x64.zip -DestinationPath phosphor-windows-x64
cd phosphor-windows-x64
powershell -ExecutionPolicy Bypass -File install.ps1   # copies phosphor\ into C:\ProgramData\obs-studio\plugins\
```

Run it from an administrator PowerShell, and restart OBS after installing.

## Build from source

`tools/install.sh` fetches the dependencies, builds a Release bundle and installs it. To build by hand:

```
sh tools/fetch-deps.sh
cmake -S . -B build -DCMAKE_BUILD_TYPE=Release && cmake --build build -j2
```

On Windows, CI builds with MSVC and packages `phosphor-windows-x64.zip` for each `v*` tag.

## Build and test

```
sh tools/fetch-deps.sh                 # OBS headers + simde into deps/
cmake -S . -B build && cmake --build build -j2
ctest --test-dir build                 # unit tests
build/ph_host_test build/phosphor.plugin out/t1 tests/media/bars.png
```

`ph_host_test` loads the plugin into the real libobs, renders the media through the filter, writes the
last frame to `<out>/<case>.ppm` and a JSON line to `<out>/report.jsonl`. Quit OBS first. Options:
`PH_W`/`PH_H` canvas size, `PH_FPS`, `PH_CASE` (for example `resize`), `PH_PRESET` (a preset id such as
`arcade`: every control is set to that preset), and `key=value` filter settings after the frame count, which
override the preset. `tools/suite.sh` runs the whole suite at 1080p (`--quick` skips the long moire sweeps). Regenerate the test media with `sh tools/make-testmedia.sh`.
