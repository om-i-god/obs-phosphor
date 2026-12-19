/* Host-test cases for the screen stage: moire (+ partial lock), moire_240p, moire_60i, moire_bright,
 * tiny_canvas, brightness_kept, fps30, beam_fattens, flat_field, beam_lines, roll_mask.
 * Each case reads back the 8-bit output it wrote (<out_dir>/<name>.ppm) and measures it inside the picture
 * rect (the tube fills the output at the picture aspect; black elsewhere). */
#include "ph_host.h"
#include <stdio.h>
#include <math.h>
#include <stdlib.h>
#include <string.h>
#include <util/platform.h>
#include "core/ph_events.h"
#include "core/ph_params.h"
#include "core/ph_presets.h"

/* ---- helpers ---------------------------------------------------------------------------------------- */

struct img {
	int w, h;
	uint8_t *px; /* rgb */
};

static int read_ppm(const char *path, struct img *im)
{
	FILE *f = fopen(path, "rb");
	im->px = NULL;
	if (!f)
		return 0;
	int mx = 0;
	if (fscanf(f, "P6 %d %d %d", &im->w, &im->h, &mx) != 3 || mx != 255 || im->w <= 0 || im->h <= 0) {
		fclose(f);
		return 0;
	}
	fgetc(f);
	size_t n = (size_t)im->w * im->h * 3;
	im->px = malloc(n);
	int ok = im->px && fread(im->px, 1, n, f) == n;
	fclose(f);
	if (!ok) {
		free(im->px);
		im->px = NULL;
	}
	return ok;
}

static int write_ppm_rgb(const char *path, int w, int h, const uint8_t *rgb)
{
	FILE *f = fopen(path, "wb");
	if (!f)
		return 0;
	fprintf(f, "P6\n%d %d\n255\n", w, h);
	fwrite(rgb, 1, (size_t)w * h * 3, f);
	fclose(f);
	return 1;
}

static double s2l(double v)
{
	return v <= 0.04045 ? v / 12.92 : pow((v + 0.055) / 1.055, 2.4);
}

/* render n frames to settle persistence, then snapshot <name> and read it back */
static int shot(struct ph_ctx *c, const char *name, int settle, struct img *im)
{
	char path[1200];
	ph_render(c, settle);
	struct ph_stats st;
	if (!ph_snapshot(c, name, &st))
		return 0;
	snprintf(path, sizeof(path), "%s/%s.ppm", c->out_dir, name);
	return read_ppm(path, im);
}

/* ---- the filter's test hooks (ph_filter.c) ---- */
static void test_clock(struct ph_ctx *c, double dt, long long frame)
{
	calldata_t cd = {0};
	calldata_set_float(&cd, "dt", dt);
	calldata_set_int(&cd, "frame", frame);
	proc_handler_call(obs_source_get_proc_handler(c->flt), "phosphor_test_clock", &cd);
	calldata_free(&cd);
}

static void test_truth(struct ph_ctx *c, double scale, double gain)
{
	calldata_t cd = {0};
	calldata_set_float(&cd, "scale", scale);
	calldata_set_float(&cd, "gain", gain);
	proc_handler_call(obs_source_get_proc_handler(c->flt), "phosphor_test_truth", &cd);
	calldata_free(&cd);
}

static void hold_bend(struct ph_ctx *c, int bend, int down)
{
	calldata_t cd = {0};
	calldata_set_int(&cd, "bend", bend);
	calldata_set_bool(&cd, "down", down != 0);
	proc_handler_call(obs_source_get_proc_handler(c->flt), "phosphor_test_event", &cd);
	calldata_free(&cd);
}

/* Pinned clock: n frames of exactly dt each, numbered from an even base, so persistence and the interlace
 * field parity reach the same state every run (and in the slow truth render). The first n-1 are rendered
 * here; the caller renders the last (snapshot or grab) and then calls clock_free. */
static long long g_clock_base = 1000000;
static void clock_run(struct ph_ctx *c, double dt, int n)
{
	g_clock_base += 1000;
	for (int i = 0; i < n; i++) {
		test_clock(c, dt, g_clock_base + i);
		if (i < n - 1)
			ph_render(c, 1);
	}
}

static void clock_free(struct ph_ctx *c)
{
	test_clock(c, 0.0, -1);
}

/* all params to a preset's values (NULL = defaults), as settings */
static void apply_preset(struct ph_ctx *c, const struct ph_preset *pr)
{
	struct ph_params p;
	ph_preset_apply(pr, &p);
	obs_data_t *d = obs_data_create();
	for (const struct ph_param_desc *k = ph_param_table; k->key; k++) {
		const unsigned char *at = (const unsigned char *)&p + k->offset;
		if (k->type == PH_T_FLOAT) {
			float v;
			memcpy(&v, at, sizeof v);
			obs_data_set_double(d, k->key, v);
		} else if (k->type == PH_T_INT) {
			int v;
			memcpy(&v, at, sizeof v);
			obs_data_set_int(d, k->key, v);
		} else {
			bool v;
			memcpy(&v, at, sizeof v);
			obs_data_set_bool(d, k->key, v);
		}
	}
	obs_source_update(c->flt, d);
	obs_data_release(d);
}

/* canvas (OBS base) W x H with OBS's output scaled to OW x OH (the filter folds a downscale into its response) */
static int g_out_w, g_out_h; /* 0 = output = canvas */
static int set_canvas_out(struct ph_ctx *c, int W, int H, int OW, int OH)
{
	int ow = OW == W && OH == H ? 0 : OW, oh = OW == W && OH == H ? 0 : OH;
	if (c->canvas_w == W && c->canvas_h == H && g_out_w == ow && g_out_h == oh)
		return 1;
	struct obs_video_info vi;
	if (!obs_get_video_info(&vi))
		return 0;
	obs_set_output_source(0, NULL);
	vi.base_width = (uint32_t)W;
	vi.base_height = (uint32_t)H;
	vi.output_width = (uint32_t)OW;
	vi.output_height = (uint32_t)OH;
	int r = obs_reset_video(&vi);
	obs_set_output_source(0, c->clip);
	os_sleep_ms(300);
	if (r != OBS_VIDEO_SUCCESS) {
		printf("FAIL: obs_reset_video %dx%d (output %dx%d) -> %d\n", W, H, OW, OH, r);
		return 0;
	}
	c->canvas_w = W;
	c->canvas_h = H;
	g_out_w = ow;
	g_out_h = oh;
	return 1;
}

static int set_canvas(struct ph_ctx *c, int W, int H)
{
	return set_canvas_out(c, W, H, W, H);
}

/* the picture rect for an output w x h at picture aspect A (what ph_screen draws) */
static void tube_rect(int w, int h, double A, int *x0, int *y0, int *x1, int *y1)
{
	double tw = w < h * A ? w : h * A, th = tw / A;
	*x0 = (int)ceil((w - tw) * 0.5);
	*y0 = (int)ceil((h - th) * 0.5);
	*x1 = (int)floor((w + tw) * 0.5);
	*y1 = (int)floor((h + th) * 0.5);
}

/* Ground-truth alias metric (moire, tiny_canvas, moire_240p, moire_60i).
 * The same grey frame is rendered twice: at the canvas, and at s x the canvas (s = 4; 2 for a 4K canvas,
 * where 4x would be 15360x8640 and over the texture limit). Mask pitch is TVL per picture height and the
 * mask's vertical lock follows the beam's gap depth (not the output size), so both show the same physical
 * mask, the big one well resolved. The truth is the big frame through the screen's own intended frequency
 * response (truth_kernel), sampled at the canvas pixel centres: what the canvas should be. The truth render
 * flattens its highlights exactly as the canvas does (the filter's truth hook, see truth_gain_fixed).
 * alias = canvas - truth, linear light, per channel, full band. The canvas is 8-bit sRGB, so the gate allows
 * for its own rounding and nothing more:
 *   max: max over pixels of (|alias| - half the canvas's 8-bit step at that pixel's value) / mean < 1.5%
 *   RMS: after a sigma 0.5 px Gaussian (gain 0.73 at 0.25 cycles/px, 0.55 at 0.35) and with the global mean
 *        difference removed, RMS/mean < 0.5%
 *   DC:  |mean difference| / mean < 1% (reported: a flat 240p field at 1080p takes only nine row values,
 *        and their rounding biases the canvas mean by about -0.5%) Near-Nyquist (nyq_rms): RMS/mean < 0.5% (the crawl of a pitch just under 2 px).
 * Over the picture inset 32 px. */
/* The screen's intended frequency response per axis (screen_final.effect hresp): Gaussian sigma 0.35 px x
 * (1 - smoothstep(0.32, 0.46, |f|)), f in cycles per canvas pixel. The big render already carries its own
 * 0.35-big-pixel Gaussian (0.35/s canvas px), so the truth's Gaussian is the remainder, sqrt(0.35^2 (1 - 1/s^2)):
 * the total is exactly the canvas's. Zero above 0.46 cycles/px, so sampling at the canvas pixels after it
 * folds nothing. Taps for subpixel offsets j = j0 .. j0+n-1 relative to s*x. */
static double smooth01(double e0, double e1, double x)
{
	double t = (x - e0) / (e1 - e0);
	t = t < 0 ? 0 : (t > 1 ? 1 : t);
	return t * t * (3 - 2 * t);
}

/* fold > 1: the response is the screen's at fold x coarser pixels (an output OBS scales down by fold, see
 * moire_scaled): H(fold f), f in cycles per canvas pixel */
static double g_fold = 1.0;

static int truth_kernel(int s, double *k, int maxn, int *j0)
{
	const double F = g_fold, R = 24.0 * F, sg2 = 0.1225 * (F * F - 1.0 / ((double)s * s));
	int lo = (int)floor(-R * s + (s - 1) * 0.5), hi = (int)ceil(R * s + (s - 1) * 0.5), n = hi - lo + 1;
	if (n > maxn)
		return 0;
	double sum = 0;
	for (int i = 0; i < n; i++) {
		double t = (lo + i - (s - 1) * 0.5) / s, v = 0;
		for (double f = 0.0005 / F; f < 0.46 / F; f += 0.001 / F)
			v += exp(-19.7392088 * f * f * sg2) * (1.0 - smooth01(0.32 / F, 0.46 / F, f)) *
			     cos(6.28318530718 * f * t);
		k[i] = v;
		sum += v;
	}
	for (int i = 0; i < n; i++)
		k[i] /= sum;
	*j0 = lo;
	return n;
}

