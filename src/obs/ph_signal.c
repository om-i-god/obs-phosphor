/* Phosphor — signal stage: the source becomes the picture a real TV's electronics would put on the tube.
 *
 *   ingest   (signal_ingest:Ingest)       source (premultiplied: transparent = black) -> aspect fit -> Y'IQ / Y'UV raster,
 *                                         VHS timebase error when tape is on
 *   line     (signal_ingest:Line*)        VHS playback (tape on), CHROMAFB, channel-change snow, FREEZE
 *                                         (ping-pong: last frame's output is the latch history)
 *   encode   (signal_encode:Encode*)      COMPOSITE / RF: 4 x fsc composite, RF snow / ghost / buzz / beat
 *   separate (signal_decode:Separate*)    notch or comb Y/C separation
 *   decode   (signal_decode:Demod* | DecodeYC*)  chroma demod (or S-Video / RGB), knobs, BURST, INVERT,
 *                                         mono, gamma -> linear RGBA16F, samples x lines (line doubling here)
 *
 * All passes run at samples x signal lines (<= 922 x 576). Bandwidths are given in MHz or TVL and turned into
 * Gaussian sigmas in samples: a Gaussian is -3 dB at f when sigma = sqrt(ln 2 / 2) / (2 pi f) = 0.1325 / f
 * (f in cycles per sample).
 */
#include <math.h>
#include "ph_stage.h"

struct ph_signal {
	struct ph_ueffect ingest, encode, decode;
	gs_texrender_t *ing_tr, *line_tr[2], *enc_tr, *sep_tr, *out_tr;
	int line_cur;         /* line_tr[line_cur] is the newest line-pass output */
	uint32_t hist_w, hist_h; /* size of that output (0 = none yet) */
	double trk_phase, last_time; /* tracking-band drift, integrated so turning Drift never jumps the band */
	bool tried;
};

/* the last raster handed out, for the host test's float checks (graphics thread only) */
static gs_texture_t *g_last_raster;
MODULE_EXPORT gs_texture_t *ph_signal_debug_raster(void);
gs_texture_t *ph_signal_debug_raster(void)
{
	return g_last_raster;
}

struct ph_signal *ph_signal_create(void)
{
	struct ph_signal *s = bzalloc(sizeof(*s));
	s->ing_tr = gs_texrender_create(GS_RGBA16F, GS_ZS_NONE);
	s->line_tr[0] = gs_texrender_create(GS_RGBA16F, GS_ZS_NONE);
	s->line_tr[1] = gs_texrender_create(GS_RGBA16F, GS_ZS_NONE);
	s->enc_tr = gs_texrender_create(GS_RGBA16F, GS_ZS_NONE);
	s->sep_tr = gs_texrender_create(GS_RGBA16F, GS_ZS_NONE);
	s->out_tr = gs_texrender_create(GS_RGBA16F, GS_ZS_NONE);
	return s;
}

void ph_signal_destroy(struct ph_signal *s)
{
	if (!s)
		return;
	if (g_last_raster && g_last_raster == gs_texrender_get_texture(s->out_tr))
		g_last_raster = NULL;
	ph_ueffect_destroy(&s->ingest);
	ph_ueffect_destroy(&s->encode);
	ph_ueffect_destroy(&s->decode);
	gs_texrender_destroy(s->ing_tr);
	gs_texrender_destroy(s->line_tr[0]);
	gs_texrender_destroy(s->line_tr[1]);
	gs_texrender_destroy(s->enc_tr);
	gs_texrender_destroy(s->sep_tr);
	gs_texrender_destroy(s->out_tr);
	bfree(s);
}

/* ---- uniforms (libobs clears them at technique end: every draw sets all of them) ------------------------ */

/* every uniform of the three signal effects; handles are looked up once at load (ph_ueffect) */
#define SIGNAL_UNIFORMS(X) X(bend) X(bp_inv) X(bright) X(bw) X(c_inv) X(cdelay) X(comb) X(comb_rows) X(fc) X(field_rate) X(fit) X(fp) X(gain) X(hist) X(hue) X(image) X(interlaced) X(inv_thr) X(lines_per_field) X(lpf) X(pal) X(pal_err) X(pal_g) X(pal_rows) X(pk_inv) X(rf) X(rf2) X(rf_on) X(sat) X(seedf) X(sharp) X(size) X(tape2) X(tape_on) X(tb) X(time) X(tnoise) X(trk) X(yuv)
enum {
#define X(n) U_##n,
	SIGNAL_UNIFORMS(X)
#undef X
	U_COUNT
};
static const char *const u_names[] = {
#define X(n) #n,
	SIGNAL_UNIFORMS(X)
#undef X
};

