/* Host-test cases for the filter glue: source size changes, 0x0 sources, ... */
#include "ph_host.h"
#include <stdio.h>
#include "core/ph_presets.h"
#include "core/ph_events.h"
#include "core/ph_thread.h"
#include <callback/proc.h>
#include <util/platform.h>
#include <stdlib.h>
#include <string.h>
#include <math.h>

/* 320x240 sits next to the main media as small.png */
static void small_path(const struct ph_ctx *c, char *out, size_t n)
{
	const char *slash = strrchr(c->media, '/');
	const char *bslash = strrchr(c->media, '\\');
	if (bslash && (!slash || bslash > slash))
		slash = bslash;
	size_t dir = slash ? (size_t)(slash - c->media + 1) : 0;
	snprintf(out, n, "%.*ssmall.png", (int)dir, c->media);
}

/* 10 frames of the media, 10 of a 320x240 image, 10 with the source emptied (0x0), 10 restored.
 * Pass: no crash, the 0x0 frames are skipped (not rendered, not blank), every other frame is good. */
static int case_resize(struct ph_ctx *c)
{
	char small[1024];
	small_path(c, small, sizeof(small));
	int fails = 0;
	ph_set_setting(c, "render_size", "1"); /* source size: the check below is about the source's own size */
	ph_counters_reset(c);

	int n1 = ph_render(c, 10);
	double mean1 = c->last.mean;
	ph_set_media(c, small);
	int n2 = ph_render(c, 10);
	int w2 = c->last.w, h2 = c->last.h;
	ph_set_media(c, NULL);
	int skipped_before = c->skipped;
	int n3 = ph_render(c, 10);
	int skipped_hidden = c->skipped - skipped_before;
	ph_set_media(c, c->media);
	int n4 = ph_render(c, 10);
	ph_set_setting(c, "render_size", "0");

	printf("resize: rendered %d/%d(320x240: got %dx%d)/%d(hidden)/%d  skipped %d  blank %d\n", n1, n2, w2, h2, n3,
	       n4, c->skipped, c->blank_frames);
	if (n1 != 10 || n2 != 10 || n4 != 10) {
		printf("FAIL resize: frames missing\n");
		fails++;
	}
	if (w2 != 320 || h2 != 240) {
		printf("FAIL resize: small source came out %dx%d\n", w2, h2);
		fails++;
	}
	if (n3 != 0 || skipped_hidden != 10) {
		printf("FAIL resize: 0x0 frames were not skipped (rendered %d, skipped %d)\n", n3, skipped_hidden);
		fails++;
	}
	if (mean1 > 0 && (c->last.mean / mean1 - 1.0 > 0.03 || c->last.mean / mean1 - 1.0 < -0.03)) {
		printf("FAIL resize: mean after restore %.5f vs %.5f before\n", c->last.mean, mean1);
		fails++;
	}
	if (c->blank_frames || c->nan_frames) {
		printf("FAIL resize: %d blank / %d NaN frames\n", c->blank_frames, c->nan_frames);
		fails++;
	}
	ph_report(c, "resize", !fails && !c->effect_failed, c->last.mean, c->last.mean, c->last.nan, 0, 0);
	return fails || c->effect_failed;
}


/* every param of a preset, written to a settings object the way the Properties dropdown does */
static obs_data_t *preset_data(const struct ph_preset *pr)
{
	struct ph_params p;
	ph_preset_apply(pr, &p);
	obs_data_t *d = obs_data_create();
	for (const struct ph_param_desc *e = ph_param_table; e->key; e++) {
		const unsigned char *at = (const unsigned char *)&p + e->offset;
		if (e->type == PH_T_FLOAT) {
			float v;
			memcpy(&v, at, sizeof v);
			obs_data_set_double(d, e->key, v);
		} else if (e->type == PH_T_INT) {
			int v;
			memcpy(&v, at, sizeof v);
			obs_data_set_int(d, e->key, v);
		} else {
			bool v;
			memcpy(&v, at, sizeof v);
			obs_data_set_bool(d, e->key, v);
		}
	}
	obs_data_set_string(d, "preset", pr->id);
	return d;
}

