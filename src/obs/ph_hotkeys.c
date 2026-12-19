/* Phosphor — per-instance hotkeys. Power / Degauss / Channel change fire on press; bends are momentary.
 * libobs marks every filter source private, and obs_hotkey_register_source refuses private sources, so the
 * hotkeys are registered on the filter's parent source when the filter is added to it (OBS then saves the
 * bindings with that source). Hotkey names carry the filter's own name so two instances on one source differ. */
#include <stdio.h>
#include <string.h>
#include "ph_filter.h"

static const char *const bend_names[PH_BEND_COUNT] = {"roll", "tear", "burst", "invert", "freeze", "chromafb",
						      "deflect"};

static void on_key(void *data, obs_hotkey_id id, obs_hotkey_t *hotkey, bool pressed)
{
	(void)id;
	(void)hotkey;
	struct ph_hotkey *k = data;
	if (k->kind >= 3) {
		ph_filter_hold(k->f, (enum ph_bend)(k->kind - 3), pressed);
		return;
	}
	if (!pressed)
		return;
	static const enum ph_event ev[3] = {PH_EV_POWER_TOGGLE, PH_EV_DEGAUSS, PH_EV_CHANNEL};
	ph_filter_trigger(k->f, ev[k->kind]);
}

void ph_hotkeys_register(struct ph_filter *f, obs_source_t *parent)
{
	char name[160], text[64], desc[160];
	const char *fname = obs_source_get_name(f->self);
	ph_hotkeys_unregister(f);
	for (int i = 0; i < PH_HOTKEY_COUNT; i++) {
		struct ph_hotkey *k = &f->keys[i];
		k->f = f;
		k->kind = i;
		if (i < 3) {
			static const char *const ids[3] = {"power", "degauss", "channel"};
			snprintf(name, sizeof(name), "phosphor.%s.%s", fname, ids[i]);
			snprintf(text, sizeof(text), "Hotkey.%s", ids[i]);
		} else {
			snprintf(name, sizeof(name), "phosphor.%s.bend_%s", fname, bend_names[i - 3]);
			snprintf(text, sizeof(text), "Hotkey.bend_%s", bend_names[i - 3]);
		}
		/* locale values are bare ("Power", "Bend: Roll"); the description is "<filter name>: <value>" */
		snprintf(desc, sizeof(desc), "%s: %s", fname, obs_module_text(text));
		k->id = obs_hotkey_register_source(parent, name, desc, on_key, k);
	}
}

void ph_hotkeys_unregister(struct ph_filter *f)
{
	for (int i = 0; i < PH_HOTKEY_COUNT; i++)
		if (f->keys[i].id != OBS_INVALID_HOTKEY_ID) {
			obs_hotkey_unregister(f->keys[i].id);
			f->keys[i].id = OBS_INVALID_HOTKEY_ID;
		}
}
