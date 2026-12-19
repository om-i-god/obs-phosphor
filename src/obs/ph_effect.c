#include <stdio.h>
#include <string.h>
#include "ph_stage.h"

gs_effect_t *ph_effect_load(const char *file)
{
	char rel[256];
	snprintf(rel, sizeof(rel), "effects/%s", file);
	char *path = obs_module_file(rel);
	char *err = NULL;
	gs_effect_t *e = path ? gs_effect_create_from_file(path, &err) : NULL;
	if (!e)
		blog(LOG_WARNING, "[phosphor] effect failed: %s: %s", file, err ? err : (path ? "?" : "file not found"));
	bfree(err);
	bfree(path);
	return e;
}

void ph_ueffect_load(struct ph_ueffect *ue, const char *file, const char *const *names, int n)
{
	memset(ue, 0, sizeof(*ue));
	ue->file = file;
	ue->names = names;
	ue->n = n > 64 ? 64 : n;
	ue->e = ph_effect_load(file);
	for (int i = 0; ue->e && i < ue->n; i++) {
		ue->u[i] = gs_effect_get_param_by_name(ue->e, names[i]);
		if (ue->u[i])
			ue->present |= 1ull << i;
	}
}

void ph_ueffect_destroy(struct ph_ueffect *ue)
{
	gs_effect_destroy(ue->e);
	memset(ue, 0, sizeof(*ue));
}

void ph_ueffect_check(struct ph_ueffect *ue, const char *tech)
{
	uint64_t unset = ue->present & ~ue->set, absent = ue->set & ~ue->present;
	ue->set = 0;
	if (ue->warned || (!unset && !absent))
		return;
	ue->warned = true;
	for (int i = 0; i < ue->n; i++) {
		if (unset & (1ull << i))
			blog(LOG_WARNING, "[phosphor] %s:%s: uniform '%s' not set", ue->file, tech, ue->names[i]);
		if (absent & (1ull << i))
			blog(LOG_WARNING, "[phosphor] %s:%s: no uniform '%s'", ue->file, tech, ue->names[i]);
	}
}
