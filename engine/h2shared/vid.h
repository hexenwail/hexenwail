/*
 * vid.h -- video driver defs
 *
 * Copyright (C) 1996-1997  Id Software, Inc.
 *
 * This program is free software; you can redistribute it and/or modify
 * it under the terms of the GNU General Public License as published by
 * the Free Software Foundation; either version 2 of the License, or (at
 * your option) any later version.
 *
 * This program is distributed in the hope that it will be useful, but
 * WITHOUT ANY WARRANTY; without even the implied warranty of
 * MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.
 *
 * See the GNU General Public License for more details.
 *
 * You should have received a copy of the GNU General Public License along
 * with this program; if not, write to the Free Software Foundation, Inc.,
 * 51 Franklin Street, Fifth Floor, Boston, MA  02110-1301  USA
 */

#ifndef __VID_DEFS_H
#define __VID_DEFS_H

#define VID_CBITS	6
#define VID_GRADES	(1 << VID_CBITS)

#define GAMMA_MAX	3.0

// a pixel can be one, two, or four bytes
typedef byte pixel_t;

typedef struct vrect_s
{
	int		x, y, width, height;
	struct vrect_s	*pnext;
} vrect_t;

typedef enum
{
	MS_WINDOWED,
	MS_FULLSCREEN,
	MS_FULLDIB,
	MS_FULLDIRECT,
	MS_UNINIT
} modestate_t;

typedef enum
{
	MCURSOR_DEFAULT = 0,
	MCURSOR_IBEAM,
	MCURSOR_HAND,
	MCURSOR_COUNT
} mousecursor_t;

#define MODE_WINDOWED		0
#define NO_MODE			(MODE_WINDOWED - 1)
#define MODE_FULLSCREEN_DEFAULT	(MODE_WINDOWED + 3)
#define MODE_SETTABLE_WINDOW	2

typedef struct
{
	pixel_t		*buffer;	// invisible buffer
	pixel_t		*colormap;	// 256 * VID_GRADES size
	unsigned short	*colormap16;	// 256 * VID_GRADES size
	int		fullbright;	// index of first fullbright color
	int		rowbytes;	// may be > width if displayed in a window
	int		width;
	int		height;
	float		aspect;		// width / height -- < 0 is taller than wide
	int		numpages;
	int		recalc_refdef;	// if true, recalc vid-based stuff
	pixel_t		*conbuffer;
	int		conrowbytes;
	int		conwidth;
	int		conheight;
	/* Displayed pixel width / height for the 2D INTERFACE -- scr_pixelaspect
	 * resolved to a number, 1 being square.  uhexen2-a5nn.37.
	 *
	 * Unrelated to VID_PixelAspect(), which answers the same question for
	 * the 3D field of view; see vid_pixelaspect and the comment on
	 * scr_pixelaspect in gl_vidsdl.c, each of which points at the other.
	 *
	 * Only the scalar is stored, deliberately.  The two squashed sizes it
	 * implies have different lifetimes: vid.width/vid.height above are the
	 * console canvas squashed and are recomputed with it (conwidth and
	 * conheight keep the unsquashed geometry the VID_ConWidth machinery
	 * clamps and archives), while the four scaled canvases squash
	 * glwidth/glheight -- which gl_postprocess.c reassigns for the duration
	 * of a scaled 3D pass.  Caching that one would make render scale and
	 * the interface disagree for part of a frame, so GL_SetCanvas derives
	 * it where it uses it.
	 *
	 * At the default both derivations are identities, which is what makes
	 * this verifiable: scr_pixelaspect 1 has to be pixel-identical. */
	float		guipixelaspect;
	int		maxwarpwidth;
	int		maxwarpheight;
	pixel_t		*direct;	// direct drawing to framebuffer,
					// if not NULL
	/* The window's pixel size changed under us (a compositor's late
	 * fullscreen configure, a fractional-scale change, a drag).  Set by
	 * the SDL event, consumed by GL_BeginRendering, as Ironwail's is.
	 * #1258 */
	int		resized;
} viddef_t;

extern	byte		globalcolormap[VID_GRADES*256];
extern	byte		lastglobalcolor, *lastsourcecolormap;

extern	viddef_t	vid;			// global video state
extern	modestate_t	modestate;
extern	qboolean	in_mode_set;

extern	unsigned short	d_8to16table[256];
extern	unsigned int	d_8to24table[256];
extern	unsigned int	d_8to24TranslucentTable[256];

extern	cvar_t		_enable_mouse;

void VID_RecalcInterfaceSize (void);
// resolve scr_pixelaspect into vid.guipixelaspect and re-derive vid.width /
// vid.height from the console geometry.  uhexen2-a5nn.37

float VID_PixelAspect (void);
// displayed pixel width / height; 1.0 unless a fullscreen mode is being
// stretched, or vid_pixelaspect overrides it.  See uhexen2-c01c.

void VID_SetPalette (const unsigned char *palette);
// called at startup and after any gamma correction