/* each of the 11 presets renders 30 frames of the media */
static int case_presets_all(struct ph_ctx *c)
{
	int fails = 0;
	if (getenv("PH_MEASURE")) {
		/* tools/suite.sh: per preset, Full (quality 0) and Light (quality 1) timing against the bare source,
		 * reported as case preset_<id>_full / _light with the last frame in <out>/preset_<id>_<q>.ppm */
		const char *keep = c->preset;
		for (size_t i = 0; i < ph_preset_count; i++)
			for (int q = 0; q < 2; q++) {
				obs_data_t *d = preset_data(&ph_presets[i]);
				obs_source_update(c->flt, d);
				obs_data_release(d);
				ph_set_setting(c, "quality", q ? "1" : "0");
				os_sleep_ms(60);
				char name[96];
				snprintf(name, sizeof(name), "preset_%s_%s", ph_presets[i].id, q ? "light" : "full");
				c->preset = ph_presets[i].id;
				ph_counters_reset(c);
				fails += ph_measure(c, name);
			}
		c->preset = keep;
		return fails;
	}
	for (size_t i = 0; i < ph_preset_count; i++) {
		obs_data_t *d = preset_data(&ph_presets[i]);
		obs_source_update(c->flt, d);
		obs_data_release(d);
		os_sleep_ms(60);
		ph_counters_reset(c);
		int n = ph_render(c, 30);
		char name[96];
		snprintf(name, sizeof(name), "preset_%s", ph_presets[i].id);
		struct ph_stats st;
		ph_snapshot(c, name, &st);
		int ok = n == 30 && !c->blank_frames && !c->nan_frames && !st.nan && !c->effect_failed;
		if (!ok)
			fails++;
		ph_report(c, ph_presets[i].id, ok, st.mean, st.mean, st.nan, 0, 0);
	}
	return fails;
}

/* pin the render clock (ph_filter.c phosphor_test_clock); frame < 0 frees it */
static void pin_clock(struct ph_ctx *c, double dt, long long frame)
{
	calldata_t cd = {0};
	calldata_set_float(&cd, "dt", dt);
	calldata_set_int(&cd, "frame", frame);
	proc_handler_call(obs_source_get_proc_handler(c->flt), "phosphor_test_clock", &cd);
	calldata_free(&cd);
}

/* n frames of exactly 1/60 s on the pinned clock; returns the last frame's pixels (NULL when skipped) */
static long long g_pin = 2000000;
static const uint8_t *pinned_frames(struct ph_ctx *c, int n, int *w, int *h)
{
	const uint8_t *px = NULL;
	for (int i = 0; i < n; i++) {
		pin_clock(c, 1.0 / 60.0, g_pin++);
		if (i < n - 1)
			ph_render(c, 1);
		else
			px = ph_grab(c, w, h);
	}
	return px;
}

/* mean of R,G,B (0..1) over rows [ya, yb) and the central fifth of the columns */
static double rows_mean(const uint8_t *px, int w, int ya, int yb)
{
	double s = 0;
	long n = 0;
	for (int y = ya; y < yb; y++)
		for (int x = w * 2 / 5; x < w * 3 / 5; x++, n++)
			s += px[((size_t)y * w + x) * 4] + px[((size_t)y * w + x) * 4 + 1] + px[((size_t)y * w + x) * 4 + 2];
	return n ? s / (255.0 * 3.0 * n) : 0;
}

/* A flat mid-grey input, for every standard, right after switching away from a rolling preset (Bent TV, ROLL
 * bend held) and again once settled. A picture still rolling, wrong raster rows or blanking shown read as a dark
 * band: every tenth of the tube's height, the top one included (central columns, vignette and curvature off),
 * must be within 12% of the centre rows. Pinned clock, so the roll phase is the same every run. */