/* big RGBA (W x H = s*w x s*h) -> truth, 3 planes of w x h, linear */
static void truth_down(const uint8_t *big, int W, int H, int s, int w, int h, double tscale, float *out)
{
	double lut[256], k[1024];
	int j0, n = truth_kernel(s, k, 1024, &j0);
	for (int i = 0; i < 256; i++)
		lut[i] = s2l(i / 255.0) * tscale;
	float *tmp = malloc((size_t)3 * H * w * sizeof(float));
	for (int y = 0; y < H; y++) {
		const uint8_t *row = big + (size_t)y * W * 4;
		for (int x = 0; x < w; x++) {
			double a[3] = {0, 0, 0};
			for (int i = 0; i < n; i++) {
				int q = s * x + j0 + i;
				q = q < 0 ? 0 : (q >= W ? W - 1 : q);
				for (int ch = 0; ch < 3; ch++)
					a[ch] += k[i] * lut[row[(size_t)q * 4 + ch]];
			}
			for (int ch = 0; ch < 3; ch++)
				tmp[((size_t)ch * H + y) * w + x] = (float)a[ch];
		}
	}
	for (int ch = 0; ch < 3; ch++)
		for (int y = 0; y < h; y++)
			for (int x = 0; x < w; x++) {
				double a = 0;
				for (int i = 0; i < n; i++) {
					int q = s * y + j0 + i;
					q = q < 0 ? 0 : (q >= H ? H - 1 : q);
					a += k[i] * tmp[((size_t)ch * H + q) * w + x];
				}
				out[((size_t)ch * h + y) * w + x] = (float)a;
			}
	free(tmp);
}

static void gauss_line(const float *in, float *out, int n, int stride, const double *k, int r)
{
	for (int i = 0; i < n; i++) {
		double s = 0;
		for (int j = -r; j <= r; j++) {
			int q = i + j;
			q = q < 0 ? 0 : (q >= n ? n - 1 : q);
			s += k[j + r] * in[(size_t)q * stride];
		}
		out[(size_t)i * stride] = (float)s;
	}
}

/* near-Nyquist part of the alias d: demodulate by (-1)^n along one axis (Nyquist -> DC), Gaussian sigma 6 px
 * along that axis only (keeps |f - 0.5| < ~0.06 cycles/px on it, whatever the other axis carries), RMS over
 * the inset rect; returns the larger of x and y, over cm */
static double nyq_rms(const float *d, int w, int h, int x0, int y0, int x1, int y1, int M, double cm, float *t1,
		      float *t2)
{
	double k[37], ks = 0, worst = 0;
	for (int j = -18; j <= 18; j++)
		ks += (k[j + 18] = exp(-j * j / 72.0));
	for (int j = 0; j < 37; j++)
		k[j] /= ks;
	for (int axis = 0; axis < 2; axis++) {
		for (int y = 0; y < h; y++)
			for (int x = 0; x < w; x++) {
				size_t i = (size_t)y * w + x;
				t1[i] = ((axis ? y : x) & 1) ? -d[i] : d[i];
			}
		if (axis == 0)
			for (int y = 0; y < h; y++)
				gauss_line(t1 + (size_t)y * w, t2 + (size_t)y * w, w, 1, k, 18);
		else
			for (int x = 0; x < w; x++)
				gauss_line(t1 + x, t2 + x, h, w, k, 18);
		double s2 = 0;
		long cnt = 0;
		for (int y = y0 + M; y < y1 - M; y++)
			for (int x = x0 + M; x < x1 - M; x++, cnt++)
				s2 += (double)t2[(size_t)y * w + x] * t2[(size_t)y * w + x];
		double r = cnt && cm > 1e-9 ? sqrt(s2 / cnt) / cm : 0;
		worst = r > worst ? r : worst;
	}
	return worst;
}

static double l2s(double v);

/* the canvas value of pixel i, channel ch, linear: from the 8-bit frame, or from cvlin (3 planes) when given */
static double cv_lin(const struct img *cv, const float *cvlin, const double *lut, size_t i, int ch)
{
	return cvlin ? cvlin[(size_t)ch * cv->w * cv->h + i] : lut[cv->px[i * 3 + ch]];
}

/* worst per-channel max|lp(canvas - truth)|/mean, RMS/mean and near-Nyquist RMS/mean inside the rect;
 * *mean = mean light. cvlin = NULL: the canvas is the 8-bit frame cv, and the max allows half its 8-bit step
 * at each pixel. cvlin given (3 linear planes, cv->w x cv->h; cv->px unused): the canvas is a scaled 8-bit
 * frame (moire_scaled), and the max allows allow_steps 8-bit steps at the pixel's value. */
static void alias_metric_ex(const struct img *cv, const float *cvlin, double allow_steps, const float *truth, int x0,
			    int y0, int x1, int y1, double *amax, double *arms, double *anyq, double *adc, double *mean)
{
	int w = cv->w, h = cv->h;
	double lut[256];
	for (int i = 0; i < 256; i++)
		lut[i] = s2l(i / 255.0);
	size_t n = (size_t)w * h;
	float *d = malloc(n * sizeof(float)), *t = malloc(n * sizeof(float)), *t2 = malloc(n * sizeof(float));
	*amax = *arms = *anyq = *adc = 0;
	double msum = 0;
	int M = 32;
	for (int ch = 0; ch < 3; ch++) {
		double cm = 0;
		long cnt = 0;
		for (size_t i = 0; i < n; i++)
			d[i] = (float)(cv_lin(cv, cvlin, lut, i, ch) - truth[(size_t)ch * n + i]);
		for (int y = y0 + M; y < y1 - M; y++)
			for (int x = x0 + M; x < x1 - M; x++, cnt++)
				cm += cv_lin(cv, cvlin, lut, (size_t)y * w + x, ch);
		cm = cnt ? cm / cnt : 0;
		double qn = nyq_rms(d, w, h, x0, y0, x1, y1, M, cm, t, t2);
		*anyq = qn > *anyq ? qn : *anyq;
		/* max beyond half the canvas's own 8-bit step, on the unfiltered alias; and the DC */
		double mxq = 0, dsum = 0;
		long dn = 0;
		for (int y = y0 + M; y < y1 - M; y++)
			for (int x = x0 + M; x < x1 - M; x++) {
				size_t i = (size_t)y * w + x;
				int code = cvlin ? (int)floor(l2s(cvlin[(size_t)ch * n + i]) * 255.0 + 0.5) : cv->px[i * 3 + ch];
				code = code < 0 ? 0 : (code > 255 ? 255 : code);
				double step = lut[code < 255 ? code + 1 : 255] - lut[code > 0 ? code - 1 : 0];
				/* step = the two-step span: half a step = a quarter of it */
				double e = fabs(d[i]) - (cvlin ? 0.5 * allow_steps : 0.25) * step;
				mxq = e > mxq ? e : mxq;
				dsum += d[i];
				dn++;
			}
		double dc = dn ? dsum / dn : 0;
		if (cm > 1e-9) {
			double r = fabs(dc) / cm;
			*adc = r > *adc ? r : *adc;
			double r1 = mxq / cm;
			*amax = r1 > *amax ? r1 : *amax;
		}
		for (size_t i = 0; i < n; i++)
			d[i] -= (float)dc;
		/* the truth has the screen's own response, so any difference is error, at any frequency. A Gaussian
		 * of sigma 0.5 px (gain 0.73 at 0.25 cycles/px, 0.55 at 0.35) only takes the edge off the 8-bit
		 * output's own quantisation (+-0.5 LSB is up to +-1.45% of a mid-grey mean at a bright pixel) */
		{
			double k5[5], k5s = 0;
			for (int j = -2; j <= 2; j++)
				k5s += (k5[j + 2] = exp(-j * j / (2.0 * 0.25)));
			for (int j = 0; j < 5; j++)
				k5[j] /= k5s;
			for (int y = 0; y < h; y++)
				gauss_line(d + (size_t)y * w, t + (size_t)y * w, w, 1, k5, 2);
			for (int x = 0; x < w; x++)
				gauss_line(t + x, d + x, h, w, k5, 2);
		}
		double s2 = 0;
		if (getenv("PH_MOIRE_DEBUG"))
			printf("    ch%d mean %.5f  mean(canvas - truth) %+.3f%%\n", ch, cm, cm > 0 ? dc / cm * 100.0 : 0);
		for (int y = y0 + M; y < y1 - M; y++)
			for (int x = x0 + M; x < x1 - M; x++) {
				double v = d[(size_t)y * w + x];
				s2 += v * v;
			}
		if (getenv("PH_MOIRE_DEBUG") && ch == 1) {
			int bx = 0, by = 0;
			double bv = 0;
			/* PH_MOIRE_DEBUG=<file.pgm>: the green alias (x2000 around mid-grey) of the last config */
			FILE *f = fopen(getenv("PH_MOIRE_DEBUG"), "wb");
			if (f)
				fprintf(f, "P5\n%d %d\n255\n", w, h);
			for (int y = 0; y < h; y++)
				for (int x = 0; x < w; x++) {
					double v = d[(size_t)y * w + x] / (cm > 0 ? cm : 1);
					int in = y >= y0 + M && y < y1 - M && x >= x0 + M && x < x1 - M;
					if (in && fabs(v) > bv) {
						bv = fabs(v);
						bx = x;
						by = y;
					}
					double q = 128 + v * 2000.0;
					if (f)
						fputc(q < 0 ? 0 : (q > 255 ? 255 : (int)q), f);
				}
			if (f)
				fclose(f);
			printf("    ch1 max at %d,%d\n", bx, by);
		}
		if (cm > 1e-9) {
			double r2 = sqrt(s2 / (cnt ? cnt : 1)) / cm;
			*arms = r2 > *arms ? r2 : *arms;
		}
		msum += cm;
	}
	free(d);
	free(t);
	free(t2);
	*mean = msum / 3.0;
}

static void alias_metric(const struct img *cv, const float *truth, int x0, int y0, int x1, int y1, double *amax,
			 double *arms, double *anyq, double *adc, double *mean)
{
	alias_metric_ex(cv, NULL, 0.0, truth, x0, y0, x1, y1, amax, arms, anyq, adc, mean);
}

static double rect_mean(const struct img *im, int x0, int y0, int x1, int y1)
{
	double s = 0;
	long n = 0;
	for (int y = y0; y < y1; y++)
		for (int x = x0; x < x1; x++)
			for (int ch = 0; ch < 3; ch++) {
				s += im->px[((size_t)y * im->w + x) * 3 + ch];
				n++;
			}
	return n ? s / (255.0 * n) : 0;
}

