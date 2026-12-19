/* ph_host_test — loads the Phosphor filter into the real libobs, headless, with a throwaway config dir,
 * and renders a still image or clip through it.
 *
 *   ph_host_test <phosphor.plugin | phosphor.dll> <out_dir> <media.png|.mp4> [frames=30] [k=v ...]
 *   env: PH_W/PH_H canvas size (1280x720), PH_FPS (60), PH_CASE=<name>, PH_PRESET=<id> (applies that preset's
 *   values to every param, as the Preset list does; k=v settings then override)
 *   writes <out_dir>/<case>.ppm (last frame) and appends one JSON line to <out_dir>/report.jsonl:
 *   {"case":..,"preset":..,"ok":bool,"mean_in":f,"mean_out":f,"nan":n,"ms_full":f,"ms_base":f}
 *   exit 1 on: effect compile failure, blank output, and (plain render only) a picture-rect mean outside
 *   0.75-1.3x mean_in (mean_out then reports the picture-rect mean).
 *   NaN/Inf are NOT detected by the 8-bit frame readback; a case that owns a float texture calls
 *   ph_count_nonfinite_rgba16f() on it.
 *
 * Timing is the mean CPU wall time of render + stage-map over the last 60 frames, minus the same with the
 * filter disabled (GL timer queries read 0 on macOS). Run it with OBS closed.
 * macOS uses /Applications/OBS.app. Windows: run from OBS's bin/64bit with OBS_ROOT=<obs dir> and
 * PH_DATA=<staged data dir>.
 */
#include <obs.h>
#include <obs-module.h>
#include <graphics/graphics.h>
#include <util/platform.h>
#include <math.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "ph_host.h"
#include "core/ph_presets.h"

#define OBS_APP "/Applications/OBS.app/Contents"

static struct ph_ctx g_ctx;
static int g_still = 1;

static void log_handler(int lvl, const char *fmt, va_list args, void *p)
{
	(void)p;
	char buf[4096];
	vsnprintf(buf, sizeof(buf), fmt, args);
	if (strstr(buf, "[phosphor] effect failed"))
		g_ctx.effect_failed = 1;
	/* ph_ueffect_check: a draw that left a uniform unset (libobs would draw it with a stale or zero value) */
	if (strstr(buf, "[phosphor]") && (strstr(buf, "' not set") || strstr(buf, ": no uniform '")))
		g_ctx.effect_failed = 1;
	if (lvl <= LOG_WARNING || strstr(buf, "[phosphor]") || getenv("PH_VERBOSE"))
		printf("%s\n", buf);
}

/* ---- rendering + readback -------------------------------------------------------------------------- */

static gs_texrender_t *g_tr;
static gs_stagesurf_t *g_ss;
static int g_tw, g_th;
static uint8_t *g_buf;
static size_t g_buf_cap;

static void free_targets(void)
{
	obs_enter_graphics();
	gs_stagesurface_destroy(g_ss);
	gs_texrender_destroy(g_tr);
	obs_leave_graphics();
	g_ss = NULL;
	g_tr = NULL;
	free(g_buf);
	g_buf = NULL;
	g_buf_cap = 0;
}

long ph_count_nonfinite_rgba16f(gs_texture_t *tex)
{
	long bad = -1;
	if (!tex)
		return -1;
	obs_enter_graphics();
	uint32_t w = gs_texture_get_width(tex), h = gs_texture_get_height(tex);
	gs_stagesurf_t *ss = gs_stagesurface_create(w, h, GS_RGBA16F);
	if (ss) {
		gs_stage_texture(ss, tex);
		uint8_t *data;
		uint32_t ls;
		if (gs_stagesurface_map(ss, &data, &ls)) {
			bad = 0;
			for (uint32_t y = 0; y < h; y++) {
				const uint16_t *row = (const uint16_t *)(data + (size_t)y * ls);
				for (uint32_t i = 0; i < w * 4; i++)
					bad += (row[i] & 0x7c00) == 0x7c00; /* exponent all ones = NaN or Inf */
			}
			gs_stagesurface_unmap(ss);
		}
		gs_stagesurface_destroy(ss);
	}
	obs_leave_graphics();
	return bad;
}

