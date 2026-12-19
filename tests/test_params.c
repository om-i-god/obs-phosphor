#include "check.h"
#include "core/ph_params.h"
#include <string.h>

static bool get9999(void *ctx, const char *key, double *out)
{
	(void)ctx;
	if (!strcmp(key, "mask_tvl")) { *out = 9999; return true; }
	return false;
}

static struct ph_raster dims(int std, int scan, int input, int aspect)
{
	struct ph_params p;
	ph_params_defaults(&p);
	p.standard = std; p.scan = scan; p.input = input; p.aspect = aspect;
	return ph_raster_dims(&p);
}

int main(void)
{
	struct ph_params p;
	ph_params_defaults(&p);

	/* defaults_in_range */
	CHECK(ph_param_count > 60);
	for (size_t i = 0; i < ph_param_count; i++) {
		const struct ph_param_desc *d = &ph_param_table[i];
		CHECK(d->key != NULL);
		CHECK(d->def >= d->min && d->def <= d->max);
	}
	CHECK(ph_param_table[ph_param_count].key == NULL);
	CHECK(ph_param_find("mask_tvl") && ph_param_find("mask_tvl")->def == 360);
	CHECK(ph_param_find("bend_deflect_depth") && ph_param_find("bend_roll"));
	CHECK(ph_param_find("overscan")->max > 0.149f && ph_param_find("overscan")->def == 0.06f);
	CHECK(ph_param_find("bend_rate")->max == 30);
	CHECK(ph_param_find("brightness")->def == 0.5f && ph_param_find("sharpness")->def == 0.5f);
	CHECK(p.mask_tvl == 360 && !p.tape && !p.bend_auto && !p.hard_glitches);
	for (int b = 0; b < PH_BEND_COUNT; b++) CHECK(!p.bend_on[b]);

	/* load_clamps / load_missing_uses_default */
	struct ph_params q;
	ph_params_load(&q, get9999, NULL);
	CHECK(q.mask_tvl == 900);
	CHECK(q.overscan == 0.06f && q.input == PH_IN_COMPOSITE);
	ph_params_load(&q, NULL, NULL);
	CHECK(memcmp(&q, &p, sizeof q) == 0);

	/* raster_dims */
	struct ph_raster r;
	r = dims(PH_STD_NTSC, PH_SCAN_INTERLACED, PH_IN_COMPOSITE, 0);
	CHECK(r.lines == 480 && r.samples == 754 && r.interlaced && !r.doubled);
	CHECK_NEAR(r.field_rate, 59.94, 1e-3);
	r = dims(PH_STD_NTSC, PH_SCAN_PROGRESSIVE, PH_IN_RF, 0);
	CHECK(r.lines == 240 && r.samples == 754 && !r.interlaced && !r.doubled);
	r = dims(PH_STD_NTSC, PH_SCAN_DOUBLED, PH_IN_RGB, 0);
	CHECK(r.lines == 480 && r.doubled && r.samples == 320);
	r = dims(PH_STD_NTSC, PH_SCAN_INTERLACED, PH_IN_SVIDEO, 0);
	CHECK(r.samples == 640);
	r = dims(PH_STD_NTSC, PH_SCAN_INTERLACED, PH_IN_RGB, PH_ASPECT_169);
	CHECK(r.samples == 853);
	r = dims(PH_STD_PAL, PH_SCAN_INTERLACED, PH_IN_COMPOSITE, 0);
	CHECK(r.lines == 576 && r.samples == 922 && r.field_rate == 50.0f);
	r = dims(PH_STD_PAL, PH_SCAN_PROGRESSIVE, PH_IN_RGB, 0);
	CHECK(r.lines == 288 && r.samples == 384 && !r.interlaced);
	r = dims(PH_STD_PAL, PH_SCAN_DOUBLED, PH_IN_RF, 0);
	CHECK(r.lines == 576 && r.doubled && r.samples == 922);
	for (int s = 0; s < 3; s++) {
		r = dims(PH_STD_VGA480, s, PH_IN_COMPOSITE, 0);
		CHECK(r.lines == 480 && !r.interlaced && !r.doubled && r.samples == 640);
		CHECK_NEAR(r.field_rate, 59.94, 1e-3);
		r = dims(PH_STD_SVGA600, s, PH_IN_RGB, 0);
		CHECK(r.lines == 600 && !r.interlaced && !r.doubled && r.samples == 800);
		CHECK_NEAR(r.field_rate, 59.94, 1e-3);
		r = dims(PH_STD_XGA768, s, PH_IN_RGB, 0);
		CHECK(r.lines == 768 && !r.interlaced && !r.doubled && r.samples == 1024);
		CHECK(r.field_rate == 60.0f);
	}

	/* out_size */
	uint32_t ow, oh;
	ph_out_size(PH_RS_CANVAS, 320, 240, 1920, 1080, &ow, &oh);
	CHECK(ow == 1440 && oh == 1080);
	ph_out_size(PH_RS_CANVAS, 1920, 1080, 1280, 720, &ow, &oh);
	CHECK(ow == 1920 && oh == 1080);
	ph_out_size(PH_RS_SOURCE, 320, 240, 1920, 1080, &ow, &oh);
	CHECK(ow == 320 && oh == 240);
	ph_out_size(PH_RS_CANVAS, 0, 0, 1920, 1080, &ow, &oh);
	CHECK(ow == 0 && oh == 0);
	ph_out_size(PH_RS_CANVAS, 321, 241, 1920, 1080, &ow, &oh);
	CHECK(ow % 2 == 0 && oh % 2 == 0 && oh <= 1080);

	/* persist */
	static const float ps[] = {0.2f, 0.5f, 1.0f};
	for (int i = 0; i < 3; i++)
		for (int c = 0; c < 3; c++) {
			float k30 = ph_persist_keep(ps[i], 1.0f / 30, c), k60 = ph_persist_keep(ps[i], 1.0f / 60, c);
			CHECK(fabsf(k30 - k60 * k60) < 1e-5f);
		}
	CHECK(ph_persist_keep(0, 1.0f / 60, 1) == 0.0f);
	CHECK(ph_persist_keep(0.5f, 1.0f / 60, 2) < ph_persist_keep(0.5f, 1.0f / 60, 0));
	CHECK(ph_persist_keep(0.5f, 1.0f / 60, 0) < ph_persist_keep(0.5f, 1.0f / 60, 1));

	/* interlace_mix */
	CHECK(ph_interlace_mix(1.0f / 60, 59.94f) == 1.0f);
	CHECK(ph_interlace_mix(1.0f / 30, 59.94f) == 0.0f);
	CHECK(ph_interlace_mix(1.0f / 24, 59.94f) == 0.0f);
	CHECK(ph_interlace_mix(1.0f / 50, 50.0f) == 1.0f);
	float mid = ph_interlace_mix(1.5f / 60, 60.0f);
	CHECK(mid > 0.0f && mid < 1.0f);

	CHECK_DONE("params");
}
