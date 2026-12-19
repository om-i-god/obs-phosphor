/* Host-test cases for the signal stage. They read the stage's own float raster (the module exports
 * ph_signal_debug_raster), so they measure the signal, independent of what the screen stage draws. Each case
 * picks its media from the folder of the media given on the command line, and writes <case>.ppm (the
 * filter's output) and <case>_raster.ppm (the raster, sRGB-encoded, 1 sample = 1 pixel). */
#include "ph_host.h"
#include <stdio.h>
#include <graphics/graphics.h>
#include <util/platform.h>
#include <math.h>
#include <stdlib.h>
#include <string.h>

/* ---- helpers ------------------------------------------------------------------------------------------ */

struct fimg {
	int w, h;
	float *px; /* RGBA, linear (raster) or 0..1 display values (source) */
};

static void fimg_free(struct fimg *m)
{
	free(m->px);
	m->px = NULL;
	m->w = m->h = 0;
}

static float half_to_float(uint16_t h)
{
	uint32_t s = (h >> 15) & 1, e = (h >> 10) & 0x1f, m = h & 0x3ff;
	float v;
	if (e == 0)
		v = ldexpf((float)m, -24);
	else if (e == 31)
		v = m ? NAN : INFINITY;
	else
		v = ldexpf((float)(m | 0x400), (int)e - 25);
	return s ? -v : v;
}

static float lin_to_srgb(float c)
{
	if (!(c > 0.0f))
		return 0.0f;
	if (c >= 1.0f)
		return 1.0f;
	return c <= 0.0031308f ? c * 12.92f : 1.055f * powf(c, 1.0f / 2.4f) - 0.055f;
}

typedef gs_texture_t *(*raster_fn)(void);

static gs_texture_t *debug_raster(void)
{
	static raster_fn fn;
	if (!fn) {
		obs_module_t *m = obs_get_module("phosphor");
		void *lib = m ? obs_get_module_lib(m) : NULL;
		fn = lib ? (raster_fn)os_dlsym(lib, "ph_signal_debug_raster") : NULL;
		if (!fn)
			printf("FAIL: ph_signal_debug_raster not exported by the module\n");
	}
	return fn ? fn() : NULL;
}

/* read the last signal raster back as floats; returns 0 on failure */
static int read_raster(struct fimg *m)
{
	int ok = 0;
	obs_enter_graphics();
	gs_texture_t *tex = debug_raster();
	if (tex) {
		uint32_t w = gs_texture_get_width(tex), h = gs_texture_get_height(tex);
		gs_stagesurf_t *ss = gs_stagesurface_create(w, h, GS_RGBA16F);
		if (ss) {
			gs_stage_texture(ss, tex);
			uint8_t *data;
			uint32_t ls;
			if (gs_stagesurface_map(ss, &data, &ls)) {
				m->w = (int)w;
				m->h = (int)h;
				m->px = malloc(sizeof(float) * 4 * w * h);
				for (uint32_t y = 0; y < h; y++) {
					const uint16_t *row = (const uint16_t *)(data + (size_t)y * ls);
					for (uint32_t i = 0; i < w * 4; i++)
						m->px[(size_t)y * w * 4 + i] = half_to_float(row[i]);
				}
				gs_stagesurface_unmap(ss);
				ok = 1;
			}
			gs_stagesurface_destroy(ss);
		}
	}
	obs_leave_graphics();
	if (!ok)
		printf("FAIL: could not read the signal raster back\n");
	return ok;
}

/* NaN/Inf in the raster; -1 = could not read (a failure) */
static long raster_nonfinite(void)
{
	obs_enter_graphics();
	gs_texture_t *tex = debug_raster();
	obs_leave_graphics();
	long n = tex ? ph_count_nonfinite_rgba16f(tex) : -1;
	if (n)
		printf("FAIL: raster non-finite check = %ld\n", n);
	return n;
}

static void write_raster_ppm(struct ph_ctx *c, const char *name, const struct fimg *m)
{
	char path[1200];
	snprintf(path, sizeof(path), "%s/%s_raster.ppm", c->out_dir, name);
	FILE *f = fopen(path, "wb");
	if (!f)
		return;
	fprintf(f, "P6\n%d %d\n255\n", m->w, m->h);
	for (long i = 0, n = (long)m->w * m->h; i < n; i++)
		for (int k = 0; k < 3; k++)
			fputc((int)(lin_to_srgb(m->px[i * 4 + k]) * 255.0f + 0.5f), f);
	fclose(f);
}