/* The target is 8-bit RGBA like OBS's own canvas, so what is measured is what the viewer sees. Float
 * NaN/Inf cannot survive that readback ("nan" stays 0 here); a NaN that reaches the screen shows up as
 * black/blank or a moved mean. Cases with float textures use ph_count_nonfinite_rgba16f(). */
static void compute_stats(const uint8_t *px, int w, int h, struct ph_stats *st)
{
	double sum = 0;
	long nonzero = 0;
	for (long i = 0, n = (long)w * h; i < n; i++)
		for (int c = 0; c < 3; c++) {
			uint8_t v = px[i * 4 + c];
			nonzero += v != 0;
			sum += v;
		}
	st->w = w;
	st->h = h;
	st->nan = 0;
	st->mean = sum / (255.0 * w * h * 3.0);
	st->blank = nonzero == 0;
}

static void write_ppm(const char *path, const uint8_t *px, int w, int h)
{
	FILE *f = fopen(path, "wb");
	if (!f)
		return;
	fprintf(f, "P6\n%d %d\n255\n", w, h);
	uint8_t *row = malloc((size_t)w * 3);
	for (int y = 0; y < h; y++) {
		for (int x = 0; x < w; x++)
			memcpy(row + x * 3, px + ((size_t)y * w + x) * 4, 3);
		fwrite(row, 1, (size_t)w * 3, f);
	}
	free(row);
	fclose(f);
}

/* one frame: render the clip (with its filters) to an 8-bit target, stage-map it. Returns 0 if skipped (0x0). */
static int render_one(struct ph_ctx *c, const char *ppm, struct ph_stats *st_out, double *ms)
{
	uint32_t w = obs_source_get_width(c->clip), h = obs_source_get_height(c->clip);
	if (!w || !h) {
		c->skipped++;
		return 0;
	}
	uint64_t t0 = os_gettime_ns();
	int got = 0;
	obs_enter_graphics();
	if (!g_tr)
		g_tr = gs_texrender_create(GS_RGBA, GS_ZS_NONE);
	if (!g_ss || (int)w != g_tw || (int)h != g_th) {
		gs_stagesurface_destroy(g_ss);
		g_ss = gs_stagesurface_create(w, h, GS_RGBA);
		g_tw = (int)w;
		g_th = (int)h;
	}
	gs_texrender_reset(g_tr);
	if (g_ss && gs_texrender_begin(g_tr, w, h)) {
		struct vec4 clear;
		vec4_zero(&clear);
		gs_clear(GS_CLEAR_COLOR, &clear, 0, 0);
		gs_ortho(0, (float)w, 0, (float)h, -100, 100);
		/* what OBS's canvas does for an 8-bit sRGB scene: sources decode on sampling, the framebuffer
		 * encodes on write, so display values round-trip */
		gs_enable_framebuffer_srgb(true);
		bool lin_was = gs_set_linear_srgb(true);
		obs_source_video_render(c->clip);
		gs_set_linear_srgb(lin_was);
		gs_enable_framebuffer_srgb(false);
		gs_texrender_end(g_tr);
		gs_stage_texture(g_ss, gs_texrender_get_texture(g_tr));
		uint8_t *data;
		uint32_t ls;
		if (gs_stagesurface_map(g_ss, &data, &ls)) {
			size_t need = (size_t)w * h * 4;
			if (need > g_buf_cap) {
				free(g_buf);
				g_buf = malloc(need);
				g_buf_cap = need;
			}
			for (uint32_t y = 0; y < h; y++)
				memcpy(g_buf + (size_t)y * w * 4, data + (size_t)y * ls, (size_t)w * 4);
			gs_stagesurface_unmap(g_ss);
			got = 1;
		}
	}
	obs_leave_graphics();
	if (ms)
		*ms = (double)(os_gettime_ns() - t0) / 1e6;
	if (!got) {
		printf("FAIL: could not read back a frame\n");
		c->blank_frames++;
		return 0;
	}
	struct ph_stats st;
	compute_stats(g_buf, (int)w, (int)h, &st);
	c->rendered++;
	if (st.blank) {
		c->blank_frames++;
		printf("FAIL: blank frame\n");
	}
	if (st.nan) {
		c->nan_frames++;
		printf("FAIL: %ld NaN/Inf channel values\n", st.nan);
	}
	c->last = st;
	if (st_out)
		*st_out = st;
	if (ppm)
		write_ppm(ppm, g_buf, (int)w, (int)h);
	return 1;
}

