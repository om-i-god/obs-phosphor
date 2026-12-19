/* TV events and bend envelopes. */
#include "check.h"
#include "core/ph_events.h"
#include <string.h>


static void zero_params(struct ph_params *p)
{
	memset(p, 0, sizeof(*p));
	for (int i = 0; i < PH_BEND_COUNT; i++)
		p->bend_depth[i] = 1.0f;
	p->bend_amount = 0.5f;
}

static void run(struct ph_events *e, struct ph_params *p, struct ph_fx *fx, float t, float dt)
{
	int n = (int)(t / dt + 0.5f);
	for (int i = 0; i < n; i++)
		ph_events_tick(e, dt, p, fx);
}

static int finite_in_range(const struct ph_fx *f)
{
	const float v[] = {f->power, f->collapse_v, f->collapse_h, f->warm, f->degauss, f->snow, f->roll};
	for (size_t i = 0; i < sizeof(v) / sizeof(v[0]); i++)
		if (!isfinite(v[i]) || v[i] < -1e-4f || v[i] > 1.0001f)
			return 0;
	if (!isfinite(f->degauss_phase))
		return 0;
	for (int i = 0; i < PH_BEND_COUNT; i++)
		if (!isfinite(f->bend[i]) || f->bend[i] < -1e-4f || f->bend[i] > 1.0001f)
			return 0;
	return 1;
}

static void power_off_sequence(void)
{
	struct ph_params p;
	struct ph_events e;
	struct ph_fx fx;
	zero_params(&p);
	ph_events_init(&e, 1);
	ph_events_tick(&e, 0.0f, &p, &fx);
	CHECK(fx.power == 1.0f && fx.collapse_v == 1.0f && fx.warm == 1.0f);
	ph_events_trigger(&e, PH_EV_POWER_OFF);
	ph_events_tick(&e, 0.12f, &p, &fx);
	CHECK(fx.collapse_v <= 0.01f);
	CHECK(fx.collapse_h > 0.9f);
	ph_events_tick(&e, 0.18f, &p, &fx);
	CHECK(fx.collapse_h <= 0.01f);
	run(&e, &p, &fx, 1.70f, 0.05f);
	CHECK(fx.power < 0.01f);

	/* toggle twice (mid-run) comes back to full power */
	ph_events_init(&e, 1);
	ph_events_trigger(&e, PH_EV_POWER_TOGGLE);
	run(&e, &p, &fx, 0.5f, 1.0f / 60.0f);
	ph_events_trigger(&e, PH_EV_POWER_TOGGLE);
	run(&e, &p, &fx, 4.0f, 1.0f / 60.0f);
	CHECK_NEAR(fx.power, 1.0, 1e-4);
	CHECK_NEAR(fx.collapse_v, 1.0, 1e-4);
	CHECK_NEAR(fx.collapse_h, 1.0, 1e-4);
	CHECK_NEAR(fx.warm, 1.0, 1e-4);

	/* OFF/ON are idempotent */
	ph_events_init(&e, 1);
	ph_events_trigger(&e, PH_EV_POWER_ON);
	ph_events_tick(&e, 0.1f, &p, &fx);
	CHECK(fx.power == 1.0f && fx.warm == 1.0f);
	ph_events_trigger(&e, PH_EV_POWER_OFF);
	run(&e, &p, &fx, 0.5f, 1.0f / 60.0f);
	ph_events_trigger(&e, PH_EV_POWER_OFF);
	run(&e, &p, &fx, 2.5f, 1.0f / 60.0f);
	CHECK(fx.power == 0.0f);
	ph_events_trigger(&e, PH_EV_POWER_OFF);
	ph_events_tick(&e, 0.1f, &p, &fx);
	CHECK(fx.power == 0.0f);
	/* power on: warm-up eases 0 -> 1 */
	ph_events_trigger(&e, PH_EV_POWER_ON);
	run(&e, &p, &fx, 2.0f, 1.0f / 60.0f);
	CHECK(fx.warm < 1.0f && fx.power > 0.99f);
	run(&e, &p, &fx, 1.4f, 1.0f / 60.0f);
	CHECK_NEAR(fx.warm, 1.0, 1e-4);
}

static void degauss_settles(void)
{
	struct ph_params p;
	struct ph_events e;
	struct ph_fx fx;
	zero_params(&p);
	ph_events_init(&e, 1);
	ph_events_trigger(&e, PH_EV_DEGAUSS);
	run(&e, &p, &fx, 0.3f, 1.0f / 60.0f);
	CHECK(fx.degauss > 0.3f);
	run(&e, &p, &fx, 1.3f, 1.0f / 60.0f);
	CHECK(fx.degauss == 0.0f);
}

