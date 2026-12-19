/* Phosphor — filter instance state shared by ph_filter.c, ph_props.c and ph_hotkeys.c. */
#pragma once
#include <obs-module.h>
#include <graphics/graphics.h>
#include "core/ph_params.h"
#include "core/ph_events.h"
#include "core/ph_thread.h"
#include "ph_stage.h"

#define PH_HOTKEY_COUNT (3 + PH_BEND_COUNT)

struct ph_filter;
struct ph_hotkey {
	struct ph_filter *f;
	int kind; /* 0..2: power, degauss, channel; 3+: bend index + 3 */
	obs_hotkey_id id;
};

struct ph_filter {
	obs_source_t *self;
	ph_mutex mu; /* guards pending, p, fx, time, dt, frame and ev: hotkeys, buttons and the test proc (other threads) race the tick */
	struct ph_params pending; /* written by update(); libobs runs update() of video sources on the graphics thread's video tick */
	struct ph_params p;       /* the tick's copy: render, get_width and get_height all read this one */
	struct ph_events ev;
	struct ph_fx fx;
	/* the preset id last seen by update(); a different one sets cut_req. The tick that takes the new params
	 * also drops the old bends (ph_events_cut) and sets cut, which the next render hands to the screen
	 * (ph_frame.cut): a switch of preset is a clean cut to the new set. Guarded by mu. */
	char preset_id[64];
	bool cut_req, cut;
	double time;
	float dt;
	uint64_t frame;
	/* host-test hooks (phosphor_test_clock, phosphor_test_truth), guarded by mu */
	bool test_clock;        /* render with test_dt / test_frame instead of the tick's clock */
	float test_dt;
	uint64_t test_frame;
	float test_ref, test_gain; /* see ph_frame.ref_scale / out_gain; 0 = off */
	/* graphics thread only: the frame number of the last render (any view), for ph_frame.gap */
	uint64_t last_rframe;
	bool rendered_once;
	struct ph_signal *sig;
	struct ph_screen *scr;
	/* bumped (under mu) by every tick and every test-hook call: everything a render depends on, other than the
	 * source and output sizes, changes only with it */
	uint64_t gen;
	/* per-frame output cache (graphics thread only): a source drawn more than once per frame (Studio Mode,
	 * multiview, projectors) is processed once; later renders with the same key draw out_tr again */
	gs_texrender_t *out_tr;
	bool out_ok;
	uint64_t out_gen;
	uint32_t out_key[4]; /* source w, h, output w, h */
	long long n_full, n_cached; /* renders processed / served from the cache, for the host test */
	struct ph_hotkey keys[PH_HOTKEY_COUNT];
};

/* events from any thread (hotkeys, buttons, the test proc); take the lock themselves */
void ph_filter_trigger(struct ph_filter *f, enum ph_event ev);
void ph_filter_hold(struct ph_filter *f, enum ph_bend b, bool down);

/* ph_props.c */
obs_properties_t *ph_props_create(void *data);
void ph_props_defaults(obs_data_t *settings);

/* ph_hotkeys.c */
void ph_hotkeys_register(struct ph_filter *f, obs_source_t *parent);
void ph_hotkeys_unregister(struct ph_filter *f);
