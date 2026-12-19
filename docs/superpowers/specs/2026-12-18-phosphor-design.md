# Phosphor — a live CRT / VHS / circuit-bent TV filter for OBS

Date: 2026-12-18 · Status: design, awaiting approval

## Intent

A native OBS filter that makes any source look like it is playing on a real
cathode-ray tube, live, at a quality on par with the best offline analog-effects
tools (the reference is an existing commercial After Effects / Premiere / Resolve /
standalone tool for CRT, VHS and circuit-bending looks; no OBS version, not
realtime). The user's words: "as true
to a CRT as you can. It will be live." Then: add VHS and circuit bending too.

The user performs live visuals (raves, installations such as River Pulse, a live
CRT-feedback piece) and streams. Phosphor goes on a source in a scene and has to
hold frame rate while everything else in the set runs.

## Goals

- **Physical truth first.** Every stage models something a real signal chain or
  tube does, in the order it happens: tape → cable/signal → tube raster →
  phosphor → glass. Processing in linear light; CRT gamma in, display gamma out.
- **Live.** Realtime in OBS on the user's Mac (Apple A18 Pro, 5-core GPU, 8 GB
  RAM) and on Windows (D3D11). Hotkey-triggered TV events for performance.
- **Every look is reachable from the TV's own controls** (Brightness, Picture,
  Color, Tint, Sharpness, plus service-menu depth), with presets as starting points.
- Same delivery as the user's other OBS plugins: macOS bundle + install.sh,
  Windows zip + install.ps1 attached by CI on `v*` tags.

## Non-goals (v1)

- Changing the source's output size or adding bezel/cabinet artwork (the screen
  edge is the frame; outside the tube is black).
- Audio reactivity (my call — the user asked for truth, not reactivity; easy v2).
- A dock / custom Qt panel. Properties + hotkeys only in v1 (my call).
- Exporting/recording beyond what OBS already does.

## Anti-goals (would be a failure even if it "works")

- Looking like a generic "CRT filter": flat black scanline stripes, a static RGB
  stripe overlay, darkening the picture, moiré from an aliased mask.
- Stutter or dropped frames in a live set. Random glitches that jerk motion when
  not asked for (user feedback across projects: no stutter by default).
- Bent / VHS chaos turned on by default. Default preset is a clean, honest TV.
- Using the reference offline analog-effects tool's name, its maker's name, its
  branding or its preset names anywhere public.

## Constraints

- OBS effect dialect (HLSL-like, transpiled to GLSL/Metal on mac). **Max 8
  textures per shader.** D3D11 binds textures to the pixel stage only.
- libobs clears effect params at technique end → set every uniform each draw.
- Video filter: render the parent via `obs_source_process_filter_begin` into a
  texrender, run own passes with `gs_texrender`s, draw the result at source size.
- Performance (user's Mac, OBS at 1080p60) — **truth first (user's choice)**:
  *Quality: Full* (default) does everything at full fidelity and may cost
  8–12 ms per instance at 1080p. That is a target, not a gate. *Quality: Light* is a
  hard ≤ 6 ms ship gate at 1080p for busy sets. It trims the halation pyramid,
  composite sample rate and comb taps, and keeps every stage, only at lower quality. Designed for
  one instance on screen. Sharing work across several instances is not in v1.
- Build/test patterns copied from `~/dev/obs-weave-filter` (CMake, fetch-deps,
  host test running the filter inside real libobs, CI on windows-2022 with
  WARP software GPU, install scripts). Repo `om-i-god/obs-phosphor`, ~/dev/obs-phosphor.
- No device names / LAN IPs in the repo. README describes what it does (no
  "what it won't do" section).

## Approaches considered

1. **Native C filter, multi-pass GPU pipeline (chosen).** Full control over
   passes, frame history (persistence, interlace, tape jitter), hotkeys, presets,
   Windows CI. Same stack as Recur/Understory/Weave.
2. **obs-shaderfilter script.** Single pass, no persistent textures, no
   multi-resolution passes → cannot do persistence, composite encode/decode or
   halation properly. Rejected: caps truth.
3. **Wrap an existing CRT shader (CRT-Royale / guest-advanced via a
   RetroArch-preset loader).** Great quality but those are tuned for emulators
   (fixed low-res pixel-art input), many passes, GPL code to port, no VHS/bend
   stage, and Royale is too heavy for this GPU. Used as *reference reading*
   for technique, not ported.

## The pipeline (passes in order)

All intermediate textures are linear-light RGBA16F unless noted.

### 0. Capture + decode
Source → texrender. Convert sRGB → linear. Resample into the **signal raster**
(below). Aspect: picture is fit 4:3 or 16:9 per setting (*Aspect: 4:3 pillarbox /
4:3 stretch / 16:9 widescreen TV*), outside = black.

### 1. Signal raster
*Standard*: NTSC (525/60, 480i or 240p) or PAL (625/50, 576i or 288p).
*Scan*: Interlaced / Progressive (240p/288p "game console" mode, with the dark
gaps between lines) / Line-doubled (late 90s 31 kHz monitor). Horizontal sample
count follows the signal path's bandwidth (stage 3), not a pixel grid.