static void sibling_path(const struct ph_ctx *c, const char *file, char *out, size_t n)
{
	snprintf(out, n, "%s/%s", c->out_dir, file);
}

/* a flat PPM of w x h at level v in out_dir */
static int make_flat(const struct ph_ctx *c, int w, int h, int v, char *path, size_t n)
{
	char name[64];
	snprintf(name, sizeof(name), "flat%02x_%dx%d_src.ppm", v, w, h);
	sibling_path(c, name, path, n);
	uint8_t *b = malloc((size_t)w * h * 3);
	memset(b, v, (size_t)w * h * 3);
	int ok = write_ppm_rgb(path, w, h, b);
	free(b);
	return ok;
}

/* set by the bright case: the flat level of the moire source (PH_MOIRE_LEVEL overrides) */
static int g_level = 0x80;

static int make_grey(const struct ph_ctx *c, int w, int h, char *path, size_t n)
{
	const char *lv = getenv("PH_MOIRE_LEVEL");
	return make_flat(c, w, h, lv ? (int)strtol(lv, NULL, 0) : g_level, path, n);
}

static const char *mask_name[] = {"grille", "slot", "shadow", "none"};

/* the ruling's moire settings: mask beat only */
static void moire_settings(struct ph_ctx *c)
{
	apply_preset(c, NULL);
	ph_set_setting(c, "curvature", "0.0");
	ph_set_setting(c, "vignette", "0.0");
	ph_set_setting(c, "overscan", "0.0");
	ph_set_setting(c, "hum", "0.0");
	ph_set_setting(c, "purity", "0.0");
	ph_set_setting(c, "halation", "0.0");
	ph_set_setting(c, "diffusion", "0.0");
	ph_set_setting(c, "corner_radius", "0.0");
	ph_set_setting(c, "input", "0");
	ph_set_setting(c, "tape", "false");
	/* no frame state, flat beams: interlaced (each field's spot covers two raster lines, so the beam is flat at
	 * every output size, also in the 4x truth) at PH_FPS=30, where the field mix is 0 both for the canvas
	 * frame and for the slow truth render, and persistence 0. Progressive scanlines are resolved in the truth,
	 * and their products with the mask are measured separately by moire_240p. */
	ph_set_setting(c, "scan", "0");
	ph_set_setting(c, "persistence", "0.0");
	/* mask beat only: the grille's two damper wires are a separate fixed feature (PH_MOIRE_DAMPER=1 keeps them) */
	if (!getenv("PH_MOIRE_DAMPER"))
		ph_set_setting(c, "damper_wires", "false");
}

/* every shipped density is in the list: 350 (Trinitron), 360 (the default, pc_monitor), 400 (PVM) */
#define NTVL 10
#define ALL_TVLS ((1u << NTVL) - 1u)
static const int moire_tvls[NTVL] = {250, 330, 350, 360, 400, 450, 600, 700, 800, 900};

/* set by cases that sweep some configs: bit m = mask m, bit t = moire_tvls[t] */
static unsigned g_masks = 0xF, g_tvls = ALL_TVLS;
/* > 0: both renders run this many frames on the pinned clock (dt = g_clock_dt), so frame state (persistence,
 * interlace field parity and mix) is identical in the canvas frame and in the slow truth render */
static int g_clock_frames = 0;
static double g_clock_dt = 1.0 / 60.0;
/* The truth render uses the filter's truth hook: the highlight compensation (how far the comb and the mask
 * are flattened under white) is evaluated for the canvas's pixel size, as the canvas itself does, and the
 * light is scaled by a gain so the resolved pattern's peaks fit the 8-bit readback (undone here). The gain is
 * 1 unless the truth frame reaches white anywhere (then 0.5, then 0.25): at 1 the truth and the canvas round
 * the same values the same way, which matters where the picture is nearly flat.
 * PH_TRUTH_GAIN fixes the gain; 0 = no hook (a plain render, as before round 4). */
static double truth_gain_fixed(void)
{
	const char *e = getenv("PH_TRUTH_GAIN");
	return e ? atof(e) : -1.0;
}

static int has_white(const uint8_t *px, int w, int h)
{
	size_t n = (size_t)w * h;
	for (size_t i = 0; i < n; i++)
		if (px[i * 4] == 255 || px[i * 4 + 1] == 255 || px[i * 4 + 2] == 255)
			return 1;
	return 0;
}

static unsigned tvl_bit(int tvl)
{
	for (int t = 0; t < NTVL; t++)
		if (moire_tvls[t] == tvl)
			return 1u << t;
	return 0;
}

static int moire_pick(int q, int m, int t)
{
	const char *e;
	if (!(g_masks & (1u << m)) || !(g_tvls & (1u << t)))
		return 0;
	if ((e = getenv("PH_MOIRE_TVL")) && atoi(e) != moire_tvls[t])
		return 0;
	/* no mask: the TVL means nothing, so only the first selected TVL is drawn */
	if (m == 3 && !getenv("PH_MOIRE_TVL") && (g_tvls & ((1u << t) - 1u)))
		return 0;
	if ((e = getenv("PH_MOIRE_MASK")) && atoi(e) != m)
		return 0;
	if ((e = getenv("PH_MOIRE_Q")) && atoi(e) != q)
		return 0;
	return 1;
}

static void moire_apply(struct ph_ctx *c, int q, int m, int t)
{
	char v[32];
	ph_set_setting(c, "quality", q ? "1" : "0");
	snprintf(v, sizeof(v), "%d", m);
	ph_set_setting(c, "mask", v);
	snprintf(v, sizeof(v), "%d.0", moire_tvls[t]);
	ph_set_setting(c, "mask_tvl", v);
}

/* The truth frame at s x the canvas through the filter's truth hook (highlight compensation evaluated for pixels
 * ref x coarser than the big frame's). The gain steps 1, 0.5, 0.25 until the frame has no white (PH_TRUTH_GAIN
 * fixes it; 0 = no hook). *tg = the gain used; the frame is valid until the next render. */
static const uint8_t *truth_grab(struct ph_ctx *c, double ref, double *tg, int *bw, int *bh)
{
	static const double gains[3] = {1.0, 0.5, 0.25};
	double fixed = truth_gain_fixed();
	const uint8_t *big = NULL;
	*tg = 1.0;
	for (int gi = 0; gi < 3; gi++) {
		*tg = fixed > 0.0 ? fixed : gains[gi];
		if (fixed != 0.0)
			test_truth(c, ref, *tg);
		if (g_clock_frames)
			clock_run(c, g_clock_dt, g_clock_frames);
		big = ph_grab(c, bw, bh);
		clock_free(c);
		if (!big || fixed >= 0.0 || !has_white(big, *bw, *bh))
			break;
		if (gi == 2) /* still white at the lowest gain: the truth is clipped and the comparison is off */
			printf("WARNING: the truth frame still reaches white at gain %.2f; its peaks are clipped\n", *tg);
	}
	if (fixed == 0.0)
		*tg = 1.0;
	test_truth(c, 0.0, 0.0);
	return big;
}

/* Full and Light x every mask x TVL at canvas W x H against the truth at s x. Pass 1 renders every canvas
 * frame (kept as PPMs), pass 2 switches the canvas to s x and compares; the canvas PPM of grille 600 is kept,
 * the rest are removed. A = picture aspect. Returns failures. */
static int moire_canvas(struct ph_ctx *c, const char *tag, double A, int W, int H, int s, double *wmax, double *wrms,
			double *mean_out)
{
	const char *qn[2] = {"full", "light"};
	int fails = 0;
	if (!set_canvas(c, W, H))
		return 1;
	for (int q = 0; q < 2; q++)
		for (int m = 0; m < 4; m++)
			for (int t = 0; t < NTVL; t++) {
				if (!moire_pick(q, m, t))
					continue;
				char name[160];
				snprintf(name, sizeof(name), "%s_%s_%s_%d_%dx%d", tag, qn[q], mask_name[m], moire_tvls[t], W, H);
				moire_apply(c, q, m, t);
				struct img im;
				ph_render(c, 6);
				if (g_clock_frames)
					clock_run(c, g_clock_dt, g_clock_frames);
				int got = shot(c, name, 0, &im);
				clock_free(c);
				if (!got) {
					printf("FAIL %s: no frame\n", name);
					fails++;
					continue;
				}
				free(im.px);
			}
	if (!set_canvas(c, W * s, H * s))
		return fails + 1;
	for (int q = 0; q < 2; q++)
		for (int m = 0; m < 4; m++)
			for (int t = 0; t < NTVL; t++) {
				if (!moire_pick(q, m, t))
					continue;
				char name[160], path[1300];
				snprintf(name, sizeof(name), "%s_%s_%s_%d_%dx%d", tag, qn[q], mask_name[m], moire_tvls[t], W, H);
				snprintf(path, sizeof(path), "%s/%s.ppm", c->out_dir, name);
				moire_apply(c, q, m, t);
				ph_render(c, 4);
				double tg = 1.0;
				int bw = 0, bh = 0;
				const uint8_t *big = truth_grab(c, (double)s, &tg, &bw, &bh);
				struct img im;
				if (!big || !read_ppm(path, &im)) {
					printf("FAIL %s: no frame\n", name);
					fails++;
					continue;
				}
				if (bw != im.w * s || bh != im.h * s) {
					printf("FAIL %s: truth %dx%d is not %dx canvas %dx%d\n", name, bw, bh, s, im.w, im.h);
					fails++;
					free(im.px);
					continue;
				}
				float *truth = malloc((size_t)3 * im.w * im.h * sizeof(float));
				truth_down(big, bw, bh, s, im.w, im.h, 1.0 / tg, truth);
				int x0, y0, x1, y1;
				tube_rect(im.w, im.h, A, &x0, &y0, &x1, &y1);
				double amax, arms, anyq, adc, mean;
				alias_metric(&im, truth, x0, y0, x1, y1, &amax, &arms, &anyq, &adc, &mean);
				int ok = amax < 0.015 && arms < 0.005 && anyq < 0.005 && adc < 0.01;
				printf("  %-34s pitch %.2f px  truth %dx @%.2g  mean %.4f  alias max %.3f%% rms %.3f%%  nyquist rms %.3f%%  dc %.3f%%  %s\n",
				       name, (y1 - y0) / (double)moire_tvls[t], s, tg, mean, amax * 100.0, arms * 100.0, anyq * 100.0,
				       adc * 100.0, ok ? "ok" : "FAIL");
				fails += !ok;
				*wmax = amax > *wmax ? amax : *wmax;
				*wrms = arms > *wrms ? arms : *wrms;
				*wrms = anyq > *wrms ? anyq : *wrms;
				*mean_out = mean;
				free(truth);
				free(im.px);
				if (!(m == 0 && moire_tvls[t] == 600) && !getenv("PH_MOIRE_KEEP"))
					remove(path);
			}
	return fails;
}

