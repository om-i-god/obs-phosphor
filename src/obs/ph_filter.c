/* Phosphor — the OBS video filter: settings → params snapshot, tick, render orchestration.
 * Render: libobs captures the filtered source (obs_source_process_filter_begin); the signal stage's ingest pass
 * reads it straight from there (source → raster), the screen stage draws raster → CRT glass into an output
 * texture, and that is drawn to the filter's target. Later renders of the same frame (other views) draw the
 * output texture again without processing anything. */
#include <stdio.h>
#include <string.h>
#include "ph_filter.h"

static const char *ph_get_name(void *unused)
{
	(void)unused;
	return obs_module_text("Phosphor");
}

static bool get_setting(void *ctx, const char *key, double *out)
{
	obs_data_item_t *it = obs_data_item_byname((obs_data_t *)ctx, key);
	if (!it)
		return false;
	bool ok = true;
	switch (obs_data_item_gettype(it)) {
	case OBS_DATA_NUMBER:
		*out = obs_data_item_numtype(it) == OBS_DATA_NUM_INT ? (double)obs_data_item_get_int(it)
								      : obs_data_item_get_double(it);
		break;
	case OBS_DATA_BOOLEAN:
		*out = obs_data_item_get_bool(it) ? 1.0 : 0.0;
		break;
	default:
		ok = false;
	}
	obs_data_item_release(&it);
	return ok;
}

static void ph_update(void *data, obs_data_t *settings)
{
	struct ph_filter *f = data;
	struct ph_params p;
	ph_params_load(&p, get_setting, settings);
	const char *id = obs_data_get_string(settings, "preset");
	ph_mutex_lock(&f->mu);
	f->pending = p;
	/* only a different preset id is a cut: Reapply (the same id again) and every other settings change
	 * update the params without cutting */
	if (strcmp(id, f->preset_id)) {
		f->cut_req = true;
		snprintf(f->preset_id, sizeof(f->preset_id), "%s", id);
	}
	ph_mutex_unlock(&f->mu);
}

void ph_filter_trigger(struct ph_filter *f, enum ph_event ev)
{
	ph_mutex_lock(&f->mu);
	ph_events_trigger(&f->ev, ev);
	ph_mutex_unlock(&f->mu);
}

void ph_filter_hold(struct ph_filter *f, enum ph_bend b, bool down)
{
	if ((int)b < 0 || b >= PH_BEND_COUNT)
		return;
	ph_mutex_lock(&f->mu);
	ph_events_hold(&f->ev, b, down);
	ph_mutex_unlock(&f->mu);
}

/* Host-test hook: phosphor_test_event(event, bend, down). bend >= 0 holds that bend; else triggers `event`. */
static void ph_test_event(void *data, calldata_t *cd)
{
	struct ph_filter *f = data;
	long long ev = 0, bend = -1;
	bool down = false;
	calldata_get_int(cd, "event", &ev);
	calldata_get_int(cd, "bend", &bend);
	calldata_get_bool(cd, "down", &down);
	if (bend >= 0)
		ph_filter_hold(f, (enum ph_bend)bend, down);
	else if (ev >= PH_EV_POWER_TOGGLE && ev <= PH_EV_CHANNEL)
		ph_filter_trigger(f, (enum ph_event)ev);
}

/* Host-test hook: phosphor_test_clock(dt, frame). frame >= 0 pins the render clock: every render (from any
 * view or thread) sees this frame number, dt and time = frame * dt until the next call, so persistence and the
 * interlace field parity advance exactly once per call, whatever the video thread's real timing. frame < 0
 * returns to the tick's clock. */
static void ph_test_clock(void *data, calldata_t *cd)
{
	struct ph_filter *f = data;
	double dt = 0.0;
	long long frame = -1;
	calldata_get_float(cd, "dt", &dt);
	calldata_get_int(cd, "frame", &frame);
	ph_mutex_lock(&f->mu);
	f->test_clock = frame >= 0;
	f->test_dt = (float)dt;
	f->test_frame = frame >= 0 ? (uint64_t)frame : 0;
	f->gen++;
	ph_mutex_unlock(&f->mu);
}

/* Host-test hook: phosphor_test_truth(scale, gain), for the ground-truth render at scale x the canvas: the
 * highlight compensation is evaluated for the canvas's pixel size, and the light is scaled by gain so the
 * resolved pattern's peaks fit the 8-bit readback. 0, 0 = off. */
