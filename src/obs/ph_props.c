/* Phosphor — Properties UI. Ranges and defaults come from ph_param_table; this file only holds labels' keys,
 * group membership and enum item names. Visible text lives in data/locale/en-US.ini, keyed by param key. */
#include <stdio.h>
#include <string.h>
#include "ph_filter.h"
#include "core/ph_presets.h"

enum { G_PICTURE, G_SIGNAL, G_TAPE, G_BEND, G_TUBE, G_MASK, G_GLASS, G_PERF, G_COUNT };
static const char *const group_names[G_COUNT] = {"Group.picture", "Group.signal", "Group.tape", "Group.bend",
						 "Group.tube",    "Group.mask",   "Group.glass", "Group.perf"};

/* group order = UI order; within a group, row order = UI order. The label is obs_module_text(key). */
static const struct {
	int group;
	const char *key;
} rows[] = {
	{G_PICTURE, "brightness"}, {G_PICTURE, "picture"}, {G_PICTURE, "color"}, {G_PICTURE, "tint"},
	{G_PICTURE, "sharpness"},

	{G_SIGNAL, "standard"}, {G_SIGNAL, "scan"}, {G_SIGNAL, "aspect"}, {G_SIGNAL, "input"},
	{G_SIGNAL, "decoder"}, {G_SIGNAL, "pal_phase"}, {G_SIGNAL, "rf_strength"}, {G_SIGNAL, "ghost"},
	{G_SIGNAL, "ghost_dist"}, {G_SIGNAL, "fine_tune"}, {G_SIGNAL, "interference"}, {G_SIGNAL, "mono"},

	{G_TAPE, "tape"}, {G_TAPE, "tape_speed"}, {G_TAPE, "tape_gen"}, {G_TAPE, "tape_jitter"},
	{G_TAPE, "tape_wobble"}, {G_TAPE, "tape_tracking"}, {G_TAPE, "tape_drift"}, {G_TAPE, "tape_dropouts"},
	{G_TAPE, "tape_noise"}, {G_TAPE, "tape_chroma_noise"}, {G_TAPE, "tape_ringing"},
	{G_TAPE, "tape_headswitch"},

	{G_BEND, "bend_roll"}, {G_BEND, "bend_roll_depth"}, {G_BEND, "bend_tear"}, {G_BEND, "bend_tear_depth"},
	{G_BEND, "bend_burst"}, {G_BEND, "bend_burst_depth"}, {G_BEND, "bend_invert"},
	{G_BEND, "bend_invert_depth"}, {G_BEND, "bend_freeze"}, {G_BEND, "bend_freeze_depth"},
	{G_BEND, "bend_chromafb"}, {G_BEND, "bend_chromafb_depth"}, {G_BEND, "bend_deflect"},
	{G_BEND, "bend_deflect_depth"}, {G_BEND, "bend_auto"}, {G_BEND, "bend_rate"}, {G_BEND, "bend_amount"},
	{G_BEND, "hard_glitches"},

	{G_TUBE, "beam_min"}, {G_TUBE, "beam_max"}, {G_TUBE, "spot"}, {G_TUBE, "persistence"}, {G_TUBE, "tube"},
	{G_TUBE, "curvature"}, {G_TUBE, "overscan"}, {G_TUBE, "corner_radius"}, {G_TUBE, "pincushion"},

	{G_MASK, "mask"}, {G_MASK, "mask_tvl"}, {G_MASK, "mask_strength"}, {G_MASK, "damper_wires"},

	{G_GLASS, "halation"}, {G_GLASS, "diffusion"}, {G_GLASS, "conv_h"}, {G_GLASS, "conv_v"},
	{G_GLASS, "conv_corner"}, {G_GLASS, "vignette"}, {G_GLASS, "hum"}, {G_GLASS, "purity"},

	{G_PERF, "quality"}, {G_PERF, "render_size"},
};

/* enum params are int lists; item text keys are "<param>.<n>" */
static const struct {
	const char *key;
	int count;
} enums[] = {
	{"standard", 5}, {"scan", 3}, {"aspect", 3}, {"input", 4}, {"decoder", 3},
	{"tape_speed", 3}, {"mask", 4}, {"tube", 3}, {"quality", 2}, {"render_size", 2},
};

static int enum_count(const char *key)
{
	for (size_t i = 0; i < sizeof(enums) / sizeof(enums[0]); i++)
		if (!strcmp(enums[i].key, key))
			return enums[i].count;
	return 0;
}

static void add_row(obs_properties_t *gp, const struct ph_param_desc *d)
{
	const char *label = obs_module_text(d->key);
	int n = enum_count(d->key);
	if (n) {
		obs_property_t *l = obs_properties_add_list(gp, d->key, label, OBS_COMBO_TYPE_LIST,
							    OBS_COMBO_FORMAT_INT);
		for (int i = 0; i < n; i++) {
			char item[96];
			snprintf(item, sizeof(item), "%s.%d", d->key, i);
			obs_property_list_add_int(l, obs_module_text(item), i);
		}
		return;
	}
	switch (d->type) {
	case PH_T_BOOL:
		obs_properties_add_bool(gp, d->key, label);
		break;
	case PH_T_INT:
		obs_properties_add_int_slider(gp, d->key, label, (int)d->min, (int)d->max, 1);
		break;
	case PH_T_FLOAT: {
		float range = d->max - d->min;
		double step = range > 100 ? 10.0 : range > 10 ? 0.5 : range <= 0.2f ? 0.005 : 0.01;
		obs_properties_add_float_slider(gp, d->key, label, d->min, d->max, step);
		break;
	}
	}
}