/* read a P6 ppm written by ph_snapshot into 0..1 display values */
static int read_ppm(const char *path, struct fimg *m)
{
	FILE *f = fopen(path, "rb");
	if (!f)
		return 0;
	int w, h, mx;
	if (fscanf(f, "P6 %d %d %d", &w, &h, &mx) != 3 || w <= 0 || h <= 0) {
		fclose(f);
		return 0;
	}
	fgetc(f);
	m->w = w;
	m->h = h;
	m->px = malloc(sizeof(float) * 4 * (size_t)w * h);
	for (long i = 0, n = (long)w * h; i < n; i++) {
		for (int k = 0; k < 3; k++)
			m->px[i * 4 + k] = (float)fgetc(f) / 255.0f;
		m->px[i * 4 + 3] = 1.0f;
	}
	fclose(f);
	return 1;
}

/* the unfiltered source as display values (filter off, one frame to <name>_in.ppm) */
static int read_source(struct ph_ctx *c, const char *name, struct fimg *m)
{
	char nm[256], path[1200];
	snprintf(nm, sizeof(nm), "%s_in", name);
	snprintf(path, sizeof(path), "%s/%s.ppm", c->out_dir, nm);
	ph_filter_enable(c, 0);
	ph_render(c, 2);
	int ok = ph_snapshot(c, nm, NULL) && read_ppm(path, m);
	ph_filter_enable(c, 1);
	if (!ok)
		printf("FAIL: could not capture the source\n");
	return ok;
}

static void sibling(const struct ph_ctx *c, const char *file, char *out, size_t n)
{
	const char *slash = strrchr(c->media, '/');
	const char *bslash = strrchr(c->media, '\\');
	if (bslash && (!slash || bslash > slash))
		slash = bslash;
	size_t dir = slash ? (size_t)(slash - c->media + 1) : 0;
	snprintf(out, n, "%.*s%s", (int)dir, c->media, file);
}

static void use_media(struct ph_ctx *c, const char *file)
{
	char p[1024];
	sibling(c, file, p, sizeof(p));
	ph_set_media(c, p);
}

/* picture rect in raster uv, as the ingest pass fits it: aspect 0/2 fill the height, centred (wider sources
 * are cut at the sides, narrower ones pillared), 1 stretches the whole source over the raster */
static void fit_rect(int aspect, double sa, double r[4])
{
	double asp = aspect == 2 ? 16.0 / 9.0 : 4.0 / 3.0;
	r[0] = 0;
	r[1] = 0;
	r[2] = 1;
	r[3] = 1;
	if (aspect == 1)
		return;
	double w = sa / asp;
	r[0] = 0.5 - 0.5 * w;
	r[2] = 0.5 + 0.5 * w;
}

static float luma(const float *p)
{
	return 0.299f * p[0] + 0.587f * p[1] + 0.114f * p[2];
}

/* sRGB-encoded copy of a raster pixel */
static void px_srgb(const struct fimg *m, int x, int y, float o[3])
{
	const float *p = m->px + ((size_t)y * m->w + x) * 4;
	for (int k = 0; k < 3; k++)
		o[k] = lin_to_srgb(p[k]);
}

static double mean_display(const struct fimg *m)
{
	double s = 0;
	for (long i = 0, n = (long)m->w * m->h; i < n; i++)
		s += m->px[i * 4] + m->px[i * 4 + 1] + m->px[i * 4 + 2];
	return s / (3.0 * m->w * m->h);
}

static void base_settings(struct ph_ctx *c)
{
	ph_set_setting(c, "tape", "false");
	ph_set_setting(c, "standard", "0");
	ph_set_setting(c, "scan", "0");
	ph_set_setting(c, "quality", "0");
}

/* ---- signal_rgb_identity -------------------------------------------------------------------------------- */

/* RGB in, tape off, knobs at default (16:9 tube so the raster is the whole source): the raster's mean within
 * 3% of the source's, and the 7 colour bars within 0.04 (sRGB, worst channel) at their centres. */
