/* Phosphor — the contract between the filter and its two GPU stages (signal: source → raster, screen:
 * raster → CRT glass). All functions run on the graphics thread. */
#pragma once
#include <obs-module.h>
#include <graphics/graphics.h>
#include "core/ph_params.h"
#include "core/ph_events.h"

struct ph_frame {
  /* draws the source (as libobs captured it for this filter: premultiplied, display-encoded) with effect e and
   * technique tech as a w x h sprite into the bound target; libobs binds the source to e's "image" uniform
   * (obs_source_process_filter_tech_end), so the source is never copied again at full resolution. The signal
   * stage calls it exactly once per render. */
  void (*draw_src)(void *ctx, gs_effect_t *e, const char *tech, uint32_t w, uint32_t h);
  void *draw_ctx;
  uint32_t src_w, src_h, out_w, out_h;
  const struct ph_params *p; const struct ph_fx *fx; struct ph_raster r;
  double time; float dt; uint64_t frame;
  /* host-test truth render (0 = off): the screen evaluates its highlight compensation for an output
   * ref_scale x coarser than the one it draws, and scales its light by out_gain before the final limit */
  float ref_scale, out_gain;
  /* OBS's output downscale (canvas height / output height when the output is smaller, else 1): the screen
   * band-limits its pattern for the final output's pixels, not the canvas's */
  float out_scale;
  /* the preset was switched since the last render: a different set, so nothing still in motion from the old
   * one carries over (the ROLL bend's run-on to the next whole picture) */
  bool cut;
  /* the last render was not of the previous frame (the source was off air: libobs ticks the filter whether or
   * not anything renders it), or this is the first render: every history (persistence, the FREEZE latch) is
   * stale and starts again from this frame */
  bool gap;
};
struct ph_signal; struct ph_screen;
struct ph_signal *ph_signal_create(void);  void ph_signal_destroy(struct ph_signal *);
/* returns linear RGBA16F, width = r.samples, height = r.lines (full frame, both fields) */
gs_texture_t *ph_signal_render(struct ph_signal *, const struct ph_frame *);
struct ph_screen *ph_screen_create(void);  void ph_screen_destroy(struct ph_screen *);
/* draws into the currently bound target, which is out_w × out_h, ortho already set */
void ph_screen_render(struct ph_screen *, const struct ph_frame *, gs_texture_t *raster);
/* the ROLL bend's current phase (picture heights, [0,1)); for the host test */
double ph_screen_roll(const struct ph_screen *);

/* Loads data/effects/<file> (e.g. "signal_ingest.effect"). On failure logs
 * "[phosphor] effect failed: <file>: <err>" and returns NULL. Graphics context required. */
gs_effect_t *ph_effect_load(const char *file);

/* An effect with its uniform handles, looked up once when it loads. names[] is the stage's list of uniform names
 * (index = the stage's U_* enum, at most 64; an effect need not have them all). libobs clears uniform values at
 * technique end, so every draw sets every uniform the effect declares: the setters record what was set, and
 * ph_ueffect_check (called before each draw) logs once per effect if a declared uniform was left unset or one
 * the effect does not have was set. */
struct ph_ueffect {
  gs_effect_t *e;
  const char *file;
  const char *const *names; int n;
  gs_eparam_t *u[64];
  uint64_t present, set;
  bool warned;
};
void ph_ueffect_load(struct ph_ueffect *ue, const char *file, const char *const *names, int n);
void ph_ueffect_destroy(struct ph_ueffect *ue);
void ph_ueffect_check(struct ph_ueffect *ue, const char *tech);
static inline gs_eparam_t *ph_u(struct ph_ueffect *ue, int i) { ue->set |= 1ull << i; return ue->u[i]; }
static inline void ph_set_f(struct ph_ueffect *ue, int i, float v)
{ gs_eparam_t *p = ph_u(ue, i); if (p) gs_effect_set_float(p, v); }
static inline void ph_set_v2(struct ph_ueffect *ue, int i, float x, float y)
{ struct vec2 v; vec2_set(&v, x, y); gs_eparam_t *p = ph_u(ue, i); if (p) gs_effect_set_vec2(p, &v); }
static inline void ph_set_v3(struct ph_ueffect *ue, int i, float x, float y, float z)
{ struct vec3 v; vec3_set(&v, x, y, z); gs_eparam_t *p = ph_u(ue, i); if (p) gs_effect_set_vec3(p, &v); }
static inline void ph_set_v4(struct ph_ueffect *ue, int i, float x, float y, float z, float w)
{ struct vec4 v; vec4_set(&v, x, y, z, w); gs_eparam_t *p = ph_u(ue, i); if (p) gs_effect_set_vec4(p, &v); }
static inline void ph_set_tex(struct ph_ueffect *ue, int i, gs_texture_t *t)
{ gs_eparam_t *p = ph_u(ue, i); if (p) gs_effect_set_texture(p, t); }