static int case_top_rows(struct ph_ctx *c)
{
	char grey[1024];
	const char *slash = strrchr(c->media, '/');
	snprintf(grey, sizeof(grey), "%.*sgrey.png", slash ? (int)(slash - c->media + 1) : 0, c->media);
	ph_set_media(c, grey);
	const struct ph_preset *bent = ph_preset_find("bent_tv"), *flat = ph_preset_find("pc_monitor");
	static const char *const std_name[] = {"ntsc", "pal", "vga480", "svga600", "xga768"};
	int fails = 0;
	double worst = 1;
	for (int s = PH_STD_NTSC; s <= PH_STD_XGA768; s++) {
		obs_data_t *d = preset_data(bent);
		obs_data_set_int(d, "standard", s);
		obs_source_update(c->flt, d);
		obs_data_release(d);
		os_sleep_ms(60);
		int rw_, rh_;
		pinned_frames(c, 20, &rw_, &rh_); /* rolling, about a tenth of a picture height in */

		d = preset_data(flat);
		obs_data_set_int(d, "standard", s);
		obs_data_set_int(d, "scan", PH_SCAN_PROGRESSIVE);
		obs_data_set_double(d, "vignette", 0.0);
		obs_data_set_double(d, "curvature", 0.0);
		obs_data_set_double(d, "corner_radius", 0.0);
		obs_data_set_double(d, "persistence", 0.0);
		obs_source_update(c->flt, d);
		obs_data_release(d);
		os_sleep_ms(60);
		for (int pass = 0; pass < 2; pass++) {
			int w = 0, h = 0;
			const uint8_t *px = pinned_frames(c, pass ? 150 : 6, &w, &h);
			if (!px) {
				printf("FAIL top_rows: %s frame skipped\n", std_name[s]);
				fails++;
				continue;
			}
			/* the picture rect (4:3 pillarbox, the default aspect) */
			double tw = w < h * 4.0 / 3.0 ? w : h * 4.0 / 3.0, th = tw * 0.75;
			int y0 = (int)ceil((h - th) * 0.5), y1 = (int)floor((h + th) * 0.5), ph_ = y1 - y0;
			double mid = rows_mean(px, w, y0 + ph_ * 45 / 100, y0 + ph_ * 55 / 100), r = 1;
			int band = 0;
			for (int k = 0; k < 10; k++) { /* each tenth, the outer 1% of the tube left out */
				int ya = y0 + ph_ * k / 10, yb = y0 + ph_ * (k + 1) / 10;
				ya = k == 0 ? ya + ph_ / 100 : ya;
				yb = k == 9 ? yb - ph_ / 100 : yb;
				double rk = mid > 0 ? rows_mean(px, w, ya, yb) / mid : 0;
				if (fabs(rk - 1) > fabs(r - 1)) {
					r = rk;
					band = k;
				}
			}
			int ok = r > 0.88 && r < 1.12;
			printf("  top_rows %-8s %-8s centre %.4f, worst tenth %d at %.3f x centre %s\n", std_name[s],
			       pass ? "settled" : "switched", mid, band, r, ok ? "ok" : "FAIL");
			fails += !ok;
			worst = fabs(r - 1) > fabs(worst - 1) ? r : worst;
		}
	}
	pin_clock(c, 0.0, -1);
	ph_set_media(c, c->media);
	printf("top_rows: worst tenth/centre ratio %.3f (limit 0.88..1.12)\n", worst);
	ph_report(c, "top_rows", !fails && !c->effect_failed, worst, worst, 0, 0, 0);
	return fails || c->effect_failed;
}

static double roll_phase(struct ph_ctx *c)
{
	calldata_t cd = {0};
	double ph = -1.0;
	proc_handler_call(obs_source_get_proc_handler(c->flt), "phosphor_test_roll", &cd);
	calldata_get_float(&cd, "phase", &ph);
	calldata_free(&cd);
	return ph;
}

static void hold(struct ph_ctx *c, int bend, bool down)
{
	calldata_t cd = {0};
	calldata_set_int(&cd, "event", 0);
	calldata_set_int(&cd, "bend", bend);
	calldata_set_bool(&cd, "down", down);
	proc_handler_call(obs_source_get_proc_handler(c->flt), "phosphor_test_event", &cd);
	calldata_free(&cd);
}

