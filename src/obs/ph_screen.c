/* Phosphor — screen stage: the raster (linear, samples x lines) becomes light on a CRT faceplate.
 *
 *   1. persist  (raster size, ping-pong): phosphor persistence, interlaced fields, static convergence
 *   2. halation (dual-filter pyramid, depth 5 Full / 3 Light) from the persisted raster; the first up pass
 *               also stores the mean picture level (the diffusion veil) in alpha
 *   3. final    (out_w x out_h, the only full-resolution pass): geometry, TV events, beam, mask, glass
 */
#include <math.h>
#include <string.h>
#include "ph_stage.h"

#define HALO_MAX 5

struct ph_screen {
	struct ph_ueffect persist, halo, final;
	bool tried;
	gs_texrender_t *hist[2];
	int cur; /* hist[cur] holds the last persisted raster */
	uint32_t hist_w, hist_h;
	bool hist_ok;
	uint64_t last_frame; /* frame the history was last advanced on */
	gs_texture_t *last_glow;
	gs_texrender_t *down[HALO_MAX], *up[HALO_MAX];
	double roll_ph; /* ROLL bend: free-running vertical roll, picture heights */
};

struct ph_screen *ph_screen_create(void)
{
	struct ph_screen *s = bzalloc(sizeof(*s));
	for (int i = 0; i < 2; i++)
		s->hist[i] = gs_texrender_create(GS_RGBA16F, GS_ZS_NONE);
	for (int i = 0; i < HALO_MAX; i++) {
		s->down[i] = gs_texrender_create(GS_RGBA16F, GS_ZS_NONE);
		s->up[i] = gs_texrender_create(GS_RGBA16F, GS_ZS_NONE);
	}
	return s;
}

void ph_screen_destroy(struct ph_screen *s)
{
	if (!s)
		return;
	ph_ueffect_destroy(&s->persist);
	ph_ueffect_destroy(&s->halo);
	ph_ueffect_destroy(&s->final);
	for (int i = 0; i < 2; i++)
		gs_texrender_destroy(s->hist[i]);
	for (int i = 0; i < HALO_MAX; i++) {
		gs_texrender_destroy(s->down[i]);
		gs_texrender_destroy(s->up[i]);
	}
	bfree(s);
}

/* every uniform of the three screen effects; handles are looked up once at load (ph_ueffect) */
#define SCREEN_UNIFORMS(X) X(aspect) X(beam_scale) X(below) X(bmax) X(bmin) X(collapse_h) X(collapse_v) X(conv) X(conv_corner) X(corner_r) X(curv) X(damper) X(deflect) X(degauss) X(degauss_phase) X(diffusion) X(doubled) X(fgain) X(halation) X(halo) X(has_hist) X(hist) X(hold) X(hum) X(hum_phase) X(image) X(imix) X(interlaced) X(keep) X(keep_below) X(mask_pitch) X(mask_str) X(mask_type) X(mask_vlines) X(out_gain) X(out_scale) X(out_size) X(overscan) X(parity) X(pin) X(power) X(purity) X(ref_scale) X(roll) X(rsize) X(spot) X(tear) X(texel) X(time) X(tube) X(tube_type) X(vignette) X(vlock) X(warm)
enum {
#define X(n) U_##n,
	SCREEN_UNIFORMS(X)
#undef X
	U_COUNT
};
static const char *const u_names[] = {
#define X(n) #n,
	SCREEN_UNIFORMS(X)
#undef X
};

/* draw a w x h pass of effect e / technique into texrender tr; returns its texture or NULL */
static gs_texture_t *pass(gs_texrender_t *tr, struct ph_ueffect *e, const char *tech, uint32_t w, uint32_t h)
{
	ph_ueffect_check(e, tech);
	gs_texrender_reset(tr);
	if (!gs_texrender_begin(tr, w, h))
		return NULL;
	gs_ortho(0.0f, (float)w, 0.0f, (float)h, -100.0f, 100.0f);
	while (gs_effect_loop(e->e, tech))
		gs_draw_sprite(NULL, 0, w, h);
	gs_texrender_end(tr);
	return gs_texrender_get_texture(tr);
}

static float clampf(float v, float lo, float hi) { return v < lo ? lo : (v > hi ? hi : v); }

