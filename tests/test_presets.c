#include "check.h"
#include "core/ph_presets.h"
#include <ctype.h>
#include <string.h>

static int has_ci(const char *s, const char *needle)
{
	size_t n = strlen(needle);
	for (; *s; s++) {
		size_t i = 0;
		while (i < n && s[i] && tolower((unsigned char)s[i]) == needle[i]) i++;
		if (i == n) return 1;
	}
	return 0;
}

int main(void)
{
	static const char *ids[] = {"living_room", "trinitron", "pvm", "arcade", "portable_bw", "rabbit_ears",
				    "vhs_sp", "vhs_ep3", "pal_living_room", "bent_tv", "pc_monitor"};
	static const char *names[] = {"Living room TV", "Trinitron monitor", "Broadcast PVM", "Arcade cabinet",
				      "Portable B&W", "Rabbit ears", "VHS SP", "VHS EP 3rd gen", "PAL living room",
				      "Bent TV", "Late-90s PC monitor"};
	CHECK(ph_preset_count == 11);

	/* ids_unique + names_exact */
	for (size_t i = 0; i < ph_preset_count; i++) {
		CHECK(strcmp(ph_presets[i].id, ids[i]) == 0);
		CHECK(strcmp(ph_presets[i].name, names[i]) == 0);
		for (size_t j = i + 1; j < ph_preset_count; j++) CHECK(strcmp(ph_presets[i].id, ph_presets[j].id) != 0);
		CHECK(ph_preset_find(ph_presets[i].id) == &ph_presets[i]);
		/* no_forbidden_names: the reference offline tool's product and maker names, stored reversed so they
		 * never appear in the repo as text */
		for (int k = 0; k < 2; k++) {
			static const char *const rev[2] = {"ezalg", "dlrowecaf"};
			char nm[16];
			size_t n = strlen(rev[k]);
			for (size_t c = 0; c < n; c++)
				nm[c] = rev[k][n - 1 - c];
			nm[n] = 0;
			CHECK(!has_ci(ph_presets[i].id, nm) && !has_ci(ph_presets[i].name, nm));
		}
	}
	CHECK(ph_preset_find("nope") == NULL);

	/* kv_keys_exist_and_in_range */
	for (size_t i = 0; i < ph_preset_count; i++)
		for (size_t k = 0; k < ph_presets[i].n; k++) {
			const struct ph_param_desc *d = ph_param_find(ph_presets[i].kv[k].key);
			CHECK(d != NULL);
			if (d) CHECK(ph_presets[i].kv[k].v >= d->min && ph_presets[i].kv[k].v <= d->max);
		}

	/* default_is_living_room */
	struct ph_params a, b;
	ph_params_defaults(&a);
	ph_preset_apply(ph_preset_find("living_room"), &b);
	CHECK(memcmp(&a, &b, sizeof a) == 0);
	CHECK(ph_presets[0].n == 0);

	/* clean_presets_have_no_bends */
	for (size_t i = 0; i < ph_preset_count; i++) {
		struct ph_params p;
		ph_preset_apply(&ph_presets[i], &p);
		int vhs = !strcmp(ph_presets[i].id, "vhs_sp") || !strcmp(ph_presets[i].id, "vhs_ep3");
		int bent = !strcmp(ph_presets[i].id, "bent_tv");
		if (!vhs) CHECK(!p.tape);
		if (!bent) for (int k = 0; k < PH_BEND_COUNT; k++) CHECK(!p.bend_on[k]);
		CHECK(!p.bend_auto && !p.hard_glitches);
	}
	struct ph_params bt;
	ph_preset_apply(ph_preset_find("bent_tv"), &bt);
	int n = 0;
	for (int k = 0; k < PH_BEND_COUNT; k++) n += bt.bend_on[k];
	CHECK(n == 2);

	CHECK_DONE("presets");
}