static void hold_roll(struct ph_ctx *c, bool down)
{
	calldata_t cd = {0};
	calldata_set_int(&cd, "event", 0);
	calldata_set_int(&cd, "bend", PH_BEND_ROLL);
	calldata_set_bool(&cd, "down", down);
	proc_handler_call(obs_source_get_proc_handler(c->flt), "phosphor_test_event", &cd);
	calldata_free(&cd);
}

/* A ROLL held on its hotkey survives a preset switch: the switch cuts the presets' own bends, but the roll the
 * performer is holding keeps going from where it was. Pinned clock (1/60 s a frame): one frame after the
 * switch the phase has moved on by one frame's step (< 0.06 picture heights), not restarted from 0. Then, with
 * the key released, a second switch is a cut and the phase is back at 0. */
static int case_roll_hold_switch(struct ph_ctx *c)
{
	int fails = 0, w, h;
	obs_data_t *d = preset_data(ph_preset_find("pc_monitor"));
	obs_source_update(c->flt, d);
	obs_data_release(d);
	os_sleep_ms(60);
	hold_roll(c, true);
	os_sleep_ms(60);
	pinned_frames(c, 24, &w, &h);
	double a = roll_phase(c);
	d = preset_data(ph_preset_find("trinitron"));
	obs_source_update(c->flt, d);
	obs_data_release(d);
	os_sleep_ms(60); /* a tick takes the new preset (and would set the cut) */
	pinned_frames(c, 1, &w, &h);
	double b = roll_phase(c);
	double step = b - a;
	step -= floor(step);
	int ok = a > 0.05 && a < 0.95 && step > 0.0 && step < 0.06;
	printf("  roll_hold_switch held:     phase %.4f -> %.4f across the switch (step %.4f, limit (0, 0.06)) %s\n", a, b,
	       step, ok ? "ok" : "FAIL");
	fails += !ok;
	hold_roll(c, false);
	os_sleep_ms(60);
	d = preset_data(ph_preset_find("pvm"));
	obs_source_update(c->flt, d);
	obs_data_release(d);
	os_sleep_ms(60);
	pinned_frames(c, 1, &w, &h);
	double r = roll_phase(c);
	int ok2 = r < 0.001;
	printf("  roll_hold_switch released: phase %.4f after the switch (limit 0) %s\n", r, ok2 ? "ok" : "FAIL");
	fails += !ok2;
	pin_clock(c, 0.0, -1);
	printf("roll_hold_switch: %s\n", fails ? "FAIL" : "ok");
	ph_report(c, "roll_hold_switch", !fails && !c->effect_failed, a, b, 0, step, r);
	return fails || c->effect_failed;
}

/* A settings thread rewrites every setting (random preset) every 5 ms and a hotkey thread fires events every 50 ms
 * while the main thread renders 600 frames. No crash, no NaN, no blank frame, no failed effect. */
struct stress {
	struct ph_ctx *c;
	volatile int stop;
	long updates, events;
};

static void *stress_ui(void *arg)
{
	struct stress *s = arg;
	unsigned r = 12345;
	while (!s->stop) {
		r = r * 1664525u + 1013904223u;
		obs_data_t *d = preset_data(&ph_presets[(r >> 16) % ph_preset_count]);
		obs_source_update(s->c->flt, d);
		obs_data_release(d);
		s->updates++;
		os_sleep_ms(5);
	}
	return NULL;
}

static void *stress_keys(void *arg)
{
	struct stress *s = arg;
	proc_handler_t *ph = obs_source_get_proc_handler(s->c->flt);
	unsigned n = 0;
	while (!s->stop) {
		calldata_t cd = {0};
		unsigned k = n++ % 12;
		if (k < 5) { /* power, degauss, channel and the explicit on/off */
			calldata_set_int(&cd, "event", (long long)(k == 0 ? PH_EV_POWER_TOGGLE : k));
			calldata_set_int(&cd, "bend", -1);
		} else {
			calldata_set_int(&cd, "bend", (long long)((k - 5) % PH_BEND_COUNT));
			calldata_set_bool(&cd, "down", (n / 12) % 2 == 0);
		}
		proc_handler_call(ph, "phosphor_test_event", &cd);
		calldata_free(&cd);
		s->events++;
		os_sleep_ms(50);
	}
	return NULL;
}