static gs_texture_t *do_persist(struct ph_screen *s, const struct ph_frame *f, gs_texture_t *raster, uint32_t rw,
				uint32_t rh)
{
	const struct ph_params *p = f->p;
	if (f->gap) /* back on air after frames that were never rendered: the history is a stale picture */
		s->hist_ok = false;
	if (rw != s->hist_w || rh != s->hist_h) {
		s->hist_ok = false;
		s->hist_w = rw;
		s->hist_h = rh;
	}
	float dt = f->dt < 0.0f ? 0.0f : f->dt;
	float keep[3], hold[3], gain[3];
	bool il = f->r.interlaced;
	float a = il ? ph_interlace_mix(dt, f->r.field_rate > 1.0f ? f->r.field_rate : 59.94f) * 0.5f : 0.0f;
	for (int c = 0; c < 3; c++) {
		keep[c] = ph_persist_keep(p->persistence, dt, c);
		hold[c] = 1.0f + (keep[c] - 1.0f) * 0.25f;
		gain[c] = (1.0f + a) / (1.0f + a * hold[c]);
	}
	struct ph_ueffect *e = &s->persist;
	gs_texture_t *prev = s->hist_ok ? gs_texrender_get_texture(s->hist[s->cur]) : NULL;
	int nxt = s->cur ^ 1;
	ph_set_tex(e, U_image, raster);
	ph_set_tex(e, U_hist, prev ? prev : raster);
	ph_set_v3(e, U_keep, keep[0], keep[1], keep[2]);
	ph_set_v3(e, U_hold, hold[0], hold[1], hold[2]);
	ph_set_v3(e, U_fgain, gain[0], gain[1], gain[2]);
	ph_set_f(e, U_imix, a);
	ph_set_f(e, U_interlaced, il ? 1.0f : 0.0f);
	ph_set_f(e, U_parity, (float)(f->frame & 1));
	ph_set_f(e, U_has_hist, prev ? 1.0f : 0.0f);
	ph_set_v2(e, U_rsize, (float)rw, (float)rh);
	/* conv_h / conv_v: up to 1.5 raster samples / lines of R against G (B opposite) */
	ph_set_v2(e, U_conv, p->conv_h * 1.5f, p->conv_v * 1.5f);
	ph_set_f(e, U_conv_corner, p->conv_corner * 2.0f);
	ph_set_f(e, U_aspect, p->aspect == PH_ASPECT_169 ? 16.0f / 9.0f : 4.0f / 3.0f);
	gs_texture_t *out = pass(s->hist[nxt], e, "Draw", rw, rh);
	if (!out)
		return raster;
	s->cur = nxt;
	s->hist_ok = true;
	return out;
}

/* returns the halation texture (rgb glow, a = mean picture level) */
static gs_texture_t *do_halation(struct ph_screen *s, gs_texture_t *img, uint32_t rw, uint32_t rh, int depth)
{
	struct ph_ueffect *e = &s->halo;
	uint32_t w[HALO_MAX], h[HALO_MAX];
	gs_texture_t *dn[HALO_MAX];
	gs_texture_t *src = img;
	uint32_t sw = rw, sh = rh;
	for (int i = 0; i < depth; i++) {
		w[i] = sw / 2 > 1 ? sw / 2 : 1;
		h[i] = sh / 2 > 1 ? sh / 2 : 1;
		ph_set_tex(e, U_image, src);
		ph_set_tex(e, U_below, src);
		ph_set_v2(e, U_texel, 1.0f / (float)sw, 1.0f / (float)sh);
		ph_set_f(e, U_keep_below, 0.0f);
		dn[i] = pass(s->down[i], e, "Down", w[i], h[i]);
		if (!dn[i])
			return NULL;
		src = dn[i];
		sw = w[i];
		sh = h[i];
	}
	/* back up: each level blends the upsampled wider glow with its own sharper level */
	for (int i = depth - 2; i >= 0; i--) {
		ph_set_tex(e, U_image, src);
		ph_set_tex(e, U_below, dn[i]);
		ph_set_v2(e, U_texel, 1.0f / (float)sw, 1.0f / (float)sh);
		ph_set_f(e, U_keep_below, 0.45f);
		src = pass(s->up[i], e, i == depth - 2 ? "UpVeil" : "Up", w[i], h[i]);
		if (!src)
			return NULL;
		sw = w[i];
		sh = h[i];
	}
	return src;
}

static void advance_roll(struct ph_screen *s, const struct ph_fx *fx, float dt)
{
	/* ROLL bend: the picture rolls while V-hold is lost and runs on to the next whole picture when it
	 * locks again, so it always settles where it started */
	float rd = fx->bend[PH_BEND_ROLL];
	if (rd > 0.005f) {
		s->roll_ph += dt * (0.15 + 2.2 * rd);
	} else if (s->roll_ph > 0.0) {
		double rem = 1.0 - s->roll_ph;
		double v = rem * 3.0;
		s->roll_ph += dt * (v < 0.08 ? 0.08 : (v > 1.0 ? 1.0 : v));
		if (s->roll_ph >= 1.0 - 0.0005)
			s->roll_ph = 0.0;
	}
	s->roll_ph -= floor(s->roll_ph);
}

