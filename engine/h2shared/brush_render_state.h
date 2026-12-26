/*
 * brush_render_state.h -- backend-neutral brush entity render policy
 *
 * Entity alpha arrives in renderer-owned canonical form.  In particular,
 * callers decode any protocol representation before filling this input: the
 * classifier deliberately does not know about network encodings.
 */
#ifndef H2_BRUSH_RENDER_STATE_H
#define H2_BRUSH_RENDER_STATE_H

#include "q_stdinc.h"

typedef enum
{
	BRUSH_SURFACE_REGULAR,
	BRUSH_SURFACE_LIQUID,
	BRUSH_SURFACE_CUTOUT
} brush_surface_kind_t;

typedef struct
{
	qboolean		has_explicit_alpha;
	float		explicit_alpha;
	float		default_alpha;
	qboolean		drawflag_translucent;
	brush_surface_kind_t	surface_kind;
} brush_render_state_input_t;

typedef struct
{
	qboolean	has_explicit_alpha;
	qboolean	visible;
	qboolean	translucent;
	qboolean	cutout;
	float		alpha;
} brush_render_state_t;

/* render_state.rs owns the shared classification and renderer-specific
 * draw plans. Only plain values cross this boundary, never engine objects. */
_Static_assert(sizeof(qboolean) == 4 && sizeof(brush_surface_kind_t) == 4,
	"Rust brush layout");
brush_render_state_t h2_rs_brush (const brush_render_state_input_t *);
brush_render_state_t h2_rs_soft_brush (byte alpha, int draw, int flags, int fence,
	int web, float liquid, float brush, int *coverage);

typedef struct {
	brush_render_state_t state;
	int blend_func, opaque, restore;
	float threshold;
	int coverage;	/* -1: leave alone */
} brush_draw_t;
brush_draw_t h2_rs_brush_draw (byte alpha, int draw, int turb, int fence,
	float material, float brush, float water, int oit, int a2c);

typedef struct {
	int blocked, refract, draw, opaque, blend_func;
} water_pass_t;
water_pass_t h2_rs_water_pass (float alpha, int forced, int phase, int oit);
float h2_rs_forced_liquid (int contents, int marked, int enabled, int vis,
	float water, float lava, float slime, float brush);
float h2_rs_translucent (float value, float water);
byte h2_rs_water_byte (float model, float water);

int h2_rs_stipple (float alpha);
int h2_rs_water_coverage (float alpha);
int h2_rs_sprite_coverage (float alpha);
int h2_rs_soft_sprites (int enabled, float distance);
int h2_rs_alias_coverage (byte alpha, int draw, int flags, float model);

typedef struct {
	int blend, blend_func;
	float threshold;
	int restore;
} sprite_draw_t;
int h2_rs_skip_sprite (byte alpha, int draw, int flags, float fx);
float h2_rs_sprite_alpha (byte alpha, int draw, int flags, int indexed,
	float fx, float sprite, float water, int software);
sprite_draw_t h2_rs_sprite_draw (float alpha, int draw, int flags, int indexed,
	float sprite, int soft, int oit);

typedef struct {
	const char *branch;
	float alpha;
	int blend, blend_func, no_cull;	/* negative blend / threshold: leave alone */
	float threshold;
	int coverage;
	float force_opaque;
	int no_depth, fullbright, restore_blend, restore_func, restore_coverage;
} alias_draw_t;
int h2_rs_skip_alias (byte alpha, int draw, int flags, float model);
alias_draw_t h2_rs_alias_draw (byte alpha, int draw, int flags, int soft_skin,
	float model, float water, int oit, int a2c);

int h2_rs_alias_translucent (byte alpha, int draw, int flags);
int h2_rs_batch_brush (const brush_render_state_t *, int draw, int flags, int deferred);
int h2_rs_trans_depth (int *write, int sprite, int oit);
int h2_rs_sort_enabled (int count, int sort, int map_checks);
int h2_rs_surface_flags (int flags, int draw, int classified);

/* Software raster family and entity pass (-1 skip, 0 opaque, 1 deferred). */
enum { RASTER_SOLID, RASTER_TINT, RASTER_ODD, RASTER_HOLEY, RASTER_SPECIAL = 5 };
typedef struct {
	int mode, coverage, stipple, spans, depth, pass;
} soft_alias_t;
typedef struct {
	float alpha, scale;
	int coverage, mode, pass;
} soft_sprite_t;
soft_alias_t h2_rs_soft_alias (byte alpha, int draw, int flags, float model, int web, int weapon);
soft_sprite_t h2_rs_soft_sprite (byte alpha, int draw, int flags, float fx, float sprite,
	int enabled, float distance, int web);

#endif /* H2_BRUSH_RENDER_STATE_H */
