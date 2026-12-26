/* SPDX-License-Identifier: GPL-2.0-or-later
 * Frozen pre-port renderer excerpts for the differential only.
 * Copyright (C) 1996-1997  Id Software, Inc.
 * Copyright (C) 1997-1998  Raven Software Corp.
 * Copyright (C) 2005-2012  O.Sezer <sezero@users.sourceforge.net>
 * Copyright (C) 2025-2026  Hexenwail contributors
 */
/* brush_render_state.h, glquake.h, gl_draw.c, bsp_liquid.h */
static inline brush_render_state_t R_ClassifyBrushRenderState (
	const brush_render_state_input_t *input)
{
	brush_render_state_t state;

	state.has_explicit_alpha = input->has_explicit_alpha;
	state.alpha = input->has_explicit_alpha ? input->explicit_alpha :
		input->default_alpha;

	if (input->has_explicit_alpha && input->surface_kind == BRUSH_SURFACE_LIQUID)
		state.alpha *= input->default_alpha;
	state.visible = state.alpha > 0.0f;
	state.cutout = input->surface_kind == BRUSH_SURFACE_CUTOUT;
	state.translucent = false;

	if (!state.visible)
		return state;

	switch (input->surface_kind)
	{
	case BRUSH_SURFACE_LIQUID:
		state.translucent = state.alpha < 1.0f;
		break;
	case BRUSH_SURFACE_CUTOUT:

		state.translucent = state.alpha < 1.0f ||
			(input->has_explicit_alpha && input->drawflag_translucent);
		break;
	case BRUSH_SURFACE_REGULAR:
	default:
		state.translucent = input->drawflag_translucent ||
			state.alpha < 1.0f;
		break;
	}

	return state;
}
static inline float R_TranslucentAlpha (float value)
{
	return value < 0 ? r_wateralpha.value : (value > 1 ? 1 : value);
}
byte GL_WaterAlphaByte (void)
{
	float	a = R_TranslucentAlpha (r_model_alpha.value);

	if (r_model_alpha.value >= 0)
		return (byte)(255.0f * a);

	if (a < 0.1f)
		a = 0.1f;
	if (a > 1.0f)
		a = 1.0f;
	return (byte)(int)(255.0f * a);
}
static inline float Mod_ClampLiquidAlpha (float a)
{
	return a < 0.1f ? 0.1f : a > 1.0f ? 1.0f : a;
}

static inline float Mod_LiquidAlpha (const texture_t *t, qboolean marked,
	qboolean unclassified_water, const liquid_alpha_t *a)
{
	switch (t->content_class)
	{
	case CONTENTS_WATER:
		return marked ? Mod_ClampLiquidAlpha (a->water) : 1.0f;
	case CONTENTS_LAVA:
		return a->lava <= 0 ? 1.0f : Mod_ClampLiquidAlpha (a->lava);
	case CONTENTS_SLIME:
		return a->slime <= 0 ? 1.0f : Mod_ClampLiquidAlpha (a->slime);
	}

	if (unclassified_water)
		return Mod_ClampLiquidAlpha (a->water);
	if (t->name[0] == '*')
	{
		const char *n = t->name + 1;
		if (!q_strncasecmp (n, "lava", 4))
			return a->lava <= 0 ? 1.0f : Mod_ClampLiquidAlpha (a->lava);
		if (!q_strncasecmp (n, "slime", 5))
			return a->slime <= 0 ? 1.0f : Mod_ClampLiquidAlpha (a->slime);
		if (!q_strncasecmp (n, "tele", 4))
			return a->tele <= 0 ? 0.7f : Mod_ClampLiquidAlpha (a->tele);
	}

	return Mod_ClampLiquidAlpha (a->turb);
}

/* gl_rsurf.c */
brush_render_state_t R_BrushEntityRenderState (const entity_t *e,
	brush_surface_kind_t surface_kind, float default_alpha)
{
	brush_render_state_input_t input;

	input.has_explicit_alpha = e->alpha != ENTALPHA_DEFAULT;

	input.explicit_alpha = input.has_explicit_alpha ?
		ENTALPHA_DECODE(e->alpha) : 1.0f;
	input.default_alpha = default_alpha;
	input.drawflag_translucent = (e->drawflags & DRF_TRANSLUCENT) != 0;
	input.surface_kind = surface_kind;

	return R_ClassifyBrushRenderState(&input);
}

static float R_BrushFenceThreshold (const brush_render_state_t *state)
{

	return 0.666f * state->alpha;
}
static float R_LiquidAlpha (const texture_t *t)
{
	const liquid_alpha_t a = {r_wateralpha.value, r_lavaalpha.value,
		r_slimealpha.value, r_telealpha.value, r_turbalpha.value};

	return Mod_LiquidAlpha (t, t->name[0] != '*' || t->translucent_turb,
		t->name[0] == '*' && Mod_HasWaterSubstring (t), &a);
}
static float R_ForcedLiquidAlpha (const texture_t *t)
{
	float a = r_wateralpha.value;

	if (!r_force_liquid_transparency.integer || a >= 1.0f || !r_viewleaf->compressed_vis)
		return 1.0f;
	switch (t->content_class)
	{
	case CONTENTS_WATER:
		if (t->translucent_turb)
			return 1.0f;
		break;
	case CONTENTS_LAVA:
		if (r_lavaalpha.value > 0)
			return 1.0f;
		break;
	case CONTENTS_SLIME:
		if (r_slimealpha.value > 0)
			return 1.0f;
		break;
	default:
		return 1.0f;
	}
	return R_TranslucentAlpha(r_brush_alpha.value) > 0 ? 0.4f + 0.6f * a : a;
}