static void ph_test_truth(void *data, calldata_t *cd)
{
	struct ph_filter *f = data;
	double scale = 0.0, gain = 0.0;
	calldata_get_float(cd, "scale", &scale);
	calldata_get_float(cd, "gain", &gain);
	ph_mutex_lock(&f->mu);
	f->test_ref = (float)scale;
	f->test_gain = (float)gain;
	f->gen++;
	ph_mutex_unlock(&f->mu);
}

/* Host-test hook: phosphor_test_roll(out phase): the screen's ROLL phase as of the last render. Read on the
 * graphics thread, which is the only one that writes it. */
static void ph_test_roll(void *data, calldata_t *cd)
{
	struct ph_filter *f = data;
	obs_enter_graphics();
	double ph = ph_screen_roll(f->scr);
	obs_leave_graphics();
	calldata_set_float(cd, "phase", ph);
}

/* Host-test hook: phosphor_test_stats(out int full, out int cached): renders processed in full and renders
 * served from the per-frame output cache, since the filter was created. */
static void ph_test_stats(void *data, calldata_t *cd)
{
	struct ph_filter *f = data;
	obs_enter_graphics();
	long long full = f->n_full, cached = f->n_cached;
	obs_leave_graphics();
	calldata_set_int(cd, "full", full);
	calldata_set_int(cd, "cached", cached);
}

static void *ph_create(obs_data_t *settings, obs_source_t *source)
{
	struct ph_filter *f = bzalloc(sizeof(*f));
	f->self = source;
	ph_mutex_init(&f->mu);
	ph_params_defaults(&f->p);
	ph_events_init(&f->ev, 0x9e3779b9u ^ (uint32_t)(uintptr_t)f);
	obs_enter_graphics();
	f->sig = ph_signal_create();
	f->scr = ph_screen_create();
	/* GS_RGBA (8-bit) on purpose: it holds display-encoded picture data, not an intermediate (those are 16F) */
	f->out_tr = gs_texrender_create(GS_RGBA, GS_ZS_NONE);
	obs_leave_graphics();
	ph_update(f, settings);
	f->p = f->pending;
	proc_handler_add(obs_source_get_proc_handler(source),
			 "void phosphor_test_event(int event, int bend, bool down)", ph_test_event, f);
	proc_handler_add(obs_source_get_proc_handler(source), "void phosphor_test_clock(float dt, int frame)",
			 ph_test_clock, f);
	proc_handler_add(obs_source_get_proc_handler(source), "void phosphor_test_truth(float scale, float gain)",
			 ph_test_truth, f);
	proc_handler_add(obs_source_get_proc_handler(source), "void phosphor_test_roll(out float phase)",
			 ph_test_roll, f);
	proc_handler_add(obs_source_get_proc_handler(source), "void phosphor_test_stats(out int full, out int cached)",
			 ph_test_stats, f);
	for (int i = 0; i < PH_HOTKEY_COUNT; i++)
		f->keys[i].id = OBS_INVALID_HOTKEY_ID;
	return f;
}

static void ph_destroy(void *data)
{
	struct ph_filter *f = data;
	ph_hotkeys_unregister(f); /* no callback can reach f after this */
	obs_enter_graphics();
	ph_signal_destroy(f->sig);
	ph_screen_destroy(f->scr);
	gs_texrender_destroy(f->out_tr);
	obs_leave_graphics();
	ph_mutex_destroy(&f->mu);
	bfree(f);
}

static void ph_tick(void *data, float seconds)
{
	struct ph_filter *f = data;
	float dt = seconds < 0.0f ? 0.0f : (seconds > 0.25f ? 0.25f : seconds);
	ph_mutex_lock(&f->mu);
	f->p = f->pending;
	if (f->cut_req) { /* the new preset's params and the cut land on the same tick */
		f->cut_req = false;
		/* the screen's roll phase restarts only if ROLL is not held: a roll the performer holds on its
		 * hotkey survives the switch, as ph_events_cut keeps the held bend itself */
		f->cut = !f->ev.hold[PH_BEND_ROLL];
		ph_events_cut(&f->ev);
	}
	f->dt = dt;
	f->time += dt;
	f->frame++;
	f->gen++;
	ph_events_tick(&f->ev, dt, &f->p, &f->fx);
	ph_mutex_unlock(&f->mu);
}

/* source size of the filter's target; 0×0 when the source is empty or gone */
static void source_size(struct ph_filter *f, uint32_t *w, uint32_t *h)
{
	obs_source_t *t = obs_filter_get_target(f->self);
	*w = t ? obs_source_get_base_width(t) : 0;
	*h = t ? obs_source_get_base_height(t) : 0;
}