static int case_settings_stress(struct ph_ctx *c)
{
	struct stress s = {.c = c};
	ph_thread t1, t2;
	ph_counters_reset(c);
	if (!ph_thread_create(&t1, stress_ui, &s) || !ph_thread_create(&t2, stress_keys, &s)) {
		printf("FAIL settings_stress: could not start threads\n");
		return 1;
	}
	int n = ph_render(c, 600);
	s.stop = 1;
	ph_thread_join(t1);
	ph_thread_join(t2);
	/* leave the filter powered on with bends released for whatever runs next */
	proc_handler_t *ph = obs_source_get_proc_handler(c->flt);
	for (int b = 0; b < PH_BEND_COUNT; b++) {
		calldata_t cd = {0};
		calldata_set_int(&cd, "bend", b);
		calldata_set_bool(&cd, "down", false);
		proc_handler_call(ph, "phosphor_test_event", &cd);
		calldata_free(&cd);
	}
	printf("settings_stress: rendered %d/600, %ld updates, %ld events, blank %d nan %d\n", n, s.updates,
	       s.events, c->blank_frames, c->nan_frames);
	int ok = n == 600 && s.updates > 20 && s.events > 5 && !c->blank_frames && !c->nan_frames && !c->effect_failed;
	ph_report(c, "settings_stress", ok, c->last.mean, c->last.mean, c->last.nan, 0, 0);
	return !ok;
}

static int count_props(obs_properties_t *ps, int *found, int *missing_label)
{
	int n = 0;
	for (obs_property_t *p = obs_properties_first(ps); p; obs_property_next(&p)) {
		n++;
		const char *name = obs_property_name(p), *desc = obs_property_description(p);
		if (!desc || !strcmp(desc, name))
			(*missing_label)++; /* obs_module_text fell back to the key: no locale entry */
		if (obs_property_get_type(p) == OBS_PROPERTY_GROUP)
			n += count_props(obs_property_group_content(p), found, missing_label);
		else if (ph_param_find(name))
			(*found)++;
	}
	return n;
}

/* hotkey name "phosphor.<filter>.<suffix>" -> locale value; the description must end with it */
static const struct {
	const char *suffix, *text;
} hk_text[] = {{"power", "Power"}, {"degauss", "Degauss"}, {"channel", "Channel change"},
	       {"bend_roll", "Bend: Roll"}, {"bend_tear", "Bend: Tear"}, {"bend_burst", "Bend: Colour burst"},
	       {"bend_invert", "Bend: Invert"}, {"bend_freeze", "Bend: Line freeze"},
	       {"bend_chromafb", "Bend: Chroma feedback"}, {"bend_deflect", "Bend: Deflection"}};

static bool count_hotkey(void *data, size_t id, obs_hotkey_t *key)
{
	(void)id;
	const char *name = obs_hotkey_get_name(key), *desc = obs_hotkey_get_description(key);
	if (strncmp(name, "phosphor.", 9))
		return true;
	int *bad = (int *)data + 1;
	(*(int *)data)++;
	const char *suffix = strrchr(name, '.') + 1;
	const char *want = NULL;
	for (size_t i = 0; i < sizeof(hk_text) / sizeof(hk_text[0]); i++)
		if (!strcmp(hk_text[i].suffix, suffix))
			want = hk_text[i].text;
	size_t dl = strlen(desc), wl = want ? strlen(want) : 0;
	if (strstr(desc, "Phosphor: Phosphor:") || !want || dl < wl || strcmp(desc + dl - wl, want)) {
		printf("props: bad hotkey description '%s' for %s\n", desc, name);
		(*bad)++;
	}
	return true;
}