/* soft_web.h, r_main.c */
static inline int Stipple_Threshold (float alpha)
{
	if (alpha >= 1.0f)
		return 16;
	if (alpha <= 0.0f)
		return 0;
	return (int)(alpha * 16.0f + 0.5f);
}
static inline int R_WaterCoverage (float alpha)
{
	const float native = 0.33f;
	if (alpha < native)
		return Stipple_Threshold (alpha / native) - 16;
	return Stipple_Threshold ((alpha - native) / (1.0f - native));
}

static inline float Soft_SpriteAlpha (const entity_t *e)
{
	qboolean translucent = (e->drawflags & DRF_TRANSLUCENT) || (e->model->flags & EF_TRANSPARENT);

	if (e->alpha != ENTALPHA_DEFAULT)
		return ENTALPHA_DECODE(e->alpha);
	if (translucent && r_fx_alpha.value >= 0)
		return r_fx_alpha.value > 1 ? 1 : r_fx_alpha.value;
	if (gl_spritealpha.value >= 0)
	{
		if (e->model->flags & EF_TRANSPARENT)
			return 127.0f / 255.0f;
		return gl_spritealpha.value >= 255 ? 1.0f : (int)gl_spritealpha.value / 255.0f;
	}
	return translucent ? -1.0f : 1.0f;
}

static inline int R_SpriteCoverage (float alpha)
{
	return alpha < 0 ? -1 : Stipple_Threshold (alpha);
}

static inline qboolean R_SoftSpritesEnabled (int enabled, float distance)
{
	return enabled && distance >= 1.0f && isfinite (distance);
}
static inline int R_AliasCoverage (const entity_t *e)
{

	if (e->alpha == ENTALPHA_ZERO)
		return 0;
	if (e->model->flags & EF_SPECIAL_TRANS)
		return -1;
	if (e->drawflags & DRF_TRANSLUCENT)
	{
		if (e->alpha != ENTALPHA_DEFAULT)
			return Stipple_Threshold (ENTALPHA_DECODE(e->alpha));
		return r_model_alpha.value >= 0 ? Stipple_Threshold (r_model_alpha.value) : -1;
	}

	if ((e->model->flags & (EF_TRANSPARENT | EF_HOLEY)) &&
	    !ENTALPHA_OPAQUE(e->alpha))
		return Stipple_Threshold (ENTALPHA_DECODE(e->alpha));
	if (e->model->flags & (EF_TRANSPARENT | EF_HOLEY))
		return -1;
	return e->alpha == ENTALPHA_DEFAULT ? 16 : Stipple_Threshold (ENTALPHA_DECODE(e->alpha));
}
brush_render_state_t R_SoftwareBrushRenderState (const entity_t *e,
	const msurface_t *surface, int *coverage)
{
	brush_render_state_input_t input;

	*coverage = -1;
	input.has_explicit_alpha = e->alpha != ENTALPHA_DEFAULT;
	input.explicit_alpha = input.has_explicit_alpha ?
		ENTALPHA_DECODE(e->alpha) : 1.0f;
	input.drawflag_translucent = (e->drawflags & DRF_TRANSLUCENT) != 0;
	if (surface->flags & SURF_DRAWTURB)
	{
		input.surface_kind = BRUSH_SURFACE_LIQUID;
		input.default_alpha = 1.0f;
#ifdef WEBSOFT
		{
			brush_render_state_t state;

			const qboolean marked = (surface->flags & SURF_TRANSLUCENT) != 0;
			const liquid_alpha_t a = {r_transwater.integer ? r_wateralpha.value : 1.0f,
				r_lavaalpha.value, r_slimealpha.value, r_telealpha.value, r_turbalpha.value};
			input.default_alpha = Mod_LiquidAlpha (surface->texinfo->texture, marked, marked, &a);
			state = R_ClassifyBrushRenderState (&input);
			*coverage = R_WaterCoverage (state.alpha);
			state.visible = *coverage > -16;
			state.translucent = state.visible && *coverage < 16;
			return state;
		}
#else
		if (surface->flags & SURF_TRANSLUCENT)
			input.default_alpha = 0.5f;
#endif
	}
	else if (surface->texinfo->texture->name[0] == '{')
	{
		input.surface_kind = BRUSH_SURFACE_CUTOUT;
		input.default_alpha = 1.0f;
	}
	else
	{
		input.surface_kind = BRUSH_SURFACE_REGULAR;

		if (surface->flags & SURF_TRANSLUCENT)
			input.drawflag_translucent = true;
		input.default_alpha = 1.0f;
	}
#ifdef WEBSOFT
	if (!(surface->flags & (SURF_DRAWSKY | SURF_DRAWBLACK | SURF_DRAWBACKGROUND | SURF_DRAWTILED)) &&
	    (input.has_explicit_alpha || (input.surface_kind == BRUSH_SURFACE_REGULAR &&
	     input.drawflag_translucent && r_brush_alpha.value >= 0)))
	{
		brush_render_state_t state;
		if (!input.has_explicit_alpha)
			input.default_alpha = q_min (r_brush_alpha.value, 1.0f);
		state = R_ClassifyBrushRenderState(&input);
		*coverage = Stipple_Threshold (state.alpha);

		state.visible = *coverage > 0;
		state.translucent = *coverage > 0 && *coverage < 16;
		return state;
	}
#endif

	return R_ClassifyBrushRenderState(&input);
}