### 2. Tape (VHS) — optional, off by default
Modelled on a real VCR playback path, applied in YIQ (NTSC) / YUV (PAL):
- Luma bandwidth by *Speed*: SP ≈ 240 TVL, LP, EP/SLP softer. Edge
  enhancement with overshoot/ringing (the "sharpness" halo).
- Chroma: heavy low-pass (~30–40 TVL), chroma delay (colour shifted right),
  chroma noise (coloured streaks along lines), colour-under smear.
- Luma noise (fine, line-correlated), *Generation* (1st…5th copy: each adds
  softness, noise, saturation loss, more ringing).
- Timebase error: per-line horizontal jitter + slow wobble (skew at top of frame).
- Head-switching noise: a torn, shifted band in the last ~6 lines.
- Tracking: *Tracking* knob — off-centre produces rolling noise bands with
  horizontal displacement; *Tracking drift* animates it.
- Dropouts: short white/black horizontal streaks, rate knob.
- Tape stage randomness is per-line hash seeded from frame count → stable
  between frames when knobs are still (no shimmer from float noise).

### 3. Signal path (how the TV is cabled)
*Input*: RGB / Component · S-Video · Composite · RF (antenna, channel 3/4).
- RGB: full bandwidth.
- S-Video: separate Y/C, chroma bandwidth limited (~0.5–1.3 MHz), no crosstalk.
- Composite: **real encode + decode**. Encode Y + modulated chroma at 4×fsc
  (NTSC subcarrier phase advancing per line and per frame; PAL with V-switch),
  then decode with *Decoder: Notch / 2-line comb / 3-line comb*. This produces
  true dot crawl, cross-colour rainbows on fine luma detail, hanging dots on
  vertical colour edges, PAL Hanover bars when *PAL phase error* > 0.
- RF: composite plus RF noise (snow, scaled by *Signal strength*), ghosting
  (delayed attenuated echo, *Ghost* distance/amount), fine-tuning error
  (audio-carrier buzz bars + chroma loss), co-channel interference (faint
  diagonal beat pattern).

### 4. Circuit bending — optional, off by default
Each is a "bend point" toggle with depth, as if wires were bridged inside the
TV/VCR. All have a hotkey that bends it momentarily (hold) for performance:
- **Sync loss**: V-hold roll (picture rolls with black blanking bar), H-hold
  tear (lines shear diagonally, picture breaks into slanted bands).
- **Burst kill / hue swing**: colour drops to B&W or hue rotates/oscillates.
- **Luma inversion / solarise**: video amplifier overdriven into fold-over.
- **Line freeze / repeat**: lines latch and repeat down the screen.
- **Chroma feedback**: chroma fed back into luma → bright colour bands and
  wavy "rainbow" bars.
- **Deflection bend**: raster squeeze/stretch/wobble (yoke current bent).
- A global *Bend amount* and *Bend rate* (how often auto-bends fire if *Auto*
  is on; default Auto off). Motion from bends eases in/out — no frame-snap
  jerks unless *Hard glitches* is ticked.

### 5. Raster / beam
Per scanline Gaussian beam profile; **beam width grows with brightness**
(*Beam min/max*), so bright lines fatten and close the gaps, dark lines stay
thin — the main thing flat scanline overlays get wrong. Horizontal spot
(*Spot size*) slightly softens along the line. Interlaced: each OBS frame draws
the alternate field (field parity from a frame counter; at 50/60 fps output it
matches a real set), and the other field is what persistence keeps glowing —
giving real interlace twitter and combing on motion. Line-doubled and
progressive modes behave as their real counterparts.

### 6. Phosphor persistence
Ping-pong feedback texture at raster resolution. Per-channel exponential decay
modelled on P22 phosphor (blue fastest, green/red slower; *Persistence* scales
all), time-based so it is frame-rate independent. Produces the trailing glow on
fast motion and lets interlaced fields blend realistically.

### 7. Shadow mask / aperture grille
Applied at output pixel resolution. *Mask*: Aperture grille (Trinitron) · Slot
mask · Shadow mask (delta triad) · None. *Mask pitch* in TVL (250–900). The
mask is **area-integrated per output pixel** (analytic box-filtered pattern) so
it never moirés, and at low output res it fades to its average rather than
aliasing. *Mask strength* plus automatic brightness compensation (mask energy
loss is restored by pushing beam intensity, then clipped like a real tube's
bloom), so the picture is not darkened. Trinitron mode includes the two faint
horizontal damper wires at 1/3 and 2/3 height (toggle).

### 8. Glass: halation, diffusion, convergence, geometry
- **Halation**: light scattering inside the glass — wide, soft, slightly
  colour-weighted glow from a downsample/upsample blur pyramid (depth 5 Full,
  3 Light) of the linear image. *Halation* and *Diffusion* amounts.
- **Bloom/blooming**: very bright areas widen (driven by beam width + halation).
- **Convergence**: static R/B offsets (*Convergence H/V*) plus radial
  misconvergence growing toward corners (*Corner misconvergence*).