/* the Properties window: every param has a control with a label; defaults carry the Living room preset */
static int case_props(struct ph_ctx *c)
{
	int fails = 0, found = 0, nolabel = 0, keys[2] = {0, 0};
	obs_enum_hotkeys(count_hotkey, keys);
	obs_properties_t *ps = obs_source_properties(c->flt);
	int n = ps ? count_props(ps, &found, &nolabel) : 0;
	obs_properties_destroy(ps);
	obs_data_t *def = obs_get_source_defaults("phosphor_filter");
	char pre[64] = "";
	if (def)
		snprintf(pre, sizeof(pre), "%s", obs_data_get_string(def, "preset"));
	int tvl = def ? (int)obs_data_get_double(def, "mask_tvl") : 0;
	obs_data_release(def);
	printf("props: %d properties, %d/%zu params have a control, %d without a label, default preset '%s' tvl %d, %d hotkeys (%d bad descriptions)\n",
	       n, found, ph_param_count, nolabel, pre, tvl, keys[0], keys[1]);
	if (found != (int)ph_param_count || nolabel || strcmp(pre, "living_room") || tvl != 360 || keys[0] != 10 || keys[1])
		fails++;
	ph_report(c, "props", !fails, 0, 0, 0, 0, 0);
	return fails;
}

/* mean of R,G,B (0..1) over the whole frame */
static double frame_mean(const uint8_t *px, int w, int h)
{
	double s = 0;
	for (long i = 0, n = (long)w * h; i < n; i++)
		s += px[i * 4] + px[i * 4 + 1] + px[i * 4 + 2];
	return s / (255.0 * 3.0 * w * h);
}

/* Back on air: a white picture settles, then the source leaves every view for ~1 s (nothing renders it, libobs
 * still ticks the filter) while it changes to mid-grey. The first frame rendered after the gap is the grey
 * picture: within 3% of the settled grey mean, no flash of the white the history last held (persistence and
 * the FREEZE latch must not reach across a gap in rendering). */
static int case_return_to_air(struct ph_ctx *c)
{
	char white[1024], grey[1024];
	const char *slash = strrchr(c->media, '/');
	int dir = slash ? (int)(slash - c->media + 1) : 0;
	snprintf(white, sizeof(white), "%.*swhite.png", dir, c->media);
	snprintf(grey, sizeof(grey), "%.*sgrey.png", dir, c->media);
	ph_set_setting(c, "persistence", "0.8");
	ph_set_media(c, white);
	ph_render(c, 40);
	int w = 0, h = 0;
	const uint8_t *px = ph_grab(c, &w, &h);
	double m_white = px ? frame_mean(px, w, h) : 0;
	obs_set_output_source(0, NULL); /* off air: no view renders the source */
	ph_set_media(c, grey);
	os_sleep_ms(1000);
	px = ph_grab(c, &w, &h); /* the first render after the gap */
	double m_first = px ? frame_mean(px, w, h) : 0;
	obs_set_output_source(0, c->clip);
	ph_render(c, 60);
	px = ph_grab(c, &w, &h);
	double m_settled = px ? frame_mean(px, w, h) : 0;
	double r = m_settled > 0 ? m_first / m_settled - 1.0 : 1.0;
	printf("return_to_air: white %.4f, first frame after the gap %.4f, settled grey %.4f (%+.1f%%)\n", m_white,
	       m_first, m_settled, r * 100.0);
	int ok = px && fabs(r) <= 0.03 && m_white > m_settled && !c->blank_frames && !c->effect_failed;
	if (!ok)
		printf("FAIL: the first frame back on air is not the new picture (limit 3%%)\n");
	ph_report(c, "return_to_air", ok, m_settled, m_first, 0, 0, 0);
	return !ok;
}

/* the filter's render counters (phosphor_test_stats); 0 when the hook is missing */
static int get_stats(struct ph_ctx *c, long long *full, long long *cached)
{
	calldata_t cd = {0};
	*full = *cached = -1;
	bool ok = proc_handler_call(obs_source_get_proc_handler(c->flt), "phosphor_test_stats", &cd);
	if (ok) {
		calldata_get_int(&cd, "full", full);
		calldata_get_int(&cd, "cached", cached);
	}
	calldata_free(&cd);
	return ok;
}