double ph_screen_roll(const struct ph_screen *s)
{
	return s ? s->roll_ph : 0.0;
}

void ph_screen_render(struct ph_screen *s, const struct ph_frame *f, gs_texture_t *raster)
{
	if (!s->tried) {
		s->tried = true;
		ph_ueffect_load(&s->persist, "screen_persist.effect", u_names, U_COUNT);
		ph_ueffect_load(&s->halo, "screen_halation.effect", u_names, U_COUNT);
		ph_ueffect_load(&s->final, "screen_final.effect", u_names, U_COUNT);
	}
	if (!s->persist.e || !s->halo.e || !s->final.e || !raster || !f->p || !f->out_w || !f->out_h)
		return;
	const struct ph_params *p = f->p;
	struct ph_fx fx;
	if (f->fx) {
		fx = *f->fx;
	} else { /* no events: the TV is on */
		memset(&fx, 0, sizeof(fx));
		fx.power = fx.collapse_v = fx.collapse_h = fx.warm = 1.0f;
	}
	uint32_t rw = gs_texture_get_width(raster), rh = gs_texture_get_height(raster);
	if (!rw || !rh)
		return;
	bool full = p->quality != PH_Q_LIGHT;
	float dt = f->dt < 0.0f ? 0.0f : f->dt;

	gs_blend_state_push();
	gs_enable_blending(false);

	/* OBS renders a source once per view (program, preview, projectors, multiview): the history and the
	 * glow advance once per frame; later renders of the same frame reuse them */
	gs_texture_t *img, *glow;
	if (f->cut) /* a new preset is a new set: it does not inherit the old one's roll */
		s->roll_ph = 0.0;
	if (s->hist_ok && s->last_frame == f->frame && rw == s->hist_w && rh == s->hist_h && s->last_glow) {
		img = gs_texrender_get_texture(s->hist[s->cur]);
		glow = s->last_glow;
	} else {
		advance_roll(s, &fx, dt);
		img = do_persist(s, f, raster, rw, rh);
		glow = do_halation(s, img, rw, rh, full ? 5 : 3);
		if (!glow)
			glow = img;
		s->last_frame = f->frame;
		s->last_glow = s->hist_ok ? glow : NULL;
	}

	/* picture rect. 4:3 pillarbox: a 4:3 tube centred, black either side. 4:3 stretch: the tube stretched over
	 * the whole output. 16:9: a 16:9 tube filling the output (letterboxed if the output is not 16:9).
	 * A is the drawn tube's aspect (curvature and corners stay round on the drawn glass). */
	float W = (float)f->out_w, H = (float)f->out_h;
	float A = p->aspect == PH_ASPECT_169 ? 16.0f / 9.0f : 4.0f / 3.0f;
	if (p->aspect == PH_ASPECT_43_STRETCH)
		A = W / H;
	float tw = W < H * A ? W : H * A, th = tw / A;

	/* hum: the band drifts at the beat between field rate and mains (60 Hz sets, 50 Hz PAL), at least
	 * 0.3 Hz so it reads as a moving band */
	float mains = p->standard == PH_STD_PAL ? 50.0f : 60.0f;
	double beat = fabs((double)f->r.field_rate - mains);
	if (beat < 0.3)
		beat = 0.3;
	double hp = f->time * beat;
	hp -= floor(hp);
	double roll = (double)fx.roll + s->roll_ph;
	roll -= floor(roll);

	struct ph_ueffect *e = &s->final;
	ph_set_tex(e, U_image, img);
	ph_set_tex(e, U_halo, glow);
	ph_set_v2(e, U_out_size, W, H);
	ph_set_v4(e, U_tube, (W - tw) * 0.5f, (H - th) * 0.5f, tw, th);
	ph_set_f(e, U_aspect, A);
	ph_set_v2(e, U_rsize, (float)rw, (float)rh);
	ph_set_f(e, U_doubled, f->r.doubled ? 1.0f : 0.0f);
	ph_set_f(e, U_tube_type, (float)p->tube);
	ph_set_f(e, U_curv, p->curvature);
	ph_set_f(e, U_pin, p->pincushion);
	ph_set_f(e, U_overscan, p->overscan);
	ph_set_f(e, U_corner_r, p->corner_radius);
	ph_set_f(e, U_bmin, p->beam_min);
	ph_set_f(e, U_bmax, p->beam_max > p->beam_min ? p->beam_max : p->beam_min);
	ph_set_f(e, U_spot, p->spot);
	ph_set_f(e, U_beam_scale, f->r.interlaced ? 1.0f : 0.5f);
	{
		/* Mask vertical lock (slot, shadow). The mask's free vertical period (slot 1.2 P, shadow row pair
		 * sqrt(3) P, P = triad pitch) is snapped to the nearest of 1/4 .. 3 line pitches; the shader blends
		 * free -> locked by vlock, which follows the beam's own gap depth (comb fundamental of the narrowest
		 * spot, 2 exp(-2 pi^2 s^2)), not the output size, so any render of the same settings has the same
		 * geometry. Nothing jumps: vlock moves continuously with beam_min and the scan mode. The lock is to
		 * the line pitch of the static raster (the shader's ys): the mask stays on the glass while TV events
		 * (roll, collapse, deflection wobble, degauss) move the picture over it. */
		static const float ratios[] = {0.25f, 1.0f / 3.0f, 0.5f, 1.0f, 2.0f, 3.0f};
		float lines = (float)(f->r.lines > 0 ? f->r.lines : 1);
		float tvl = p->mask_tvl > 1.0f ? p->mask_tvl : 1.0f;
		float vfree = (p->mask == PH_MASK_SHADOW ? 1.7320508f : 1.2f) * lines / tvl; /* in line pitches */
		float best = 1.0f, bd = 1e9f;
		for (int i = 0; i < 6; i++) {
			float d = fabsf(logf(vfree / ratios[i]));
			if (d < bd) {
				bd = d;
				best = ratios[i];
			}
		}
		float smin = p->beam_min * (f->r.interlaced ? 1.0f : 0.5f);
		float gap = 2.0f * expf(-19.7392088f * smin * smin);
		float t = (gap - 0.03f) / (0.15f - 0.03f);
		t = t < 0.0f ? 0.0f : (t > 1.0f ? 1.0f : t);
		ph_set_f(e, U_mask_vlines, best);
		ph_set_f(e, U_vlock, t * t * (3.0f - 2.0f * t));
	}
	ph_set_f(e, U_mask_type, (float)p->mask);
	ph_set_f(e, U_mask_pitch, th / (p->mask_tvl > 1.0f ? p->mask_tvl : 1.0f));
	ph_set_f(e, U_mask_str, p->mask_strength);
	ph_set_f(e, U_damper, p->damper_wires ? 1.0f : 0.0f);
	ph_set_f(e, U_halation, p->halation);
	ph_set_f(e, U_diffusion, p->diffusion);
	ph_set_f(e, U_vignette, p->vignette);
	ph_set_f(e, U_hum, p->hum);
	ph_set_f(e, U_hum_phase, (float)hp);
	ph_set_f(e, U_purity, p->purity);
	ph_set_f(e, U_power, clampf(fx.power, 0.0f, 1.0f));
	ph_set_f(e, U_warm, clampf(fx.warm, 0.0f, 1.0f));
	ph_set_f(e, U_collapse_v, clampf(fx.collapse_v, 0.0f, 1.0f));
	ph_set_f(e, U_collapse_h, clampf(fx.collapse_h, 0.0f, 1.0f));
	ph_set_f(e, U_degauss, clampf(fx.degauss, 0.0f, 1.0f));
	ph_set_f(e, U_degauss_phase, (float)fmod(fx.degauss_phase, 6.283185307));
	ph_set_f(e, U_roll, (float)roll);
	ph_set_f(e, U_tear, clampf(fx.bend[PH_BEND_TEAR], 0.0f, 1.0f));
	ph_set_f(e, U_deflect, clampf(fx.bend[PH_BEND_DEFLECT], 0.0f, 1.0f));
	ph_set_f(e, U_time, (float)fmod(f->time, 3600.0));
	ph_set_f(e, U_ref_scale, f->ref_scale > 0.0f ? f->ref_scale : 1.0f);
	ph_set_f(e, U_out_gain, f->out_gain > 0.0f ? f->out_gain : 1.0f);
	ph_set_f(e, U_out_scale, f->out_scale > 1.0f ? f->out_scale : 1.0f);
	const char *tech = full ? "Full" : "Light";
	ph_ueffect_check(e, tech);
	while (gs_effect_loop(e->e, tech))
		gs_draw_sprite(NULL, 0, f->out_w, f->out_h);

	gs_blend_state_pop();
}
