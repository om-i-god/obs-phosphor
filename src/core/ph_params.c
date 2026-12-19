/* Phosphor — parameter descriptor table, load/clamp, raster dims, persistence and interlace math. */
#include "ph_params.h"
#include <math.h>
#include <string.h>

#define F(k, mn, mx, df) {#k, PH_T_FLOAT, mn, mx, df, offsetof(struct ph_params, k)}
#define I(k, mn, mx, df) {#k, PH_T_INT, mn, mx, df, offsetof(struct ph_params, k)}
#define B(k, df) {#k, PH_T_BOOL, 0, 1, df, offsetof(struct ph_params, k)}
#define BEND(n, i) \
	{"bend_" #n, PH_T_BOOL, 0, 1, 0, offsetof(struct ph_params, bend_on) + (i) * sizeof(bool)}, \
	{"bend_" #n "_depth", PH_T_FLOAT, 0, 1, 0.5f, offsetof(struct ph_params, bend_depth) + (i) * sizeof(float)}

/* Defaults reproduce the "Living room TV" preset: composite, slot mask, interlaced NTSC, nothing bent. */
const struct ph_param_desc ph_param_table[] = {
	/* signal */
	I(standard, 0, PH_STD_XGA768, PH_STD_NTSC),
	I(scan, 0, PH_SCAN_DOUBLED, PH_SCAN_INTERLACED),
	I(aspect, 0, PH_ASPECT_169, PH_ASPECT_43_PILLAR),
	I(input, 0, PH_IN_RF, PH_IN_COMPOSITE),
	I(decoder, 0, PH_DEC_COMB3, PH_DEC_COMB2),
	F(pal_phase, 0, 1, 0),
	F(rf_strength, 0, 1, 1),
	F(ghost, 0, 1, 0),
	F(ghost_dist, 0, 1, 0.3f),
	F(fine_tune, -1, 1, 0),
	F(interference, 0, 1, 0),
	B(mono, 0),
	/* tape */
	B(tape, 0),
	I(tape_speed, 0, PH_TAPE_EP, PH_TAPE_SP),
	I(tape_gen, 1, 5, 1),
	F(tape_jitter, 0, 1, 0.3f),
	F(tape_wobble, 0, 1, 0.3f),
	F(tape_tracking, -1, 1, 0),
	F(tape_drift, 0, 1, 0),
	F(tape_dropouts, 0, 1, 0.2f),
	F(tape_noise, 0, 1, 0.3f),
	F(tape_chroma_noise, 0, 1, 0.3f),
	F(tape_ringing, 0, 1, 0.3f),
	F(tape_headswitch, 0, 1, 0.3f),
	/* bends, in enum order */
	BEND(roll, PH_BEND_ROLL),
	BEND(tear, PH_BEND_TEAR),
	BEND(burst, PH_BEND_BURST),
	BEND(invert, PH_BEND_INVERT),
	BEND(freeze, PH_BEND_FREEZE),
	BEND(chromafb, PH_BEND_CHROMAFB),
	BEND(deflect, PH_BEND_DEFLECT),
	B(bend_auto, 0),
	F(bend_rate, 0, 30, 4),
	F(bend_amount, 0, 1, 0.5f),
	B(hard_glitches, 0),
	/* beam + phosphor */
	F(beam_min, 0, 1, 0.35f),
	F(beam_max, 0, 1, 0.8f),
	F(spot, 0, 1, 0.4f),
	F(persistence, 0, 1, 0.5f),
	/* mask */
	I(mask, 0, PH_MASK_NONE, PH_MASK_SLOT),
	F(mask_tvl, 250, 900, 360),
	F(mask_strength, 0, 1, 0.6f),
	B(damper_wires, 1),
	/* glass */
	F(halation, 0, 1, 0.3f),
	F(diffusion, 0, 1, 0.2f),
	F(conv_h, -1, 1, 0),
	F(conv_v, -1, 1, 0),
	F(conv_corner, -1, 1, 0.2f),
	I(tube, 0, PH_TUBE_SPHERICAL, PH_TUBE_SPHERICAL),
	F(curvature, 0, 1, 0.25f),
	F(overscan, 0, 0.15f, 0.06f),
	F(corner_radius, 0, 1, 0.3f),
	F(vignette, 0, 1, 0.3f),
	F(pincushion, 0, 1, 0.1f),
	F(hum, 0, 1, 0),
	F(purity, 0, 1, 0),
	/* TV knobs: 0.5 is neutral, the signal stage maps them */
	F(brightness, 0, 1, 0.5f),
	F(picture, 0, 1, 0.5f),
	F(color, 0, 1, 0.5f),
	F(tint, 0, 1, 0.5f),
	F(sharpness, 0, 1, 0.5f),
	/* output */
	I(quality, 0, PH_Q_LIGHT, PH_Q_FULL),
	I(render_size, 0, PH_RS_SOURCE, PH_RS_CANVAS),
	{NULL, PH_T_INT, 0, 0, 0, 0},
};
const size_t ph_param_count = sizeof(ph_param_table) / sizeof(ph_param_table[0]) - 1;

static void store(struct ph_params *p, const struct ph_param_desc *d, double v)
{
	unsigned char *at = (unsigned char *)p + d->offset;
	if (!(v == v))
		v = d->def;
	if (v < d->min)
		v = d->min;
	if (v > d->max)
		v = d->max;
	switch (d->type) {
	case PH_T_FLOAT: {
		float f = (float)v;
		memcpy(at, &f, sizeof f);
		break;
	}
	case PH_T_INT: {
		int i = (int)floor(v + 0.5);
		memcpy(at, &i, sizeof i);
		break;
	}
	case PH_T_BOOL: {
		bool b = v >= 0.5;
		memcpy(at, &b, sizeof b);
		break;
	}
	}
}

void ph_param_set(struct ph_params *p, const struct ph_param_desc *d, double v) { store(p, d, v); }

void ph_params_defaults(struct ph_params *p)
{
	memset(p, 0, sizeof(*p));
	for (const struct ph_param_desc *d = ph_param_table; d->key; d++)
		store(p, d, d->def);
}

void ph_params_load(struct ph_params *p, ph_get_fn get, void *ctx)
{
	ph_params_defaults(p);
	if (!get)
		return;
	for (const struct ph_param_desc *d = ph_param_table; d->key; d++) {
		double v;
		if (get(ctx, d->key, &v))
			store(p, d, v);
	}
}

struct ph_raster ph_raster_dims(const struct ph_params *p)
{
	struct ph_raster r = {0};
	int content = 0;
	switch (p->standard) {
	case PH_STD_PAL:
	case PH_STD_NTSC: {
		bool pal = p->standard == PH_STD_PAL;
		int full = pal ? 576 : 480;
		r.field_rate = pal ? 50.0f : 59.94f;
		r.interlaced = p->scan == PH_SCAN_INTERLACED;
		r.doubled = p->scan == PH_SCAN_DOUBLED;
		content = r.interlaced ? full : full / 2;
		r.lines = r.doubled ? full : content;
		break;
	}
	case PH_STD_SVGA600:
		r.lines = content = 600;
		r.field_rate = 59.94f;
		break;
	case PH_STD_XGA768:
		r.lines = content = 768;
		r.field_rate = 60.0f;
		break;
	default:
		r.lines = content = 480;
		r.field_rate = 59.94f;
		break;
	}
	/* "lines" is what the raster draws; visible content lines drive the RGB/S-Video sample count */
	if (r.doubled)
		content = r.lines / 2;
	if ((p->input == PH_IN_COMPOSITE || p->input == PH_IN_RF) &&
	    (p->standard == PH_STD_NTSC || p->standard == PH_STD_PAL)) {
		r.samples = p->standard == PH_STD_PAL ? 922 : 754;
	} else {
		double asp = p->aspect == PH_ASPECT_169 ? 16.0 / 9.0 : 4.0 / 3.0;
		r.samples = (int)floor(content * asp + 0.5);
	}
	return r;
}

void ph_out_size(int render_size, uint32_t sw, uint32_t sh, uint32_t cw, uint32_t ch, uint32_t *ow, uint32_t *oh)
{
	*ow = sw;
	*oh = sh;
	if (!sw || !sh || render_size != PH_RS_CANVAS || !cw || !ch)
		return;
	double s = fmin((double)cw / sw, (double)ch / sh);
	if (s > 1.0) {
		*ow = (uint32_t)floor(sw * s) & ~1u;
		*oh = (uint32_t)floor(sh * s) & ~1u;
	}
}

float ph_persist_keep(float persistence, float dt, int channel)
{
	static const float tau[3] = {0.030f, 0.036f, 0.012f};
	if (persistence <= 0.0f)
		return 0.0f;
	if (channel < 0 || channel > 2)
		channel = 1;
	return expf(-dt / (persistence * tau[channel]));
}

float ph_interlace_mix(float frame_dt, float field_rate)
{
	float lo = 1.25f / field_rate, hi = 1.9f / field_rate;
	if (frame_dt <= lo)
		return 1.0f;
	if (frame_dt >= hi)
		return 0.0f;
	float t = (frame_dt - lo) / (hi - lo);
	return 1.0f - t * t * (3.0f - 2.0f * t);
}

const struct ph_param_desc *ph_param_find(const char *key)
{
	for (const struct ph_param_desc *d = ph_param_table; d->key; d++)
		if (!strcmp(d->key, key))
			return d;
	return NULL;
}
