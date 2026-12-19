# Phosphor look log

Task 7 look pass. Every change, with before and after measurements and the reason for it. Renders are
1920x1080 through `tools/look.sh`. Crops are 600x400 at 1:1, in `out/look/final/<preset>_<media>_{before,after,cmp}.png`,
which is not committed. Gap measurements are per-row means over a 12 px column, in sRGB 0-255 (`tools/prof.py`). "Blue" is the
text card's dark-blue background at (700, 525) over 40 rows. "White" is a vertical stroke of the title at
(852, 400) over 80 rows. References are in `out/refs/`, mainly `5_240p_consumer_mitsubishi.jpg`.

## 2026-12-18: scanlines, masks, RF brightness

### 1. 240p scanline depth: what limited it

On Arcade (beam 0.4/0.9, halation 0.4) the measurements were blue 87-134 and white 252-255, which is flat.
I isolated each candidate on the text card (blue / white):

| change from Arcade | blue | white |
|---|---|---|
| none | 87-134 | 249-254 |
| halation 0 | 73-135 | 254-255 |
| beam_max 0.5 | 78-139 | 252-255 |
| persistence 0 | 87-134 | 252-255 (no effect) |
| mask_strength 0 | 89-145 | 254-255 |
| beam 0.25/0.55, halation 0, mask 0 | **5-169** | 253-255 |
| beam 0.25/0.55, halation 0 | 23-152 | 253-255 |
| beam 0.25/0.55 (halation 0.4) | 61-147 | 251-255 |

- **The dark gaps** are limited by two things. One is the beam width at low light: with `pow(lum, 0.6)`, a
  dark blue line already gets a sigma of about 0.23 lines, so the comb fundamental is about 0.7 and the
  min/max is about 4:1 linear. The other, larger, one is halation: halation 0.4 redistributes 20% of the
  light as a uniform floor that fills the gaps. The mask fills them a little (5 -> 23). Neither persistence
  nor the 2nd-harmonic fade is a factor: the fundamental alone, at 0.9 response at 4.7 px pitch, can reach
  black.
- **The white gaps** are limited by two things, and lowering the beam alone never helped. First, beam_max 0.9
  makes the bright sigma 0.45 lines, which is physically closed. Second, the highlight roll-off charged the
  scanline comb against HEADROOM 1.2, so even a resolved comb was flattened to a peak 20% over its mean in
  whites. That made white either flat (picture boosted, clipped) or grey (~222-232 mean at picture 0.5).

### 2. Shader: the comb is no longer charged to HEADROOM (`screen_final.effect`)

`hr = min((1 + mp0)(1 + pkd) - 1, HEADROOM - 1)` became `min(..., (1 + mp0) * HEADROOM - 1)`.

Reason: the comb's depth in highlights is already the beam's own bloom. Bright lines fatten to beam_max,
which is the physical control, so flattening them again in the roll-off counted the bloom twice. Now a
resolved comb keeps its depth, its line centres land on white, and HEADROOM bounds only the mask on top.
The mean of a white 240p area drops to about 1 / ((1 + mp0) * 1.2), as on a real tube, where a white
field's mean is below its line peaks. The new cap still uses only smooth quantities (b, and mp0 at
`ref_scale`), so the pattern is still only scaled and the truth render flattens exactly as the canvas does.
Interlaced lines at 1080p have mp0 of about 0.007, so 480i presets are effectively unchanged:
living_room white went from 234-249 to 233-246.

### 3. Arcade: beam 0.4/0.9 -> 0.3/0.55, halation 0.4 -> 0.2

- Blue 87-134 -> **48-148** (about 11:1 linear; the gaps read as dark lines, as in the Mitsubishi photo).
- White 252-255 (flat) -> **190-250**: visible gaps through white text, with line centres at 250 (p99 per
  pixel 250).
- Bright sigma 0.275 lines leaves a comb fundamental of about 0.45 in white, which matches the reference
  (gaps narrower but clearly there through white).
- Halation 0.2 still gives a glow around the title without lifting the gap floor.
- picture stays 0.62. brightness_kept went from 1.187 to 1.076.

### 4. Masks visible at 1080p: lower TVL

