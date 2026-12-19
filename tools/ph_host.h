/* ph_host — shared API for the headless libobs host test and its case files (cases_*.c). */
#pragma once
#include <obs.h>
#include <stdint.h>
#include <stdio.h>

struct ph_stats {
	int w, h;
	double mean; /* mean of R,G,B over the frame, 0..1 */
	long nan;    /* non-finite channel values */
	int blank;   /* every pixel black */
};

struct ph_ctx {
	obs_source_t *clip; /* image/media source carrying the filter */
	obs_source_t *flt;  /* the phosphor filter */
	const char *out_dir;
	const char *media;  /* path of the media given on the command line */
	const char *preset; /* PH_PRESET or "" */
	int canvas_w, canvas_h, fps, frames;
	int rendered, skipped; /* frame counters (reset by ph_counters_reset) */
	int blank_frames, nan_frames;
	double mean_tol; /* ph_measure fails when |mean_out/mean_in - 1| > mean_tol; 0 = no check */
	/* ph_measure, when pic_hi > 0: mean_out is the mean of the picture rect (the tube at the filter's aspect,
	 * black bars excluded) and must lie within [pic_lo, pic_hi] x mean_in */
	double pic_lo, pic_hi;
	int effect_failed; /* set by the log handler */
	struct ph_stats last;
};

struct ph_case {
	const char *name;
	int (*run)(struct ph_ctx *ctx); /* 0 = pass */
};
extern const struct ph_case ph_cases_signal[];
extern const struct ph_case ph_cases_screen[];
extern const struct ph_case ph_cases_glue[];

/* Render n frames at the canvas rate (paced). A frame whose source is 0x0 is skipped, not rendered.
 * Returns the number of frames actually rendered. ctx->last holds the stats of the last one. */
int ph_render(struct ph_ctx *ctx, int n);
/* Render one frame, write <out_dir>/<name>.ppm and fill *st (st may be NULL). 0 when skipped. */
int ph_snapshot(struct ph_ctx *ctx, const char *name, struct ph_stats *st);
void ph_counters_reset(struct ph_ctx *ctx);
/* Render one frame and return its pixels (RGBA, w x h, valid until the next render), or NULL when skipped.
 * No file is written: for frames too large to keep as PPMs. */
const uint8_t *ph_grab(struct ph_ctx *ctx, int *w, int *h);

/* filter settings: numbers by look ('.' = float, else int), "true"/"false" = bool, anything else string */
void ph_set_setting(struct ph_ctx *ctx, const char *key, const char *value);
/* swap the image source's file; NULL or "" empties it (the source drops to 0x0) */
void ph_set_media(struct ph_ctx *ctx, const char *path);
void ph_filter_enable(struct ph_ctx *ctx, int on);

/* The standard measurement: filter off (mean_in + baseline ms), filter on (frames rendered, last frame
 * written to <name>.ppm, mean_out + ms), then one report line. Returns 0 on pass. */
int ph_measure(struct ph_ctx *ctx, const char *name);
/* Hook for float checks: read back an RGBA16F texture (graphics context taken internally) and return the
 * number of NaN/Inf channel values, or -1 if it could not be read. The 8-bit frame readback cannot see NaN. */
long ph_count_nonfinite_rgba16f(gs_texture_t *tex);
/* append {"case":..,"preset":..,"ok":..,...} to <out_dir>/report.jsonl and print it */
void ph_report(struct ph_ctx *ctx, const char *name, int ok, double mean_in, double mean_out, long nan,
	       double ms_full, double ms_base);