void VID_ShiftPalette (const unsigned char *palette);
// called for bonus and pain flashes, and for underwater color changes
// in gl mode, used to update hardware gamma.

void VID_Init (const unsigned char *palette);
/* The renderer backend this run is drawing with, by r_renderer's names:
 * "opengl", "gles", "software", or under -gpu SDL_GPU's driver ("vulkan",
 * "direct3d12", "metal").  GitHub #103. */
const char *VID_RendererName (void);
#ifdef GLQUAKE
/* Borrowed strings for the active graphics device, not the requested backend. */
void VID_GetDriverInfo (const char **vendor, const char **device, const char **version);
#endif
/* r_renderer auto decided this run's backend (SDL_GPU if its probe passed,
 * OpenGL if not); false on every build without SDL_GPU.  GitHub #103. */
qboolean VID_RendererAuto (void);
// Called at startup to set up translation tables, takes 256 8 bit RGB values
// the palette data will go away after the call, so it must be copied off if
// the video driver will need it again

void VID_Shutdown (void);
// Called at shutdown

void VID_Update (vrect_t *rects);
// flushes the given rectangles from the view buffer to the screen

void VID_LockBuffer (void);
void VID_UnlockBuffer (void);
// video buffer locking. some drivers don't need it.

void VID_HandlePause (qboolean paused);
// releases the mouse when pause happens

void VID_ToggleFullscreen (void);	// from Steven
// toggles between windowed/fullscreen modes. for unix/sdl

void VID_Lock (void);
// hold every mode change until the "vid_unlock" command. Host_Game_f wraps the
// incoming mod's config.cfg in this so its vid_width / vid_height / vid_fullscreen
// cannot move the window the player is looking at. uhexen2-a5nn.26

#if defined(GLQUAKE) || defined(WEBQUAKE)
void VID_ChangeConsize (int dir);
// changes effective console size. callback for the opengl features menu

float VID_ReportConsize(void);
// returns console size scale for the opengl features menu.

void VID_AutoConScale (void);
// puts the console on a multiplier derived from the current mode -- the
// console half of the scr_autoscale command.  uhexen2-a5nn.33
#endif	/* GLQUAKE || WEBQUAKE */

void D_ShowLoadingSize (void);
// displays progress bars while loading a map. (not used in hexenworld.)

extern void (*vid_menudrawfn)(void);
extern void (*vid_menukeyfn)(int key);
// video menu function pointers

#if defined(GLQUAKE) || defined(WEBQUAKE)
/* Video menu helpers for combined Display menu */
void VID_MenuInit (void);		/* call on menu enter */
qboolean VID_MenuNeedApply (void);	/* true if settings changed */
void VID_MenuApply (void);		/* apply pending changes */
void VID_MenuReset (void);		/* revert pending changes */

/* video menu state accessors */
const char *VID_MenuGetResolution (qboolean *is_current);
const char *VID_MenuGetAspect (void);
int VID_MenuGetWindowMode (void);	/* 0=windowed, 1=borderless, 2=fullscreen */
qboolean VID_MenuWindowModePending (void);	/* selected mode still needs Apply */
int VID_MenuGetMultisample (qboolean *is_current, qboolean *available);
int VID_MenuGetVSync (void);
qboolean VID_MenuGetTexFilter (void);	/* true = smooth */
int VID_MenuGetAnisotropy (qboolean *available);

/* video menu adjusters (dir = -1 or +1) */
void VID_MenuAdjustWindowMode (int dir);
void VID_MenuAdjustAspect (int dir);
void VID_MenuAdjustResolution (int dir);
void VID_MenuAdjustMultisample (int dir);
void VID_MenuAdjustVSync (int dir);
void VID_MenuAdjustTexFilter (void);
void VID_MenuAdjustAnisotropy (int dir);
#endif

#if defined(SDLQUAKE)
qboolean VID_HasMouseOrInputFocus (void);
qboolean VID_IsMinimized (void);
struct SDL_Window *VID_GetWindow (void);
// Pointer position in window points (what SDL mouse events carry) -> the
// framebuffer pixel under it, the space glwidth/glheight and the 2D canvases
// are measured in.  Covers HiDPI and, on the software web renderer, the
// letterboxed upscale.  Issue #137.
void VID_PointerToFramebuffer (float wx, float wy, float *fx, float *fy);

void VID_SetWindowTitle (const char *title);
// Sets the window title bar.  The build's own name is appended, and NULL means
// "just that name" -- HexenWorld and Hexen II do not share it, so the caller
// must not have to know which one this is.  cl_titlestats drives it from the
// client.  uhexen2-a5nn.34
void VID_InitMouseCursors (void);
void VID_SetMouseCursor (mousecursor_t cursor);
#endif
#if !defined(PLATFORM_WINDOWS)
#define	msg_suppress_1		false
#else
extern	qboolean	msg_suppress_1;
// suppresses resolution and cache size console output a fullscreen
// DIB focus gain/loss. used by the Win32 software (MGL) renderer.
#endif

#endif	/* __VID_DEFS_H */