/* ---- cases ------------------------------------------------------------------------------------------ */

/* Review Focus 5: grey, Full and Light x every mask x TVL {250,330,350,360,400,450,600,700,800,900} x canvas {1280x720,
 * 1920x1080, 3840x2160 if PH_BIG}: no alias against the ground truth (see alias_metric). PH_MOIRE_CANVAS=WxH,
 * PH_MOIRE_TVL, PH_MOIRE_MASK, PH_MOIRE_Q narrow the sweep; PH_MOIRE_KEEP keeps every canvas PPM. */
static int moire_main(struct ph_ctx *c, const char *tag, const char *scan)
{
	if (c->fps != 30) {
		printf("FAIL %s: canvas runs at %d fps; run with PH_FPS=30 (no field mix in either render)\n", tag, c->fps);
		ph_report(c, tag, 0, 0, 0, 0, 0, 0);
		return 1;
	}
	char grey[1024];
	make_grey(c, 1280, 720, grey, sizeof(grey));
	ph_set_media(c, grey);
	moire_settings(c);
	ph_set_setting(c, "scan", scan);
	ph_set_setting(c, "aspect", "2"); /* 16:9 picture = the 16:9 source, so the picture is all grey */
	int sizes[3][3] = {{1280, 720, 4}, {1920, 1080, 4}, {3840, 2160, 2}};
	int n = getenv("PH_BIG") ? 3 : 2, fails = 0;
	const char *only = getenv("PH_MOIRE_CANVAS"); /* e.g. 1920x1080 */
	double wmax = 0, wrms = 0, mean = 0;
	for (int i = 0; i < 3; i++) {
		char nm[32];
		snprintf(nm, sizeof(nm), "%dx%d", sizes[i][0], sizes[i][1]);
		if (only ? strcmp(only, nm) != 0 : i >= n)
			continue;
		fails += moire_canvas(c, tag, 16.0 / 9.0, sizes[i][0], sizes[i][1], sizes[i][2], &wmax, &wrms, &mean);
	}
	printf("%s: worst alias max %.3f%% (limit 1.5%%), worst rms incl. near-Nyquist %.3f%% (limit 0.5%%)\n", tag,
	       wmax * 100.0, wrms * 100.0);
	ph_report(c, tag, !fails && !c->effect_failed, s2l(0x80 / 255.0), mean, 0, wmax * 100.0, wrms * 100.0);
	return fails || c->effect_failed;
}

/* Partial lock (PH_FPS=30): interlaced with beam_min 0.4, where the mask's vertical lock is half way
 * (vlock ~0.44: the mask's vertical period sits between free and line-locked, so its products with the
 * scanlines are real beats, not line harmonics). Slot and shadow, every TVL, Full and Light, 1080p. */
static int moire_plock(struct ph_ctx *c)
{
	if (c->fps != 30) {
		printf("FAIL moire_plock: canvas runs at %d fps; run with PH_FPS=30\n", c->fps);
		ph_report(c, "moire_plock", 0, 0, 0, 0, 0, 0);
		return 1;
	}
	char grey[1024];
	make_grey(c, 1280, 720, grey, sizeof(grey));
	ph_set_media(c, grey);
	moire_settings(c);
	ph_set_setting(c, "aspect", "2");
	ph_set_setting(c, "beam_min", "0.4");
	g_masks = (1u << 1) | (1u << 2);
	double wmax = 0, wrms = 0, mean = 0;
	int fails = moire_canvas(c, "moireplock", 16.0 / 9.0, 1920, 1080, 4, &wmax, &wrms, &mean);
	g_masks = 0xF;
	printf("moire_plock: worst alias max %.3f%% (limit 1.5%%), worst rms incl. near-Nyquist %.3f%% (limit 0.5%%)\n",
	       wmax * 100.0, wrms * 100.0);
	ph_report(c, "moire_plock", !fails && !c->effect_failed, s2l(0x80 / 255.0), mean, 0, wmax * 100.0, wrms * 100.0);
	return fails || c->effect_failed;
}

static int case_moire_plock(struct ph_ctx *c)
{
	return moire_plock(c);
}

static int case_moire(struct ph_ctx *c)
{
	int fails = moire_main(c, "moire", "0");
	const char *only = getenv("PH_MOIRE_CANVAS");
	if (c->fps == 30 && (!only || !strcmp(only, "1920x1080")))
		fails += moire_plock(c);
	return fails;
}

/* Bright content (PH_FPS=30): a near-white field (0xF0) through the grey sweeps' worst mask configs (grille,
 * slot and shadow at 250, 330 and 360 TVL, plus no mask; 720p and 1080p; Full and Light), interlaced and then
 * 240p. Here the highlight roll-off is at work: the mask and the scanlines are flattened and the light is scaled so the pattern's peaks
 * stay under white. Nothing in it is a per-pixel curve, so no new harmonics may appear: same gates as the grey
 * sweep. The truth render evaluates the compensation at the canvas's pixel size and is scaled to fit 8 bits
 * (the filter's truth hook; the gain steps down from 1 until the truth frame is below white). */
static int case_moire_bright(struct ph_ctx *c)
{
	if (c->fps != 30) {
		printf("FAIL moire_bright: canvas runs at %d fps; run with PH_FPS=30\n", c->fps);
		ph_report(c, "moire_bright", 0, 0, 0, 0, 0, 0);
		return 1;
	}
	char grey[1024];
	g_level = 0xF0;
	make_grey(c, 1280, 720, grey, sizeof(grey));
	ph_set_media(c, grey);
	g_tvls = tvl_bit(250) | tvl_bit(330) | tvl_bit(360);
	g_masks = 0xF; /* no mask too: the highlight roll-off then acts on the scanline comb alone */
	double wmax = 0, wrms = 0, mean = 0;
	int fails = 0;
	static const int cv[2][2] = {{1280, 720}, {1920, 1080}};
	for (int k = 0; k < 2; k++)
		for (int scan = 0; scan < 2; scan++) {
			moire_settings(c);
			ph_set_setting(c, "aspect", "2");
			ph_set_setting(c, "scan", scan ? "1" : "0");
			fails += moire_canvas(c, scan ? "bright240" : "bright", 16.0 / 9.0, cv[k][0], cv[k][1], 4, &wmax,
					      &wrms, &mean);
		}
	g_tvls = ALL_TVLS;
	g_masks = 0xF;
	g_level = 0x80;
	printf("moire_bright: worst alias max %.3f%% (limit 1.5%%), worst rms incl. near-Nyquist %.3f%% (limit 0.5%%)\n",
	       wmax * 100.0, wrms * 100.0);
	ph_report(c, "moire_bright", !fails && !c->effect_failed, s2l(0xF0 / 255.0), mean, 0, wmax * 100.0,
		  wrms * 100.0);
	return fails || c->effect_failed;
}

/* Resolved scanlines (PH_FPS=30): the same sweep on 240p progressive (deep line gaps: the beam's line
 * structure multiplies with every mask harmonic that has a vertical component), then the pc_monitor case:
 * 480p progressive (VGA), shadow 360 TVL at strength 0.65 as the preset ships, on 1080p (4x truth) and 4K (2x). */
static int case_moire_240p(struct ph_ctx *c)
{
	int fails = moire_main(c, "moire240", "1");
	if (c->fps != 30)
		return 1;
	moire_settings(c);
	ph_set_setting(c, "aspect", "2");
	ph_set_setting(c, "standard", "2");
	ph_set_setting(c, "scan", "1");
	ph_set_setting(c, "mask_strength", "0.65");
	g_masks = 1u << 2;
	g_tvls = tvl_bit(360);
	double wmax = 0, wrms = 0, mean = 0;
	int f2 = moire_canvas(c, "pcmon480p", 16.0 / 9.0, 1920, 1080, 4, &wmax, &wrms, &mean);
	f2 += moire_canvas(c, "pcmon480p", 16.0 / 9.0, 3840, 2160, 2, &wmax, &wrms, &mean);
	g_masks = 0xF;
	g_tvls = ALL_TVLS;
	printf("pcmon480p: worst alias max %.3f%% (limit 1.5%%), worst rms incl. near-Nyquist %.3f%% (limit 0.5%%)\n",
	       wmax * 100.0, wrms * 100.0);
	ph_report(c, "pcmon480p", !f2 && !c->effect_failed, s2l(0x80 / 255.0), mean, 0, wmax * 100.0, wrms * 100.0);
	return fails || f2 || c->effect_failed;
}

/* The default path at the canvas rate (60 fps, interlaced, persistence on): slot 360 TVL (the default) on 1080p. Both
 * renders run 12 frames on the pinned clock (dt = 1/60 s), so the canvas frame and the slow truth render hold
 * the same persistence history and the same field parity and mix: the interlace twitter is identical in both
 * and the full gates apply. Full and Light are captured on the same parity. */
static int case_moire_60i(struct ph_ctx *c)
{
	if (c->fps < 50) {
		printf("FAIL moire_60i: canvas runs at %d fps; run at 60 (the default)\n", c->fps);
		ph_report(c, "moire_60i", 0, 0, 0, 0, 0, 0);
		return 1;
	}
	char grey[1024];
	make_grey(c, 1280, 720, grey, sizeof(grey));
	ph_set_media(c, grey);
	moire_settings(c);
	ph_set_setting(c, "aspect", "2");
	ph_set_setting(c, "scan", "0");
	ph_set_setting(c, "persistence", "0.5");
	g_masks = getenv("PH_MOIRE_MASK") ? 0xF : 1u << 1; /* PH_MOIRE_MASK / PH_MOIRE_TVL pick another config */
	g_tvls = getenv("PH_MOIRE_TVL") ? ALL_TVLS : tvl_bit(360);
	g_clock_frames = 12;
	g_clock_dt = 1.0 / 60.0;
	double wmax = 0, wrms = 0, mean = 0;
	int fails = moire_canvas(c, "moire60i", 16.0 / 9.0, 1920, 1080, 4, &wmax, &wrms, &mean);
	g_masks = 0xF;
	g_tvls = ALL_TVLS;
	g_clock_frames = 0;
	printf("moire_60i: worst alias max %.3f%% (limit 1.5%%), worst rms incl. near-Nyquist %.3f%% (limit 0.5%%)\n",
	       wmax * 100.0, wrms * 100.0);
	ph_report(c, "moire_60i", !fails && !c->effect_failed, s2l(0x80 / 255.0), mean, 0, wmax * 100.0, wrms * 100.0);
	return fails || c->effect_failed;
}