/* write every param into settings (what selecting a preset does) */
static void write_params(obs_data_t *s, const struct ph_params *p, bool as_default)
{
	for (const struct ph_param_desc *d = ph_param_table; d->key; d++) {
		const unsigned char *at = (const unsigned char *)p + d->offset;
		switch (d->type) {
		case PH_T_FLOAT: {
			float v;
			memcpy(&v, at, sizeof v);
			if (as_default)
				obs_data_set_default_double(s, d->key, (double)v);
			else
				obs_data_set_double(s, d->key, (double)v);
			break;
		}
		case PH_T_INT: {
			int v;
			memcpy(&v, at, sizeof v);
			if (as_default)
				obs_data_set_default_int(s, d->key, v);
			else
				obs_data_set_int(s, d->key, v);
			break;
		}
		case PH_T_BOOL: {
			bool v;
			memcpy(&v, at, sizeof v);
			if (as_default)
				obs_data_set_default_bool(s, d->key, v);
			else
				obs_data_set_bool(s, d->key, v);
			break;
		}
		}
	}
}

static void apply_preset(obs_data_t *settings, const char *id)
{
	const struct ph_preset *pr = ph_preset_find(id);
	if (!pr)
		return;
	struct ph_params p;
	ph_preset_apply(pr, &p); /* defaults, then the preset's overrides */
	write_params(settings, &p, false);
	obs_data_set_string(settings, "preset_applied", id);
}

/* The Properties window may run every modified callback when it opens; only act on a real change. */
static bool preset_changed(void *priv, obs_properties_t *props, obs_property_t *prop, obs_data_t *settings)
{
	(void)priv;
	(void)props;
	(void)prop;
	const char *id = obs_data_get_string(settings, "preset");
	if (!strcmp(id, obs_data_get_string(settings, "preset_applied")))
		return false;
	apply_preset(settings, id);
	return true;
}

static bool reapply_clicked(obs_properties_t *props, obs_property_t *prop, void *priv)
{
	(void)props;
	(void)prop;
	struct ph_filter *f = priv;
	if (!f)
		return false;
	obs_data_t *s = obs_source_get_settings(f->self);
	apply_preset(s, obs_data_get_string(s, "preset"));
	obs_source_update(f->self, s);
	obs_data_release(s);
	return true;
}

static bool power_clicked(obs_properties_t *props, obs_property_t *prop, void *priv)
{
	(void)props;
	(void)prop;
	if (priv)
		ph_filter_trigger(priv, PH_EV_POWER_TOGGLE);
	return false; /* no refresh */
}

static bool degauss_clicked(obs_properties_t *props, obs_property_t *prop, void *priv)
{
	(void)props;
	(void)prop;
	if (priv)
		ph_filter_trigger(priv, PH_EV_DEGAUSS);
	return false;
}

static bool channel_clicked(obs_properties_t *props, obs_property_t *prop, void *priv)
{
	(void)props;
	(void)prop;
	if (priv)
		ph_filter_trigger(priv, PH_EV_CHANNEL);
	return false;
}

obs_properties_t *ph_props_create(void *data)
{
	obs_properties_t *props = obs_properties_create();

	obs_property_t *pl = obs_properties_add_list(props, "preset", obs_module_text("preset"), OBS_COMBO_TYPE_LIST,
						     OBS_COMBO_FORMAT_STRING);
	for (size_t i = 0; i < ph_preset_count; i++)
		obs_property_list_add_string(pl, obs_module_text(ph_presets[i].id), ph_presets[i].id);
	obs_property_set_modified_callback2(pl, preset_changed, NULL);
	obs_properties_add_button2(props, "preset_reapply", obs_module_text("preset_reapply"), reapply_clicked, data);

	obs_properties_add_button2(props, "btn_power", obs_module_text("btn_power"), power_clicked, data);
	obs_properties_add_button2(props, "btn_degauss", obs_module_text("btn_degauss"), degauss_clicked, data);
	obs_properties_add_button2(props, "btn_channel", obs_module_text("btn_channel"), channel_clicked, data);

	for (int g = 0; g < G_COUNT; g++) {
		obs_properties_t *gp = obs_properties_create();
		for (size_t i = 0; i < sizeof(rows) / sizeof(rows[0]); i++) {
			if (rows[i].group != g)
				continue;
			const struct ph_param_desc *d = ph_param_find(rows[i].key);
			if (d)
				add_row(gp, d);
			else
				blog(LOG_WARNING, "[phosphor] no param for property row '%s'", rows[i].key);
		}
		obs_properties_add_group(props, group_names[g], obs_module_text(group_names[g]), OBS_GROUP_NORMAL, gp);
	}
	return props;
}

void ph_props_defaults(obs_data_t *settings)
{
	struct ph_params p;
	ph_params_defaults(&p);
	write_params(settings, &p, true);
	obs_data_set_default_string(settings, "preset", "living_room");
	obs_data_set_default_string(settings, "preset_applied", "living_room");
}