static int case_rgb_identity(struct ph_ctx *c)
{
	const char *name = "signal_rgb_identity";
	use_media(c, "bars.png");
	base_settings(c);
	ph_set_setting(c, "input", "0");
	ph_set_setting(c, "aspect", "2");
	struct fimg src = {0}, ras = {0};
	int ok = read_source(c, name, &src);
	ph_render(c, 6);
	ok = ok && ph_snapshot(c, name, NULL) && read_raster(&ras);
	long nan = raster_nonfinite();
	double mean_in = 0, mean_out = 0, worst = 0;
	if (ok) {
		write_raster_ppm(c, name, &ras);
		mean_in = mean_display(&src);
		double s = 0;
		for (int y = 0; y < ras.h; y++)
			for (int x = 0; x < ras.w; x++) {
				float o[3];
				px_srgb(&ras, x, y, o);
				s += o[0] + o[1] + o[2];
			}
		mean_out = s / (3.0 * ras.w * ras.h);
		/* smptehdbars: 1/8 grey pillar, then 7 bars across 3/4 of the width, top 7/12 of the height */
		for (int b = 0; b < 7; b++) {
			double u = 0.125 + (b + 0.5) * (0.75 / 7.0), v = 0.3;
			double si[3] = {0}, so[3] = {0};
			int ni = 0, no = 0;
			for (int dy = -4; dy <= 4; dy++)
				for (int dx = -4; dx <= 4; dx++) {
					int x = (int)(u * src.w) + dx, y = (int)(v * src.h) + dy;
					for (int k = 0; k < 3; k++)
						si[k] += src.px[((size_t)y * src.w + x) * 4 + k];
					ni++;
				}
			for (int dy = -2; dy <= 2; dy++)
				for (int dx = -2; dx <= 2; dx++) {
					float o[3];
					px_srgb(&ras, (int)(u * ras.w) + dx, (int)(v * ras.h) + dy, o);
					for (int k = 0; k < 3; k++)
						so[k] += o[k];
					no++;
				}
			double e = 0;
			for (int k = 0; k < 3; k++)
				e = fmax(e, fabs(si[k] / ni - so[k] / no));
			printf("  bar %d: in %.3f %.3f %.3f  out %.3f %.3f %.3f  err %.4f\n", b, si[0] / ni, si[1] / ni,
			       si[2] / ni, so[0] / no, so[1] / no, so[2] / no, e);
			worst = fmax(worst, e);
		}
		double r = mean_out / mean_in - 1.0;
		printf("  mean_in %.4f mean_out %.4f (%.2f%%), worst bar error %.4f\n", mean_in, mean_out, r * 100, worst);
		if (fabs(r) > 0.03) {
			printf("FAIL: mean moved %.2f%%\n", r * 100);
			ok = 0;
		}
		if (worst >= 0.04) {
			printf("FAIL: bar colour error %.4f\n", worst);
			ok = 0;
		}
	}
	ok = ok && nan == 0 && !c->effect_failed;
	ph_report(c, name, ok, mean_in, mean_out, nan, 0, 0);
	fimg_free(&src);
	fimg_free(&ras);
	return !ok;
}

/* ---- composite_dotcrawl ---------------------------------------------------------------------------------- */

/* zone plate on composite: consecutive frames differ where cross-colour sits (the subcarrier's frame phase
 * flips), and the luma mean of the picture stays within 3% of the source's. */