/* thin_beam_4k: the thinnest beam (beam_min = beam_max = 0) on 240p at a 3840x2160 canvas, where the scanline
 * comb's harmonics come close to 2 (a fine output resolves the narrow lines) and the comb's non-negativity cap
 * once took the square root of a negative number. Full and Light: the picture-rect mean stays within 15% of the
 * grey source's (the filtered comb has mean 1; a broken cap reshapes it, Light came out 1.24x). */
static int case_thin_beam_4k(struct ph_ctx *c)
{
	int fails = 0;
	if (!set_canvas(c, 3840, 2160))
		return 1;
	char grey[1024];
	make_grey(c, 1280, 720, grey, sizeof(grey));
	ph_set_media(c, grey);
	moire_settings(c);
	ph_set_setting(c, "aspect", "2");
	ph_set_setting(c, "scan", "1");
	ph_set_setting(c, "beam_min", "0.0");
	ph_set_setting(c, "beam_max", "0.0");
	double in = s2l(0x80 / 255.0);
	for (int q = 0; q < 2; q++) {
		ph_set_setting(c, "quality", q ? "1" : "0");
		ph_render(c, 8);
		int w = 0, h = 0;
		const uint8_t *px = ph_grab(c, &w, &h);
		double m = 0;
		long n = 0;
		int x0, y0, x1, y1;
		if (px) {
			tube_rect(w, h, 16.0 / 9.0, &x0, &y0, &x1, &y1);
			for (int y = y0 + 32; y < y1 - 32; y++)
				for (int x = x0 + 32; x < x1 - 32; x++, n++)
					for (int ch = 0; ch < 3; ch++)
						m += s2l(px[((size_t)y * w + x) * 4 + ch] / 255.0);
		}
		m = n ? m / (3.0 * n) : 0;
		int ok = px && m >= 0.85 * in && m <= 1.15 * in;
		printf("thin_beam_4k %s: %dx%d, picture mean %.4f linear = %.3f x the source%s\n", q ? "light" : "full", w, h, m,
		       m / in, ok ? "" : "  FAIL");
		fails += !ok;
	}
	set_canvas(c, 1920, 1080);
	ph_report(c, "thin_beam_4k", !fails && !c->effect_failed, in, 0, 0, 0, 0);
	return fails || c->effect_failed;
}

static double l2s(double v)
{
	if (v <= 0.0)
		return 0.0;
	return v <= 0.0031308 ? v * 12.92 : 1.055 * pow(v, 1.0 / 2.4) - 0.055;
}

/* the same scaler on linear planes (3 x W x H): in the display-encoded domain, as OBS filters its 8-bit canvas,
 * back to linear; no rounding (the truth) */
static void bilinear_down_lin(const float *src, int W, int H, float *dst, int w, int h)
{
	float *enc = malloc((size_t)3 * W * H * sizeof(float));
	for (size_t i = 0, n = (size_t)3 * W * H; i < n; i++)
		enc[i] = (float)l2s(src[i]);
	double sx = (double)W / w, sy = (double)H / h;
	for (int ch = 0; ch < 3; ch++) {
		const float *p = enc + (size_t)ch * W * H;
		for (int y = 0; y < h; y++) {
			double fy = (y + 0.5) * sy - 0.5;
			int y0 = (int)floor(fy);
			double ty = fy - y0;
			int ya = y0 < 0 ? 0 : (y0 >= H ? H - 1 : y0), yb = y0 + 1 >= H ? H - 1 : (y0 + 1 < 0 ? 0 : y0 + 1);
			for (int x = 0; x < w; x++) {
				double fx = (x + 0.5) * sx - 0.5;
				int x0 = (int)floor(fx);
				double tx = fx - x0;
				int xa = x0 < 0 ? 0 : (x0 >= W ? W - 1 : x0), xb = x0 + 1 >= W ? W - 1 : (x0 + 1 < 0 ? 0 : x0 + 1);
				double a = p[(size_t)ya * W + xa] * (1 - tx) + p[(size_t)ya * W + xb] * tx;
				double b = p[(size_t)yb * W + xa] * (1 - tx) + p[(size_t)yb * W + xb] * tx;
				dst[((size_t)ch * h + y) * w + x] = (float)s2l(a * (1 - ty) + b * ty);
			}
		}
	}
	free(enc);
}

/* moire_scaled (PH_FPS=30): a 1920x1080 canvas whose OBS output is scaled to 1280x720. The filter folds that
 * downscale into its frequency response, so the mask fades as the 720p output requires (the default 360 TVL slot
 * is 3 canvas px but 2 output px). The harness cannot read OBS's own scaled output at full precision (it leaves
 * as NV12 for the encoder), so the scaler is emulated: the filter's 1080p frame (8-bit, as it leaves the filter)
 * is bilinear-downscaled to 720p in the display-encoded domain, as OBS filters its 8-bit canvas, and kept in float
 * (OBS's final 8-bit rounding is left out so that the only rounding in play is the frame's own). The truth is the
 * 4x-of-1080p frame through the screen's intended response at 720p pixel size (H(1.5 f): truth_kernel with
 * g_fold), its highlight compensation evaluated for 720p pixels (truth hook at 6x), rounded to 8 bits at 1080p as
 * the frame is, then through the same scaler. What remains is the frame's departure from the folded response as
 * it lands on the 720p output: mask energy above 720p's band folds into beats there. Every mask x TVL, Full and
 * Light; the moire gates, the max allowing one 8-bit step (a frame a fraction of a step from the truth across a
 * rounding boundary differs from it by one code). The 1080p frame against the unrounded folded truth is reported
 * too, before the scaler. */
static int case_moire_scaled(struct ph_ctx *c)
{
	if (c->fps != 30) {
		printf("FAIL moire_scaled: canvas runs at %d fps; run with PH_FPS=30\n", c->fps);
		ph_report(c, "moire_scaled", 0, 0, 0, 0, 0, 0);
		return 1;
	}
	const char *qn[2] = {"full", "light"};
	const int W = 1920, H = 1080, OW = 1280, OH = 720, s = 4;
	const double fold = (double)H / OH;
	char grey[1024];
	make_grey(c, 1280, 720, grey, sizeof(grey));
	ph_set_media(c, grey);
	moire_settings(c);
	ph_set_setting(c, "aspect", "2");
	int fails = 0;
	double wmax = 0, wrms = 0, mean_out = 0;
	if (!set_canvas_out(c, W, H, OW, OH))
		return 1;
	for (int q = 0; q < 2; q++)
		for (int m = 0; m < 4; m++)
			for (int t = 0; t < NTVL; t++) {
				if (!moire_pick(q, m, t))
					continue;
				char name[160], path[1300];
				snprintf(name, sizeof(name), "scaled_%s_%s_%d_%dx%d_to_%dx%d", qn[q], mask_name[m], moire_tvls[t], W,
					 H, OW, OH);
				snprintf(path, sizeof(path), "%s/%s.ppm", c->out_dir, name);
				moire_apply(c, q, m, t);
				ph_render(c, 6);
				struct ph_stats st;
				if (!ph_snapshot(c, name, &st) || st.w != W || st.h != H) {
					printf("FAIL %s: no %dx%d frame\n", name, W, H);
					fails++;
				}
			}
	if (!set_canvas(c, W * s, H * s))
		return fails + 1;
	for (int q = 0; q < 2; q++)
		for (int m = 0; m < 4; m++)
			for (int t = 0; t < NTVL; t++) {
				if (!moire_pick(q, m, t))
					continue;
				char name[160], path[1300];
				snprintf(name, sizeof(name), "scaled_%s_%s_%d_%dx%d_to_%dx%d", qn[q], mask_name[m], moire_tvls[t], W,
					 H, OW, OH);
				snprintf(path, sizeof(path), "%s/%s.ppm", c->out_dir, name);
				moire_apply(c, q, m, t);
				ph_render(c, 4);
				double tg = 1.0;
				int bw = 0, bh = 0;
				const uint8_t *big = truth_grab(c, s * fold, &tg, &bw, &bh);
				struct img cv; /* the 1080p canvas frame, 8-bit as the filter outputs it */
				if (!big || !read_ppm(path, &cv)) {
					printf("FAIL %s: no frame\n", name);
					fails++;
					continue;
				}
				if (bw != W * s || bh != H * s || cv.w != W || cv.h != H) {
					printf("FAIL %s: truth %dx%d / canvas %dx%d do not match %dx of %dx%d\n", name, bw, bh, cv.w, cv.h,
					       s, W, H);
					fails++;
					free(cv.px);
					continue;
				}
				float *t1080 = malloc((size_t)3 * W * H * sizeof(float));
				float *c1080 = malloc((size_t)3 * W * H * sizeof(float));
				float *truth = malloc((size_t)3 * OW * OH * sizeof(float));
				float *cout = malloc((size_t)3 * OW * OH * sizeof(float));
				g_fold = fold;
				truth_down(big, bw, bh, s, W, H, 1.0 / tg, t1080);
				g_fold = 1.0;
				int a0, b0, a1, b1;
				tube_rect(W, H, 16.0 / 9.0, &a0, &b0, &a1, &b1);
				double m1, r1, n1, d1, mn1;
				alias_metric(&cv, t1080, a0, b0, a1, b1, &m1, &r1, &n1, &d1, &mn1);
				printf("  %-44s before the scaler, canvas %dx%d vs folded truth: alias max %.3f%% rms %.3f%% nyquist rms %.3f%% dc %.3f%%\n",
				       name, W, H, m1 * 100.0, r1 * 100.0, n1 * 100.0, d1 * 100.0);
				/* the truth leaves the filter as the frame does, 8-bit at 1080p, so wherever the frame matches it the
				 * two round to the same codes and that rounding cancels (otherwise the frame's rounding of the faded
				 * mask residue, period 3 or 6 canvas px, lands exactly on the 720p Nyquist through the 1.5x scaler
				 * and reads as alias no response could remove). Where the frame is a fraction of a step from the
				 * truth across a rounding boundary they differ by one code: the gate allows one 8-bit step. */
				for (size_t i = 0, n = (size_t)3 * W * H; i < n; i++) {
					t1080[i] = (float)s2l(floor(l2s(t1080[i]) * 255.0 + 0.5) / 255.0);
					size_t px = i % ((size_t)W * H);
					int ch = (int)(i / ((size_t)W * H));
					c1080[i] = (float)s2l(cv.px[px * 3 + ch] / 255.0);
				}
				bilinear_down_lin(t1080, W, H, truth, OW, OH);
				bilinear_down_lin(c1080, W, H, cout, OW, OH);
				struct img o = {OW, OH, NULL};
				int x0, y0, x1, y1;
				tube_rect(OW, OH, 16.0 / 9.0, &x0, &y0, &x1, &y1);
				double amax, arms, anyq, adc, mean;
				alias_metric_ex(&o, cout, 1.0, truth, x0, y0, x1, y1, &amax, &arms, &anyq, &adc, &mean);
				int ok = amax < 0.015 && arms < 0.005 && anyq < 0.005 && adc < 0.01;
				printf("  %-44s pitch %.2f out px  truth %dx @%.2g  mean %.4f  alias max %.3f%% rms %.3f%%  nyquist rms %.3f%%  dc %.3f%%  %s\n",
				       name, (y1 - y0) / (double)moire_tvls[t], s, tg, mean, amax * 100.0, arms * 100.0, anyq * 100.0,
				       adc * 100.0, ok ? "ok" : "FAIL");
				fails += !ok;
				wmax = amax > wmax ? amax : wmax;
				wrms = arms > wrms ? arms : wrms;
				wrms = anyq > wrms ? anyq : wrms;
				mean_out = mean;
				free(t1080);
				free(c1080);
				free(truth);
				free(cout);
				free(cv.px);
				if (!(m == 1 && moire_tvls[t] == 360) && !getenv("PH_MOIRE_KEEP"))
					remove(path);
			}
	set_canvas(c, W, H);
	printf("moire_scaled: worst alias max %.3f%% (limit 1.5%%), worst rms incl. near-Nyquist %.3f%% (limit 0.5%%)\n",
	       wmax * 100.0, wrms * 100.0);
	ph_report(c, "moire_scaled", !fails && !c->effect_failed, s2l(0x80 / 255.0), mean_out, 0, wmax * 100.0,
		  wrms * 100.0);
	return fails || c->effect_failed;
}

