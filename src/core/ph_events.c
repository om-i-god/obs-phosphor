/* Phosphor — TV events and circuit-bend envelopes.
 * Every output is a function of continuous state, so retriggering mid-run never jumps. */
#include "ph_events.h"
#include <math.h>
#include <string.h>

#define MAX_DT 0.25f
#define OFF_V_END 0.12f   /* collapse_v 1 -> 0.004 over 0 .. 0.12 s */
#define OFF_H_END 0.30f   /* collapse_h 1 -> 0.004 over 0.12 .. 0.30 s */
#define OFF_END 2.0f      /* power decays 0.30 .. 2.0 s */
#define COLLAPSE_MIN 0.004f
#define WARM_TIME 1.2f
#define DEGAUSS_TIME 1.5f
#define DEGAUSS_RISE 0.12f
#define SNOW_RISE 0.12f
#define CHANNEL_TIME 0.35f
#define BEND_ATTACK 0.08f
#define BEND_RELEASE 0.25f
#define TWO_PI 6.28318530717958647692f

static float clamp01(float x) { return x < 0.0f ? 0.0f : (x > 1.0f ? 1.0f : x); }
static float smooth(float x) { x = clamp01(x); return x * x * (3.0f - 2.0f * x); }
static float lerpf(float a, float b, float t) { return a + (b - a) * t; }

static uint32_t xorshift(uint32_t *s)
{
	uint32_t x = *s;
	x ^= x << 13;
	x ^= x >> 17;
	x ^= x << 5;
	*s = x;
	return x;
}
static float rand01(uint32_t *s) { return (float)(xorshift(s) >> 8) * (1.0f / 16777216.0f); }

void ph_events_init(struct ph_events *e, uint32_t seed)
{
	memset(e, 0, sizeof(*e));
	e->seed = seed;
	e->rng = seed ? seed : 0x9e3779b9u;
	e->on = true;
	e->warm_t = WARM_TIME;
}

static float cur_snow(const struct ph_events *e)
{
	if (!e->ch_active) return 0.0f;
	if (e->ch_t < SNOW_RISE) return e->ch_t / SNOW_RISE;
	return clamp01(1.0f - (e->ch_t - SNOW_RISE) / (CHANNEL_TIME - SNOW_RISE));
}

static float cur_degauss(const struct ph_events *e)
{
	if (!e->dg_active) return 0.0f;
	if (e->dg_t < DEGAUSS_RISE) return e->dg_t / DEGAUSS_RISE;
	float x = clamp01((e->dg_t - DEGAUSS_RISE) / (DEGAUSS_TIME - DEGAUSS_RISE));
	return (1.0f - x) * (1.0f - x);
}

void ph_events_trigger(struct ph_events *e, enum ph_event ev)
{
	switch (ev) {
	case PH_EV_POWER_TOGGLE: e->on = !e->on; break;
	case PH_EV_POWER_OFF: e->on = false; break;
	case PH_EV_POWER_ON: e->on = true; break;
	case PH_EV_DEGAUSS:
		/* restart on the rising edge at the current level */
		e->dg_t = cur_degauss(e) * DEGAUSS_RISE;
		e->dg_active = true;
		break;
	case PH_EV_CHANNEL:
		e->ch_t = cur_snow(e) * SNOW_RISE;
		e->ch_base = e->roll;
		e->ch_span = e->roll < 1e-6f ? 1.0f : 1.0f - e->roll; /* always end on a whole picture height */
		e->ch_r = 0.0f;
		e->ch_active = true;
		break;
	}
}

void ph_events_hold(struct ph_events *e, enum ph_bend b, bool down)
{
	if ((int)b >= 0 && b < PH_BEND_COUNT) e->hold[b] = down;
}

void ph_events_cut(struct ph_events *e)
{
	for (int i = 0; i < PH_BEND_COUNT; i++) {
		if (e->hold[i]) continue;
		e->b_cur[i] = e->b_from[i] = e->b_to[i] = 0.0f;
		e->b_t[i] = e->b_dur[i] = 0.0f;
		e->auto_left[i] = 0.0f;
	}
}

