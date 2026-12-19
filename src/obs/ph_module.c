/* Phosphor — OBS module entry. */
#include <obs-module.h>

OBS_DECLARE_MODULE()
OBS_MODULE_USE_DEFAULT_LOCALE("phosphor", "en-US")

MODULE_EXPORT const char *obs_module_description(void)
{
	return "Phosphor: a CRT television, VHS deck and circuit-bent glitch box for any source";
}

extern struct obs_source_info ph_filter_info; /* ph_filter.c */

bool obs_module_load(void)
{
	obs_register_source(&ph_filter_info);
	blog(LOG_INFO, "[phosphor] loaded");
	return true;
}
