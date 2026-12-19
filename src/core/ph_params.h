/* Phosphor — parameter block, enums, descriptor table and raster / persistence math. */
#pragma once
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

enum ph_standard { PH_STD_NTSC, PH_STD_PAL, PH_STD_VGA480, PH_STD_SVGA600, PH_STD_XGA768 };
enum ph_scan     { PH_SCAN_INTERLACED, PH_SCAN_PROGRESSIVE, PH_SCAN_DOUBLED };
enum ph_aspect   { PH_ASPECT_43_PILLAR, PH_ASPECT_43_STRETCH, PH_ASPECT_169 };
enum ph_input    { PH_IN_RGB, PH_IN_SVIDEO, PH_IN_COMPOSITE, PH_IN_RF };
enum ph_decoder  { PH_DEC_NOTCH, PH_DEC_COMB2, PH_DEC_COMB3 };
enum ph_speed    { PH_TAPE_SP, PH_TAPE_LP, PH_TAPE_EP };
enum ph_mask     { PH_MASK_GRILLE, PH_MASK_SLOT, PH_MASK_SHADOW, PH_MASK_NONE };
enum ph_tube     { PH_TUBE_FLAT, PH_TUBE_TRINITRON, PH_TUBE_SPHERICAL };
enum ph_quality  { PH_Q_FULL, PH_Q_LIGHT };
enum ph_rsize    { PH_RS_CANVAS, PH_RS_SOURCE };
enum ph_bend { PH_BEND_ROLL, PH_BEND_TEAR, PH_BEND_BURST, PH_BEND_INVERT, PH_BEND_FREEZE,
               PH_BEND_CHROMAFB, PH_BEND_DEFLECT, PH_BEND_COUNT };

struct ph_params {
  int standard, scan, aspect, input, decoder; float pal_phase, rf_strength, ghost, ghost_dist,
      fine_tune, interference; bool mono;
  bool tape; int tape_speed, tape_gen; float tape_jitter, tape_wobble, tape_tracking, tape_drift,
      tape_dropouts, tape_noise, tape_chroma_noise, tape_ringing, tape_headswitch;
  bool bend_on[PH_BEND_COUNT]; float bend_depth[PH_BEND_COUNT]; bool bend_auto;
      float bend_rate /*per minute*/, bend_amount; bool hard_glitches;
  float beam_min, beam_max, spot, persistence;
  int mask; float mask_tvl, mask_strength; bool damper_wires;
  float halation, diffusion, conv_h, conv_v, conv_corner; int tube; float curvature, overscan,
      corner_radius, vignette, pincushion, hum, purity;
  float brightness, picture, color, tint, sharpness;
  int quality, render_size;
};

enum ph_ptype { PH_T_INT, PH_T_FLOAT, PH_T_BOOL };
struct ph_param_desc { const char *key; enum ph_ptype type; float min, max, def; size_t offset; };
extern const struct ph_param_desc ph_param_table[];   /* NULL-key terminated */
extern const size_t ph_param_count;
/* settings keys = field names; bend arrays use "bend_roll", "bend_roll_depth", … in enum order */

void ph_params_defaults(struct ph_params *p);
typedef bool (*ph_get_fn)(void *ctx, const char *key, double *out); /* false = key absent → default */
void ph_params_load(struct ph_params *p, ph_get_fn get, void *ctx); /* clamps to [min,max] */

struct ph_raster { int lines, samples; float field_rate; bool interlaced, doubled; };
struct ph_raster ph_raster_dims(const struct ph_params *p);
void  ph_out_size(int render_size, uint32_t sw, uint32_t sh, uint32_t cw, uint32_t ch,
                  uint32_t *ow, uint32_t *oh);
float ph_persist_keep(float persistence, float dt, int channel /*0 R,1 G,2 B*/);
float ph_interlace_mix(float frame_dt, float field_rate);
/* Set one field by descriptor (clamped); used by presets. */
void ph_param_set(struct ph_params *p, const struct ph_param_desc *d, double v);
const struct ph_param_desc *ph_param_find(const char *key);