Mask pitch is picture height / TVL. The screen response fades a stripe fundamental to zero at about
2.2 px and fully keeps it from about 3.1 px. At 1080p that means a grille or slot needs TVL <= ~400 to show,
and a delta shadow mask (its first shell cancels in luminance, so only the finer black-matrix shell carries
brightness) needs <= ~330. I compared them side by side on the river frame and the text card (3x zoom):

- **Trinitron 600 -> 350.** At 300-350 the grille is clearly visible; at 400 it is faint. 350 is a consumer
  Trinitron TV or monitor in RGB (a 13-14" KV/KX grille).
- **PVM 800 -> 400.** 450 is gone and 400 is faint but present at 1:1. 400 is the low end of real broadcast
  monitors (small 13" PVM / JVC TM-class sets, 400-450 TVL). The usual 600-800 TVL PVMs cannot be resolved
  at 1080p: 600 TVL is a 1.8 px triad.
- **PC monitor 700 -> 360, strength 0.5 -> 0.65.** At 400 the shadow mask is barely visible; at 360 / 0.65 it
  shows as a faint dot texture on dark areas; 300 is clearly dotted. 360 is coarser than any late-90s
  monitor (0.25-0.28 mm, ~700-900 triads per height) and close to a cheap 0.52 mm 14" monitor (~430). See
  "Concerns" below.
- **Living room (the defaults) 450 -> 360** (`ph_params.c` default; the `test_params` and `props`
  expectations are updated to match). At 450 the slot was a 2.4 px triad and faded almost completely, which
  is why the default looked like "soft video" and not a TV. At 360 the slot mask is visible across the
  picture, the same as the dot-crawl reference. This is within 20-27" consumer slot-mask sets. mask_strength
  stays 0.6, because the moiré sweeps run on the default strength. VHS SP, VHS EP, PAL living room, Bent TV
  and Rabbit ears inherit the default and now show the slot mask too.

### 5. brightness_kept: RF presets (gate 0.80-1.25 unchanged)

The excess was all signal side: the "screen neutral" ratio was 1.321 and 1.391. Zero-mean RF snow in the
gamma-domain signal, clipped at black and decoded through gamma, raises the linear mean. That is real: a
snowy set looks washed out, and its owner turns the picture down.

- **portable_bw**: + picture 0.36, brightness 0.46. Ratio 1.338 -> **1.127**.
- **rabbit_ears**: rf_strength 0.35 -> 0.45, + picture 0.34, brightness 0.45. Ratio 1.420 -> **1.128**. Before,
  the river frame was almost all colour snow and the picture was barely there. Now the picture, the ghost
  and the snow are all readable.
- An intermediate step (picture 0.42 / 0.40) passed at only 1.222 / 1.231, too close to the gate, so I
  stepped further.

Final brightness_kept range: [0.961, 1.128] (before [1.015, 1.420]).

### 6. Per-preset "photo of a TV?" check (after)

- **living_room**: slot mask now visible, composite chroma bleed on red text. Reads as a TV. Lines are
  unresolved, as 480i at 1080p should be.
- **trinitron, pvm**: 240p progressive. Strong scanlines, and the grille is visible on dark and mid tones.
- **arcade**: see 3.
- **portable_bw**: mono, soft, snow; no lines or mask. 480i lines cannot resolve at 1080p, and the set has no
  mask, so the TV cues are curvature, vignette and phosphor tint. Acceptable, but the weakest of the set.
- **rabbit_ears**: see 5.
- **vhs_sp / vhs_ep3**: unchanged values. Tape chroma noise and smear are plausible; EP3 is heavy, as a
  3rd-generation EP copy is. They now get the visible default slot mask.
- **pal_living_room**: unchanged values; gets the default mask.
- **bent_tv**: unchanged; rolling picture with the blanking bar; gets the default mask.
- **pc_monitor**: 480p lines are unresolved at 1080p (2.25 px) and the dot mask is faint. It is the cleanest
  preset by design. The dark band at the top is being fixed in the main tree and is ignored here.

### 7. Verification

- ctest 3/3. Host cases render, props, presets_all, brightness_kept, beam_lines, flat_field, beam_fattens and
  roll_mask all ok at 1920x1080.
- Moiré sweeps after the shader change, run serially at PH_FPS=30 except 60i: all ok.
  - moire (720p + 1080p): worst max 0.301%, rms 0.436%.
  - moire_plock: 0.474% / 0.366%.
  - moire_240p: 0.388% / 0.431%. pcmon480p: 0.641% / 0.359%.
  - moire_bright: 0.499% / 0.275%.
  - moire_60i: 0.419% / 0.356%.
  - Limits: 1.5% max / 0.5% rms.

### 8. Concerns

- **PVM 400 and pc_monitor 360 are outside the usual hardware.** Most PVMs are 600-800 TVL, and late-90s PC
  monitors were about 700-900 triads per picture height. The reason: finer masks cannot be represented at
  1080p. A triad under about 3 px fades to its mean through the screen's response, and 600 TVL is a 1.8 px
  triad. So the presets use the finest density that still shows. On a 4K canvas, raise mask_tvl toward the
  real value; 4K resolves it. The same note is at the top of `src/core/ph_presets.c`.
- **480i presets cannot show scanlines at 1080p** (2.25 px line pitch). portable_bw has neither lines nor a
  mask, so it is the weakest "photo of a TV".
- **RF brightness was fixed with the presets' picture and brightness knobs**, not in the encoder. The excess
  is signal-side: snow brightens the linear mean.

## 2026-12-19: Fix round 1 (task review)

First merged v1, which brings in 49c3904 (the preset-switch roll fix, with top_rows) and the suite.sh changes.

1. **suite.sh gate.** Not-ok lines in the measure_* timing runs now fail the suite. So does every non-zero
   exit: before, a failed dir only counted when it had no reports or all-ok reports.
   - Proof, on a scratch output dir with one faked `preset_arcade_light` ok:false line in measure_photo:
     the old parser printed `SUITE PASSED` (only a "!" in the table); the new one prints `SUITE FAILED`.
     The fake was never in the tree.
   - Also: moire_4k now sets `PH_MOIRE_CANVAS=3840x2160`, so it no longer repeats 720p and 1080p.
   - The outdir must match `out/?*` with no `..` before `rm -rf`. `/tmp/x`, `out/`, `out/../x` and `.` are
     refused with exit 2.
2. **A held ROLL survives a preset switch.** The tick sets `f->cut` only if ROLL is not held on its hotkey,
   matching ph_events_cut, which keeps held bends. There is a new comment on why Reapply (same id) never cuts.
   - New host case `roll_hold_switch` (also in suite.sh). It holds ROLL on pc_monitor, switches to
     trinitron, and checks the phase moves by one frame's step. Then it releases, switches to pvm, and checks
     the phase is back to 0.
   - RED before the fix: 0.5813 -> 0.0417 (step 0.46). GREEN after: 0.5577 -> 0.5994 (step 0.0417, limit
     < 0.06), and 0.0000 after the released switch.
   - A test hook `phosphor_test_roll(out phase)` and `ph_screen_roll()` expose the phase.
3. **Moiré sweeps now cover the shipped densities.**
   - moire_tvls is now {250, 330, 350, 360, 400, 450, 600, 700, 800, 900}.
   - "No mask" is drawn once per sweep, not once per TVL.
   - moire_60i runs slot 360, the default.
   - pcmon480p runs shadow 360 at strength 0.65, as pc_monitor ships, on 1080p (4x truth) and 4K (2x).
4. **moire_bright** adds no mask, 360 TVL and a 720p canvas, alongside 1080p.
5. Added the Concerns section (8) above, and put the same reason at the top of ph_presets.c, replacing the
   stale "Task 7 tunes them by eye" line.

Verification:
- ctest 3/3.
- Host cases ok: props, presets_all, top_rows, roll_hold_switch, settings_stress, brightness_kept, roll_mask,
  beam_lines, beam_fattens, render, flat_field.
- Moiré, run serially, all ok (limits 1.5% max / 0.5% rms):
  - moire: 0.318% / 0.436%.
  - moire_plock: 0.506% / 0.366%.
  - moire_240p: 0.559% / 0.464%. pcmon480p: 0.407% / 0.395%.
  - moire_bright: 0.499% / 0.320%.
  - moire_60i: 0.580% / 0.430%.
- moire240's rms, 0.464%, is the closest to its limit.
- No timing runs: OBS is running.