/* Review Focus 5: a 320x240 source on a 1920x1080 canvas with Render size = Canvas comes out 1440x1080 and
 * passes the moire sweep. */
static int case_tiny_canvas(struct ph_ctx *c)
{
	int fails = 0;
	if (c->fps != 30) {
		printf("FAIL tiny_canvas: canvas runs at %d fps; run with PH_FPS=30 (no field mix in either render)\n",
		       c->fps);
		ph_report(c, "tiny_canvas", 0, 0, 0, 0, 0, 0);
		return 1;
	}
	if (!set_canvas(c, 1920, 1080))
		return 1;
	char grey[1024];
	make_grey(c, 320, 240, grey, sizeof(grey));
	ph_set_media(c, grey);
	moire_settings(c);
	ph_set_setting(c, "render_size", "0");
	ph_render(c, 4);
	uint32_t w = obs_source_get_width(c->clip), h = obs_source_get_height(c->clip);
	printf("tiny_canvas: 320x240 on 1920x1080 -> %ux%u\n", w, h);
	if (w != 1440 || h != 1080) {
		printf("FAIL tiny_canvas: expected 1440x1080\n");
		fails++;
	}
	double wmax = 0, wrms = 0, mean = 0;
	fails += moire_canvas(c, "tiny", 4.0 / 3.0, 1920, 1080, 4, &wmax, &wrms, &mean);
	printf("tiny_canvas: worst alias max %.3f%% (limit 1.5%%), worst rms incl. near-Nyquist %.3f%% (limit 0.5%%)\n",
	       wmax * 100.0, wrms * 100.0);
	ph_report(c, "tiny_canvas", !fails && !c->effect_failed, s2l(0x80 / 255.0), mean, 0, wmax * 100.0,
		  wrms * 100.0);
	return fails || c->effect_failed;
}

/* "never darkens": every non-bent preset on the photo keeps mean_out/mean_in in [0.80, 1.25]. Measured over
 * the middle 80% of the picture against the middle 80% of the source; the picture is set to 16:9 to match
 * the 16:9 source so no letterbox enters either mean. */
static int case_brightness_kept(struct ph_ctx *c)
{
	int fails = 0;
	struct img in;
	ph_filter_enable(c, 0);
	int got = shot(c, "brightness_in", 2, &in);
	ph_filter_enable(c, 1);
	if (!got) {
		printf("FAIL brightness_kept: no input frame\n");
		return 1;
	}
	double mi = rect_mean(&in, in.w / 10, in.h / 10, in.w - in.w / 10, in.h - in.h / 10);
	free(in.px);
	double lo = 1e9, hi = 0;
	for (size_t i = 0; i < ph_preset_count; i++) {
		const struct ph_preset *pr = &ph_presets[i];
		if (!strcmp(pr->id, "bent_tv"))
			continue;
		apply_preset(c, pr);
		ph_set_setting(c, "aspect", "2");
		char name[128];
		snprintf(name, sizeof(name), "brightness_%s", pr->id);
		struct img im;
		if (!shot(c, name, 12, &im)) {
			printf("FAIL %s: no frame\n", name);
			fails++;
			continue;
		}
		int x0, y0, x1, y1;
		tube_rect(im.w, im.h, 16.0 / 9.0, &x0, &y0, &x1, &y1);
		int mx = (x1 - x0) / 10, my = (y1 - y0) / 10;
		double mo = rect_mean(&im, x0 + mx, y0 + my, x1 - mx, y1 - my);
		double r = mi > 0 ? mo / mi : 0;
		int ok = r >= 0.80 && r <= 1.25;
		/* diagnostic: the same preset with the screen's glass and mask neutral, to tell a signal-side
		 * change (snow, ghost, knobs) from a screen-side one */
		ph_set_setting(c, "mask", "3");
		ph_set_setting(c, "halation", "0.0");
		ph_set_setting(c, "diffusion", "0.0");
		ph_set_setting(c, "vignette", "0.0");
		ph_set_setting(c, "curvature", "0.0");
		ph_set_setting(c, "overscan", "0.0");
		ph_set_setting(c, "corner_radius", "0.0");
		double rn = 0;
		struct img nim;
		char nname[160];
		snprintf(nname, sizeof(nname), "%s_screen_neutral", name);
		if (shot(c, nname, 12, &nim)) {
			rn = rect_mean(&nim, x0 + mx, y0 + my, x1 - mx, y1 - my) / (mi > 0 ? mi : 1);
			free(nim.px);
		}
		printf("  %-18s mean_in %.4f mean_out %.4f ratio %.3f (screen neutral %.3f, screen alone x%.3f) %s\n",
		       pr->id, mi, mo, r, rn, rn > 0 ? r / rn : 0, ok ? "ok" : "FAIL");
		fails += !ok;
		lo = r < lo ? r : lo;
		hi = r > hi ? r : hi;
		free(im.px);
	}
	printf("brightness_kept: ratio range [%.3f, %.3f] (limit [0.80, 1.25])\n", lo, hi);
	ph_report(c, "brightness_kept", !fails && !c->effect_failed, mi, mi * lo, 0, 0, 0);
	return fails || c->effect_failed;
}

/* Review Focus 3: PH_FPS=30, NTSC interlaced on bars. Over 30 frames the frame-to-frame change of the
 * whole-picture mean and of each 1/8-height band mean stays <= 3% (no comb lock, no 30 Hz flicker). */
static int case_fps30(struct ph_ctx *c)
{
	if (c->fps != 30) {
		printf("FAIL fps30: canvas runs at %d fps; run with PH_FPS=30\n", c->fps);
		ph_report(c, "fps30", 0, 0, 0, 0, 0, 0);
		return 1;
	}
	apply_preset(c, NULL); /* Living room TV: NTSC, interlaced */
	ph_render(c, 10);
	double prev[9] = {0}, worst = 0;
	int fails = 0, have = 0;
	for (int i = 0; i < 30; i++) {
		uint64_t t = os_gettime_ns();
		struct img im;
		struct ph_stats st;
		char path[1200];
		if (!ph_snapshot(c, i == 29 ? "fps30" : "fps30_tmp", &st)) {
			fails++;
			continue;
		}
		snprintf(path, sizeof(path), "%s/%s.ppm", c->out_dir, i == 29 ? "fps30" : "fps30_tmp");
		if (!read_ppm(path, &im)) {
			fails++;
			continue;
		}
		int x0, y0, x1, y1;
		tube_rect(im.w, im.h, 4.0 / 3.0, &x0, &y0, &x1, &y1);
		double m[9];
		m[0] = rect_mean(&im, x0, y0, x1, y1);
		for (int b = 0; b < 8; b++)
			m[b + 1] = rect_mean(&im, x0, y0 + (y1 - y0) * b / 8, x1, y0 + (y1 - y0) * (b + 1) / 8);
		if (have)
			for (int k = 0; k < 9; k++) {
				double d = fabs(m[k] - prev[k]) / (prev[k] > 0.02 ? prev[k] : 0.02);
				if (d > worst)
					worst = d;
			}
		memcpy(prev, m, sizeof(m));
		have = 1;
		free(im.px);
		uint64_t due = t + (uint64_t)(1e9 / c->fps), now = os_gettime_ns();
		if (due > now)
			os_sleep_ms((uint32_t)((due - now) / 1000000));
	}
	int ok = !fails && worst <= 0.03 && !c->effect_failed;
	printf("fps30: worst frame-to-frame change %.3f%% (limit 3%%) at %d fps\n", worst * 100.0, c->fps);
	ph_report(c, "fps30", ok, 0, prev[0], 0, worst * 100.0, 0);
	return !ok;
}

/* A black-to-white ramp, 240p: the dark gap between lines is shallower where the picture is bright (the beam
 * fattens) than where it is dark. Gap depth = 1 - min/max of the row profile (linear light) of a column band. */
static double gap_depth(const struct img *im, int xa, int xb, int y0, int y1)
{
	double mn = 1e9, mx = 0;
	for (int y = y0; y < y1; y++) {
		double s = 0;
		for (int x = xa; x < xb; x++) {
			const uint8_t *p = &im->px[((size_t)y * im->w + x) * 3];
			s += 0.2126 * s2l(p[0] / 255.0) + 0.7152 * s2l(p[1] / 255.0) + 0.0722 * s2l(p[2] / 255.0);
		}
		s /= (xb - xa);
		mn = s < mn ? s : mn;
		mx = s > mx ? s : mx;
	}
	return mx > 0 ? 1.0 - mn / mx : 0;
}