/* two renders of the clip back to back inside one graphics section (as two views of one frame), each read back
 * into a malloc'd RGBA buffer; t[i] is the CPU time of render i (submission, no readback) */
static int render_pair(struct ph_ctx *c, long long pin, uint8_t *px[2], double t[2], int *w, int *h)
{
	uint32_t W = obs_source_get_width(c->clip), H = obs_source_get_height(c->clip);
	if (!W || !H) {
		printf("render_pair: source is %ux%u\n", W, H);
		return 0;
	}
	int ok = 1;
	obs_enter_graphics(); /* OBS's own views wait: only these two renders draw the frame */
	pin_clock(c, 1.0 / 60.0, pin); /* a new frame */
	gs_texrender_t *tr[2];
	for (int i = 0; i < 2; i++) {
		tr[i] = gs_texrender_create(GS_RGBA, GS_ZS_NONE);
		uint64_t t0 = os_gettime_ns();
		if (!gs_texrender_begin(tr[i], W, H)) {
			ok = 0;
			continue;
		}
		struct vec4 clear;
		vec4_zero(&clear);
		gs_clear(GS_CLEAR_COLOR, &clear, 0, 0);
		gs_ortho(0, (float)W, 0, (float)H, -100, 100);
		gs_enable_framebuffer_srgb(true);
		bool lin_was = gs_set_linear_srgb(true);
		obs_source_video_render(c->clip);
		gs_set_linear_srgb(lin_was);
		gs_enable_framebuffer_srgb(false);
		gs_texrender_end(tr[i]);
		t[i] = (double)(os_gettime_ns() - t0) / 1e6;
	}
	for (int i = 0; i < 2; i++) {
		px[i] = NULL;
		gs_stagesurf_t *ss = ok ? gs_stagesurface_create(W, H, GS_RGBA) : NULL;
		uint8_t *data;
		uint32_t ls;
		if (ss) {
			gs_stage_texture(ss, gs_texrender_get_texture(tr[i]));
			if (gs_stagesurface_map(ss, &data, &ls)) {
				px[i] = malloc((size_t)W * H * 4);
				for (uint32_t y = 0; y < H; y++)
					memcpy(px[i] + (size_t)y * W * 4, data + (size_t)y * ls, (size_t)W * 4);
				gs_stagesurface_unmap(ss);
			}
			gs_stagesurface_destroy(ss);
		}
		if (!px[i])
			ok = 0;
		gs_texrender_destroy(tr[i]);
	}
	obs_leave_graphics();
	*w = (int)W;
	*h = (int)H;
	return ok;
}

/* A source drawn twice in one frame (Studio Mode, multiview, projectors) is processed once: with the moving clip
 * and the FREEZE bend held, two renders inside one frame give identical output, the second is served from the
 * filter's output cache (it runs neither stage, so the FREEZE latch and every history advance once per frame),
 * and it costs a fraction of the first (CPU time; a sanity check only, valid with OBS closed). Each pair pins a
 * new frame on the test clock and renders inside one graphics section, so OBS's own view cannot draw between
 * them; a pair that a tick splits (full +2) is retried. */
