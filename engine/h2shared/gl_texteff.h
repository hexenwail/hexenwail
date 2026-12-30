/* gl_texteff.h -- jsHexen2 TextEff/ effect maps on the GL and SDL_GPU paths
 *
 * Copyright (C) 2026  Hexenwail contributors
 *
 * This program is free software; you can redistribute it and/or modify
 * it under the terms of the GNU General Public License as published by
 * the Free Software Foundation; either version 2 of the License, or
 * (at your option) any later version.
 */

/* Four effects from a jsHexen2 pack's TextEff/ folder (#808), each falling
 * back to what the engine did without one:
 *
 *   caustics   caust00..NN, animated, in place of the procedural pattern
 *              (r_caustics_texture 1, the default: 16 fps; 2: one loop/s);
 *              r_caustics and r_caustics_intensity still gate it
 *   detail     detail, a grey grain tiled over world surfaces (r_detail,
 *              off by default)
 *   crosshair  cross00..NN, chosen by crosshair_image (-1, the default, is
 *              the built-in crosshair)
 *   blood      blood00..NN, full-screen or view-only overlay on damage
 *              (r_bloodscreen, off by default; its cvars are cl_view.rs's,
 *              since the damage hook is there)
 *
 * Texture lifetime.  The images are late textures, never statics: loading a
 * pack's worth inside the static set would make the set's size depend on the
 * gamedir, and Draw_CheckStaticSet would fire on every `game` change between
 * a dir with a pack and one without.  So R_TextEff_Apply runs where
 * Draw_ApplyExternalFonts does -- at startup once gl_texlevel is counted,
 * after D_FlushCaches' purge, and at the end of VID_ChangeVideoMode and
 * Draw_ReInit -- and every image sits above the watermark and is reloaded
 * after every purge.  (-gpu's vid_restart, VID_ChangeVideoMode_GPU, rebuilds
 * no texture, so nothing there needs reloading.)  Everything present is loaded, whatever the cvars say,
 * so toggling an effect needs no reload: the full v38 set is about 4 MB.
 *
 * The world and alias stages read the caustic frame and the detail texture on
 * two units of their own.  R_TextEff_BindUnits is called from R_SetWorldFrag
 * and R_SetAliasCausticsU, which every draw path of those programs calls
 * before its flush, so a unit SSAO borrowed in between (its passes use 8-11)
 * is always put back before the next world or alias draw reads it.
 */

#ifndef GL_TEXTEFF_H
#define GL_TEXTEFF_H

#define TEXEFF_CAUSTIC_TMU	10
#define TEXEFF_DETAIL_TMU	11
/* #809.  Units 0-15 were all spoken for (12-15 are the MBOIT targets, bound
 * once per OIT pass and read by every OIT draw in it, so a non-OIT world draw
 * there could not borrow them), so these are 16 and 17: GL guarantees 32
 * combined units on ES 3.0 / WebGL2 and 80 on 4.3, and RT_MAX_TEXTURE_UNITS
 * (gl_texbind.h) was raised to cover them.  The shine map and the chrome map
 * share 16: one belongs to the world programs, the other to the alias ones,
 * and every draw binds its own. */
#define TEXEFF_SHINY_TMU	16
#define TEXEFF_RUSTY_TMU	17

extern cvar_t	r_caustics_texture;
/* True only with projection enabled and a usable frame this view. */
extern qboolean	r_surface_caustics;
extern cvar_t	r_detail;
extern cvar_t	r_detail_scale;
extern cvar_t	r_detail_alpha;
extern cvar_t	r_water_reflection;
extern cvar_t	crosshair_image;
extern cvar_t	crosshair_image_size;
extern cvar_t	crosshair_image_pixels;
extern cvar_t	crosshair_image_alpha;

/* Cvars and the jsHexen2 spellings.  After r_caustics_intensity is
 * registered (gl_rmisc.c R_Init). */
void	R_TextEff_Init (void);

/* (Re)load every TextEff image present in the current gamedirs.  See the
 * lifetime note above for where it must be called. */
void	R_TextEff_Apply (void);

/* Point a freshly linked program's u_caustictex / u_detailtex at their units;
 * a no-op for a program that declares neither.  With the program in use. */
void	R_TextEff_InitProgram (GLuint program);