- **Geometry**: curvature (*Tube*: Flat · Trinitron = cylindrical, flat
  vertically · Spherical), *Curvature* amount, *Overscan* (real sets cropped
  5–10%), corner radius, edge darkening (*Vignette*), *Pincushion*.
- **Purity / hum**: optional slow rolling hum bar (dark band, mains
  frequency beat) and slight colour purity blotches at corners (magnetised tube).

### 9. TV controls + output
Front-panel knobs applied where a real set applies them (after decode):
*Brightness* (black level), *Picture* (contrast/beam current), *Color*
(saturation), *Tint* (NTSC hue), *Sharpness* (peaking). Then display gamma
encode → sRGB output. Outside the tube = black (alpha 1).

## Live performance: TV events (hotkeys + Properties buttons)

True CRT behaviours, each a hotkey and a button:
- **Power off**: picture collapses to a bright horizontal line, then a dot,
  then fades (phosphor afterglow). **Power on**: warm-up bloom from centre.
- **Degauss**: the "thunk" wobble — picture rainbows and shudders, settles ~1.5 s.
- **Channel change**: snow burst + sync roll for ~0.3 s, back to picture.
- **Bend hotkeys**: one per bend point (hold = bent).
- Events and bends ease in and out; nothing snaps unless the user asks.

## Presets

Presets set every control; the user edits from there (OBS's own filter
properties; "Preset" dropdown at the top, choosing one overwrites controls).
Shipped: **Living room TV** (composite, slot mask, default), **Trinitron
monitor** (RGB, grille), **Broadcast PVM** (RGB, fine grille, flat-ish),
**Arcade cabinet** (240p RGB, coarse slot, strong curvature), **Portable B&W**
(RF, monochrome phosphor), **Rabbit ears** (weak RF, snow, ghost), **VHS SP**,
**VHS EP 3rd gen**, **PAL living room**, **Bent TV** (two bends on low depth),
**Late-90s PC monitor** (line-doubled, fine shadow mask). Names are generic
descriptions, never the offline tool's.

## Testing / verification

- C unit tests for anything CPU-side (preset table integrity, decay constants
  vs time, field-parity/seed logic, hotkey event envelopes).
- Host test (pattern from weave_host_test): runs the filter inside real
  libobs on a set of stills/clips per preset, writes PNGs; checks effect
  compiles, no NaNs, mean luminance within a band of the input (no darkening
  anti-goal), mask produces no low-frequency moiré energy (FFT/radial check on
  a flat-grey input), and per-preset GPU/CPU time within budget.
- Contact sheet of every preset on reference footage reviewed by eye against
  real CRT close-up photos before shipping (look bar: would someone think this
  is a photo of a TV?).
- Windows CI compiles the effect on D3D11 (WARP) and runs the host test.

## Decided by the user

- Native OBS filter, live; truth to a real CRT is the priority.
- Include VHS and circuit bending in scope.
- Performance: truth first. Full quality is the default and may run 8–12 ms. Light mode holds 6 ms.

## My calls (flag for review)

- Name *Phosphor* / repo `obs-phosphor`.
- PAL included alongside NTSC.
- TV events (power off/on, degauss, channel change) as live hotkeys.
- No audio reactivity, no dock, no bezel art in v1.

## Calls made after the builder check

- **What the eye sees wins over literal physics.** Real P22 phosphor decays in
  ~1–2 ms, and a camera or eye integrates a 60 Hz CRT over time. Persistence
  is a *perceptual* model: it shows the time-averaged look of a real set
  (soft field blending, slight motion trail on bright highlights), not a
  per-frame literal decay. Interlace shows real twitter on fine
  horizontal detail and combing on fast motion. It never blacks out alternate lines
  per frame, so 30 fps streams and dropped frames can't lock it into a comb.
  Tests check decay *as perceived* (trail length in frames vs Persistence).
- **Render size.** *Render size: Source / Canvas (default)*. When the source is
  smaller than the canvas, the filter outputs at canvas size (preserving the
  source aspect), so the mask and beam are drawn at the pixels the audience
  sees, not upscaled by OBS afterward. Mask pitch is in TVL across the picture
  height, so it looks the same at any size.
- **Lines beyond SD.** *Standard* gains *VGA 480p*, *SVGA 600p* and *XGA 768p*
  (progressive, 31–48 kHz monitors) for the PC monitor preset. PVM presets stay
  480i/240p, which is what those sets displayed.
- **Tape motion.** VHS timebase error is mostly low-frequency, smooth wobble
  and skew. Per-frame line jitter is real, so it's present but small by
  default and set by *Jitter*. Dropouts and tracking bands appear and fade over
  a few frames. Turning VHS on means accepting tape motion. The no-stutter
  rule still bans whole-frame jumps unless *Hard glitches* is ticked.

## Left to the builder

Pass layout and texture formats, how to fit within 8 textures per pass,
exact filter kernels/constants (sourced from published NTSC/VHS specs and
phosphor data), uniform packing, property page layout/grouping, internal
resolution of composite encode, test footage selection.