static int case_beam_fattens(struct ph_ctx *c)
{
	set_canvas(c, 1920, 1080);
	int w = 1280, h = 720;
	uint8_t *b = malloc((size_t)w * h * 3);
	for (int y = 0; y < h; y++)
		for (int x = 0; x < w; x++)
			memset(&b[((size_t)y * w + x) * 3], (int)floor(x * 255.0 / (w - 1) + 0.5), 3);
	char path[1024];
	sibling_path(c, "ramp_src.ppm", path, sizeof(path));
	write_ppm_rgb(path, w, h, b);
	free(b);
	ph_set_media(c, path);
	moire_settings(c);
	ph_set_setting(c, "aspect", "2");
	ph_set_setting(c, "scan", "1"); /* 240p progressive: real gaps */
	ph_set_setting(c, "mask", "3");
	struct img im;
	if (!shot(c, "beam_fattens", 8, &im))
		return 1;
	int x0, y0, x1, y1;
	tube_rect(im.w, im.h, 16.0 / 9.0, &x0, &y0, &x1, &y1);
	int tw = x1 - x0, ya = y0 + (y1 - y0) * 3 / 8, yb = y0 + (y1 - y0) * 5 / 8;
	double dark = gap_depth(&im, x0 + tw * 15 / 100, x0 + tw * 25 / 100, ya, yb);
	double mid = gap_depth(&im, x0 + tw * 45 / 100, x0 + tw * 55 / 100, ya, yb);
	double bright = gap_depth(&im, x0 + tw * 85 / 100, x0 + tw * 95 / 100, ya, yb);
	free(im.px);
	int ok = bright < dark && !c->effect_failed;
	printf("beam_fattens: gap depth dark %.3f  mid %.3f  bright %.3f  (bright must be < dark)\n", dark, mid,
	       bright);
	ph_report(c, "beam_fattens", ok, dark, bright, 0, 0, 0);
	return !ok;
}

/* Throughput timing: n back-to-back renders of the filtered source into a canvas-size target, one readback at
 * the end (forces the GPU to finish), filter on minus filter off, per frame. Far steadier than per-frame CPU
 * wall time. The history/halation passes run once per OBS tick (renders within a tick reuse them), so this is
 * mostly the full-resolution final pass plus capture and the signal stage. Run with OBS closed. */
static double loop_ms(struct ph_ctx *c, int n)
{
	uint32_t w = obs_source_get_width(c->clip), h = obs_source_get_height(c->clip);
	if (!w || !h)
		return -1;
	obs_enter_graphics();
	gs_texrender_t *tr = gs_texrender_create(GS_RGBA, GS_ZS_NONE);
	gs_stagesurf_t *ss = gs_stagesurface_create(w, h, GS_RGBA);
	uint64_t t0 = os_gettime_ns();
	for (int i = 0; i < n; i++) {
		gs_texrender_reset(tr);
		if (!gs_texrender_begin(tr, w, h))
			break;
		struct vec4 clear;
		vec4_zero(&clear);
		gs_clear(GS_CLEAR_COLOR, &clear, 0, 0);
		gs_ortho(0, (float)w, 0, (float)h, -100, 100);
		gs_enable_framebuffer_srgb(true);
		bool lin_was = gs_set_linear_srgb(true);
		obs_source_video_render(c->clip);
		gs_set_linear_srgb(lin_was);
		gs_enable_framebuffer_srgb(false);
		gs_texrender_end(tr);
	}
	gs_stage_texture(ss, gs_texrender_get_texture(tr));
	uint8_t *d;
	uint32_t ls;
	if (gs_stagesurface_map(ss, &d, &ls))
		gs_stagesurface_unmap(ss);
	double ms = (double)(os_gettime_ns() - t0) / 1e6 / n;
	gs_stagesurface_destroy(ss);
	gs_texrender_destroy(tr);
	obs_leave_graphics();
	return ms;
}

static int case_screen_ms(struct ph_ctx *c)
{
	const char *qn[2] = {"full", "light"};
	double best[2] = {1e9, 1e9}, base = 1e9;
	ph_render(c, 20);
	for (int rep = 0; rep < 5; rep++) {
		ph_filter_enable(c, 0);
		ph_render(c, 3);
		double b = loop_ms(c, 240);
		base = b < base ? b : base;
		ph_filter_enable(c, 1);
		for (int q = 0; q < 2; q++) {
			ph_set_setting(c, "quality", q ? "1" : "0");
			ph_render(c, 10);
			double m = loop_ms(c, 240);
			best[q] = m < best[q] ? m : best[q];
		}
	}
	for (int q = 0; q < 2; q++)
		printf("screen_ms: %s %.3f ms/frame with the filter, %.3f without -> filter %.3f ms (out %ux%u)\n", qn[q],
		       best[q], base, best[q] - base, obs_source_get_width(c->clip), obs_source_get_height(c->clip));
	ph_report(c, "screen_ms", !c->effect_failed, 0, 0, 0, best[0] - base, best[1] - base);
	return c->effect_failed;
}

/* Flat fields stay flat: interlaced, the widest beam (beam_min = beam_max = 1, sigma ~1.13 lines with the
 * near-Nyquist widening at 1080p), no mask or glass, at PH_FPS=30 (no interlace twitter). The row profile's
 * line-rate ripple (max-min over mean, central rows, all columns averaged) stays < 1% in Full and Light, and
 * Light's mean is within 1% of Full's: the beam window does not truncate the Gaussian. */
static double row_ripple(const struct img *im, int x0, int y0, int x1, int y1, double *mean)
{
	double mn = 1e9, mx = 0, all = 0;
	int ya = y0 + (y1 - y0) / 4, yb = y1 - (y1 - y0) / 4;
	for (int y = ya; y < yb; y++) {
		double s = 0;
		for (int x = x0 + (x1 - x0) / 4; x < x1 - (x1 - x0) / 4; x++) {
			const uint8_t *p = &im->px[((size_t)y * im->w + x) * 3];
			s += 0.2126 * s2l(p[0] / 255.0) + 0.7152 * s2l(p[1] / 255.0) + 0.0722 * s2l(p[2] / 255.0);
		}
		s /= (x1 - x0) - 2 * ((x1 - x0) / 4);
		mn = s < mn ? s : mn;
		mx = s > mx ? s : mx;
		all += s;
	}
	*mean = all / (yb - ya);
	return *mean > 0 ? (mx - mn) / *mean : 0;
}

static int case_flat_field(struct ph_ctx *c)
{
	if (c->fps != 30) {
		printf("FAIL flat_field: canvas runs at %d fps; run with PH_FPS=30\n", c->fps);
		ph_report(c, "flat_field", 0, 0, 0, 0, 0, 0);
		return 1;
	}
	set_canvas(c, 1920, 1080);
	int fails = 0, levels[2] = {0x80, 0xE0};
	double worst = 0, worst_dm = 0;
	for (int l = 0; l < 2; l++) {
		char path[1024];
		make_flat(c, 1280, 720, levels[l], path, sizeof(path));
		ph_set_media(c, path);
		moire_settings(c);
		ph_set_setting(c, "aspect", "2");
		ph_set_setting(c, "mask", "3");
		ph_set_setting(c, "beam_min", "1.0");
		ph_set_setting(c, "beam_max", "1.0");
		double mean[2] = {0, 0};
		for (int q = 0; q < 2; q++) {
			ph_set_setting(c, "quality", q ? "1" : "0");
			char name[64];
			snprintf(name, sizeof(name), "flat_field_%02x_%s", levels[l], q ? "light" : "full");
			struct img im;
			if (!shot(c, name, 8, &im)) {
				fails++;
				continue;
			}
			int x0, y0, x1, y1;
			tube_rect(im.w, im.h, 16.0 / 9.0, &x0, &y0, &x1, &y1);
			double rip = row_ripple(&im, x0, y0, x1, y1, &mean[q]);
			int ok = rip < 0.01;
			printf("  %-22s ripple %.3f%%  mean %.5f  %s\n", name, rip * 100.0, mean[q], ok ? "ok" : "FAIL");
			fails += !ok;
			worst = rip > worst ? rip : worst;
			free(im.px);
		}
		double dm = mean[0] > 0 ? fabs(mean[1] / mean[0] - 1.0) : 1;
		printf("  level 0x%02X: Light mean / Full mean - 1 = %.3f%% %s\n", levels[l], dm * 100.0,
		       dm < 0.01 ? "ok" : "FAIL");
		fails += dm >= 0.01;
		worst_dm = dm > worst_dm ? dm : worst_dm;
	}
	printf("flat_field: worst ripple %.3f%%, worst Light/Full mean difference %.3f%% (limits 1%%)\n", worst * 100.0,
	       worst_dm * 100.0);
	ph_report(c, "flat_field", !fails && !c->effect_failed, 0, 0, 0, worst * 100.0, worst_dm * 100.0);
	return fails || c->effect_failed;
}

/* The beam on vertical detail, 240p progressive at 1080p (4.5 px per line), the Arcade beam (beam_min 0.4,
 * beam_max 0.9), no mask or glass: alternating white / black lines, and one white line on black. The row
 * profile (linear light, central columns) is compared with the physical beam computed here: each line a
 * Gaussian of its own sigma = lerp(beam_min, beam_max, luma^0.6) / 2 lines and unit area, summed directly.
 * Full (4 nearest lines) must match it within 0.04 of white, Light (3 nearest) within 0.04 too; the output's
 * 0.35 px prefilter and the highlight roll-off (the lit line's peak is brought under white) are inside that. */
static double beam_ref(const uint8_t *lines_on, int nl, double y, double bmin, double bmax)
{
	double s = 0;
	int l0 = (int)floor(y);
	for (int l = l0 - 6; l <= l0 + 6; l++) {
		if (l < 0 || l >= nl)
			continue;
		double cl = lines_on[l] ? 1.0 : 0.0;
		double sg = (bmin + (bmax - bmin) * pow(cl, 0.6)) * 0.5;
		sg = sg < 0.02 ? 0.02 : sg;
		double d = y - (l + 0.5);
		s += cl * exp(-d * d / (2 * sg * sg)) / (sg * 2.50662827463);
	}
	return s;
}

