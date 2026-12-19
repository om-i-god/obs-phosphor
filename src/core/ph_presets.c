/* Phosphor — presets, tuned by eye against real CRT photos (docs/look-log.md).
 * Mask densities are chosen so the mask still shows at 1080p: a triad finer than about 3 px (TVL above ~360-400
 * at 1080p) cannot be represented there and fades to its mean. So PVM ships at 400 TVL (the low end of real
 * broadcast monitors; most PVMs are 600-800) and pc_monitor at 360 (coarser than any late-90s monitor, ~700-900).
 * On a 4K canvas, raise mask_tvl toward the real values: 4K resolves them. */
#include "ph_presets.h"
#include <string.h>

#define KV(a) a, sizeof(a) / sizeof((a)[0])

/* Living room TV is the defaults: composite, slot mask, interlaced NTSC. */
static const struct ph_kv trinitron[] = {
	{"input", PH_IN_RGB}, {"mask", PH_MASK_GRILLE}, {"mask_tvl", 350}, {"tube", PH_TUBE_TRINITRON},
	{"curvature", 0.3}, {"mask_strength", 0.55}, {"beam_min", 0.3}, {"beam_max", 0.75},
	{"damper_wires", 1}, {"halation", 0.25}, {"scan", PH_SCAN_PROGRESSIVE}, {"sharpness", 0.55},
};
static const struct ph_kv pvm[] = {
	{"input", PH_IN_RGB}, {"mask", PH_MASK_GRILLE}, {"mask_tvl", 400}, {"tube", PH_TUBE_FLAT},
	{"curvature", 0.05}, {"overscan", 0.02}, {"mask_strength", 0.45}, {"beam_min", 0.25},
	{"beam_max", 0.65}, {"spot", 0.25}, {"halation", 0.15}, {"diffusion", 0.1}, {"vignette", 0.15},
	{"corner_radius", 0.1}, {"conv_corner", 0.05}, {"scan", PH_SCAN_PROGRESSIVE}, {"sharpness", 0.6},
};
static const struct ph_kv arcade[] = {
	{"input", PH_IN_RGB}, {"scan", PH_SCAN_PROGRESSIVE}, {"mask", PH_MASK_SLOT}, {"mask_tvl", 330},
	{"mask_strength", 0.7}, {"tube", PH_TUBE_SPHERICAL}, {"curvature", 0.55}, {"corner_radius", 0.45},
	{"vignette", 0.45}, {"halation", 0.2}, {"beam_min", 0.3}, {"beam_max", 0.55}, {"conv_corner", 0.45},
	{"pincushion", 0.2}, {"picture", 0.62},
};
static const struct ph_kv portable_bw[] = {
	{"input", PH_IN_RF}, {"mono", 1}, {"mask", PH_MASK_NONE}, {"tube", PH_TUBE_SPHERICAL},
	{"curvature", 0.4}, {"corner_radius", 0.5}, {"rf_strength", 0.75}, {"persistence", 0.8},
	{"halation", 0.45}, {"diffusion", 0.35}, {"vignette", 0.5}, {"spot", 0.6}, {"overscan", 0.08},
	{"decoder", PH_DEC_NOTCH}, {"conv_corner", 0}, {"picture", 0.36}, {"brightness", 0.46},
};
static const struct ph_kv rabbit_ears[] = {
	{"input", PH_IN_RF}, {"rf_strength", 0.45}, {"picture", 0.34}, {"brightness", 0.45}, {"ghost", 0.5},
	{"ghost_dist", 0.4}, {"fine_tune", 0.2},
	{"interference", 0.25}, {"decoder", PH_DEC_NOTCH}, {"halation", 0.35}, {"spot", 0.55},
};
static const struct ph_kv vhs_sp[] = {
	{"input", PH_IN_COMPOSITE}, {"tape", 1}, {"tape_speed", PH_TAPE_SP}, {"tape_gen", 1},
	{"tape_jitter", 0.25}, {"tape_wobble", 0.25}, {"tape_dropouts", 0.15}, {"tape_noise", 0.25},
	{"tape_chroma_noise", 0.25}, {"tape_ringing", 0.3}, {"tape_headswitch", 0.3},
};
static const struct ph_kv vhs_ep3[] = {
	{"input", PH_IN_COMPOSITE}, {"tape", 1}, {"tape_speed", PH_TAPE_EP}, {"tape_gen", 3},
	{"tape_jitter", 0.55}, {"tape_wobble", 0.5}, {"tape_tracking", 0.15}, {"tape_drift", 0.3},
	{"tape_dropouts", 0.4}, {"tape_noise", 0.55}, {"tape_chroma_noise", 0.55}, {"tape_ringing", 0.5},
	{"tape_headswitch", 0.5}, {"decoder", PH_DEC_NOTCH},
};
static const struct ph_kv pal_living_room[] = {
	{"standard", PH_STD_PAL}, {"input", PH_IN_COMPOSITE}, {"decoder", PH_DEC_COMB2}, {"pal_phase", 0.1},
};
static const struct ph_kv bent_tv[] = {
	{"bend_roll", 1}, {"bend_roll_depth", 0.25}, {"bend_chromafb", 1}, {"bend_chromafb_depth", 0.3},
	{"bend_amount", 0.4}, {"input", PH_IN_COMPOSITE},
};
static const struct ph_kv pc_monitor[] = {
	{"standard", PH_STD_VGA480}, {"scan", PH_SCAN_PROGRESSIVE}, {"input", PH_IN_RGB},
	{"mask", PH_MASK_SHADOW}, {"mask_tvl", 360}, {"mask_strength", 0.65}, {"tube", PH_TUBE_FLAT},
	{"curvature", 0.08}, {"overscan", 0.02}, {"beam_min", 0.3}, {"beam_max", 0.6}, {"spot", 0.3},
	{"halation", 0.15}, {"vignette", 0.15}, {"corner_radius", 0.1}, {"persistence", 0.25},
};

const struct ph_preset ph_presets[] = {
	{"living_room", "Living room TV", NULL, 0},
	{"trinitron", "Trinitron monitor", KV(trinitron)},
	{"pvm", "Broadcast PVM", KV(pvm)},
	{"arcade", "Arcade cabinet", KV(arcade)},
	{"portable_bw", "Portable B&W", KV(portable_bw)},
	{"rabbit_ears", "Rabbit ears", KV(rabbit_ears)},
	{"vhs_sp", "VHS SP", KV(vhs_sp)},
	{"vhs_ep3", "VHS EP 3rd gen", KV(vhs_ep3)},
	{"pal_living_room", "PAL living room", KV(pal_living_room)},
	{"bent_tv", "Bent TV", KV(bent_tv)},
	{"pc_monitor", "Late-90s PC monitor", KV(pc_monitor)},
};
const size_t ph_preset_count = sizeof(ph_presets) / sizeof(ph_presets[0]);

const struct ph_preset *ph_preset_find(const char *id)
{
	if (!id)
		return NULL;
	for (size_t i = 0; i < ph_preset_count; i++)
		if (!strcmp(ph_presets[i].id, id))
			return &ph_presets[i];
	return NULL;
}

void ph_preset_apply(const struct ph_preset *pr, struct ph_params *p)
{
	ph_params_defaults(p);
	if (!pr)
		return;
	for (size_t i = 0; i < pr->n; i++) {
		const struct ph_param_desc *d = ph_param_find(pr->kv[i].key);
		if (d)
			ph_param_set(p, d, pr->kv[i].v);
	}
}