/* Once per view, from R_SetupWorldFrame: picks the caustic frame for `time`
 * and writes the frame-level caustic and detail parameters. */
void	R_TextEff_SetupFrame (double time);
void	R_TextEff_UnlitBrush (const msurface_t *face);
void	R_TextEff_EndUnlitBrush (void);

/* The current caustic frame and the detail texture on their units, or the
 * white sentinel where there is none. */
void	R_TextEff_BindUnits (void);

/* Shinywater shares the overlay unit: no liquid takes rust or cracks.
 * Returns the view's (scale s, scale t, drift), or NULL when off. */
const float *R_TextEff_BindWater (void);

/* Effective image settings. Zero pixels means native scaling. */
float	R_TextEff_CrosshairPixels (void);
float	R_TextEff_CrosshairOpacity (void);
/* False falls back to the built-in sight. A positive preview extent draws
 * on CANVAS_MENU instead, fitting oversized art to that square. */
qboolean	R_TextEff_DrawCrosshair (int x, int y, int canvas_w, int canvas_h, int preview);

/* The blood screen at CANVAS_DEFAULT, under the HUD. */
void	R_TextEff_DrawBlood (void);

/* How many frames of each set loaded, for the status line and the tests. */
void	R_TextEff_Counts (int *caustics, int *detail, int *crosshairs, int *blood);

/* ---- #809: shiny / rusty world surfaces, chrome alias models ----------
 *
 * World.  Each texture_t carries its jsHexen2 class (texteff_class, from
 * TextEff_AnimSurfaceClass at load).  Every world path that binds a texture
 * calls R_TextEff_BindWorldTexture with it (GL_BindMaterialMaps does, and the
 * paths that bind without it call it themselves): that binds the class's shine
 * and overlay maps on TEXEFF_SHINY_TMU / TEXEFF_RUSTY_TMU, or white, writes
 * WorldFrag's shiny / rusty members and flushes if they changed, since most
 * paths flush once per batch before their per-texture binds.  R_SetWorldFrag
 * carries the members from then on, and R_TextEff_SetupFrame resets them to
 * off at the start of each view.  The OIT twins declare neither sampler:
 * jsHexen2 draws no shine on a translucent surface, and the world OIT stage
 * already uses 15 of SDL_GPU's 16 sampler slots.
 *
 * Alias.  R_DrawAliasModel calls R_TextEff_SetAliasChrome per entity and
 * R_TextEff_ClearAliasChrome after it; every alias-family flush passes
 * R_SetAliasCausticsU, which calls R_TextEff_BindAliasChrome, so the strength
 * (0 for every other draw), the map and sskeletal_vert's inputs always come
 * from the entity being drawn.  The immediate path computes each vertex's uv
 * on the CPU (TextEff_ChromeUV) and streams it as the lmcoord attribute; the
 * skeletal stage computes it from its skinned normal; the instanced path
 * never draws a chrome entity (R_TextEff_ChromeWanted keeps them out of the
 * batch: its MDL records carry only the anorm index, no normal). */
extern cvar_t	r_shiny, r_rusty, r_chrome;
/* Whether any #809 effect can draw this view, or something of one is still
 * bound and has to be put back to off once: R_TextEff_SetupFrame sets it.
 * Every per-texture and per-entity call site tests it inline first, so with
 * the effects off the frame makes none of those calls (master's CPU work). */
extern qboolean	r_texeff_live;

int	R_TextEff_MapCount (void);
void	R_TextEff_BindWorldClass (int surfclass);
void	R_TextEff_BindWorldTexture (const texture_t *t);

qboolean	R_TextEff_ChromeWanted (const qmodel_t *m);
qboolean	R_TextEff_SetAliasChrome (const entity_t *e);
void		R_TextEff_ClearAliasChrome (void);
/* Whether the entity being drawn has chrome: R_AliasProgram's pick (#809). */
qboolean	R_TextEff_AliasChromeOn (void);
/* The current entity's uv scale and drift, false when it has no chrome. */
qboolean	R_TextEff_AliasChrome (float *scale, float *drift2);
/* The eye in the space a column-major modelview maps from; false if singular. */
qboolean	R_TextEff_ModelEye (const float *mv, float *eye3);
void		R_TextEff_SetChromeEye (const float *eye3);
void		R_TextEff_BindAliasChrome (void);

#endif	/* GL_TEXTEFF_H */