static int case_dotcrawl(struct ph_ctx *c)
{
	const char *name = "composite_dotcrawl";
	use_media(c, "zone.png");
	base_settings(c);
	ph_set_setting(c, "input", "2");
	ph_set_setting(c, "aspect", "0");
	struct fimg src = {0}, a = {0}, b = {0};
	int ok = read_source(c, name, &src);
	ph_render(c, 6);
	ok = ok && read_raster(&a);
	ok = ok && ph_snapshot(c, name, NULL) && read_raster(&b);
	long nan = raster_nonfinite();
	double ymean_in = 0, ymean_out = 0, crawl = 0;
	long chroma_px = 0;
	if (ok) {
		write_raster_ppm(c, name, &a);
		for (long i = 0, n = (long)src.w * src.h; i < n; i++)
			ymean_in += luma(src.px + i * 4);
		ymean_in /= (double)src.w * src.h;
		double r[4];
		fit_rect(0, (double)src.w / src.h, r);
		int y0 = (int)ceil(r[1] * a.h), y1 = (int)floor(r[3] * a.h);
		long n = 0;
		for (int y = y0; y < y1; y++)
			for (int x = 0; x < a.w; x++) {
				float pa[3], pb[3];
				px_srgb(&a, x, y, pa);
				px_srgb(&b, x, y, pb);
				ymean_out += luma(pa);
				n++;
				float ci = 0.596f * pa[0] - 0.274f * pa[1] - 0.322f * pa[2];
				float cq = 0.211f * pa[0] - 0.523f * pa[1] + 0.312f * pa[2];
				if (sqrtf(ci * ci + cq * cq) > 0.03f) {
					chroma_px++;
					crawl += (fabsf(pa[0] - pb[0]) + fabsf(pa[1] - pb[1]) + fabsf(pa[2] - pb[2])) / 3.0f;
				}
			}
		ymean_out /= (double)n;
		crawl = chroma_px ? crawl / chroma_px : 0;
		double rr = ymean_out / ymean_in - 1.0;
		printf("  chroma-heavy samples %ld (%.1f%%), mean |frame0 - frame1| there %.4f, luma %.4f vs %.4f (%.2f%%)\n",
		       chroma_px, 100.0 * chroma_px / n, crawl, ymean_out, ymean_in, rr * 100);
		if (chroma_px < n / 200 || crawl <= 0.002) {
			printf("FAIL: no dot crawl (cross-colour samples %ld, change %.4f)\n", chroma_px, crawl);
			ok = 0;
		}
		if (fabs(rr) > 0.03) {
			printf("FAIL: luma mean moved %.2f%%\n", rr * 100);
			ok = 0;
		}
	}
	ok = ok && nan == 0 && !c->effect_failed;
	ph_report(c, name, ok, ymean_in, ymean_out, nan, 0, 0);
	fimg_free(&src);
	fimg_free(&a);
	fimg_free(&b);
	return !ok;
}

/* ---- tape_motion_smooth ----------------------------------------------------------------------------------- */

/* Per-line horizontal position of the picture: the black gap the timebase error opens at one end of the
 * line (left gap - right gap, sub-sample). NAN for a line with no picture. */
static void line_shifts(const struct fimg *m, float *out)
{
	for (int y = 0; y < m->h; y++) {
		const float *row = m->px + (size_t)y * m->w * 4;
		float mid = lin_to_srgb(luma(row + (m->w / 2) * 4));
		out[y] = NAN;
		if (mid < 0.2f)
			continue;
		float thr = 0.5f * mid, prev = 0.0f, xl = -1, xr = -1;
		for (int x = 0; x < m->w; x++) {
			float v = lin_to_srgb(luma(row + x * 4));
			if (v >= thr) {
				xl = x == 0 ? 0.0f : (float)x - (v - thr) / fmaxf(v - prev, 1e-4f);
				break;
			}
			prev = v;
		}
		prev = 0.0f;
		for (int x = m->w - 1; x >= 0; x--) {
			float v = lin_to_srgb(luma(row + x * 4));
			if (v >= thr) {
				xr = x == m->w - 1 ? (float)m->w : (float)x + 1.0f + (v - thr) / fmaxf(v - prev, 1e-4f);
				break;
			}
			prev = v;
		}
		if (xl >= 0 && xr >= 0)
			out[y] = fmaxf(xl, 0.0f) - fmaxf((float)m->w - xr, 0.0f);
	}
}

/* grey with tape on, default jitter: across 20 consecutive frame pairs, the mean |per-line shift change|
 * stays <= 2 samples (tape wobbles; it never jumps the whole picture). */
