/* Phosphor — TV events (power, degauss, channel change) and circuit-bend envelopes. */
#pragma once
#include "ph_params.h"

enum ph_event { PH_EV_POWER_TOGGLE, PH_EV_POWER_OFF, PH_EV_POWER_ON, PH_EV_DEGAUSS, PH_EV_CHANNEL };
struct ph_fx {
  float power;      /* 1 on … 0 off: overall beam */
  float collapse_v, collapse_h;  /* raster scale 1 = full, → ~0.004 line / dot */
  float warm;       /* 0..1 power-on warm-up bloom */
  float degauss, degauss_phase;  /* envelope 0..1, phase radians */
  float snow;       /* 0..1 channel-change snow */
  float roll;       /* vertical roll offset, picture heights, wraps [0,1) */
  float bend[PH_BEND_COUNT];     /* eased effective depth 0..1 (hold, toggle×depth, auto) */
  uint32_t seed;    /* changes only when a new random event starts */
};
struct ph_events {
  uint32_t seed, rng;
  bool on;                         /* power target */
  float pwr_s, warm_t;             /* power-off timeline position (0 on .. 2 off), warm-up clock */
  bool dg_active; float dg_t, dg_phase;
  bool ch_active; float ch_t, ch_r, ch_base, ch_span, roll;
  bool hold[PH_BEND_COUNT];
  float b_from[PH_BEND_COUNT], b_to[PH_BEND_COUNT], b_t[PH_BEND_COUNT], b_dur[PH_BEND_COUNT],
      b_cur[PH_BEND_COUNT], auto_left[PH_BEND_COUNT];
};
void ph_events_init(struct ph_events *e, uint32_t seed);
void ph_events_trigger(struct ph_events *e, enum ph_event ev);
void ph_events_hold(struct ph_events *e, enum ph_bend b, bool down);
/* preset switch: bends not held by a hotkey drop to 0 at once (no release ramp, auto bursts end); the next tick
 * attacks whatever the new params turn on */
void ph_events_cut(struct ph_events *e);
void ph_events_tick(struct ph_events *e, float dt, const struct ph_params *p, struct ph_fx *out);
