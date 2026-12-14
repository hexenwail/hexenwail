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
 *              (r_caustics_texture 1, the default: same feature, the pack's
 *              art); r_caustics and r_caustics_intensity still gate it
 *   detail     detail, a grey grain tiled over world surfaces (r_detail,
 *              off by default)
 *   crosshair  cross00..NN, chosen by crosshair_image (-1, the default, is
 *              the built-in crosshair)
 *   blood      blood00..NN, a full-screen overlay on damage (r_bloodscreen,
 *              off by default; its cvars are view.c's, since the damage hook
 *              is there)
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

extern cvar_t	r_caustics_texture;
extern cvar_t	r_detail;
extern cvar_t	r_detail_scale;
extern cvar_t	r_detail_alpha;
extern cvar_t	crosshair_image;
extern cvar_t	crosshair_image_size;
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

/* The current caustic frame and the detail texture on their units, or the
 * white sentinel where there is none. */
void	R_TextEff_BindUnits (void);

/* The crosshair image centred on (x, y) of the current canvas.  False when
 * crosshair_image is off or names no loaded image, and nothing was drawn. */
qboolean	R_TextEff_DrawCrosshair (int x, int y);

/* The blood screen over the whole window, at CANVAS_DEFAULT. */
void	R_TextEff_DrawBlood (void);

/* How many frames of each set loaded, for the status line and the tests. */
void	R_TextEff_Counts (int *caustics, int *detail, int *crosshairs, int *blood);

#endif	/* GL_TEXTEFF_H */