static void pace(uint64_t t_start, int fps)
{
	uint64_t due = t_start + (uint64_t)(1e9 / fps), now = os_gettime_ns();
	if (due > now)
		os_sleep_ms((uint32_t)((due - now) / 1000000));
}

void ph_counters_reset(struct ph_ctx *c)
{
	c->rendered = c->skipped = c->blank_frames = c->nan_frames = 0;
}

int ph_render(struct ph_ctx *c, int n)
{
	int got = 0;
	for (int i = 0; i < n; i++) {
		uint64_t t = os_gettime_ns();
		got += render_one(c, NULL, NULL, NULL);
		pace(t, c->fps);
	}
	return got;
}

const uint8_t *ph_grab(struct ph_ctx *c, int *w, int *h)
{
	struct ph_stats st;
	if (!render_one(c, NULL, &st, NULL))
		return NULL;
	*w = st.w;
	*h = st.h;
	return g_buf;
}

int ph_snapshot(struct ph_ctx *c, const char *name, struct ph_stats *st)
{
	char path[1200];
	snprintf(path, sizeof(path), "%s/%s.ppm", c->out_dir, name);
	return render_one(c, path, st, NULL);
}

/* ---- settings / media ------------------------------------------------------------------------------ */

void ph_set_setting(struct ph_ctx *c, const char *k, const char *v)
{
	obs_data_t *d = obs_data_create();
	char *end = NULL;
	if (!strcmp(v, "true") || !strcmp(v, "false"))
		obs_data_set_bool(d, k, !strcmp(v, "true"));
	else if (strchr(v, '.') && (strtod(v, &end), end && !*end))
		obs_data_set_double(d, k, atof(v));
	else if ((strtol(v, &end, 10), end && !*end && *v))
		obs_data_set_int(d, k, atoi(v));
	else
		obs_data_set_string(d, k, v);
	obs_source_update(c->flt, d);
	obs_data_release(d);
}

void ph_set_media(struct ph_ctx *c, const char *path)
{
	obs_data_t *d = obs_data_create();
	obs_data_set_string(d, g_still ? "file" : "local_file", path ? path : "");
	obs_source_update(c->clip, d);
	obs_data_release(d);
	os_sleep_ms(120);
}

void ph_filter_enable(struct ph_ctx *c, int on)
{
	obs_source_set_enabled(c->flt, on != 0);
	os_sleep_ms(60);
}

/* ---- reporting + the standard measurement ----------------------------------------------------------- */

void ph_report(struct ph_ctx *c, const char *name, int ok, double mean_in, double mean_out, long nan, double ms_full,
	       double ms_base)
{
	char line[1024], path[1200];
	snprintf(line, sizeof(line),
		 "{\"case\":\"%s\",\"preset\":\"%s\",\"ok\":%s,\"mean_in\":%.5f,\"mean_out\":%.5f,\"nan\":%ld,\"ms_full\":%.3f,\"ms_base\":%.3f}",
		 name, c->preset, ok ? "true" : "false", mean_in, mean_out, nan, ms_full, ms_base);
	printf("%s\n", line);
	snprintf(path, sizeof(path), "%s/report.jsonl", c->out_dir);
	FILE *f = fopen(path, "ab");
	if (f) {
		fprintf(f, "%s\n", line);
		fclose(f);
	}
}

/* mean of the last frame read back (g_buf, w x h) inside the picture rect: the tube at the filter's aspect
 * (0: 4:3 pillarboxed, 1: stretched over the whole output, 2: 16:9), as the screen stage draws it */
static double picture_mean(struct ph_ctx *c, int w, int h)
{
	obs_data_t *st = obs_source_get_settings(c->flt);
	long long aspect = obs_data_get_int(st, "aspect");
	obs_data_release(st);
	double A = aspect == 2 ? 16.0 / 9.0 : (aspect == 1 ? (double)w / h : 4.0 / 3.0);
	double tw = w < h * A ? w : h * A, th = tw / A;
	int x0 = (int)ceil((w - tw) * 0.5), y0 = (int)ceil((h - th) * 0.5);
	int x1 = (int)floor((w + tw) * 0.5), y1 = (int)floor((h + th) * 0.5);
	double sum = 0;
	long n = 0;
	for (int y = y0; y < y1; y++)
		for (int x = x0; x < x1; x++, n++)
			for (int k = 0; k < 3; k++)
				sum += g_buf[((size_t)y * w + x) * 4 + k];
	return n ? sum / (255.0 * 3.0 * n) : 0;
}