static int case_tape_motion(struct ph_ctx *c)
{
	const char *name = "tape_motion_smooth";
	use_media(c, "grey.png");
	base_settings(c);
	ph_set_setting(c, "tape", "true");
	ph_set_setting(c, "input", "2");
	ph_set_setting(c, "aspect", "0");
	ph_render(c, 6);
	struct fimg m = {0};
	int ok = read_raster(&m);
	float *s0 = NULL, *s1 = NULL;
	double worst = 0, sum = 0, max_shift = 0;
	int pairs = 0;
	if (ok) {
		write_raster_ppm(c, name, &m);
		s0 = malloc(sizeof(float) * m.h);
		s1 = malloc(sizeof(float) * m.h);
		line_shifts(&m, s0);
		for (int f = 0; f < 20 && ok; f++) {
			fimg_free(&m);
			ph_render(c, 1);
			if (!read_raster(&m)) {
				ok = 0;
				break;
			}
			line_shifts(&m, s1);
			double d = 0;
			int n = 0;
			for (int y = 0; y < m.h; y++)
				if (s0[y] == s0[y] && s1[y] == s1[y]) {
					d += fabs(s1[y] - s0[y]);
					max_shift = fmax(max_shift, fabs(s1[y]));
					n++;
				}
			d = n ? d / n : 0;
			if (n < m.h / 2) {
				printf("FAIL: only %d of %d lines carry picture\n", n, m.h);
				ok = 0;
			}
			worst = fmax(worst, d);
			sum += d;
			pairs++;
			float *t = s0;
			s0 = s1;
			s1 = t;
		}
		printf("  mean |line shift change| per frame pair: avg %.3f, worst %.3f samples; largest line shift %.2f\n",
		       pairs ? sum / pairs : 0, worst, max_shift);
		if (worst > 2.0) {
			printf("FAIL: tape moved lines %.3f samples between frames (limit 2)\n", worst);
			ok = 0;
		}
		ok = ph_snapshot(c, name, NULL) && ok;
	}
	long nan = raster_nonfinite();
	ok = ok && nan == 0 && !c->effect_failed;
	ph_report(c, name, ok, 0, worst, nan, 0, 0);
	free(s0);
	free(s1);
	fimg_free(&m);
	return !ok;
}

/* ---- alpha (Review Focus 1) -------------------------------------------------------------------------------- */

/* white disc on transparency, default settings: every raster sample whose source pixel has alpha 0 (40 px
 * clear of the disc's soft edge) is black, < 0.02 linear; and across the soft edge (alpha 1/6 .. 5/6) the raster
 * matches OBS's own drawing of the source over black within 0.05 (sRGB): libobs hands the filter premultiplied
 * colour, so alpha must not be applied a second time (that squares it: a = 0.5 comes out 0.25). */
static int case_alpha(struct ph_ctx *c)
{
	const char *name = "alpha";
	use_media(c, "alpha.png");
	base_settings(c);
	struct fimg src = {0};
	int ok = read_source(c, name, &src);
	ph_render(c, 6);
	struct fimg m = {0};
	ok = ok && ph_snapshot(c, name, NULL) && read_raster(&m);
	long nan = raster_nonfinite();
	double worst = 0, inside = 0, edge = 0;
	long n = 0, ne = 0;
	if (ok) {
		write_raster_ppm(c, name, &m);
		uint32_t sw = obs_source_get_base_width(c->clip), sh = obs_source_get_base_height(c->clip);
		double r[4];
		fit_rect(0, (double)sw / sh, r);
		for (int y = 0; y < m.h; y++)
			for (int x = 0; x < m.w; x++) {
				double u = ((x + 0.5) / m.w - r[0]) / (r[2] - r[0]);
				double v = ((y + 0.5) / m.h - r[1]) / (r[3] - r[1]);
				const float *p = m.px + ((size_t)y * m.w + x) * 4;
				float mx = fmaxf(p[0], fmaxf(p[1], p[2]));
				if (u < 0 || u > 1 || v < 0 || v > 1)
					continue;
				/* alpha.png: a = clip(255 (260 - r) / 60) about (640, 360) at 1280x720 -> 0 beyond r = 260 */
				double dx = u * 1280.0 - 640.0, dy = v * 720.0 - 360.0;
				double rad = sqrt(dx * dx + dy * dy);
				if (rad > 300.0) {
					worst = fmax(worst, mx);
					n++;
				} else if (rad < 150.0) {
					inside = fmax(inside, p[1]);
				} else if (rad > 210.0 && rad < 250.0) {
					/* soft edge: the source as OBS draws it at the same point, display values */
					int sx = (int)(u * src.w), sy = (int)(v * src.h);
					if (sx < 0 || sy < 0 || sx >= src.w || sy >= src.h)
						continue;
					float o[3];
					px_srgb(&m, x, y, o);
					edge = fmax(edge, fabs(o[1] - src.px[((size_t)sy * src.w + sx) * 4 + 1]));
					ne++;
				}
			}
		printf("  %ld transparent samples, brightest %.5f linear; disc centre %.3f\n", n, worst, inside);
		printf("  soft edge: %ld samples, worst |raster - source| %.4f (sRGB)\n", ne, edge);
		if (ne < 1000 || edge >= 0.05) {
			printf("FAIL: the soft edge does not match the source (%.4f over %ld samples)\n", edge, ne);
			ok = 0;
		}
		if (n < 1000 || worst >= 0.02) {
			printf("FAIL: transparent area not black (%.5f over %ld samples)\n", worst, n);
			ok = 0;
		}
		if (inside < 0.5) {
			printf("FAIL: the opaque disc did not come through (%.3f)\n", inside);
			ok = 0;
		}
	}
	ok = ok && nan == 0 && !c->effect_failed;
	ph_report(c, name, ok, 0, worst, nan, 0, 0);
	fimg_free(&src);
	fimg_free(&m);
	return !ok;
}