static void out_size(struct ph_filter *f, int render_size, uint32_t sw, uint32_t sh, uint32_t *ow, uint32_t *oh)
{
	struct obs_video_info ovi = {0};
	obs_get_video_info(&ovi);
	*ow = *oh = 0;
	if (!sw || !sh)
		return;
	ph_out_size(render_size, sw, sh, ovi.base_width, ovi.base_height, ow, oh);
}

static uint32_t ph_get_width(void *data)
{
	struct ph_filter *f = data;
	uint32_t sw, sh, ow, oh;
	source_size(f, &sw, &sh);
	ph_mutex_lock(&f->mu);
	int rs = f->p.render_size; /* the tick's copy, as render uses */
	ph_mutex_unlock(&f->mu);
	out_size(f, rs, sw, sh, &ow, &oh);
	return ow;
}

static uint32_t ph_get_height(void *data)
{
	struct ph_filter *f = data;
	uint32_t sw, sh, ow, oh;
	source_size(f, &sw, &sh);
	ph_mutex_lock(&f->mu);
	int rs = f->p.render_size; /* the tick's copy, as render uses */
	ph_mutex_unlock(&f->mu);
	out_size(f, rs, sw, sh, &ow, &oh);
	return oh;
}

/* ph_frame.draw_src: the source as libobs captured it (obs_source_process_filter_begin), drawn through the
 * signal stage's ingest effect into its raster-sized target */
static void draw_src(void *ctx, gs_effect_t *e, const char *tech, uint32_t w, uint32_t h)
{
	obs_source_process_filter_tech_end((obs_source_t *)ctx, e, w, h, tech);
}

/* draw the output texture to the filter's target (premultiplied; the picture is opaque) */
static void draw_out(gs_texture_t *out, uint32_t ow, uint32_t oh)
{
	gs_effect_t *e = obs_get_base_effect(OBS_EFFECT_DEFAULT);
	gs_effect_set_texture(gs_effect_get_param_by_name(e, "image"), out);
	gs_blend_state_push();
	gs_blend_function(GS_BLEND_ONE, GS_BLEND_INVSRCALPHA);
	while (gs_effect_loop(e, "Draw"))
		gs_draw_sprite(out, 0, ow, oh);
	gs_blend_state_pop();
}