/* full-target draw of one technique into tr (w x h); blending off */
static gs_texture_t *run_pass(gs_texrender_t *tr, uint32_t w, uint32_t h, struct ph_ueffect *e, const char *tech)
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

/* the ingest pass: the filter's source drawn through the ingest effect straight from libobs's capture */
static gs_texture_t *ingest_pass(gs_texrender_t *tr, uint32_t w, uint32_t h, struct ph_ueffect *e,
				 const struct ph_frame *f)
{
	ph_u(e, U_image); /* bound by libobs in draw_src */
	ph_ueffect_check(e, "Ingest");
	gs_texrender_reset(tr);
	if (!gs_texrender_begin(tr, w, h))
		return NULL;
	gs_ortho(0.0f, (float)w, 0.0f, (float)h, -100.0f, 100.0f);
	f->draw_src(f->draw_ctx, e->e, "Ingest", w, h);
	gs_texrender_end(tr);
	return gs_texrender_get_texture(tr);
}

static float clampf(float v, float lo, float hi)
{
	return v < lo ? lo : (v > hi ? hi : v);
}
static float smoothstepf(float a, float b, float x)
{
	float t = clampf((x - a) / (b - a), 0.0f, 1.0f);
	return t * t * (3.0f - 2.0f * t);
}
/* Gaussian sigma (samples) that is -3 dB at mhz, for a sample rate fs_mhz */
static float sigma_mhz(float mhz, float fs_mhz)
{
	return 0.1325f * fs_mhz / mhz;
}
/* same for a horizontal resolution in TV lines (per picture height) across a picture of aspect asp, W samples */
static float sigma_tvl(float tvl, float asp, float w)
{
	return 0.1325f * w / (tvl * asp * 0.5f);
}

#define PI_F 3.14159265f

/* The common timing uniforms: every effect declares these. */
struct timing {
	float W, H, interlaced, fc, field_rate, seedf, time, lpf_lines;
};

static void set_timing(struct ph_ueffect *e, const struct timing *t, bool full)
{
	ph_set_v2(e, U_size, t->W, t->H);
	ph_set_f(e, U_interlaced, t->interlaced);
	ph_set_f(e, U_fc, t->fc);
	if (full) {
		ph_set_f(e, U_field_rate, t->field_rate);
		ph_set_f(e, U_seedf, t->seedf);
		ph_set_f(e, U_time, t->time);
		ph_set_f(e, U_lines_per_field, t->lpf_lines);
	}
}