int ph_measure(struct ph_ctx *c, const char *name)
{
	int K = c->frames < 60 ? c->frames : 60;
	if (K < 1)
		K = 1;
	ph_counters_reset(c);
	struct ph_stats sin = {0}, sout = {0};
	double base = 0, full = 0, ms;
	int nb = 0, nf = 0;

	ph_filter_enable(c, 0);
	for (int i = 0; i < K; i++) {
		uint64_t t = os_gettime_ns();
		char inp[1200];
		snprintf(inp, sizeof(inp), "%s/%s_in.ppm", c->out_dir, name);
		if (render_one(c, getenv("PH_DUMP_IN") ? inp : NULL, &sin, &ms)) {
			base += ms;
			nb++;
		}
		pace(t, c->fps);
	}
	ph_filter_enable(c, 1);
	int warm = c->frames - K;
	for (int i = 0; i < warm; i++) {
		uint64_t t = os_gettime_ns();
		render_one(c, NULL, NULL, NULL);
		pace(t, c->fps);
	}
	char ppm[1200];
	snprintf(ppm, sizeof(ppm), "%s/%s.ppm", c->out_dir, name);
	for (int i = 0; i < K; i++) {
		uint64_t t = os_gettime_ns();
		if (render_one(c, i == K - 1 ? ppm : NULL, &sout, &ms)) {
			full += ms;
			nf++;
		}
		pace(t, c->fps);
	}
	double ms_base = nb ? base / nb : 0, ms_full = nf ? full / nf : 0;
	int ok = nf > 0 && !c->blank_frames && !c->nan_frames && !c->effect_failed;
	if (ok && c->mean_tol > 0 && sin.mean > 0) {
		double r = sout.mean / sin.mean - 1.0;
		if (fabs(r) > c->mean_tol) {
			printf("FAIL: mean_out %.5f differs from mean_in %.5f by %.1f%% (limit %.1f%%)\n", sout.mean,
			       sin.mean, r * 100.0, c->mean_tol * 100.0);
			ok = 0;
		}
	}
	if (ok && c->pic_hi > 0 && sin.mean > 0) {
		double pm = picture_mean(c, sout.w, sout.h), r = pm / sin.mean;
		printf("picture rect mean %.5f = %.3f x mean_in (limit [%.2f, %.2f])\n", pm, r, c->pic_lo, c->pic_hi);
		sout.mean = pm;
		if (r < c->pic_lo || r > c->pic_hi) {
			printf("FAIL: picture mean %.3f x mean_in is outside [%.2f, %.2f]\n", r, c->pic_lo, c->pic_hi);
			ok = 0;
		}
	}
	if (!nf)
		printf("FAIL: no frames rendered (source is 0x0?)\n");
	if (c->effect_failed)
		printf("FAIL: an effect did not compile\n");
	ph_report(c, name, ok, sin.mean, sout.mean, sout.nan, ms_full, ms_base);
	return ok ? 0 : 1;
}

/* the plain render: the screen is not a passthrough (mask, beam, glass, pillarbox), so it checks a non-blank
 * picture whose mean inside the picture rect is 0.75-1.3x the input mean. NaN/Inf cannot be seen through the
 * 8-bit readback here; the signal cases check the float raster with ph_count_nonfinite_rgba16f(). */
static int case_render(struct ph_ctx *c)
{
	c->mean_tol = 0;
	c->pic_lo = 0.75;
	c->pic_hi = 1.3;
	return ph_measure(c, "render");
}

/* ---- setup ------------------------------------------------------------------------------------------ */

static obs_module_t *load(const char *bin, const char *data)
{
	obs_module_t *mod = NULL;
	int r = obs_open_module(&mod, bin, data);
	if (r != MODULE_SUCCESS || !obs_init_module(mod)) {
		printf("FAIL load %s (%d)\n", bin, r);
		exit(1);
	}
	return mod;
}