/* ---- alpha_half -------------------------------------------------------------------------------------------- */

/* white at a flat 50% alpha, RGB in, 16:9 tube (the raster is the whole source): the raster (sRGB) matches OBS's
 * own drawing of the source over black, mean within 3% and every sample within 0.04. */
static int case_alpha_half(struct ph_ctx *c)
{
	const char *name = "alpha_half";
	use_media(c, "half.png");
	base_settings(c);
	ph_set_setting(c, "input", "0");
	ph_set_setting(c, "aspect", "2");
	struct fimg src = {0}, ras = {0};
	int ok = read_source(c, name, &src);
	ph_render(c, 6);
	ok = ok && ph_snapshot(c, name, NULL) && read_raster(&ras);
	long nan = raster_nonfinite();
	double mean_in = 0, mean_out = 0, worst = 0;
	if (ok) {
		write_raster_ppm(c, name, &ras);
		mean_in = mean_display(&src);
		double s = 0;
		/* 4 samples clear of the raster's edges (the prefilter reads the blanking there) */
		long n = 0;
		for (int y = 4; y < ras.h - 4; y++)
			for (int x = 4; x < ras.w - 4; x++) {
				float o[3];
				px_srgb(&ras, x, y, o);
				for (int k = 0; k < 3; k++) {
					s += o[k];
					worst = fmax(worst, fabs(o[k] - mean_in));
				}
				n++;
			}
		mean_out = n ? s / (3.0 * n) : 0;
		double r = mean_in > 0 ? mean_out / mean_in - 1.0 : 1.0;
		printf("  source (OBS over black) %.4f, raster %.4f (%.2f%%), worst sample error %.4f\n", mean_in,
		       mean_out, r * 100, worst);
		if (fabs(r) > 0.03 || worst >= 0.04) {
			printf("FAIL: half-alpha white is not passed through (%.2f%%, worst %.4f)\n", r * 100, worst);
			ok = 0;
		}
	}
	ok = ok && nan == 0 && !c->effect_failed;
	ph_report(c, name, ok, mean_in, mean_out, nan, 0, 0);
	fimg_free(&src);
	fimg_free(&ras);
	return !ok;
}

/* ---- signal_looks: one raster per signal path, for eyes, plus a NaN check on each -------------------------- */

struct look {
	const char *name, *media;
	const char *kv[12];
};

static const struct look g_looks[] = {
	{"look_composite_bars", "bars.png", {"input", "2", NULL}},
	{"look_notch_zone", "zone.png", {"input", "2", "decoder", "0", NULL}},
	{"look_comb3_photo", "photo.png", {"input", "2", "decoder", "2", NULL}},
	{"look_svideo_bars", "bars.png", {"input", "1", NULL}},
	{"look_rf_photo", "photo.png", {"input", "3", "rf_strength", "0.55", "ghost", "0.35", "fine_tune", "0.4", "interference", "0.4", NULL}},
	{"look_vhs_sp_photo", "photo.png", {"tape", "true", "input", "2", NULL}},
	{"look_vhs_ep3_bars", "bars.png", {"tape", "true", "tape_speed", "2", "tape_gen", "3", "tape_tracking", "0.5", "input", "2", NULL}},
	{"look_pal_bars", "bars.png", {"standard", "1", "input", "2", "pal_phase", "0.6", "decoder", "0", NULL}},
	{"look_240p_bars", "bars.png", {"scan", "1", "input", "2", NULL}},
	{"look_doubled_photo", "photo.png", {"scan", "2", "input", "0", NULL}},
	{"look_light_vhs_photo", "photo.png", {"quality", "1", "tape", "true", "input", "2", NULL}},
};