static void channel_settles(void)
{
	struct ph_params p;
	struct ph_events e;
	struct ph_fx fx;
	zero_params(&p);
	ph_events_init(&e, 1);
	ph_events_trigger(&e, PH_EV_CHANNEL);
	run(&e, &p, &fx, 0.15f, 1.0f / 60.0f);
	CHECK(fx.snow > 0.5f);
	run(&e, &p, &fx, 0.35f, 1.0f / 60.0f);
	CHECK(fx.snow == 0.0f);
	CHECK_NEAR(fx.roll, 0.0, 1e-4);
}

static float wrapdist(float a, float b)
{
	float d = fabsf(a - b);
	return d > 0.5f ? 1.0f - d : d;
}

static int worst_step(float dt, int ticks, float amount, float *worst_out)
{
	struct ph_params p;
	struct ph_events e;
	struct ph_fx prev, fx;
	float worst = 0.0f;
	zero_params(&p);
	p.bend_amount = amount;
	p.bend_auto = true;
	p.bend_rate = 30.0f;
	for (int i = 0; i < PH_BEND_COUNT; i++)
		p.bend_on[i] = true;
	ph_events_init(&e, 99);
	ph_events_tick(&e, dt, &p, &prev);
	for (int i = 0; i < ticks; i++) {
		/* scripted events, including retriggers mid-run */
		if (i % 400 == 50) ph_events_trigger(&e, PH_EV_CHANNEL);
		if (i % 400 == 60) ph_events_trigger(&e, PH_EV_CHANNEL);
		if (i % 400 == 120) ph_events_trigger(&e, PH_EV_DEGAUSS);
		if (i % 400 == 130) ph_events_trigger(&e, PH_EV_DEGAUSS);
		if (i % 400 == 200) ph_events_trigger(&e, PH_EV_POWER_TOGGLE);
		if (i % 400 == 215) ph_events_trigger(&e, PH_EV_POWER_TOGGLE);
		if (i % 400 == 260) ph_events_trigger(&e, PH_EV_POWER_OFF);
		if (i % 400 == 300) ph_events_trigger(&e, PH_EV_POWER_ON);
		if (i % 400 == 320) ph_events_hold(&e, PH_BEND_TEAR, true);
		if (i % 400 == 340) ph_events_hold(&e, PH_BEND_TEAR, false);
		ph_events_tick(&e, dt, &p, &fx);
		if (!finite_in_range(&fx))
			return 0;
		float d[] = {fabsf(fx.power - prev.power), fabsf(fx.collapse_v - prev.collapse_v),
			     fabsf(fx.collapse_h - prev.collapse_h), fabsf(fx.warm - prev.warm),
			     fabsf(fx.degauss - prev.degauss), fabsf(fx.snow - prev.snow),
			     wrapdist(fx.roll, prev.roll)};
		for (size_t k = 0; k < sizeof(d) / sizeof(d[0]); k++)
			if (d[k] > worst) worst = d[k];
		for (int b = 0; b < PH_BEND_COUNT; b++) {
			float x = fabsf(fx.bend[b] - prev.bend[b]);
			if (x > worst) worst = x;
		}
		prev = fx;
	}
	*worst_out = worst;
	return 1;
}

static void continuity(void)
{
	float w;
	CHECK(worst_step(1.0f / 60.0f, 4000, 0.5f, &w));
	CHECK(w <= 0.2f);
	printf("  worst step @60: %g\n", w);
	CHECK(worst_step(1.0f / 30.0f, 2000, 0.5f, &w));
	CHECK(w <= 0.35f);
	printf("  worst step @30: %g\n", w);
}

static void continuity_full_amount(void)
{
	float w;
	CHECK(worst_step(1.0f / 60.0f, 4000, 1.0f, &w));
	CHECK(w <= 0.35f);
	printf("  worst step @60, amount 1: %g\n", w);
}