static int case_render_twice(struct ph_ctx *c)
{
	char motion[1024];
	const char *slash = strrchr(c->media, '/');
	snprintf(motion, sizeof(motion), "%.*smotion.mp4", slash ? (int)(slash - c->media + 1) : 0, c->media);
	if (strcmp(c->media, motion))
		printf("render_twice: note: run it on motion.mp4 for a moving picture (media is %s)\n", c->media);
	hold(c, PH_BEND_FREEZE, true);
	ph_render(c, 30);
	int ok = 0, tries = 0, same = 0, w = 0, h = 0;
	long long f0 = 0, c0 = 0, f1 = 0, c1 = 0;
	double t[2] = {0, 0};
	int have_stats = get_stats(c, &f0, &c0);
	for (tries = 1; tries <= 20; tries++) {
		uint8_t *px[2] = {NULL, NULL};
		os_sleep_ms(3); /* just after a tick */
		have_stats = get_stats(c, &f0, &c0);
		int got = render_pair(c, 3000000 + tries, px, t, &w, &h);
		get_stats(c, &f1, &c1);
		same = got && !memcmp(px[0], px[1], (size_t)w * h * 4);
		free(px[0]);
		free(px[1]);
		if (!got)
			break;
		if (!have_stats || (f1 - f0 == 1 && c1 - c0 == 1)) {
			ok = 1;
			break;
		}
		os_sleep_ms(10);
	}
	hold(c, PH_BEND_FREEZE, false);
	pin_clock(c, 0.0, -1);
	double ratio = t[0] > 0 ? t[1] / t[0] : 1.0;
	printf("render_twice: try %d, outputs %s, stats %s (full +%lld, cached +%lld), render ms %.3f then %.3f "
	       "(ratio %.2f)\n",
	       tries, same ? "identical" : "DIFFER", have_stats ? "ok" : "MISSING", f1 - f0, c1 - c0, t[0], t[1],
	       ratio);
	if (!have_stats) {
		printf("FAIL: no phosphor_test_stats hook: the second render is not served from a cache\n");
		ok = 0;
	}
	if (!ok)
		printf("FAIL: no same-frame pair was served once in full and once from the cache\n");
	if (!same) {
		printf("FAIL: two renders of one frame differ\n");
		ok = 0;
	}
	if (ratio > 0.5)
		printf("WARNING: second render not much cheaper than the first (ratio %.2f; timings are noisy with OBS "
		       "open)\n",
		       ratio);
	ok = ok && !c->effect_failed;
	ph_report(c, "render_twice", ok, t[0], t[1], 0, t[0], t[1]);
	return !ok;
}

/* PH_PRESET=<id> applies that preset: every param in the filter's settings is the preset's value. */
static int case_preset_env(struct ph_ctx *c)
{
	const struct ph_preset *pr = ph_preset_find(c->preset);
	if (!pr) {
		printf("FAIL preset_env: run with PH_PRESET=<preset id> (got '%s')\n", c->preset);
		ph_report(c, "preset_env", 0, 0, 0, 0, 0, 0);
		return 1;
	}
	struct ph_params want;
	ph_preset_apply(pr, &want);
	obs_data_t *st = obs_source_get_settings(c->flt);
	int bad = 0;
	for (const struct ph_param_desc *e = ph_param_table; e->key; e++) {
		const unsigned char *at = (const unsigned char *)&want + e->offset;
		double w, got;
		if (e->type == PH_T_FLOAT) {
			float v;
			memcpy(&v, at, sizeof v);
			w = v;
			got = obs_data_get_double(st, e->key);
		} else if (e->type == PH_T_INT) {
			int v;
			memcpy(&v, at, sizeof v);
			w = v;
			got = (double)obs_data_get_int(st, e->key);
		} else {
			bool v;
			memcpy(&v, at, sizeof v);
			w = v;
			got = obs_data_get_bool(st, e->key);
		}
		if (fabs(w - got) > 1e-4) {
			if (bad < 8)
				printf("  %s: %g, preset %s has %g\n", e->key, got, pr->id, w);
			bad++;
		}
	}
	obs_data_release(st);
	printf("preset_env: %s, %d params differ from the preset\n", pr->id, bad);
	ph_report(c, "preset_env", !bad, 0, bad, 0, 0, 0);
	return bad != 0;
}

const struct ph_case ph_cases_glue[] = {
	{"props", case_props},
	{"resize", case_resize},
	{"presets_all", case_presets_all},
	{"top_rows", case_top_rows},
	{"roll_hold_switch", case_roll_hold_switch},
	{"settings_stress", case_settings_stress},
	{"return_to_air", case_return_to_air},
	{"render_twice", case_render_twice},
	{"preset_env", case_preset_env},
	{NULL, NULL},
};