gs_texture_t *ph_signal_render(struct ph_signal *s, const struct ph_frame *f)
{
	if (!s->tried) {
		s->tried = true;
		ph_ueffect_load(&s->ingest, "signal_ingest.effect", u_names, U_COUNT);
		ph_ueffect_load(&s->encode, "signal_encode.effect", u_names, U_COUNT);
		ph_ueffect_load(&s->decode, "signal_decode.effect", u_names, U_COUNT);
	}
	if (!s->ingest.e || !s->encode.e || !s->decode.e || !f->draw_src || !f->p || !f->fx || f->r.samples <= 0 ||
	    f->r.lines <= 0 || !f->src_w || !f->src_h)
		return NULL;
	const struct ph_params *p = f->p;
	const struct ph_fx *fx = f->fx;
	const bool light = p->quality == PH_Q_LIGHT;
	const bool tv = p->standard == PH_STD_NTSC || p->standard == PH_STD_PAL;
	const bool pal = p->standard == PH_STD_PAL;
	const bool yuv = p->standard != PH_STD_NTSC; /* PAL and the PC standards are Y'UV */
	/* PC monitors take RGB only: the Input setting applies to the TV standards */
	const int input = tv ? p->input : PH_IN_RGB;
	const bool composite = input == PH_IN_COMPOSITE || input == PH_IN_RF;

	/* line doubling happens after decode: the signal itself is the content lines */
	const uint32_t W = (uint32_t)f->r.samples, HO = (uint32_t)f->r.lines;
	const uint32_t H = f->r.doubled ? HO / 2 : HO;
	if (!H)
		return NULL;
	const float fstep = f->r.interlaced ? 2.0f : 1.0f;
	const float asp = p->aspect == PH_ASPECT_169 ? 16.0f / 9.0f : 4.0f / 3.0f;
	/* active line 52.66 us (NTSC, SMPTE 170M) / 52 us (PAL); composite rasters are exactly 4 x fsc */
	const float active_us = pal ? 52.0f : 52.66f;
	const float fs = tv ? (float)W / active_us : 0.0f;
	const float unit = (float)W / 754.0f; /* tape motion scales with the line, in NTSC-composite samples */

	double frate = f->r.field_rate > 1.0f ? f->r.field_rate : 59.94;
	/* the field counter wraps at 4096 (~68 s): fold the wrap count into the seed so noise never loops */
	double fields = floor(f->time * frate);
	double epoch = floor(fields / 4096.0);
	struct timing tm = {
		.W = (float)W,
		.H = (float)H,
		.interlaced = f->r.interlaced ? 1.0f : 0.0f,
		.fc = (float)fmod(fields, 4096.0),
		.field_rate = (float)frate,
		.seedf = (float)fmod((double)(fx->seed % 1024u) + epoch * 37.0, 4096.0),
		.time = (float)fmod(f->time, 3600.0),
		.lpf_lines = (float)H / fstep,
	};

	if (f->gap) /* back on air: the FREEZE latch's history is a stale picture */
		s->hist_w = s->hist_h = 0;
	gs_blend_state_push();
	gs_enable_blending(false);
	gs_texture_t *out = NULL;

	/* ---- 1. ingest ---------------------------------------------------------------------------------- */
	/* Aspect: the source always fills the tube's height and is centred. A wider source has its sides cut
	 * (16:9 on a 4:3 tube = centre cut, never letterboxed); a narrower one is pillared. 4:3 stretch squeezes
	 * the whole source into the 4:3 raster (the screen stretches the tube to the output). */
	float x0 = 0, y0 = 0, x1 = 1, y1 = 1;
	if (p->aspect != PH_ASPECT_43_STRETCH) {
		float w = ((float)f->src_w / (float)f->src_h) / asp; /* picture width in tube widths */
		x0 = 0.5f - 0.5f * w;
		x1 = 0.5f + 0.5f * w;
	}
	const float g = (float)(p->tape_gen - 1);
	const float tape_on = p->tape ? 1.0f : 0.0f;
	float sev = smoothstepf(0.03f, 1.0f, fabsf(p->tape_tracking));
	{
		/* by frame time, not per call: a second render of the same frame (projector, multiview) adds nothing */
		double dt = f->time - s->last_time;
		if (dt > 0.0 && dt < 0.25)
			s->trk_phase = fmod(s->trk_phase + p->tape_drift * 0.06 * dt, 1.0);
		s->last_time = f->time;
	}
	float trk_c = (float)fmod(0.62 + 0.3 * p->tape_tracking + s->trk_phase, 1.0);
	{
		struct ph_ueffect *e = &s->ingest;
		/* image: libobs binds the source in draw_src. hist is unused here: bound to the line pass's last output
		 * (NULL only on the very first frame) */
		ph_set_tex(e, U_hist, gs_texrender_get_texture(s->line_tr[s->line_cur]));
		set_timing(e, &tm, true);
		ph_set_v4(e, U_fit, x0, y0, x1, y1);
		ph_set_v2(e, U_fp, 1.0f / (3.0f * W), 1.0f / (3.0f * H));
		ph_set_f(e, U_yuv, yuv ? 1.0f : 0.0f);
		ph_set_f(e, U_tape_on, tape_on);
		ph_set_v4(e, U_tb, p->tape_wobble * 2.5f * unit, p->tape_jitter * 2.5f * unit,
		       p->tape_headswitch * 40.0f * unit, 30.0f * unit);
		ph_set_v4(e, U_trk, trk_c, 0.04f + 0.12f * sev, sev, 0.0f);
		ph_set_v4(e, U_lpf, 1, 1, 0, 1);
		ph_set_f(e, U_cdelay, 0);
		ph_set_v4(e, U_tnoise, 0, 0, 0, 1);
		ph_set_v4(e, U_tape2, 0, 0, 0, 0);
		ph_set_v4(e, U_bend, 0, 0, 0, 0);
	}
	gs_texture_t *ing = ingest_pass(s->ing_tr, W, H, &s->ingest, f);
	if (!ing)
		goto done;

	/* ---- 2. line pass: VHS playback + signal bends ------------------------------------------------- */
	{
		static const float speed_tvl[3] = {240.0f, 200.0f, 170.0f}; /* SP, LP, EP */
		int sp = p->tape_speed < 0 ? 0 : (p->tape_speed > 2 ? 2 : p->tape_speed);
		float tvl = speed_tvl[sp] * powf(0.85f, g); /* each generation softens */
		float ls = sigma_tvl(tvl, asp, (float)W);
		float cs = sigma_tvl(35.0f, asp, (float)W);
		float gn = 1.0f + 0.5f * g; /* noise grows per generation */
		int prev = s->line_cur;
		int cur = prev ^ 1;
		bool hist_ok = s->hist_w == W && s->hist_h == H;
		struct ph_ueffect *e = &s->ingest;
		ph_set_tex(e, U_image, ing);
		ph_set_tex(e, U_hist, hist_ok ? gs_texrender_get_texture(s->line_tr[prev]) : ing);
		set_timing(e, &tm, true);
		ph_set_v4(e, U_fit, x0, y0, x1, y1);
		ph_set_v2(e, U_fp, 0, 0);
		ph_set_f(e, U_yuv, yuv ? 1.0f : 0.0f);
		ph_set_f(e, U_tape_on, tape_on);
		ph_set_v4(e, U_tb, 0, 0, 0, 0);
		ph_set_v4(e, U_trk, trk_c, 0.04f + 0.12f * sev, sev, 0.0f);
		ph_set_v4(e, U_lpf, ls, 2.2f * ls + 0.6f, p->tape_ringing * 1.1f * (1.0f + 0.3f * g), cs);
		ph_set_f(e, U_cdelay, 0.02f * (float)W);
		ph_set_v4(e, U_tnoise, p->tape_noise * gn, p->tape_chroma_noise * gn, p->tape_dropouts * 0.015f * gn,
		       powf(0.92f, g)); /* ~8% saturation lost per generation */
		ph_set_v4(e, U_tape2, clampf(p->tape_headswitch * 1.5f, 0.0f, 1.0f), 0, 0, 0);
		ph_set_v4(e, U_bend, fx->bend[PH_BEND_FREEZE], fx->bend[PH_BEND_CHROMAFB], fx->snow, hist_ok ? 1.0f : 0.0f);
		const char *tech = !p->tape ? "Line" : (light ? "LineTapeLight" : "LineTape");
		gs_texture_t *ln = run_pass(s->line_tr[cur], W, H, e, tech);
		if (!ln)
			goto done;
		s->line_cur = cur;
		s->hist_w = W;
		s->hist_h = H;
		ing = ln;
	}

	/* ---- 3. composite / RF encode, 4. Y/C separation ------------------------------------------------ */
	gs_texture_t *yc = ing; /* what the decode pass reads */
	if (composite) {
		bool rf = input == PH_IN_RF;
		float ft = p->fine_tune;
		float cg = 1.0f - clampf(fmaxf(-ft, 0.0f) * 0.9f + fmaxf(ft, 0.0f) * 0.35f, 0.0f, 1.0f);
		cg *= smoothstepf(0.0f, 0.3f, p->rf_strength); /* colour killer on a weak carrier */
		struct ph_ueffect *e = &s->encode;
		ph_set_tex(e, U_image, ing);
		set_timing(e, &tm, true);
		ph_set_f(e, U_pal, pal ? 1.0f : 0.0f);
		ph_set_v4(e, U_bw, sigma_mhz(pal ? 5.0f : 4.2f, fs), sigma_mhz(1.3f, fs), sigma_mhz(pal ? 1.3f : 0.5f, fs), 0);
		ph_set_f(e, U_pal_err, pal ? p->pal_phase * (40.0f / 360.0f) : 0.0f);
		ph_set_f(e, U_rf_on, rf ? 1.0f : 0.0f);
		ph_set_v4(e, U_rf, 1.0f - p->rf_strength, p->ghost, (0.02f + 0.2f * p->ghost_dist) * (float)W, cg);
		ph_set_v4(e, U_rf2, fmaxf(ft, 0.0f) + 0.25f * fmaxf(-ft, 0.0f), p->interference,
		       pal ? 1.07f / fs : 0.92f / fs, 0);
		gs_texture_t *comp = run_pass(s->enc_tr, W, H, e, light ? "EncodeLight" : "Encode");
		if (!comp)
			goto done;

		e = &s->decode;
		ph_set_tex(e, U_image, comp);
		set_timing(e, &tm, false);
		ph_set_f(e, U_pal, pal ? 1.0f : 0.0f);
		ph_set_f(e, U_yuv, yuv ? 1.0f : 0.0f);
		ph_set_f(e, U_comb, p->decoder == PH_DEC_COMB3 ? 3.0f : (p->decoder == PH_DEC_COMB2 ? 2.0f : 0.0f));
		ph_set_f(e, U_comb_rows, fstep * (pal ? 2.0f : 1.0f));
		/* band-pass: Gaussian window whose spectrum is +/-1.3 MHz (half width at -3 dB) around fsc */
		float bp_sf = (1.3f / fs) / 1.1774f;
		float bp_s = 1.0f / (2.0f * PI_F * bp_sf);
		ph_set_f(e, U_bp_inv, -0.5f / (bp_s * bp_s));
		/* fill the rest so this draw sets every uniform */
		ph_set_f(e, U_c_inv, -1.0f);
		ph_set_f(e, U_pk_inv, -1.0f);
		ph_set_f(e, U_pal_g, 1.0f);
		ph_set_f(e, U_pal_rows, fstep);
		ph_set_f(e, U_sharp, 0);
		ph_set_v2(e, U_hue, 1, 0);
		ph_set_f(e, U_sat, 1);
		ph_set_f(e, U_gain, 1);
		ph_set_f(e, U_bright, 0);
		ph_set_f(e, U_inv_thr, 2);
		yc = run_pass(s->sep_tr, W, H, e, light ? "SeparateLight" : "Separate");
		if (!yc)
			goto done;
	}

	/* ---- 5. decode + knobs ------------------------------------------------------------------------------ */
	{
		float t = (float)fmod(f->time, 3600.0);
		float b = fx->bend[PH_BEND_BURST];
		/* BURST: the burst is attenuated, so saturation falls steadily with depth (full depth = B&W), and the
		 * colour that is left swings in hue as the reference oscillator loses lock */
		float burst_sat = 1.0f - clampf(b, 0.0f, 1.0f);
		float burst_hue = b * PI_F * sinf(2.0f * PI_F * 0.6f * t);
		float th = (p->tint - 0.5f) * (60.0f * PI_F / 180.0f) + burst_hue; /* tint +/-30 deg */
		float sat = p->color * 2.0f * burst_sat * (p->mono ? 0.0f : 1.0f);   /* color 0..2x */
		sat *= 1.0f - clampf(fx->snow, 0.0f, 1.0f); /* no carrier, no burst: the colour killer shuts chroma off */
		float sh = p->sharpness < 0.5f ? (p->sharpness - 0.5f) * 2.0f : (p->sharpness - 0.5f) * 4.0f;
		float c_s; /* chroma low-pass after demod / for S-Video, sigma in samples */
		if (composite)
			c_s = sigma_mhz(pal ? 1.0f : 0.6f, fs);
		else if (input == PH_IN_SVIDEO)
			c_s = sigma_mhz(1.0f, fs);
		else
			c_s = 0.0f;
		float pk_s = tv ? sigma_mhz(2.0f, fs) : 1.0f; /* peaking boosts above ~2 MHz */
		struct ph_ueffect *e = &s->decode;
		ph_set_tex(e, U_image, yc);
		set_timing(e, &tm, false);
		ph_set_f(e, U_pal, pal ? 1.0f : 0.0f);
		ph_set_f(e, U_yuv, yuv ? 1.0f : 0.0f);
		ph_set_f(e, U_comb, 0);
		ph_set_f(e, U_comb_rows, fstep);
		ph_set_f(e, U_bp_inv, -1.0f);
		ph_set_f(e, U_c_inv, c_s > 0.0f ? -0.5f / (c_s * c_s) : -1.0e4f);
		ph_set_f(e, U_pk_inv, -0.5f / (pk_s * pk_s));
		ph_set_f(e, U_pal_g, 1.0f - 0.35f * p->pal_phase);
		ph_set_f(e, U_pal_rows, fstep);
		ph_set_f(e, U_sharp, sh);
		ph_set_v2(e, U_hue, cosf(th), sinf(th));
		ph_set_f(e, U_sat, sat);
		ph_set_f(e, U_gain, 0.5f + p->picture);                /* picture 0.5..1.5x */
		ph_set_f(e, U_bright, (p->brightness - 0.5f) * 0.2f);  /* black level +/-0.1 */
		/* INVERT: the luma amp folds over at 1 - 0.75 x depth (full depth = solarised, not black); from 2.0
		 * (off) the threshold eases down over the first 0.1 of depth so the bend never steps on */
		float iv = clampf(fx->bend[PH_BEND_INVERT], 0.0f, 1.0f);
		float ivt = 1.0f - 0.75f * iv;
		ph_set_f(e, U_inv_thr, 2.0f + (ivt - 2.0f) * smoothstepf(0.0f, 0.1f, iv));
		const char *tech = composite ? (light ? "DemodLight" : "Demod") : (light ? "DecodeYCLight" : "DecodeYC");
		out = run_pass(s->out_tr, W, HO, e, tech);
	}

done:
	gs_blend_state_pop();
	g_last_raster = out;
	return out;
}