static void bend_tick(struct ph_events *e, float dt, const struct ph_params *p)
{
	float amt = clamp01(p->bend_amount);
	int n_idle = 0;
	for (int i = 0; i < PH_BEND_COUNT; i++) {
		if (!(p->bend_auto && p->bend_on[i])) e->auto_left[i] = 0.0f;
		else if (e->auto_left[i] <= 0.0f) n_idle++;
	}
	/* one Poisson process at bend_rate per minute, landing on a random idle enabled bend */
	if (n_idle > 0 && p->bend_rate > 0.0f) {
		float prob = 1.0f - expf(-p->bend_rate / 60.0f * dt);
		if (rand01(&e->rng) < prob) {
			int pick = (int)(xorshift(&e->rng) % (uint32_t)n_idle);
			for (int i = 0; i < PH_BEND_COUNT; i++) {
				if (!(p->bend_auto && p->bend_on[i]) || e->auto_left[i] > 0.0f) continue;
				if (pick-- == 0) {
					e->auto_left[i] = 0.5f + 2.5f * rand01(&e->rng);
					e->seed = xorshift(&e->rng);
					break;
				}
			}
		}
	}
	for (int i = 0; i < PH_BEND_COUNT; i++) {
		/* auto on: enabled bends rest at 0 and bursts rise to depth x amount; auto off: held there */
		float lvl = p->bend_on[i] ? clamp01(p->bend_depth[i]) * amt : 0.0f;
		float tgt = p->bend_auto ? 0.0f : lvl;
		if (e->auto_left[i] > 0.0f) tgt = fmaxf(tgt, lvl);
		if (e->hold[i]) tgt = fmaxf(tgt, amt > 0.0f ? amt : 1.0f);
		tgt = clamp01(tgt);
		if (e->auto_left[i] > 0.0f) e->auto_left[i] -= dt;
		if (p->hard_glitches) {
			e->b_cur[i] = e->b_from[i] = e->b_to[i] = tgt;
			e->b_t[i] = e->b_dur[i] = 0.0f;
			continue;
		}
		if (tgt != e->b_to[i]) {
			e->b_from[i] = e->b_cur[i];
			e->b_to[i] = tgt;
			e->b_t[i] = 0.0f;
			e->b_dur[i] = tgt > e->b_cur[i] ? BEND_ATTACK : BEND_RELEASE;
		}
		e->b_t[i] += dt;
		float k = e->b_dur[i] > 0.0f ? smooth(e->b_t[i] / e->b_dur[i]) : 1.0f;
		e->b_cur[i] = lerpf(e->b_from[i], e->b_to[i], k);
	}
}

void ph_events_tick(struct ph_events *e, float dt, const struct ph_params *p, struct ph_fx *out)
{
	if (!(dt > 0.0f)) dt = 0.0f; /* also catches NaN */
	if (dt > MAX_DT) dt = MAX_DT;

	/* power: position on a 0..2 s power-off timeline, walked forward (off) or back (on) */
	e->pwr_s = e->on ? e->pwr_s - dt : e->pwr_s + dt;
	e->pwr_s = e->pwr_s < 0.0f ? 0.0f : (e->pwr_s > OFF_END ? OFF_END : e->pwr_s);
	if (!e->on) e->warm_t -= dt;
	else if (e->pwr_s <= OFF_H_END) e->warm_t += dt;
	e->warm_t = e->warm_t < 0.0f ? 0.0f : (e->warm_t > WARM_TIME ? WARM_TIME : e->warm_t);

	/* degauss */
	if (e->dg_active) {
		e->dg_t += dt;
		e->dg_phase = fmodf(e->dg_phase + TWO_PI * 4.0f * dt, TWO_PI);
		if (e->dg_t >= DEGAUSS_TIME) e->dg_active = false;
	}
	/* channel change */
	if (e->ch_active) {
		e->ch_t += dt;
		e->ch_r += dt;
		if (e->ch_r >= CHANNEL_TIME) {
			e->ch_active = false;
			e->roll = 0.0f;
		} else {
			e->roll = fmodf(e->ch_base + e->ch_span * smooth(e->ch_r / CHANNEL_TIME), 1.0f);
		}
	}

	bend_tick(e, dt, p);

	memset(out, 0, sizeof(*out));
	float s = e->pwr_s;
	out->collapse_v = s >= OFF_V_END ? COLLAPSE_MIN : lerpf(1.0f, COLLAPSE_MIN, s / OFF_V_END);
	out->collapse_h = s <= OFF_V_END ? 1.0f
			  : (s >= OFF_H_END ? COLLAPSE_MIN
					    : lerpf(1.0f, COLLAPSE_MIN, (s - OFF_V_END) / (OFF_H_END - OFF_V_END)));
	if (s <= OFF_H_END) out->power = 1.0f;
	else if (s >= OFF_END) out->power = 0.0f;
	else {
		const float k = 5.0f, floor_ = expf(-k);
		float u = (s - OFF_H_END) / (OFF_END - OFF_H_END);
		out->power = (expf(-k * u) - floor_) / (1.0f - floor_);
	}
	out->warm = smooth(e->warm_t / WARM_TIME);
	out->degauss = cur_degauss(e);
	out->degauss_phase = e->dg_phase;
	out->snow = cur_snow(e);
	out->roll = e->roll;
	for (int i = 0; i < PH_BEND_COUNT; i++) out->bend[i] = clamp01(e->b_cur[i]);
	out->seed = e->seed;
}