/* gl_rmain.c */
static float R_SpriteAlpha (const entity_t *e, const mspriteframe_t *frame)
{
	qboolean translucent = (e->drawflags & DRF_TRANSLUCENT) || (e->model->flags & EF_TRANSPARENT);

	if (e->alpha != ENTALPHA_DEFAULT)
		return ENTALPHA_DECODE(e->alpha);
	if (translucent && r_fx_alpha.value >= 0)
		return R_TranslucentAlpha(r_fx_alpha.value);
	if (frame->indexed && gl_spritealpha.value >= 0)
	{

		if (e->model->flags & EF_TRANSPARENT)
			return 127.0f / 255.0f;
		return gl_spritealpha.value >= 255 ? 1.0f : (int)gl_spritealpha.value / 255.0f;
	}
	return translucent ? R_TranslucentAlpha(r_fx_alpha.value) : 1.0f;
}
static void original_alias(entity_t *e)
{
	if (e->model->flags & EF_SPECIAL_TRANS)
	{
		branch_taken = "EF_SPECIAL_TRANS";
		R_SetBlend (true);
		if (!OIT_InPass())
		{

			R_SetBlendFunc (GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA);
		}
		model_constant_alpha = 1.0f;
		R_SetCull (false);
		GL_SetForceOpaqueAlpha(0.0f);
	}
	else if (e->drawflags & DRF_TRANSLUCENT)
	{
		branch_taken = "DRF_TRANSLUCENT";
		R_SetBlend (true);
		if (!OIT_InPass())
		{
			R_SetBlendFunc (GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA);
		}
		if (e->alpha != ENTALPHA_DEFAULT)
			model_constant_alpha = ENTALPHA_DECODE(e->alpha);
		else
			model_constant_alpha = R_TranslucentAlpha(r_model_alpha.value);
		GL_SetForceOpaqueAlpha(0.0f);
	}
	else if (e->model->flags & EF_TRANSPARENT)
	{
		branch_taken = "EF_TRANSPARENT";
		R_SetBlend (true);
		if (!OIT_InPass())
		{
			R_SetBlendFunc (GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA);
		}
		model_constant_alpha = ENTALPHA_DECODE(e->alpha);
		GL_SetForceOpaqueAlpha(0.0f);
	}
	else if ((e->model->flags & EF_HOLEY) && e->model->skin_soft_alpha)
	{

		branch_taken = "EF_HOLEY (soft alpha -> blend)";
		R_SetBlend (true);
		if (!OIT_InPass())
		{
			R_SetBlendFunc (GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA);
		}
		model_constant_alpha = ENTALPHA_DECODE(e->alpha);
		GL_SetForceOpaqueAlpha(0.0f);
	}
	else if (e->model->flags & EF_HOLEY)
	{
		const qboolean fading = !ENTALPHA_OPAQUE(e->alpha);
		model_constant_alpha = ENTALPHA_DECODE(e->alpha);
		branch_taken = "EF_HOLEY (alpha test)";
		if (!OIT_InPass())
		{
			R_SetBlend (fading);
			if (fading)
				R_SetBlendFunc (GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA);
		}

		GL_SetAlphaThreshold(0.666f * model_constant_alpha);
		if (r_alphatocoverage.integer && !fading)
			R_SetAlphaToCoverage (true);
		GL_SetForceOpaqueAlpha(fading ? 0.0f : 1.0f);
	}
	else if (e->alpha != ENTALPHA_DEFAULT)
	{
		branch_taken = "per-entity ENTALPHA";
		R_SetBlend (true);
		if (!OIT_InPass())
		{
			R_SetBlendFunc (GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA);
		}
		model_constant_alpha = ENTALPHA_DECODE(e->alpha);
		GL_SetForceOpaqueAlpha(0.0f);
	}
	else
	{

		if (!OIT_InPass())
		{
			R_SetBlend (false);
			R_SetBlendFunc (GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA);
		}
		branch_taken = "opaque";
		model_constant_alpha = 1.0f;
		GL_SetForceOpaqueAlpha(1.0f);
	}
}