static int case_looks(struct ph_ctx *c)
{
	int fails = 0;
	for (size_t i = 0; i < sizeof(g_looks) / sizeof(g_looks[0]); i++) {
		const struct look *l = &g_looks[i];
		use_media(c, l->media);
		base_settings(c);
		ph_set_setting(c, "input", "2");
		ph_set_setting(c, "decoder", "1");
		ph_set_setting(c, "aspect", "0");
		ph_set_setting(c, "tape_speed", "0");
		ph_set_setting(c, "tape_gen", "1");
		ph_set_setting(c, "tape_tracking", "0.0");
		ph_set_setting(c, "rf_strength", "1.0");
		ph_set_setting(c, "ghost", "0.0");
		ph_set_setting(c, "fine_tune", "0.0");
		ph_set_setting(c, "interference", "0.0");
		ph_set_setting(c, "pal_phase", "0.0");
		for (int k = 0; l->kv[k]; k += 2)
			ph_set_setting(c, l->kv[k], l->kv[k + 1]);
		ph_render(c, 8);
		struct fimg m = {0};
		int ok = ph_snapshot(c, l->name, NULL) && read_raster(&m);
		long nan = raster_nonfinite();
		double mean = 0;
		if (ok) {
			write_raster_ppm(c, l->name, &m);
			mean = mean_display(&m);
		}
		ok = ok && nan == 0 && !c->effect_failed && !c->last.blank;
		ph_report(c, l->name, ok, 0, mean, nan, 0, 0);
		fails += !ok;
		fimg_free(&m);
	}
	return fails;
}

/* ---- signal_perf: whole-filter time per signal path (screen stage included), Full and Light ---------------- */

static int case_perf(struct ph_ctx *c)
{
	static const struct look perf[] = {
		{"perf_rgb_full", "photo.png", {"input", "0", "quality", "0", NULL}},
		{"perf_composite_full", "photo.png", {"input", "2", "decoder", "2", "quality", "0", NULL}},
		{"perf_composite_light", "photo.png", {"input", "2", "decoder", "2", "quality", "1", NULL}},
		{"perf_vhs_rf_full", "photo.png", {"tape", "true", "input", "3", "ghost", "0.3", "quality", "0", NULL}},
		{"perf_vhs_rf_light", "photo.png", {"tape", "true", "input", "3", "ghost", "0.3", "quality", "1", NULL}},
		{"perf_pal_vhs_full", "photo.png", {"standard", "1", "tape", "true", "input", "2", "decoder", "2", "quality", "0", NULL}},
	};
	int fails = 0;
	for (size_t i = 0; i < sizeof(perf) / sizeof(perf[0]); i++) {
		use_media(c, perf[i].media);
		base_settings(c);
		for (int k = 0; perf[i].kv[k]; k += 2)
			ph_set_setting(c, perf[i].kv[k], perf[i].kv[k + 1]);
		c->mean_tol = 0;
		fails += ph_measure(c, perf[i].name) != 0;
	}
	return fails;
}

/* ---- signal_bench: unpaced min / median time per filtered frame minus the unfiltered one (batched) -------- */

static gs_texrender_t *g_btr;
static gs_stagesurf_t *g_bss;

/* 16 frames of the clip at canvas size back to back, then one readback (waits for the GPU); ms per frame */
#define BENCH_BATCH 16
static double bench_frame(struct ph_ctx *c)
{
	uint32_t w = obs_source_get_width(c->clip), h = obs_source_get_height(c->clip);
	if (!w || !h)
		return -1;
	uint64_t t0 = os_gettime_ns();
	obs_enter_graphics();
	if (!g_btr)
		g_btr = gs_texrender_create(GS_RGBA, GS_ZS_NONE);
	if (!g_bss || gs_stagesurface_get_width(g_bss) != w || gs_stagesurface_get_height(g_bss) != h) {
		gs_stagesurface_destroy(g_bss);
		g_bss = gs_stagesurface_create(w, h, GS_RGBA);
	}
	for (int i = 0; i < BENCH_BATCH; i++) {
		gs_texrender_reset(g_btr);
		if (gs_texrender_begin(g_btr, w, h)) {
			struct vec4 clear;
			vec4_zero(&clear);
			gs_clear(GS_CLEAR_COLOR, &clear, 0, 0);
			gs_ortho(0, (float)w, 0, (float)h, -100, 100);
			obs_source_video_render(c->clip);
			gs_texrender_end(g_btr);
		}
	}
	gs_stage_texture(g_bss, gs_texrender_get_texture(g_btr));
	uint8_t *d;
	uint32_t ls;
	if (gs_stagesurface_map(g_bss, &d, &ls))
		gs_stagesurface_unmap(g_bss);
	obs_leave_graphics();
	return (double)(os_gettime_ns() - t0) / 1e6 / BENCH_BATCH;
}