static void channel_retrigger_settles(void)
{
	struct ph_params p;
	struct ph_events e;
	struct ph_fx fx;
	zero_params(&p);
	ph_events_init(&e, 1);
	ph_events_trigger(&e, PH_EV_CHANNEL);
	run(&e, &p, &fx, 0.15f, 1.0f / 60.0f);
	CHECK(fx.roll > 0.05f && fx.roll < 0.95f);
	ph_events_trigger(&e, PH_EV_CHANNEL);
	run(&e, &p, &fx, 0.6f, 1.0f / 60.0f);
	CHECK(wrapdist(fx.roll, 0.0f) < 1e-4f);
	CHECK(fx.snow == 0.0f);
	/* and a third overlapping retrigger */
	ph_events_trigger(&e, PH_EV_CHANNEL);
	run(&e, &p, &fx, 0.2f, 1.0f / 60.0f);
	ph_events_trigger(&e, PH_EV_CHANNEL);
	run(&e, &p, &fx, 0.6f, 1.0f / 60.0f);
	CHECK(wrapdist(fx.roll, 0.0f) < 1e-4f);
}

static void bend_holds(void)
{
	struct ph_params p;
	struct ph_events e;
	struct ph_fx fx;
	zero_params(&p);
	p.bend_depth[PH_BEND_TEAR] = 0.6f;
	p.bend_on[PH_BEND_TEAR] = true;
	ph_events_init(&e, 1);
	run(&e, &p, &fx, 1.0f, 1.0f / 60.0f);
	CHECK_NEAR(fx.bend[PH_BEND_TEAR], 0.3, 1e-4); /* depth x amount */
	CHECK(fx.bend[PH_BEND_ROLL] == 0.0f);
	ph_events_hold(&e, PH_BEND_ROLL, true);
	run(&e, &p, &fx, 1.0f, 1.0f / 60.0f);
	CHECK_NEAR(fx.bend[PH_BEND_ROLL], 0.5, 1e-4); /* max(0, amount) */
	ph_events_hold(&e, PH_BEND_TEAR, true);
	run(&e, &p, &fx, 1.0f, 1.0f / 60.0f);
	CHECK_NEAR(fx.bend[PH_BEND_TEAR], 0.5, 1e-4);
	ph_events_hold(&e, PH_BEND_ROLL, false);
	run(&e, &p, &fx, 1.0f, 1.0f / 60.0f);
	CHECK(fx.bend[PH_BEND_ROLL] == 0.0f);
	/* amount 0: hold uses depth 1 */
	p.bend_amount = 0.0f;
	ph_events_hold(&e, PH_BEND_BURST, true);
	run(&e, &p, &fx, 1.0f, 1.0f / 60.0f);
	CHECK_NEAR(fx.bend[PH_BEND_BURST], 1.0, 1e-4);
	/* no auto bends when auto is off */
	p.bend_amount = 0.5f;
	p.bend_rate = 600.0f;
	ph_events_init(&e, 5);
	for (int i = 0; i < PH_BEND_COUNT; i++) p.bend_on[i] = false;
	p.bend_on[PH_BEND_INVERT] = true;
	p.bend_depth[PH_BEND_INVERT] = 0.5f;
	uint32_t s0 = 5;
	run(&e, &p, &fx, 20.0f, 1.0f / 60.0f);
	CHECK(fx.seed == s0);
	/* auto on: enabled bend rests at 0 between bursts, bursts reach depth x amount; others never move */
	p.bend_auto = true;
	float mx_other = 0, mx_inv = 0, mn_inv = 1;
	for (int i = 0; i < 1200; i++) {
		ph_events_tick(&e, 1.0f / 60.0f, &p, &fx);
		for (int b = 0; b < PH_BEND_COUNT; b++) {
			if (b == PH_BEND_INVERT) {
				if (fx.bend[b] > mx_inv) mx_inv = fx.bend[b];
				if (fx.bend[b] < mn_inv) mn_inv = fx.bend[b];
			} else if (fx.bend[b] > mx_other) mx_other = fx.bend[b];
		}
	}
	CHECK(mx_other == 0.0f);
	CHECK_NEAR(mx_inv, 0.25, 1e-4);
	CHECK(mn_inv == 0.0f);
	CHECK(fx.seed != s0);
}