static int case_beam_lines(struct ph_ctx *c)
{
	enum { NL = 240 };
	const double bmin = 0.4, bmax = 0.9;
	const char *pn[2] = {"alt", "lone"}, *qn[2] = {"full", "light"};
	const double tol[2] = {0.04, 0.04};
	set_canvas(c, 1920, 1080);
	int fails = 0;
	double worst[2] = {0, 0};
	for (int pat = 0; pat < 2; pat++) {
		uint8_t on[NL];
		for (int l = 0; l < NL; l++)
			on[l] = pat == 0 ? (l & 1) == 0 : l == NL / 2;
		int w = 1280, h = NL * 3;
		uint8_t *b = malloc((size_t)w * h * 3);
		for (int y = 0; y < h; y++)
			memset(&b[(size_t)y * w * 3], on[y / 3] ? 255 : 0, (size_t)w * 3);
		char path[1024], nm[64];
		snprintf(nm, sizeof(nm), "beam_lines_%s_src.ppm", pn[pat]);
		sibling_path(c, nm, path, sizeof(path));
		write_ppm_rgb(path, w, h, b);
		free(b);
		ph_set_media(c, path);
		moire_settings(c);
		ph_set_setting(c, "aspect", "2");
		ph_set_setting(c, "scan", "1");
		ph_set_setting(c, "mask", "3");
		ph_set_setting(c, "beam_min", "0.4");
		ph_set_setting(c, "beam_max", "0.9");
		for (int q = 0; q < 2; q++) {
			ph_set_setting(c, "quality", q ? "1" : "0");
			snprintf(nm, sizeof(nm), "beam_lines_%s_%s", pn[pat], qn[q]);
			struct img im;
			if (!shot(c, nm, 8, &im)) {
				printf("FAIL %s: no frame\n", nm);
				fails++;
				continue;
			}
			int x0, y0, x1, y1;
			tube_rect(im.w, im.h, 16.0 / 9.0, &x0, &y0, &x1, &y1);
			double th = y1 - y0, emax = 0, at_dark = -1, ref_dark = 0, at_lit = -1, ref_lit = 0, dd = 9, dl = 9;
			int ya = pat == 0 ? y0 + (y1 - y0) / 4 : y0 + (int)((NL / 2 - 6) * th / NL);
			int yb = pat == 0 ? y1 - (y1 - y0) / 4 : y0 + (int)((NL / 2 + 7) * th / NL);
			int ey = 0;
			for (int y = ya; y < yb; y++) {
				double v = 0;
				int xa = x0 + (x1 - x0) * 3 / 8, xb = x0 + (x1 - x0) * 5 / 8;
				for (int x = xa; x < xb; x++)
					v += s2l(im.px[((size_t)y * im.w + x) * 3 + 1] / 255.0);
				v /= xb - xa;
				double yl = (y + 0.5 - y0) * NL / th; /* in lines; line l is centred on l + 0.5 */
				double r = beam_ref(on, NL, yl, bmin, bmax);
				r = r > 1.0 ? 1.0 : r;
				double e = fabs(v - r);
				if (e > emax) {
					emax = e;
					ey = y;
				}
				/* the rows nearest the centre of a dark line next to a lit one, and of a lit line */
				int l = (int)floor(yl);
				double dc = fabs(yl - (l + 0.5));
				int dark_nb = l >= 1 && l < NL - 1 && !on[l] && (on[l - 1] || on[l + 1]);
				if (dark_nb && dc < dd && (pat == 0 ? l == NL / 2 + 1 : 1)) {
					dd = dc;
					at_dark = v;
					ref_dark = r;
				}
				if (on[l] && dc < dl && (pat == 0 ? l == NL / 2 : 1)) {
					dl = dc;
					at_lit = v;
					ref_lit = r;
				}
			}
			int ok = emax <= tol[q];
			printf("  %-24s max |out - physical| %.3f at row %d (limit %.2f)   dark-line centre %.3f (physical %.3f)   lit-line centre %.3f (physical %.3f)  %s\n",
			       nm, emax, ey, tol[q], at_dark, ref_dark, at_lit, ref_lit, ok ? "ok" : "FAIL");
			fails += !ok;
			worst[q] = emax > worst[q] ? emax : worst[q];
			free(im.px);
		}
	}
	printf("beam_lines: worst error Full %.3f (limit 0.04), Light %.3f (limit 0.04)\n", worst[0], worst[1]);
	ph_report(c, "beam_lines", !fails && !c->effect_failed, 0, 0, 0, worst[0] * 100.0, worst[1] * 100.0);
	return fails || c->effect_failed;
}

/* The mask is on the glass: while the picture rolls (ROLL bend held), the mask does not move. Grey field,
 * slot 250 TVL at 1080p, interlaced (the default: vertical lock on). Frames taken at different roll positions
 * are compared where neither shows the blanking bar: with each column's mean removed (the stripes, which have
 * no vertical structure) what is left is the bridges' pattern, and it must be the same picture in both:
 * correlation >= 0.9 for at least four pairs whose bars are >= 24 px apart. */
static int bar_rows(const struct img *im, int x0, int y0, int x1, int y1, uint8_t *bar, int *centre)
{
	int n = 0;
	double cy = 0, sum = 0;
	double *rm = malloc((size_t)im->h * sizeof(double));
	for (int y = y0; y < y1; y++) {
		double v = 0;
		for (int x = x0 + (x1 - x0) / 4; x < x1 - (x1 - x0) / 4; x += 3)
			v += im->px[((size_t)y * im->w + x) * 3 + 1];
		rm[y] = v;
		sum += v;
	}
	sum /= (y1 - y0);
	for (int y = y0; y < y1; y++) {
		bar[y] = rm[y] < 0.5 * sum;
		if (bar[y]) {
			n++;
			cy += y;
		}
	}
	free(rm);
	*centre = n ? (int)(cy / n) : -1;
	return n;
}

static int case_roll_mask(struct ph_ctx *c)
{
	enum { NSHOT = 9 };
	set_canvas(c, 1920, 1080);
	char grey[1024];
	make_grey(c, 1280, 720, grey, sizeof(grey));
	ph_set_media(c, grey);
	moire_settings(c);
	ph_set_setting(c, "aspect", "2");
	ph_set_setting(c, "mask", "1");
	ph_set_setting(c, "mask_tvl", "250.0");
	ph_render(c, 6);
	hold_bend(c, PH_BEND_ROLL, 1);
	ph_render(c, 30);
	struct img im[NSHOT];
	uint8_t *bar[NSHOT];
	int bc[NSHOT], got = 0, fails = 0;
	for (int i = 0; i < NSHOT; i++) {
		char nm[64];
		snprintf(nm, sizeof(nm), i == 0 ? "roll_mask" : "roll_mask_tmp");
		if (!shot(c, nm, i ? 5 : 0, &im[got]))
			continue;
		bar[got] = calloc((size_t)im[got].h, 1);
		got++;
	}
	hold_bend(c, PH_BEND_ROLL, 0);
	int x0 = 0, y0 = 0, x1 = 0, y1 = 0, pairs = 0;
	double wcorr = 1.0;
	if (got)
		tube_rect(im[0].w, im[0].h, 16.0 / 9.0, &x0, &y0, &x1, &y1);
	for (int i = 0; i < got; i++)
		bar_rows(&im[i], x0, y0, x1, y1, bar[i], &bc[i]);
	for (int i = 1; i < got; i++) {
		if (bc[0] < 0 || bc[i] < 0 || abs(bc[i] - bc[0]) < 24)
			continue;
		/* rows clear of both bars (and 24 px around them), central columns */
		int w = im[0].w, xa = x0 + (x1 - x0) / 4, xb = x1 - (x1 - x0) / 4, nr = 0;
		uint8_t *use = calloc((size_t)im[0].h, 1);
		for (int y = y0 + 32; y < y1 - 32; y++) {
			int clear = 1;
			for (int k = -24; k <= 24 && clear; k++) {
				int yy = y + k;
				if (yy >= y0 && yy < y1 && (bar[0][yy] || bar[i][yy]))
					clear = 0;
			}
			use[y] = (uint8_t)clear;
			nr += clear;
		}
		double sab = 0, saa = 0, sbb = 0;
		for (int x = xa; x < xb && nr > 50; x++) {
			double ma = 0, mb = 0;
			for (int y = y0; y < y1; y++)
				if (use[y]) {
					ma += s2l(im[0].px[((size_t)y * w + x) * 3 + 1] / 255.0);
					mb += s2l(im[i].px[((size_t)y * w + x) * 3 + 1] / 255.0);
				}
			ma /= nr;
			mb /= nr;
			for (int y = y0; y < y1; y++)
				if (use[y]) {
					double a = s2l(im[0].px[((size_t)y * w + x) * 3 + 1] / 255.0) - ma;
					double b = s2l(im[i].px[((size_t)y * w + x) * 3 + 1] / 255.0) - mb;
					sab += a * b;
					saa += a * a;
					sbb += b * b;
				}
		}
		free(use);
		if (nr <= 50 || saa <= 0 || sbb <= 0)
			continue;
		double corr = sab / sqrt(saa * sbb);
		printf("  roll_mask pair 0/%d: blanking bar at row %d / %d, %d rows compared, bridge pattern rms %.4f, correlation %.3f %s\n",
		       i, bc[0], bc[i], nr, sqrt(saa / ((double)nr * (xb - xa))), corr, corr >= 0.9 ? "ok" : "FAIL");
		pairs++;
		fails += corr < 0.9;
		wcorr = corr < wcorr ? corr : wcorr;
	}
	for (int i = 0; i < got; i++) {
		free(im[i].px);
		free(bar[i]);
	}
	if (pairs < 4) {
		printf("FAIL roll_mask: only %d usable pairs (the picture did not roll?)\n", pairs);
		fails++;
	}
	ph_render(c, 150); /* let the roll run out */
	printf("roll_mask: %d pairs at different roll positions, worst correlation of the mask's vertical pattern %.3f (limit 0.9)\n",
	       pairs, wcorr);
	ph_report(c, "roll_mask", !fails && !c->effect_failed, 0, 0, 0, wcorr, pairs);
	return fails || c->effect_failed;
}

const struct ph_case ph_cases_screen[] = {
	{"moire", case_moire},
	{"moire_240p", case_moire_240p},
	{"moire_60i", case_moire_60i},
	{"moire_plock", case_moire_plock},
	{"moire_bright", case_moire_bright},
	{"moire_scaled", case_moire_scaled},
	{"thin_beam_4k", case_thin_beam_4k},
	{"beam_lines", case_beam_lines},
	{"roll_mask", case_roll_mask},
	{"tiny_canvas", case_tiny_canvas},
	{"brightness_kept", case_brightness_kept},
	{"fps30", case_fps30},
	{"beam_fattens", case_beam_fattens},
	{"screen_ms", case_screen_ms},
	{"flat_field", case_flat_field},
	{NULL, NULL},
};