static int cmp_d(const void *a, const void *b)
{
	double x = *(const double *)a, y = *(const double *)b;
	return x < y ? -1 : x > y;
}

static void bench_stats(struct ph_ctx *c, int n, double *mn, double *med)
{
	double t[64];
	if (n > 64)
		n = 64;
	for (int i = 0; i < 4; i++)
		bench_frame(c);
	for (int i = 0; i < n; i++) {
		t[i] = bench_frame(c);
		os_sleep_ms(4);
	}
	qsort(t, (size_t)n, sizeof(double), cmp_d);
	*mn = t[0];
	*med = t[n / 2];
}

static int case_bench(struct ph_ctx *c)
{
	static const struct look cfg[] = {
		{"bench_rgb_full", "photo.png", {"input", "0", "quality", "0", NULL}},
		{"bench_svideo_full", "photo.png", {"input", "1", "quality", "0", NULL}},
		{"bench_composite_full", "photo.png", {"input", "2", "decoder", "2", "quality", "0", NULL}},
		{"bench_composite_light", "photo.png", {"input", "2", "decoder", "2", "quality", "1", NULL}},
		{"bench_vhs_composite_full", "photo.png", {"tape", "true", "input", "2", "quality", "0", NULL}},
		{"bench_vhs_composite_light", "photo.png", {"tape", "true", "input", "2", "quality", "1", NULL}},
		{"bench_vhs_rf_ghost_full", "photo.png", {"tape", "true", "input", "3", "ghost", "0.3", "quality", "0", NULL}},
		{"bench_pal_vhs_comb3_full", "photo.png", {"standard", "1", "tape", "true", "input", "2", "decoder", "2", "quality", "0", NULL}},
		{"bench_pal_vhs_comb3_light", "photo.png", {"standard", "1", "tape", "true", "input", "2", "decoder", "2", "quality", "1", NULL}},
	};
	use_media(c, "photo.png");
	/* OBS's own video thread would render the same clip at 60 fps in parallel: take it off the output so the
	 * GPU only runs the frames being timed (the filter's clock stands still meanwhile) */
	obs_set_output_source(0, NULL);
	ph_filter_enable(c, 0);
	double bmin, bmed;
	bench_stats(c, 12, &bmin, &bmed);
	ph_filter_enable(c, 1);
	printf("  unfiltered: min %.3f ms, median %.3f ms\n", bmin, bmed);
	for (size_t i = 0; i < sizeof(cfg) / sizeof(cfg[0]); i++) {
		base_settings(c);
		ph_set_setting(c, "input", "2");
		ph_set_setting(c, "decoder", "1");
		ph_set_setting(c, "ghost", "0.0");
		for (int k = 0; cfg[i].kv[k]; k += 2)
			ph_set_setting(c, cfg[i].kv[k], cfg[i].kv[k + 1]);
		for (int k = 0; k < 3; k++)
			bench_frame(c);
		double mn, med;
		bench_stats(c, 12, &mn, &med);
		printf("  %-28s min %.3f ms (+%.3f), median %.3f ms (+%.3f)\n", cfg[i].name, mn, mn - bmin, med,
		       med - bmed);
		/* the report's ms_full / ms_base carry the medians */
		ph_report(c, cfg[i].name, !c->effect_failed, 0, mn - bmin, 0, med, bmed);
	}
	obs_enter_graphics();
	gs_stagesurface_destroy(g_bss);
	gs_texrender_destroy(g_btr);
	obs_leave_graphics();
	g_bss = NULL;
	g_btr = NULL;
	obs_set_output_source(0, c->clip);
	return c->effect_failed;
}

const struct ph_case ph_cases_signal[] = {
	{"signal_bench", case_bench},
	{"signal_rgb_identity", case_rgb_identity},
	{"composite_dotcrawl", case_dotcrawl},
	{"tape_motion_smooth", case_tape_motion},
	{"alpha", case_alpha},
	{"alpha_half", case_alpha_half},
	{"signal_looks", case_looks},
	{"signal_perf", case_perf},
	{NULL, NULL},
};