static void ph_render(void *data, gs_effect_t *unused)
{
	(void)unused;
	struct ph_filter *f = data;
	uint32_t sw, sh, ow, oh;
	source_size(f, &sw, &sh);
	if (!sw || !sh || !obs_filter_get_parent(f->self)) { /* empty source: draw nothing */
		obs_source_skip_video_filter(f->self);
		return;
	}

	struct ph_params p;
	struct ph_fx fx;
	double time;
	float dt;
	uint64_t frame, gen;
	float test_ref, test_gain;
	bool cut;
	ph_mutex_lock(&f->mu);
	cut = f->cut;
	f->cut = false;
	p = f->p;
	fx = f->fx;
	time = f->time;
	dt = f->dt;
	frame = f->frame;
	gen = f->gen;
	if (f->test_clock) {
		dt = f->test_dt;
		frame = f->test_frame;
		time = (double)f->test_frame * (double)f->test_dt;
	}
	test_ref = f->test_ref;
	test_gain = f->test_gain;
	ph_mutex_unlock(&f->mu);
	out_size(f, p.render_size, sw, sh, &ow, &oh);
	if (!ow || !oh) {
		obs_source_skip_video_filter(f->self);
		return;
	}

	/* Like a libobs filter without OBS_SOURCE_SRGB: all textures are display-encoded values read raw, and the
	 * framebuffer never encodes on write. The stages do their own sRGB <-> linear conversion. */
	bool lin_was = gs_set_linear_srgb(false);
	bool srgb_was = gs_framebuffer_srgb_enabled();
	gs_enable_framebuffer_srgb(false);

	/* 0. a later render of the same frame (another view): the output is already made. Nothing a render depends
	 * on changes between ticks except the sizes (and the test hooks, which bump gen too). */
	const uint32_t key[4] = {sw, sh, ow, oh};
	if (f->out_ok && f->out_gen == gen && !memcmp(f->out_key, key, sizeof(key))) {
		f->n_cached++;
		draw_out(gs_texrender_get_texture(f->out_tr), ow, oh);
		gs_enable_framebuffer_srgb(srgb_was);
		gs_set_linear_srgb(lin_was);
		return;
	}
	f->out_ok = false;

	/* 1. the source, as OBS shows it (premultiplied alpha, display-encoded), captured by libobs; the signal
	 * stage's ingest pass reads it from there (draw_src) */
	if (!obs_source_process_filter_begin(f->self, GS_RGBA, OBS_NO_DIRECT_RENDERING)) {
		/* libobs already skipped the filter; send nothing else down the chain */
		gs_enable_framebuffer_srgb(srgb_was);
		gs_set_linear_srgb(lin_was);
		return;
	}

	/* OBS scales the canvas to its output: fold a downscale into the screen's response (never an upscale) */
	struct obs_video_info ovi = {0};
	float out_scale = 1.0f;
	if (obs_get_video_info(&ovi) && ovi.output_height && ovi.output_height < ovi.base_height)
		out_scale = (float)ovi.base_height / (float)ovi.output_height;

	/* 2. signal → raster → glass. A render that does not follow the previous frame's (the source was off air
	 * while libobs kept ticking) starts every history afresh, so no stale picture flashes back on. */
	bool gap = !f->rendered_once || (frame != f->last_rframe && frame != f->last_rframe + 1);
	f->rendered_once = true;
	f->last_rframe = frame;
	struct ph_frame fr = {.draw_src = draw_src, .draw_ctx = f->self, .src_w = sw, .src_h = sh, .out_w = ow,
			      .out_h = oh, .p = &p, .fx = &fx, .r = ph_raster_dims(&p), .time = time, .dt = dt,
			      .frame = frame, .ref_scale = test_ref, .out_gain = test_gain, .out_scale = out_scale,
			      .cut = cut, .gap = gap};
	gs_texture_t *raster = ph_signal_render(f->sig, &fr);
	gs_texture_t *out = NULL;
	if (raster) {
		struct vec4 clear;
		vec4_zero(&clear);
		gs_texrender_reset(f->out_tr);
		if (gs_texrender_begin(f->out_tr, ow, oh)) {
			gs_clear(GS_CLEAR_COLOR, &clear, 0.0f, 0);
			gs_ortho(0.0f, (float)ow, 0.0f, (float)oh, -100.0f, 100.0f);
			ph_screen_render(f->scr, &fr, raster);
			gs_texrender_end(f->out_tr);
			out = gs_texrender_get_texture(f->out_tr);
		}
	}

	/* 3. to the target; a failed stage (effect did not compile) falls back to the untouched source */
	if (!out) {
		gs_enable_framebuffer_srgb(srgb_was);
		gs_set_linear_srgb(lin_was);
		obs_source_skip_video_filter(f->self);
		return;
	}
	f->n_full++;
	f->out_ok = true;
	f->out_gen = gen;
	memcpy(f->out_key, key, sizeof(key));
	draw_out(out, ow, oh);
	gs_enable_framebuffer_srgb(srgb_was);
	gs_set_linear_srgb(lin_was);
}

static void ph_filter_add(void *data, obs_source_t *parent) { ph_hotkeys_register(data, parent); }

static void ph_filter_remove(void *data, obs_source_t *parent)
{
	(void)parent;
	struct ph_filter *f = data;
	ph_hotkeys_unregister(f);
	/* a bend held when the filter is removed would otherwise stay held (no release will arrive) */
	ph_mutex_lock(&f->mu);
	for (int b = 0; b < PH_BEND_COUNT; b++)
		ph_events_hold(&f->ev, (enum ph_bend)b, false);
	ph_mutex_unlock(&f->mu);
}

static obs_properties_t *ph_get_properties(void *data) { return ph_props_create(data); }

static void ph_get_defaults(obs_data_t *settings) { ph_props_defaults(settings); }

struct obs_source_info ph_filter_info = {
	.id = "phosphor_filter",
	.type = OBS_SOURCE_TYPE_FILTER,
	.output_flags = OBS_SOURCE_VIDEO,
	.get_name = ph_get_name,
	.create = ph_create,
	.destroy = ph_destroy,
	.update = ph_update,
	.filter_add = ph_filter_add,
	.filter_remove = ph_filter_remove,
	.get_properties = ph_get_properties,
	.get_defaults = ph_get_defaults,
	.get_width = ph_get_width,
	.get_height = ph_get_height,
	.video_tick = ph_tick,
	.video_render = ph_render,
};