static const struct ph_case *find_case(const char *name)
{
	const struct ph_case *lists[] = {ph_cases_signal, ph_cases_screen, ph_cases_glue};
	for (int l = 0; l < 3; l++)
		for (const struct ph_case *k = lists[l]; k->name; k++)
			if (!strcmp(k->name, name))
				return k;
	return NULL;
}

int main(int argc, char **argv)
{
	if (argc < 4) {
		fprintf(stderr, "usage: %s phosphor.plugin out_dir media.png|.mp4 [frames=30] [k=v ...]\n", argv[0]);
		return 2;
	}
	const char *plugin = argv[1], *out = argv[2], *media = argv[3];
	int ai_ = 4, frames = 30;
	if (argc > ai_ && !strchr(argv[ai_], '=')) {
		frames = atoi(argv[ai_]);
		ai_++;
	}
	int W = getenv("PH_W") ? atoi(getenv("PH_W")) : 1280, H = getenv("PH_H") ? atoi(getenv("PH_H")) : 720;
	int fps = getenv("PH_FPS") ? atoi(getenv("PH_FPS")) : 60;
	const char *cname = getenv("PH_CASE"), *preset = getenv("PH_PRESET");
	if (W < 16 || H < 16 || fps < 1 || frames < 1) {
		fprintf(stderr, "bad PH_W/PH_H/PH_FPS/frames\n");
		return 2;
	}
	const struct ph_case *kase = NULL;
	if (cname && *cname && strcmp(cname, "render")) {
		kase = find_case(cname);
		if (!kase) {
			printf("FAIL: unknown PH_CASE '%s'\n", cname);
			return 2;
		}
	}

	base_set_log_handler(log_handler, NULL);
	char cfg[1024];
	snprintf(cfg, sizeof(cfg), "%s/obs-config", out);
	os_mkdirs(cfg);
	if (!obs_startup("en-US", cfg, NULL)) {
		printf("FAIL obs_startup\n");
		return 1;
	}
#ifdef _WIN32
	const char *root = getenv("OBS_ROOT");
	if (!root) {
		printf("FAIL: set OBS_ROOT to the OBS folder (the one containing bin/ and data/)\n");
		return 1;
	}
	char dp[1024];
	snprintf(dp, sizeof(dp), "%s/data/libobs/", root);
	obs_add_data_path(dp);
#else
	obs_add_data_path(OBS_APP "/Frameworks/libobs.framework/Versions/A/Resources/");
#endif
	struct obs_audio_info ai = {.samples_per_sec = 48000, .speakers = SPEAKERS_STEREO};
	obs_reset_audio(&ai);
	struct obs_video_info vi = {0};
#ifdef _WIN32
	vi.graphics_module = "libobs-d3d11";
#else
	vi.graphics_module = OBS_APP "/Frameworks/libobs-opengl.dylib";
#endif
	vi.fps_num = (uint32_t)fps;
	vi.fps_den = 1;
	vi.base_width = vi.output_width = (uint32_t)W;
	vi.base_height = vi.output_height = (uint32_t)H;
	vi.output_format = VIDEO_FORMAT_NV12;
	vi.colorspace = VIDEO_CS_709;
	vi.range = VIDEO_RANGE_PARTIAL;
	vi.scale_type = OBS_SCALE_BICUBIC;
	vi.gpu_conversion = true;
	if (obs_reset_video(&vi) != OBS_VIDEO_SUCCESS) {
		printf("FAIL obs_reset_video\n");
		return 1;
	}
	char bin[1024], data[1024];
#ifdef _WIN32
	const char *mods[2] = {"obs-ffmpeg", "image-source"};
	for (int i = 0; i < 2; i++) {
		snprintf(bin, sizeof(bin), "%s/obs-plugins/64bit/%s.dll", root, mods[i]);
		snprintf(data, sizeof(data), "%s/data/obs-plugins/%s", root, mods[i]);
		load(bin, data);
	}
	/* libobs names a module after the text past the last '/', as OBS's own loader passes it */
	snprintf(bin, sizeof(bin), "%s", plugin);
	snprintf(data, sizeof(data), "%s", getenv("PH_DATA") ? getenv("PH_DATA") : "data");
	for (char *q = bin; *q; q++)
		if (*q == '\\')
			*q = '/';
	for (char *q = data; *q; q++)
		if (*q == '\\')
			*q = '/';
#else
	load(OBS_APP "/PlugIns/obs-ffmpeg.plugin/Contents/MacOS/obs-ffmpeg",
	     OBS_APP "/PlugIns/obs-ffmpeg.plugin/Contents/Resources");
	load(OBS_APP "/PlugIns/image-source.plugin/Contents/MacOS/image-source",
	     OBS_APP "/PlugIns/image-source.plugin/Contents/Resources");
	snprintf(bin, sizeof(bin), "%s/Contents/MacOS/phosphor", plugin);
	snprintf(data, sizeof(data), "%s/Contents/Resources", plugin);
#endif
	load(bin, data);

	const char *ext = strrchr(media, '.');
	g_still = ext && (!strcmp(ext, ".png") || !strcmp(ext, ".jpg") || !strcmp(ext, ".jpeg") ||
			  !strcmp(ext, ".ppm") || !strcmp(ext, ".bmp"));
	obs_data_t *vs = obs_data_create();
	obs_data_set_string(vs, g_still ? "file" : "local_file", media);
	obs_data_set_bool(vs, "looping", true);
	obs_source_t *clip = obs_source_create(g_still ? "image_source" : "ffmpeg_source", "clip", vs, NULL);
	obs_data_release(vs);

	obs_data_t *fs = obs_data_create();
	if (preset && *preset) {
		/* the preset's values for every param, as choosing it in the Preset list writes them */
		const struct ph_preset *pr = ph_preset_find(preset);
		if (!pr) {
			printf("FAIL: unknown PH_PRESET '%s'\n", preset);
			return 2;
		}
		struct ph_params pp;
		ph_preset_apply(pr, &pp);
		for (const struct ph_param_desc *e = ph_param_table; e->key; e++) {
			const unsigned char *at = (const unsigned char *)&pp + e->offset;
			if (e->type == PH_T_FLOAT) {
				float v;
				memcpy(&v, at, sizeof v);
				obs_data_set_double(fs, e->key, v);
			} else if (e->type == PH_T_INT) {
				int v;
				memcpy(&v, at, sizeof v);
				obs_data_set_int(fs, e->key, v);
			} else {
				bool v;
				memcpy(&v, at, sizeof v);
				obs_data_set_bool(fs, e->key, v);
			}
		}
		obs_data_set_string(fs, "preset", preset);
		obs_data_set_string(fs, "preset_applied", preset);
	}
	obs_source_t *flt = obs_source_create("phosphor_filter", "phosphor", fs, NULL);
	obs_data_release(fs);
	if (!clip || !flt) {
		printf("FAIL create (clip %p filter %p)\n", (void *)clip, (void *)flt);
		return 1;
	}
	g_ctx.clip = clip;
	g_ctx.flt = flt;
	g_ctx.out_dir = out;
	g_ctx.media = media;
	g_ctx.preset = preset ? preset : "";
	g_ctx.canvas_w = W;
	g_ctx.canvas_h = H;
	g_ctx.fps = fps;
	g_ctx.frames = frames;
	for (int i = ai_; i < argc; i++) {
		const char *eq = strchr(argv[i], '=');
		if (!eq || eq - argv[i] >= 128)
			continue;
		char k[128];
		memcpy(k, argv[i], (size_t)(eq - argv[i]));
		k[eq - argv[i]] = 0;
		ph_set_setting(&g_ctx, k, eq + 1);
	}
	obs_source_filter_add(clip, flt);
	obs_set_output_source(0, clip);
	os_sleep_ms(1500); /* let the media open and the video thread tick the filter */
	printf("clip %ux%u -> filtered %ux%u\n", obs_source_get_base_width(clip), obs_source_get_base_height(clip),
	       obs_source_get_width(clip), obs_source_get_height(clip));

	int fails = (kase ? kase->run : case_render)(&g_ctx);

	free_targets();
	obs_set_output_source(0, NULL);
	obs_source_filter_remove(clip, flt);
	obs_source_release(flt);
	obs_source_release(clip);
	obs_shutdown();
	printf(fails ? "PHOSPHOR HOST TEST FAILED\n" : "PHOSPHOR HOST TEST PASSED\n");
	return fails ? 1 : 0;
}