static void hard_glitches_allow_steps(void)
{
	struct ph_params p;
	struct ph_events e;
	struct ph_fx fx;
	zero_params(&p);
	p.hard_glitches = true;
	p.bend_amount = 1.0f;
	ph_events_init(&e, 1);
	ph_events_hold(&e, PH_BEND_TEAR, true);
	ph_events_tick(&e, 1.0f / 60.0f, &p, &fx);
	CHECK(fx.bend[PH_BEND_TEAR] == 1.0f);
	ph_events_hold(&e, PH_BEND_TEAR, false);
	ph_events_tick(&e, 1.0f / 60.0f, &p, &fx);
	CHECK(fx.bend[PH_BEND_TEAR] == 0.0f);
	/* eased when off */
	p.hard_glitches = false;
	ph_events_hold(&e, PH_BEND_TEAR, true);
	ph_events_tick(&e, 1.0f / 60.0f, &p, &fx);
	CHECK(fx.bend[PH_BEND_TEAR] < 0.5f);
}

static void hitch_finite(void)
{
	struct ph_params p;
	struct ph_events e;
	struct ph_fx fx;
	zero_params(&p);
	p.bend_auto = true;
	p.bend_rate = 60.0f;
	for (int i = 0; i < PH_BEND_COUNT; i++) p.bend_on[i] = true;
	ph_events_init(&e, 3);
	ph_events_trigger(&e, PH_EV_CHANNEL);
	ph_events_trigger(&e, PH_EV_DEGAUSS);
	ph_events_tick(&e, 5.0f, &p, &fx);
	CHECK(finite_in_range(&fx));
	/* the 5 s stall counted as 0.25 s: snow is not done yet or just done, never garbage */
	ph_events_trigger(&e, PH_EV_POWER_OFF);
	ph_events_tick(&e, 5.0f, &p, &fx);
	CHECK(finite_in_range(&fx));
	CHECK(fx.collapse_v < 1.0f && fx.power == 1.0f);
	ph_events_tick(&e, -1.0f, &p, &fx);
	CHECK(finite_in_range(&fx));
	ph_events_tick(&e, NAN, &p, &fx);
	CHECK(finite_in_range(&fx));
}

static void deterministic(void)
{
	struct ph_params p;
	struct ph_events a, b;
	struct ph_fx fa, fb;
	zero_params(&p);
	p.bend_auto = true;
	p.bend_rate = 30.0f;
	for (int i = 0; i < PH_BEND_COUNT; i++) p.bend_on[i] = true;
	ph_events_init(&a, 1234);
	ph_events_init(&b, 1234);
	for (int i = 0; i < 3000; i++) {
		if (i == 100) { ph_events_trigger(&a, PH_EV_CHANNEL); ph_events_trigger(&b, PH_EV_CHANNEL); }
		ph_events_tick(&a, 1.0f / 60.0f, &p, &fa);
		ph_events_tick(&b, 1.0f / 60.0f, &p, &fb);
		CHECK(memcmp(&fa, &fb, sizeof(fa)) == 0);
	}
	CHECK(fa.seed != 1234);
}

/* a preset switch is a cut: a bend the old preset had on is gone on the next tick, not released over 0.25 s
 * (a rolling bend left on would keep the new preset's picture rolling); a held hotkey bend stays */
static void cut_drops_bends(void)
{
	struct ph_params p;
	struct ph_events e;
	struct ph_fx fx;
	zero_params(&p);
	ph_events_init(&e, 7);
	p.bend_on[PH_BEND_ROLL] = true;
	p.bend_on[PH_BEND_TEAR] = true;
	ph_events_hold(&e, PH_BEND_INVERT, true);
	run(&e, &p, &fx, 1.0f, 1.0f / 60.0f);
	CHECK(fx.bend[PH_BEND_ROLL] > 0.4f && fx.bend[PH_BEND_INVERT] > 0.4f);
	zero_params(&p);
	ph_events_cut(&e);
	ph_events_tick(&e, 1.0f / 60.0f, &p, &fx);
	CHECK(fx.bend[PH_BEND_ROLL] == 0.0f);
	CHECK(fx.bend[PH_BEND_TEAR] == 0.0f);
	CHECK(fx.bend[PH_BEND_INVERT] > 0.4f);
	/* a cut onto a preset with the bend on attacks it as usual */
	p.bend_on[PH_BEND_ROLL] = true;
	ph_events_cut(&e);
	run(&e, &p, &fx, 0.5f, 1.0f / 60.0f);
	CHECK(fx.bend[PH_BEND_ROLL] > 0.4f);
}

int main(void)
{
	power_off_sequence();
	degauss_settles();
	channel_settles();
	continuity();
	continuity_full_amount();
	channel_retrigger_settles();
	bend_holds();
	hard_glitches_allow_steps();
	hitch_finite();
	deterministic();
	cut_drops_bends();
	CHECK_DONE("events");
}
