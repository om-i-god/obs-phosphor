/* Phosphor — preset table. A preset is defaults plus a short list of overrides. */
#pragma once
#include "ph_params.h"

struct ph_kv { const char *key; double v; };
struct ph_preset { const char *id, *name; const struct ph_kv *kv; size_t n; };
extern const struct ph_preset ph_presets[];
extern const size_t ph_preset_count;
const struct ph_preset *ph_preset_find(const char *id);
void ph_preset_apply(const struct ph_preset *pr, struct ph_params *p); /* defaults, then kv */
