/*
 * screen.c -- master for refresh, status bar, console, chat, notify, etc
 *
 * Copyright (C) 1996-1997  Id Software, Inc.
 * Copyright (C) 1997-1998  Raven Software Corp.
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

/*=============================================================================

	background clear
	rendering
	turtle/net/ram icons
	sbar
	centerprint / slow centerprint
	notify lines
	intermission / finale overlay
	loading plaque
	console
	menu

	required background clears
	required update regions

	syncronous draw mode or async
	One off screen buffer, with updates either copied or xblited
	Need to double buffer?

	async draw will require the refresh area to be cleared, because
	it will be xblited, but sync draw can just ignore it.

	sync
	draw

	CenterPrint ()
	SlowPrint ()
	Screen_Update ();
	Con_Printf ();

	net
	turn off messages option

	the refresh is always rendered, unless the console is full screen

	console is:
		notify lines
		half
		full

=============================================================================*/

#include "quakedef.h"
#include <time.h>	/* SCR_DrawClock's wall-clock modes */
//#include "r_local.h"
#ifdef PLATFORM_WINDOWS
#include "winquake.h"
#endif


static qboolean	scr_initialized;	// ready to draw

vrect_t		scr_vrect;
//vrect_t		*pconupdate;

/* these are only functional in the software renderer */
int		scr_copytop;		// only the refresh window will be updated
int		scr_copyeverything;	// unless these variables are flagged
int		scr_topupdate;
int		scr_fullupdate;
static qboolean	scr_needfull = false;

static int	clearconsole;
int		clearnotify;

float		scr_con_current;
float		scr_conlines;		// lines of console to display

int		trans_level = 0;

cvar_t		scr_viewsize = {"viewsize", "110", CVAR_ARCHIVE};
cvar_t		scr_fov = {"fov", "90", CVAR_NONE};	// 10 - 170
cvar_t		scr_fov_adapt = {"fov_adapt", "1", CVAR_ARCHIVE};	// "Hor+" scaling

/* Read-only mirrors of the field of view the engine actually renders with,
 * published for gamecode: cvar("fov_effective") / cvar("fov_effective_y").
 *
 * QC could previously only read "fov", which is the unadapted 4:3 value.  The
 * renderer runs it through AdaptFovx for the display aspect and blends it
 * toward scr_zoomfov while zooming, and neither result was visible to a mod.
 * Anything placed at a fixed distance to cover a fixed slice of the screen was
 * therefore tuned for one aspect ratio and wrong everywhere else -- Shadows of
 * Chaos puts its pop-up menus at eye + v_forward * (25.5 - 0.15 * fov), which
 * fills the width exactly on 16:9 and overflows by 18% on 4:3.  uhexen2-vsxi
 *
 * Deliberately not named fov_adapted: one character from the fov_adapt toggle,
 * and a mod that reached for the wrong one would silently get 1 instead of a
 * field of view. */
cvar_t		scr_fov_effective = {"fov_effective", "90", CVAR_ROM};
cvar_t		scr_fov_effective_y = {"fov_effective_y", "73.74", CVAR_ROM};
cvar_t		scr_contrans = {"contrans", "0", CVAR_ARCHIVE};
static	cvar_t	scr_conspeed = {"scr_conspeed", "300", CVAR_NONE};
static	cvar_t	scr_centertime = {"scr_centertime", "4", CVAR_NONE};
static	cvar_t	scr_showram = {"showram", "1", CVAR_NONE};
static	cvar_t	scr_showturtle = {"showturtle", "0", CVAR_NONE};
static	cvar_t	scr_showpause = {"showpause", "1", CVAR_NONE};
static	cvar_t	scr_showfps = {"showfps", "0", CVAR_ARCHIVE};	/* as in gl_screen.c: #104 */
/* The other two bottom-right readouts, with gl_screen.c's names, defaults and
 * Quake-lineage aliases, so a config means the same thing in either renderer
 * and the Graphics menu's rows work here too (#329). */
static	cvar_t	scr_showspeed = {"scr_showspeed", "0", CVAR_ARCHIVE};
static	cvar_t	scr_showclock = {"showclock", "0", CVAR_ARCHIVE};
static	cvar_t	alias_scr_showfps = {"scr_showfps", "0", CVAR_NONE};
static	cvar_t	alias_scr_clock = {"scr_clock", "0", CVAR_NONE};
#if defined(WEBSOFT)
/* Owned by gl_screen.c in every GL build; the software renderer draws its 2D
 * through this screen module, so it owns them here.
 * scr_centerprintbg: 0 = off, 1 = full-width thin dim strip, 2 = text-width dim box.
 * scr_menubgstyle:   0 = off, 1 = Raven's fade, 2 = fade + menu-area box,
 *                    3 = Panel around the menu text (default), 4 = Ironwail's
 *                    black fade; gl_screen.c has the full list.  Stippled here
 *                    by Draw_FillAlpha wherever GL blends. */
cvar_t		scr_centerprintbg = {"scr_centerprintbg", "2", CVAR_ARCHIVE};
cvar_t		scr_menubgstyle = {"scr_menubgstyle", "3", CVAR_ARCHIVE};
/* Same name and default as the GL renderer's, and it has to exist here or
 * menu.c does not link for the 8bpp/WEBSOFT target -- the three renderer
 * pathways share menu.c and only this file or gl_screen.c is compiled.
 *
 * For the Raven style (1) it is on/off here: the software fade is a palette
 * translation through mainTransTable, not a blend, so 0 means no dim and
 * anything above it means the classic Hexen II fade (interpolating the table
 * would change a deliberate look; uhexen2-a5nn.33).  Since #769 it also
 * scales the Panel, Dark, Raven + Box and row-strip backdrops, which this
 * renderer draws as a stippled Draw_FillAlpha. */
cvar_t		scr_menubgalpha = {"scr_menubgalpha", "1", CVAR_ARCHIVE};
#endif

#if !defined(H2W)
static qboolean	scr_drawloading;
/* realtime of the last progress, for the 25 s load timeout: see gl_screen.c */
static double	scr_disabled_time;
int		total_loading_size, current_loading_size, loading_stage;
#endif	/* H2W */
qboolean	scr_disabled_for_loading;
qboolean	scr_skipupdate;
qboolean	block_drawing;

static qpic_t	*scr_ram;
static qpic_t	*scr_net;
static qpic_t	*scr_turtle;

static void SCR_ScreenShot_f (void);

static const char	*plaquemessage = "";	// pointer to current plaque message

static void Plaque_Draw (const char *message, qboolean AlwaysDraw);
#if !defined(H2W)
/* procedures for the mission pack intro messages and objectives */
static void Info_Plaque_Draw (const char *message);
static void Bottom_Plaque_Draw (const char *message);
#endif	/* H2W */


/*
===============================================================================

CENTER PRINTING

===============================================================================
*/

static char	scr_centerstring[1024];
float		scr_centertime_off;
static int	scr_center_lines;
static int	scr_erase_lines;
//static int	scr_erase_center;

#define	MAXLINES	27
static int	lines;
static int	StartC[MAXLINES], EndC[MAXLINES], CorrectionC[MAXLINES];

#if !defined(H2W)
/* mission pack objectives: */
#define	MAX_INFO	1024
static char	infomessage[MAX_INFO];

static void UpdateInfoMessage (void)
{
	unsigned int i, check;
	const char *newmessage;

	q_strlcpy(infomessage, "Objectives:", sizeof(infomessage));

	if (!info_string_count)
		return;

	for (i = 0; i < 32; i++)
	{
		check = (1 << i);

		if (cl.info_mask & check)
		{
			newmessage = CL_GetInfoString(i);
			q_strlcat(infomessage, "@@", sizeof(infomessage));
			q_strlcat(infomessage, newmessage, sizeof(infomessage));
		}
	}

	for (i = 0; i < 32; i++)
	{
		check = (1 << i);

		if (cl.info_mask2 & check)
		{
			newmessage = CL_GetInfoString(i + 32);
			q_strlcat(infomessage, "@@", sizeof(infomessage));
			q_strlcat(infomessage, newmessage, sizeof(infomessage));
		}
	}
}
#endif	/* H2W */

/*
 * FindTextBreaks splits message into lines of at most Width visible columns
 * for the plaque and centerprint draws.  Each draw site copies a line into a
 * char[80], so no line may be longer than 79 bytes.  The lettering codes
 * \1..\4 (M_Print's charset selects) take no columns, so a run of them makes
 * a line of any length: an svc_centerprint of 300 codes overflowed the
 * client's stack.  A line that would not fit is cut at its last space within
 * 79 bytes (else at 79 bytes, never inside a code pair) and the rest is
 * broken afresh.  Every line that fits breaks exactly as it always has.
 */
static void FindTextBreaks (const char *message, int Width)
{
	const int	maxbytes = 79;
	int	pos, start, lastspace, oldlast, end, i;

	lines = pos = start = 0;
	lastspace = -1;
	CorrectionC[lines] = 0;

	while (1)
	{
		if (message[pos] == '\\' && (message[pos + 1] == '1' || message[pos + 1] == '2' || message[pos + 1] == '3' || message[pos + 1] == '4')) CorrectionC[lines] -= 2; 
		
		if (pos - start + CorrectionC[lines] >= Width || message[pos] == '@' || message[pos] == 0)
		{
			oldlast = lastspace;
			if (message[pos] == '@' || lastspace == -1 || message[pos] == 0)
				lastspace = pos;

			if (lastspace - start > maxbytes)
			{
				for (end = start + maxbytes; end > start && message[end] != 32; end--)
					;
				if (message[end] == 32)
					pos = end + 1;
				else
				{
					end = start + maxbytes;
					if (message[end - 1] == '\\' && message[end] >= '1' && message[end] <= '4')
						end--;
					pos = end;
				}

				StartC[lines] = start;
				EndC[lines] = end;
				CorrectionC[lines] = 0;
				for (i = start; i < end; i++)
				{
					if (message[i] == '\\' && message[i + 1] >= '1' && message[i + 1] <= '4')
						CorrectionC[lines] -= 2;
				}
				lines++;
				if (lines == MAXLINES)
					return;
				CorrectionC[lines] = 0;
				start = pos;
				lastspace = -1;
				continue;
			}

			StartC[lines] = start;
			EndC[lines] = lastspace;
			lines++;
			if (lines == MAXLINES)
				return;
			CorrectionC[lines] = 0;
			if (message[pos] == '@')
				start = pos + 1;
			else if (oldlast == -1)
				start = lastspace;
			else
				start = lastspace + 1;

			lastspace = -1;
		}

		if (message[pos] == 32)
			lastspace = pos;
		else if (message[pos] == 0)
			break;

		pos++;
	}
}

/* Line i of the last FindTextBreaks, never more than size - 1 bytes. */
static int SCR_TextLine (char *dst, size_t size, const char *message, int i)
{
	int	cnt = EndC[i] - StartC[i];

	if (cnt < 0)
		cnt = 0;
	if (cnt > (int)size - 1)
		cnt = (int)size - 1;
	memcpy (dst, message + StartC[i], cnt);
	dst[cnt] = 0;
	return cnt;
}

/*
==============
SCR_CenterPrint

Called for important messages that should stay in the center of the screen
for a few moments
==============
*/
void SCR_CenterPrint (const char *str)
{
	strncpy (scr_centerstring, str, sizeof(scr_centerstring)-1);
	scr_centertime_off = scr_centertime.value;

	/* skip leading _ for line count (bottom plaque prefix) */
	FindTextBreaks(scr_centerstring[0] == '_' ?
		       scr_centerstring + 1 : scr_centerstring, 38);
	scr_center_lines = lines;
}

/* No console echo to leave out: this renderer has no con_logcenterprint. */
void SCR_CenterPrintNoLog (const char *str)
{
	SCR_CenterPrint (str);
}

/*
static void SCR_EraseCenterString (void)
{
	int	y, height;

	if (scr_erase_center++ > vid.numpages)
	{
		scr_erase_lines = 0;
		return;
	}

//	y = (25-lines) * 8 / 2;
	y = (scr_center_lines <= 4) ? vid.height*0.35 : 48;

	scr_copytop = 1;
	height = q_min(8 * scr_erase_lines, vid.height - y - 1);
	Draw_TileClear (0, y, vid.width, height);
}
*/

static void SCR_DrawCenterString (void)
{
	int	i;
	int	bx, by;
	char	temp[80];

//	scr_erase_center = 0;

	FindTextBreaks(scr_centerstring, 38);

	by = (25-lines) * 8 / 2 + ((vid.height - 200)>>1);

#if defined(WEBSOFT)
	/* gl_screen.c's background, same rectangles and alphas; the 8bpp
	 * framebuffer has no blend, so Draw_FillAlpha stipples it as every
	 * other translucent fill here does (#329). */
	if (scr_centerprintbg.integer && lines > 0)
	{
		const int pad = 8;
		int bg_w = (scr_centerprintbg.integer == 1) ? (int)vid.width : 38 * 8 + pad * 2;

		Draw_FillAlpha ((vid.width - bg_w) / 2, by - pad, bg_w, lines * 8 + pad * 2,
				0.0f, 0.0f, 0.0f,
				(scr_centerprintbg.integer == 1) ? 0.30f : 0.50f);
	}
#endif

	for (i = 0; i < lines; i++, by += 8)
	{
		SCR_TextLine (temp, sizeof(temp), scr_centerstring, i);
		bx = (40-strlen(temp) - CorrectionC[i]) * 8 / 2;
		M_Print (bx, by, temp);
	}
}

static qboolean SCR_CheckDrawCenterString2 (void)
{
	scr_copytop = 1;
	if (scr_center_lines > scr_erase_lines)
		scr_erase_lines = scr_center_lines;

	scr_centertime_off -= host_frametime;

	if (scr_centertime_off <= 0 && !cl.intermission)
		return false;
	if (Key_GetDest() != key_game)
		return false;

	return true;
}

static void SCR_CheckDrawCenterString (void)
{
	if (! SCR_CheckDrawCenterString2())
		return;
#if !defined(H2W)
	if (intro_playing || scr_centerstring[0] == '_')
	{
		Bottom_Plaque_Draw(scr_centerstring[0] == '_' ?
				   scr_centerstring + 1 : scr_centerstring);
		return;
	}
#endif	/* H2W */
	SCR_DrawCenterString ();
}

//=============================================================================


/*
====================
AdaptFovx
Adapt a 4:3 horizontal FOV to the current screen size using the "Hor+" scaling:
2.0 * atan(width / height * 3.0 / 4.0 * tan(fov43 / 2.0))
====================
*/
static float AdaptFovx (float fov_x, float width, float height)
{
	float	a, x;

	if (fov_x < 1 || fov_x > 179)
		Sys_Error ("Bad fov: %f", fov_x);

	if (!scr_fov_adapt.integer)
		return fov_x;
	if ((x = height / width) == 0.75)
		return fov_x;
	a = atan(0.75 / x * tan(fov_x / 360 * M_PI));
	a = a * 360 / M_PI;
	return a;
}

/*
====================
CalcFovy
====================
*/
static float CalcFovy (float fov_x, float width, float height)
{
	float	a, x;

	if (fov_x < 1 || fov_x > 179)
		Sys_Error ("Bad fov: %f", fov_x);

	x = width / tan(fov_x / 360 * M_PI);
	a = atan(height / x);
	a = a * 360 / M_PI;
	return a;
}

/*
=================
SCR_CalcRefdef

Must be called whenever vid changes
Internal use only
=================
*/
/*
====================
SCR_PublishEffectiveFov

Mirror the rendered field of view into the read-only cvars gamecode can see.
Guarded on change: the values only move when fov, the window aspect or the
zoom does, so the usual frame does a float compare and nothing else.
uhexen2-vsxi
====================
*/
/* gl_screen.c's SCR_ZoomFovScale (#766).  This renderer draws fov and
 * never zoom_fov, so input never needs scaling for a narrower view. */
float SCR_ZoomFovScale (void)
{
	return 1.f;
}

static void SCR_PublishEffectiveFov (void)
{
	if (scr_fov_effective.value != r_refdef.fov_x)
		Cvar_SetValueROM ("fov_effective", r_refdef.fov_x);
	if (scr_fov_effective_y.value != r_refdef.fov_y)
		Cvar_SetValueROM ("fov_effective_y", r_refdef.fov_y);
}

static void SCR_CalcRefdef (void)
{
	vrect_t		vrect;

	scr_fullupdate = 0;		// force a background redraw

// bound viewsize
	if (scr_viewsize.integer < 30)
		Cvar_SetQuick (&scr_viewsize, "30");
	else if (scr_viewsize.integer > 140)
		Cvar_SetQuick (&scr_viewsize, "140");

// bound field of view
	if (scr_fov.integer < 10)
		Cvar_SetQuick (&scr_fov, "10");
	else if (scr_fov.integer > 130)
		Cvar_SetQuick (&scr_fov, "130");

	vid.recalc_refdef = 0;

// force the status bar to redraw
	SB_ViewSizeChanged ();
	Sbar_Changed();

// intermission is always full screen
	if (scr_viewsize.integer >= 110 || cl.intermission)
		sb_lines = 0;		// no status bar
	else
		sb_lines = 46;

// these calculations mirror those in R_Init() for r_refdef, but take no
// account of water warping
	vrect.x = 0;
	vrect.y = 0;
	vrect.width = vid.width;
	vrect.height = vid.height;

	R_SetVrect (&vrect, &scr_vrect, sb_lines);
	r_refdef.vrect = scr_vrect;
	r_refdef.fov_x = AdaptFovx (scr_fov.value, r_refdef.vrect.width, r_refdef.vrect.height);
	r_refdef.fov_y = CalcFovy (r_refdef.fov_x, r_refdef.vrect.width, r_refdef.vrect.height);

	SCR_PublishEffectiveFov ();

// guard against going from one mode to another that's less than half the
// vertical resolution
	if (scr_con_current > vid.height)
		scr_con_current = vid.height;

// notify the refresh of the change
	R_ViewChanged (vid.aspect);
}

//=============================================================================


/*
=================
SCR_SizeUp_f

Keybinding command
=================
*/
static void SCR_SizeUp_f (void)
{
	Cvar_SetValueQuick (&scr_viewsize, scr_viewsize.integer + 10);
}

/*
=================
SCR_SizeDown_f

Keybinding command
=================
*/
static void SCR_SizeDown_f (void)
{
	Cvar_SetValueQuick (&scr_viewsize, scr_viewsize.integer - 10);
}

static void SCR_Callback_refdef (cvar_t *var)
{
	vid.recalc_refdef = 1;
}

//=============================================================================


/*
==================
SCR_Init
==================
*/
void SCR_Init (void)
{
	scr_ram = Draw_PicFromWad ("ram");
	scr_net = Draw_PicFromWad ("net");
	scr_turtle = Draw_PicFromWad ("turtle");

	if (draw_reinit)
		return;

	Cvar_SetCallback (&scr_fov, SCR_Callback_refdef);
	Cvar_SetCallback (&scr_fov_adapt, SCR_Callback_refdef);
	Cvar_SetCallback (&scr_viewsize, SCR_Callback_refdef);
	Cvar_RegisterVariable (&scr_fov);
	Cvar_RegisterVariable (&scr_fov_effective);
	Cvar_RegisterVariable (&scr_fov_effective_y);
	Cvar_RegisterVariable (&scr_fov_adapt);
	Cvar_RegisterVariable (&scr_viewsize);
	Cvar_RegisterVariable (&scr_contrans);
	Cvar_RegisterVariable (&scr_conspeed);
	Cvar_RegisterVariable (&scr_showram);
	Cvar_RegisterVariable (&scr_showturtle);
	Cvar_RegisterVariable (&scr_showpause);
	Cvar_RegisterVariable (&scr_showfps);
	Cvar_RegisterVariable (&scr_showspeed);
	Cvar_RegisterVariable (&scr_showclock);
	Cvar_RegisterAlias (&alias_scr_showfps, &scr_showfps);
	Cvar_RegisterAlias (&alias_scr_clock, &scr_showclock);
#if defined(WEBSOFT)
	Cvar_RegisterVariable (&scr_centerprintbg);
	Cvar_RegisterVariable (&scr_menubgstyle);
	Cvar_RegisterVariable (&scr_menubgalpha);
#endif
	Cvar_RegisterVariable (&scr_centertime);

	Cmd_AddCommand ("screenshot",SCR_ScreenShot_f);
	Cmd_AddCommand ("sizeup",SCR_SizeUp_f);
	Cmd_AddCommand ("sizedown",SCR_SizeDown_f);

	scr_initialized = true;
	con_forcedup = true;	// we're just initialized and not connected yet
}

//=============================================================================


/*
==============
SCR_DrawRam
==============
*/
static void SCR_DrawRam (void)
{
	if (!scr_showram.integer)
		return;

	if (!r_cache_thrash)
		return;

	Draw_Pic (scr_vrect.x+32, scr_vrect.y, scr_ram);
}

/*
==============
SCR_DrawTurtle
==============
*/
static void SCR_DrawTurtle (void)
{
	static int	count;

	if (!scr_showturtle.integer)
		return;

	if (host_frametime < HX_FRAME_TIME)
	{
		count = 0;
		return;
	}

	count++;
	if (count < 3)
		return;

	Draw_Pic (scr_vrect.x, scr_vrect.y, scr_turtle);
}

/*
==============
SCR_DrawNet
==============
*/
static void SCR_DrawNet (void)
{
#if !defined(H2W)
	if (realtime - cl.last_received_message < 0.3)
		return;
#else
	if (cls.netchan.outgoing_sequence -
			cls.netchan.incoming_acknowledged < UPDATE_BACKUP-1)
		return;
#endif
	if (cls.demoplayback)
		return;

	Draw_Pic (scr_vrect.x+64, scr_vrect.y, scr_net);
}

/*
==============
SCR_DrawDevStats

The 8bpp pathway's copy of the devstats overlay.  Present because `devstats`
itself is declared in cl_main.c, which both clients compile -- a cvar that
exists on this target and draws nothing would be worse than no cvar at all.

Same rows and the same reading as the GL one (gl_screen.c), minus the canvas:
this renderer has no CANVAS_INFO and no scr_infoscale, so the overlay is 8px
text at a fixed corner, which is what everything else here is.
uhexen2-a5nn.34
==============
*/
static void SCR_DrawDevStats (void)
{
	const int	x = 8;
	char	str[48];
	int	y = 8;

	if (!devstats.integer)
		return;

	sprintf (str, "devstats | Curr  Peak");
	Draw_String (x, y, str);	y += 8;
	sprintf (str, "---------+-----------");
	Draw_String (x, y, str);	y += 8;

	sprintf (str, "Edicts   |%5i %5i", dev_stats.edicts, dev_peakstats.edicts);
	Draw_String (x, y, str);	y += 8;
	sprintf (str, "Packet   |%5i %5i", dev_stats.packetsize, dev_peakstats.packetsize);
	Draw_String (x, y, str);	y += 8;
	sprintf (str, "Visedicts|%5i %5i", dev_stats.visedicts, dev_peakstats.visedicts);
	Draw_String (x, y, str);	y += 8;
	sprintf (str, "Efrags   |%5i %5i", dev_stats.efrags, dev_peakstats.efrags);
	Draw_String (x, y, str);	y += 8;
	sprintf (str, "Dlights  |%5i %5i", dev_stats.dlights, dev_peakstats.dlights);
	Draw_String (x, y, str);	y += 8;
	sprintf (str, "Effects  |%5i %5i", dev_stats.effects, dev_peakstats.effects);
	Draw_String (x, y, str);	y += 8;
	sprintf (str, "Streams  |%5i %5i", dev_stats.streams, dev_peakstats.streams);
	Draw_String (x, y, str);
}

static void SCR_DrawFPS (void)
{
	static double	oldtime = 0;
	static double	lastfps = 0;
	static int	oldframecount = 0;
	double	elapsed_time;
	int	frames;
	char	st[16];
	int	x, y;

	if (!scr_showfps.integer)
		return;

	elapsed_time = realtime - oldtime;
	frames = r_framecount - oldframecount;

	if (elapsed_time < 0 || frames < 0)
	{
		oldtime = realtime;
		oldframecount = r_framecount;
		return;
	}
	// update value every 3/4 second
	if (elapsed_time > 0.75)
	{
		lastfps = frames / elapsed_time;
		oldtime = realtime;
		oldframecount = r_framecount;
	}

	sprintf(st, "%4.0f FPS", lastfps);
	x = vid.width - strlen(st) * 8 - 8;
	y = vid.height - sb_lines - 8;
//	Draw_TileClear(x, y, strlen(st) * 8, 8);
	Draw_String(x, y, st);
}

/* SCR_DrawClock / SCR_DrawSpeed: gl_screen.c's, stacked the same way above
 * the FPS line, in this module's bottom-right corner (vid size less the
 * status bar) since there is no SCR_InfoCorner canvas here.  #329 */
static void SCR_DrawClock (void)
{
	char	st[16];
	int	x, y, right;
	int	minutes, seconds;

	if (!scr_showclock.integer)
		return;

	if (scr_showclock.integer >= 2)
	{
		/* Wall clock (real time) */
		time_t	rawtime;
		struct tm *ti;
		time(&rawtime);
		ti = localtime(&rawtime);
		if (!ti) return;
		if (scr_showclock.integer == 3)
			sprintf(st, "%02d:%02d:%02d", ti->tm_hour, ti->tm_min, ti->tm_sec);
		else
			sprintf(st, "%02d:%02d", ti->tm_hour, ti->tm_min);
	}
	else
	{
		/* Game time (level elapsed) */
		seconds = (int)cl.time;
		minutes = seconds / 60;
		seconds %= 60;
		if (minutes >= 60)
			sprintf(st, "%d:%02d:%02d", minutes / 60, minutes % 60, seconds);
		else
			sprintf(st, "%d:%02d", minutes, seconds);
	}

	right = vid.width;
	y = vid.height - sb_lines;
	x = right - strlen(st) * 8 - 8;
	y -= 16 + (scr_showfps.integer ? 8 : 0);
	Draw_String(x, y, st);

	/* Also show host uptime below the clock */
	if (scr_showclock.integer >= 2)
	{
		seconds = (int)realtime;
		minutes = seconds / 60;
		seconds %= 60;
		if (minutes >= 60)
			sprintf(st, "%d:%02d:%02d", minutes / 60, minutes % 60, seconds);
		else
			sprintf(st, "%d:%02d", minutes, seconds);
		x = right - strlen(st) * 8 - 8;
		y -= 8;
		Draw_String(x, y, st);
	}
}

static void SCR_DrawSpeed (void)
{
	static float	display_speed = -1;
	static float	maxspeed = 0;
	static double	lasttime = 0;
	vec3_t		vel;
	float		speed;
	char		st[12];
	int		x, y;

	if (!scr_showspeed.integer)
		return;
	if (cls.state != ca_active)
		return;

	/* horizontal speed only (no vertical component) */
	vel[0] = cl.velocity[0];
	vel[1] = cl.velocity[1];
	vel[2] = 0;
	speed = VectorLength (vel);
	if (speed > maxspeed)
		maxspeed = speed;

	/* update display value every 0.1 seconds */
	if (realtime - lasttime >= 0.1)
	{
		display_speed = maxspeed;
		maxspeed = 0;
		lasttime = realtime;
	}
	if (display_speed < 0)
		return;

	sprintf (st, "%d", (int)display_speed);
	x = vid.width - strlen(st) * 8 - 8;
	y = vid.height - sb_lines - 8;
	if (scr_showfps.integer)
		y -= 8;
	if (scr_showclock.integer)
		y -= 8;
	Draw_String (x, y, st);
}

/*
==============
DrawPause
==============
*/
static void SCR_DrawPause (void)
{
	static qboolean	newdraw = false;
	static float	LogoPercent, LogoTargetPercent;
	qpic_t	*pic;
	int	finaly;
	float	delta;

	if (!scr_showpause.integer)	// turn off for screenshots
		return;

	if (!cl.paused)
	{
		newdraw = false;
		return;
	}

	if (!newdraw)
	{
		newdraw = true;
		LogoTargetPercent = 1;
		LogoPercent = 0;
	}

	pic = Draw_CachePic ("gfx/menu/paused.lmp");
//	Draw_Pic ( (vid.width - pic->width)/2, (vid.height - 48 - pic->height)/2, pic);

	if (LogoPercent < LogoTargetPercent)
	{
		delta = ((LogoTargetPercent - LogoPercent) / .5) * host_frametime;
		if (delta < 0.004)
			delta = 0.004;
		LogoPercent += delta;
		if (LogoPercent > LogoTargetPercent)
			LogoPercent = LogoTargetPercent;
	}

	finaly = ((float)pic->height * LogoPercent) - pic->height;
	Draw_TransPicCropped ( (vid.width - pic->width)/2, finaly, pic);
}

#if !defined(H2W)
#include "scr_loading.inc"

/*
==============
SCR_DrawLoading
==============
*/
#if !defined(DRAW_PROGRESSBARS)
void SCR_DrawLoading (void)
{
	int	offset;
	qpic_t	*pic;

	if (!scr_drawloading && loading_stage == 0)
		return;

	pic = Draw_CacheLoadingPic ();
	offset = (vid.width - pic->width) / 2;
	Draw_TransPic (offset, 0, pic);
	/* The 8bpp framebuffer keeps the last frame: wipe the old line. */
	if (scr_loadinglive)
		Draw_Fill (0, pic->height + 5, vid.width, 26, 0);
	SCR_DrawLoadingStatus (pic->height + 8);
}
#else
void SCR_DrawLoading (void)
{
	int	size, count, offset;
	qpic_t	*pic;

	if (!scr_drawloading && loading_stage == 0)
		return;

	pic = Draw_CachePic ("gfx/menu/loading.lmp");
	offset = (vid.width - pic->width) / 2;
	Draw_TransPic (offset, 0, pic);
	if (scr_loadinglive)
		Draw_Fill (0, pic->height + 5, vid.width, 26, 0);
	SCR_DrawLoadingStatus (pic->height + 8);

	if (loading_stage == 0)
		return;

	size = (total_loading_size) ?
		(current_loading_size * 106 / total_loading_size) : 0;
	offset += 42;

	count = (loading_stage == 1) ? size : 106;
	if (count)
	{
		Draw_Fill (offset, 87+0, count, 1, 136);
		Draw_Fill (offset, 87+1, count, 4, 138);
		Draw_Fill (offset, 87+5, count, 1, 136);
	}

	count = (loading_stage == 2) ? size : 0;
	if (count)
	{
		Draw_Fill (offset, 97+0, count, 1, 168);
		Draw_Fill (offset, 97+1, count, 4, 170);
		Draw_Fill (offset, 97+5, count, 1, 168);
	}
}
#endif	/* !DRAW_PROGRESSBARS */

/*
===============
SCR_BeginLoadingPlaque

================
*/
void SCR_BeginLoadingPlaque (void)
{
	S_StopAllSounds (true);

	if (cls.state != ca_connected)
		return;
	if (cls.signon != SIGNONS)
		return;

// redraw with no console and the loading plaque
	Con_ClearNotify ();
	scr_centertime_off = 0;
	scr_con_current = 0;

	SCR_LoadingBegin ();
	scr_drawloading = true;
	scr_fullupdate = 0;
	Sbar_Changed();
	SCR_UpdateScreen ();
	scr_drawloading = false;

	scr_disabled_for_loading = true;
	scr_disabled_time = realtime;
}

/*
===============
SCR_EndLoadingPlaque

================
*/
void SCR_EndLoadingPlaque (void)
{
	scr_disabled_for_loading = false;
	scr_fullupdate = 0;
	scr_topupdate = 0;
	SCR_LoadingEnd ();
	Con_ClearNotify ();
}

/* The plaque is up: redraw it and its status line over the frame the 8bpp
 * buffer still holds, with nothing from the world. */
static void SCR_DrawLoadingLive (void)
{
	vrect_t		vrect;

	if (!scr_initialized || !con_initialized || cls.state == ca_dedicated)
		return;

	scr_loadinglive = true;
	scr_drawloading = true;
	D_EnableBackBufferAccess ();
	SCR_DrawLoading ();
	D_DisableBackBufferAccess ();
	scr_drawloading = false;
	scr_loadinglive = false;

	vrect.x = 0;
	vrect.y = 0;
	vrect.width = vid.width;
	vrect.height = vid.height;
	vrect.pnext = NULL;
	VID_Update (&vrect);
	SCR_LoadingFrameDone ();
}
#endif	/* H2W */

//=============================================================================


/*
==================
SCR_SetUpToDrawConsole
==================
*/
static void SCR_SetUpToDrawConsole (void)
{
	Con_CheckResize ();

#if !defined(H2W)
	if (scr_drawloading)
		return;		// never a console with loading plaque

	con_forcedup = !cl.worldmodel || cls.signon != SIGNONS;
#else
	con_forcedup = cls.state != ca_active;
#endif	/* H2W */

	/* con_forcedup is decided here and nowhere else, and it is half of what
	 * decides where typed characters go -- so re-sync SDL text input with it
	 * here rather than leaving it to whoever last called Key_SetDest.  A
	 * Host_Error during a map load is the path that gets reported: it longjmps
	 * out with key_dest still key_game, the console comes up full height
	 * carrying the error, and without this the player can press Enter and the
	 * arrows but cannot type a single letter into it.  uhexen2-lx4m */
	Key_UpdateTextInputMode ();

// decide on the height of the console
	if (con_forcedup)
	{
		scr_conlines = vid.height;	// full screen
		scr_con_current = scr_conlines;
	}
	else if (Key_GetDest() == key_console)
		scr_conlines = vid.height / 2;	// half screen
	else
		scr_conlines = 0;		// none visible

	if (scr_conlines < scr_con_current)
	{
		scr_con_current -= scr_conspeed.value * host_frametime;
		if (scr_conlines > scr_con_current)
			scr_con_current = scr_conlines;
	}
	else if (scr_conlines > scr_con_current)
	{
		scr_con_current += scr_conspeed.value * host_frametime;
		if (scr_conlines < scr_con_current)
			scr_con_current = scr_conlines;
	}

	if (clearconsole++ < vid.numpages)
	{
		scr_copytop = 1;
		Draw_TileClear (0,(int)scr_con_current,vid.width, vid.height - (int)scr_con_current);
		Sbar_Changed();
	}
	else if (clearnotify++ < vid.numpages)
	{
		scr_copytop = 1;
		Draw_TileClear (0,0,vid.width, con_notifylines);
	}
	else
		con_notifylines = 0;
}

/*
==================
SCR_DrawConsole
==================
*/
static void SCR_DrawConsole (void)
{
	if (scr_con_current)
	{
		scr_copyeverything = 1;
		Con_DrawConsole (scr_con_current);
		clearconsole = 0;
	}
	else
	{
		keydest_t dest = Key_GetDest();
		if (dest == key_game || dest == key_message)
			Con_DrawNotify ();	// only draw notify in game
	}
}


/*
==============================================================================

SCREEN SHOTS

==============================================================================
*/

#if !defined(H2W)	/* FIXME!!! */
typedef struct
{
	char	manufacturer;
	char	version;
	char	encoding;
	char	bits_per_pixel;
	unsigned short	xmin,ymin,xmax,ymax;
	unsigned short	hres,vres;
	unsigned char	palette[48];
	char	reserved;
	char	color_planes;
	unsigned short	bytes_per_line;
	unsigned short	palette_type;
	char	filler[58];
	unsigned char	data;	// unbounded
} pcx_t;
#endif	/* H2W */

/*
==============
WritePCXfile
==============
*/
static int WritePCXfile (const char *filename, byte *data, int width, int height, int rowbytes, byte *palette)
{
	int	i, j;
	size_t	length;
	pcx_t	*pcx;
	byte	*pack;

	pcx = (pcx_t *) Hunk_TempAlloc (width*height*2+1000);
	if (pcx == NULL)
	{
		Con_Printf("%s: not enough memory\n", __thisfunc__);
		return -1;
	}

	pcx->manufacturer = 0x0a;	// PCX id
	pcx->version = 5;		// 256 color
	pcx->encoding = 1;		// uncompressed
	pcx->bits_per_pixel = 8;	// 256 color
	pcx->xmin = 0;
	pcx->ymin = 0;
	pcx->xmax = LittleShort((short)(width-1));
	pcx->ymax = LittleShort((short)(height-1));
	pcx->hres = LittleShort((short)width);
	pcx->vres = LittleShort((short)height);
	memset (pcx->palette, 0, sizeof(pcx->palette));
	pcx->color_planes = 1;		// chunky image
	pcx->bytes_per_line = LittleShort((short)width);
	pcx->palette_type = LittleShort(2);	// not a grey scale
	memset (pcx->filler, 0, sizeof(pcx->filler));

// pack the image
	pack = &pcx->data;

	for (i = 0; i < height; i++)
	{
		for (j = 0; j < width; j++)
		{
			if ( (*data & 0xc0) != 0xc0)
				*pack++ = *data++;
			else
			{
				*pack++ = 0xc1;
				*pack++ = *data++;
			}
		}

		data += rowbytes - width;
	}

// write the palette
	*pack++ = 0x0c;	// palette ID byte
	for (i = 0; i < 768; i++)
		*pack++ = *palette++;

// write output file 
	length = pack - (byte *)pcx;
	return FS_WriteFile(filename, pcx, length);
}

/*
==================
SCR_ScreenShot_f
==================
*/
#if !defined(H2W)
static const char scr_shotbase[] = "shots/hexen00.pcx";
#define SHOTNUM_POS 11
#else
static const char scr_shotbase[] = "shots/hw00.pcx";
#define SHOTNUM_POS 8
#endif
static void SCR_ScreenShot_f (void)
{
	char	pcxname[80];
	char	checkname[MAX_OSPATH];
	int	i;

	FS_MakePath_BUF (FS_USERDIR, NULL, checkname, sizeof(checkname), "shots");
	Sys_mkdir (checkname, false);
	// find a slot to save it to
	q_strlcpy (pcxname, scr_shotbase, sizeof(pcxname));
	for (i = 0; i <= 99; i++)
	{
		pcxname[SHOTNUM_POS+0] = i/10 + '0';
		pcxname[SHOTNUM_POS+1] = i%10 + '0';
		FS_MakePath_BUF (FS_USERDIR, NULL, checkname, sizeof(checkname), pcxname);
		if (Sys_FileType(checkname) == FS_ENT_NONE)
			break;	// file doesn't exist
	}
	if (i == 100)
	{
		Con_Printf ("%s: Couldn't create a PCX file\n", __thisfunc__);
		return;
	}

//
// save the pcx file
//
	D_EnableBackBufferAccess ();	// enable direct drawing of console
					// to back buffer

	i = WritePCXfile (pcxname, vid.buffer, vid.width, vid.height, vid.rowbytes, host_basepal);

	D_DisableBackBufferAccess ();	// for adapters that can't stay mapped
					// in for linear writes all the time

	if (i == 0)
		Con_Printf ("Wrote %s\n", pcxname);
}

//=============================================================================


static const char	*scr_notifystring;
static qboolean	scr_drawdialog;

static void SCR_DrawNotifyString (void)
{
	Plaque_Draw(scr_notifystring, true);
}

/*
==================
SCR_ModalMessage

Displays a text string in the center of the screen
and waits for a Y or N keypress.
==================
*/
int SCR_ModalMessage (const char *text, float timeout)
{
	double	deadline;

#if !defined(H2W)
	if (cls.state == ca_dedicated)
		return true;
#endif	/* H2W */

	/* See the note on this function in screen.h.  Waiting for a keypress by
	 * blocking cannot work on a target that delivers one only between frames,
	 * so decline rather than hang, and say so: a silent no is indistinguishable
	 * from a real answer.  The menus do not come through here: they draw their
	 * confirmations as a menu state instead. */
#ifdef __EMSCRIPTEN__
	Con_Printf ("SCR_ModalMessage: cannot wait for a keypress on this target; answering no\n");
	return false;
#else
	scr_notifystring = text;

// draw a fresh screen
	scr_fullupdate = 0;
	scr_drawdialog = true;
	SCR_UpdateScreen ();
	scr_drawdialog = false;

	S_ClearBuffer ();		// so dma doesn't loop current sound

	/* A timeout answers no.  Nothing needed one until vid_test, and vid_test
	 * needs it for the case the whole command exists to cover: a mode that
	 * comes up black, or outside what the monitor will display, where the
	 * player cannot read the prompt they are being asked to answer.  Waiting
	 * forever there is waiting forever.  uhexen2-x5e6 */
	deadline = (timeout > 0.0f) ? Sys_DoubleTime () + timeout : 0.0;

	do
	{
		key_count = -1;		// wait for a key down and up
		Sys_SendKeyEvents ();
		/* Sys_SendKeyEvents alone spins a core flat.  16 ms is a frame at
		 * 60 Hz and is imperceptible on a prompt nobody answers instantly. */
		Sys_Sleep (16);
		if (deadline > 0.0 && Sys_DoubleTime () > deadline)
			return false;
	} while (key_lastpress != 'y' && key_lastpress != 'n' && key_lastpress != K_ESCAPE);

	scr_fullupdate = 0;
	SCR_UpdateScreen ();

	return key_lastpress == 'y';
#endif	/* __EMSCRIPTEN__ */
}

//=============================================================================

/*
===============
SCR_BringDownConsole

Brings the console down and fades the palettes back to normal
================
*/
#if 0	/* all uses are commented out */
void SCR_BringDownConsole (void)
{
	int	i;

	scr_centertime_off = 0;

	for (i = 0; i < 20 && scr_conlines != scr_con_current; i++)
		SCR_UpdateScreen ();

	cl.cshifts[0].percent = 0;	// no area contents palette on next frame
	VID_SetPalette (host_basepal);
}
#endif

//=============================================================================

void SCR_SetPlaqueMessage (const char *msg)
{
	plaquemessage = msg;
}

static void Plaque_Draw (const char *message, qboolean AlwaysDraw)
{
	int	i;
	int	bx, by;
	char	temp[80];

	/* Any visible console, not just a full-screen one.  The old test only
	 * caught scr_con_current == vid.height, so the ordinary half-height
	 * drop-down let the plaque draw straight over the console text --
	 * BloodShot's "overriding the sprints", with a wall of gold plaque text
	 * across the lines he was trying to read.  Centerprints already behave
	 * this way (SCR_CheckDrawCenterString2 bails on key_dest != key_game);
	 * this makes the plaque agree with them.  AlwaysDraw still wins, which
	 * is what keeps the modal notify plaques visible.  uhexen2-u1n6 */
	if (scr_con_current > 0 && !AlwaysDraw)
		return;

	if (!*message)
		return;

	scr_needfull = true;

	FindTextBreaks(message, PLAQUE_WIDTH);

	by = (25-lines) * 8 / 2 + ((vid.height - 200)>>1);
	M_DrawTextBox (32, by - 16, PLAQUE_WIDTH + 4, lines + 2);

	for (i = 0; i < lines; i++, by += 8)
	{
		SCR_TextLine (temp, sizeof(temp), message, i);
		bx = (40-strlen(temp) - CorrectionC[i]) * 8 / 2;
		M_Print (bx, by, temp);
	}
}

#if !defined(H2W)
static void Info_Plaque_Draw (const char *message)
{
	int	i;
	int	bx, by;
	char	temp[80];

	/* Same as Plaque_Draw: suppress for any visible console, not only a
	 * full-screen one.  uhexen2-u1n6 */
	if (scr_con_current > 0)
		return;

	if (!info_string_count || !*message)
		return;

	scr_needfull = true;

	FindTextBreaks(message, PLAQUE_WIDTH+4);

	if (lines == MAXLINES)
	{
		Con_DPrintf("%s: line overflow error\n", __thisfunc__);
		lines = MAXLINES-1;
	}

	by = (25-lines) * 8 / 2 + ((vid.height - 200)>>1);
	M_DrawTextBox (15, by - 16, PLAQUE_WIDTH + 4 + 4, lines + 2);

	for (i = 0; i < lines; i++, by += 8)
	{
		SCR_TextLine (temp, sizeof(temp), message, i);
		bx = (40-strlen(temp) - CorrectionC[i]) * 8 / 2;
		M_Print (bx, by, temp);
	}
}

static void Bottom_Plaque_Draw (const char *message)
{
	int	i;
	int	bx, by;
	char	temp[80];

	if (!*message)
		return;

	scr_needfull = true;

	FindTextBreaks(message, PLAQUE_WIDTH);

	by = (((vid.height) / 8) - lines - 2) * 8;
	M_DrawTextBox (32, by - 16, PLAQUE_WIDTH + 4, lines + 2);

	for (i = 0; i < lines; i++, by += 8)
	{
		SCR_TextLine (temp, sizeof(temp), message, i);
		bx = (40-strlen(temp) - CorrectionC[i]) * 8 / 2;
		M_Print (bx, by, temp);
	}
}

//=============================================================================


static void I_Print (int cx, int cy, const char *str, int flags)
{
	int	num, x, y;
	const char	*s;

	x = cx + ((vid.width - 320)>>1);
	y = cy;
	if (!(flags & (INTERMISSION_PRINT_TOP|INTERMISSION_PRINT_TOPMOST)))
		y += ((vid.height - 200)>>1);
	s = str;

	while (*s)
	{
		num = (unsigned char)(*s);
		if (!(flags & INTERMISSION_PRINT_WHITE))
			num += 256;
		Draw_Character (x, y, num);
		s++;
		x += 8;
	}
}

#if FULLSCREEN_INTERMISSIONS
# if defined(WEBQUAKE)
/* The web builds publish the GL build's intermission API (draw_soft_web.c
 * supplies it for the 8bpp path), so they stretch at draw time rather than
 * caching a pre-resized copy. */
#	define	Load_IntermissionPic_FN(X,Y,Z)	Draw_CachePicNoTrans((X))
#	define	Draw_IntermissionPic_FN(X,Y,Z)	Draw_IntermissionPic((Z))
# else
#	define	Load_IntermissionPic_FN(X,Y,Z)	Draw_CachePicResize((X),(Y),(Z))
#	define	Draw_IntermissionPic_FN(X,Y,Z)	Draw_Pic(0,0,(Z))
# endif
#else
#	define	Load_IntermissionPic_FN(X,Y,Z)	Draw_CachePic((X))
#	define	Draw_IntermissionPic_FN(X,Y,Z)	Draw_Pic((X),(Y),(Z))
#endif

/*
===============
SB_IntermissionOverlay
===============
*/
static void SB_IntermissionOverlay (void)
{
	qpic_t	*pic;
	int	elapsed, size, bx, by, i;
	double	t;
	char		temp[80];
	const char	*message;

	scr_copyeverything = 1;
	scr_fullupdate = 0;

#if !defined(H2W)
	if (cl.gametype == GAME_DEATHMATCH)
#else
	if (!cl_siege)
#endif
	{
		Sbar_DeathmatchOverlay ();
		return;
	}

	if (cl.intermission_pic == NULL)
		Host_Error ("%s: NULL intermission picture", __thisfunc__);
	else
	{
		pic = Load_IntermissionPic_FN (cl.intermission_pic, vid.width, vid.height);
		Draw_IntermissionPic_FN (((vid.width - 320)>>1), ((vid.height - 200)>>1), pic);
	}

	if (cl.message_index >= 0 && cl.message_index < host_string_count)
		message = Host_GetString (cl.message_index);
	else if (cl.intermission_flags & INTERMISSION_NO_MESSAGE)
		message = "";
	else
	{
		message = ""; /* silence compilers */
		Host_Error ("%s: Intermission string #%d not available (host_string_count: %d)",
					__thisfunc__, cl.message_index, host_string_count);
	}

	if (cl.intermission_flags & INTERMISSION_NOT_CONNECTED)
		t = (realtime - cl.completed_time) * 20;
	else	t = (cl.time  - cl.completed_time) * 20;
	/* elapsed ends up indexing temp[]: a server can step svc_time back
	 * past completed_time, or send a time no int holds */
	if (!(t > 0))
		elapsed = 0;
	else if (t > 16777216)
		elapsed = 16777216;
	else
		elapsed = (int)t;
	if (cl.intermission_flags & INTERMISSION_PRINT_DELAY)
	{
		elapsed -= 50;	/* delay about 2.5 seconds */
		if (elapsed < 0)
			elapsed = 0;
	}

	FindTextBreaks(message, 38);

	if (cl.intermission_flags & INTERMISSION_PRINT_TOPMOST)
		by =  16;
	else	by = (25-lines) * 8 / 2;

	for (i = 0; i < lines; i++, by += 8)
	{
		size = SCR_TextLine (temp, sizeof(temp), message, i);

		if (size > elapsed)
			size = elapsed;
		temp[size] = 0;

		bx = (40-strlen(temp) - CorrectionC[i]) * 8 / 2;
		I_Print (bx, by, temp, cl.intermission_flags);

		elapsed -= size;
		if (elapsed <= 0)
			break;
	}

	if (i == lines && cl.lasting_time && elapsed >= 20*cl.lasting_time)
		CL_SetupIntermission (cl.intermission_next);
}
#endif	/* H2W */

//=============================================================================

/*
==============
SCR_DrawDemoBar

The demo playback bar for the 8bpp software renderer (GitHub #123): seek rail
and cursor, demo name, playback state, base speed and elapsed map time.  The
body below is gl_screen.c's SCR_DrawDemoBar (Ironwail's SCR_DrawDemoControls)
line for line -- read that copy's header for the layout and the timeout rules,
and change the two together.  It runs unmodified because draw_soft_web.c
republishes the 2D API it uses: GL_SetCanvas places the 320-wide canvases,
Draw_FillAlpha and Draw_SetCharacterAlpha fade with the ordered stipple, and
SCR_CalcUIScale is 1, so the intermission placement reduces to 7/8 down the
framebuffer.

One difference from the GL copy: it ends by restoring CANVAS_DEFAULT.  A
software canvas is a translation of the drawing origin, and everything this
file draws after the bar's two call sites expects the default one.
==============
*/
#define DEMOBAR_CHARS	38	/* Ironwail's TIMEBAR_CHARS */
#define DEMOBAR_FADE	0.5f	/* seconds of fade-out at the end of the timeout */

static void SCR_DrawDemoBar (void)
{
	static float	showtime = 0.0f;
	static double	lastframe = 0.0;
	static double	lastactivity = 0.0;
	static qboolean	wasplaying = false;
	static qboolean	waspaused = false;
	static float	prevspeed = -1.0f;
	static float	prevbasespeed = -1.0f;
	int		i, x, y, cursor, mins, secs;
	float		frac, alpha, s;
	const char	*str, *colon;
	double		dt;

	if (!cls.demoplayback || scr_demobar_timeout.value < 0.0f)
	{
		showtime = 0.0f;
		wasplaying = false;
		lastframe = realtime;
		lastactivity = cls.demoactivity;
		return;
	}

	dt = realtime - lastframe;
	lastframe = realtime;
	if (dt < 0.0 || dt > 1.0)
		dt = 0.0;	/* loading hitch or clock reset: don't eat the timeout */

	if (!wasplaying || cl.paused != waspaused ||
	    cls.demospeed != prevspeed || cls.basedemospeed != prevbasespeed ||
	    cls.demospeed > cls.basedemospeed ||
	    cls.demoactivity != lastactivity || scr_demobar_timeout.value == 0.0f)
	{
		wasplaying = true;
		waspaused = cl.paused;
		prevspeed = cls.demospeed;
		prevbasespeed = cls.basedemospeed;
		lastactivity = cls.demoactivity;
		showtime = (scr_demobar_timeout.value > 0.0f) ? scr_demobar_timeout.value : 1.0f;
	}
	else
	{
		showtime -= (float) dt;
		if (showtime <= 0.0f)
		{
			showtime = 0.0f;
			return;
		}
	}

	alpha = (showtime < DEMOBAR_FADE) ? showtime / DEMOBAR_FADE : 1.0f;

	frac = (cls.demofh.length > 0)
		? (float)(cls.demofh.pos / (double) cls.demofh.length) : 0.0f;
	if (frac < 0.0f) frac = 0.0f;
	else if (frac > 1.0f) frac = 1.0f;

	if (cl.intermission)
	{
		int	gw, gh;

		GL_SetCanvas (CANVAS_MENU);
		SCR_GuiSize (&gw, &gh);
		s = SCR_CalcUIScale (&scr_menuscale);
		if (s > (float)gw / (float)UI_CANVAS_WIDTH)
			s = (float)gw / (float)UI_CANVAS_WIDTH;
		if (s < 0.0001f)
			s = 1.0f;
		y = (int)((float)gh / s) * 7 / 8;
	}
	else
	{
		GL_SetCanvas (CANVAS_SBAR);
		y = UI_SBAR_CANVAS_HEIGHT - 89;
	}
	x = (UI_CANVAS_WIDTH - DEMOBAR_CHARS * 8) / 2;

	Draw_FillAlpha (x - 8, y - 23, DEMOBAR_CHARS * 8 + 16, 35,
			0.0f, 0.0f, 0.0f, 0.5f * alpha);

	Draw_SetCharacterAlpha (alpha);

	if (cls.demospeed == 0.0f)
		str = "II";
	else if (cls.demospeed < 0.0f)
		str = "<<";	/* rewind, GitHub #76 */
	else if (cls.demospeed > 1.0f)
		str = ">>";
	else
		str = ">";
	Draw_String (x, y, str);

	if (cls.basedemospeed >= 1.0f)
		str = va ("%gx", cls.basedemospeed);
	else if (cls.basedemospeed > 0.0f)
		str = va ("1/%gx", 1.0f / cls.basedemospeed);
	else
		str = "";
	Draw_String (x + (DEMOBAR_CHARS - (int)strlen(str)) * 8, y, str);

	if (cls.demofilename[0])
		Draw_String ((UI_CANVAS_WIDTH - (int)strlen(cls.demofilename) * 8) / 2,
			     y, cls.demofilename);

	cursor = x + (int)((DEMOBAR_CHARS - 1) * 8 * frac);
	y -= 8;
	Draw_Character (x - 8, y, 256);
	for (i = 0; i < DEMOBAR_CHARS; i++)
		Draw_Character (x + i * 8, y, 257);
	Draw_Character (x + i * 8, y, 258);
	Draw_Character (cursor, y, 259);

	y -= 11;
	secs = (int) cl.time;
	mins = secs / 60;
	secs %= 60;
	str = va ("%i:%02i", mins, secs);
	colon = strchr (str, ':');
	x = cursor - (int)(colon - str) * 8;
	if (x < 0)
		x = 0;
	else if (x + (int)strlen(str) * 8 > UI_CANVAS_WIDTH)
		x = UI_CANVAS_WIDTH - (int)strlen(str) * 8;
	Draw_String (x, y, str);

	Draw_SetCharacterAlpha (1.0f);
	GL_SetCanvas (CANVAS_DEFAULT);
}


/*
==================
SCR_UpdateScreen

This is called every frame, and can also be called explicitly to flush
text to the screen.

WARNING: be very careful calling this from elsewhere, because the refresh
needs almost the entire 256k of stack space!
==================
*/
void SCR_UpdateScreen (void)
{
	vrect_t		vrect;

	if (scr_skipupdate || block_drawing)
		return;

	// don't draw if minimized (VID_IsMinimized is SDL3)
	if (VID_IsMinimized())
		return;

	scr_copytop = 0;
	scr_copyeverything = 0;

#if defined(H2W)
	if (scr_disabled_for_loading)
		return;
#else
	if (scr_disabled_for_loading)
	{
		if (!scr_loadingintick && realtime - scr_disabled_time > 25) {
		/* this can happen with clients connected to servers
		 * older than uHexen2-1.5.6 who don't issue an error
		 * upon changelevel failures. Or, it could happen if
		 * loading is taking a really long time.
		 */
			scr_disabled_for_loading = false;
			total_loading_size = 0;
			loading_stage = 0;
			SCR_LoadingEnd ();
			Con_Printf ("load timeout.\n");
		}
		else {
			if (SCR_LoadingFrameDue ())
				SCR_DrawLoadingLive ();
			return;
		}
	}

	if (cls.state == ca_dedicated)
		return;		// stdout only
#endif	/* H2W */

	if (!scr_initialized || !con_initialized)
		return;		// not initialized yet

//
// check for vid changes
//
	if (vid.recalc_refdef)
	{
		// something changed, so reorder the screen
		SCR_CalcRefdef ();
	}

//
// do 3D refresh drawing, and then update the screen
//
	D_EnableBackBufferAccess ();	// of all overlay stuff if drawing directly

	if (scr_needfull && (!plaquemessage || !*plaquemessage || !SCR_CheckDrawCenterString2()))
		scr_fullupdate = 0;

	if (scr_fullupdate++ < vid.numpages)
	{	// clear the entire screen
		scr_copyeverything = 1;
		Draw_TileClear (0,0,vid.width,vid.height);
		Sbar_Changed();
	}
	else if (scr_topupdate++ < vid.numpages)
	{
		scr_copyeverything = 1;
		Draw_TileClear (0,0,vid.width,100);
		Sbar_Changed();
	}

//	pconupdate = NULL;

	SCR_SetUpToDrawConsole ();
//	SCR_EraseCenterString ();

	D_DisableBackBufferAccess ();	// for adapters that can't stay mapped
					// in for linear writes all the time

#if FULLSCREEN_INTERMISSIONS
	// no need to draw view in fullscreen intermission screens
	if (!cl.intermission)
#endif
	{
		VID_LockBuffer ();
		V_RenderView ();
		VID_UnlockBuffer ();
	}

	D_EnableBackBufferAccess ();	// of all overlay stuff if drawing directly

	if (scr_drawdialog)
	{
		Sbar_Draw ();
		GL_SetCanvas (CANVAS_DEFAULT);
		Draw_FadeScreen ();
		SCR_DrawNotifyString ();
		scr_copyeverything = true;
	}
	else if (cl.intermission)
	{
#if !defined(H2W)
		SB_IntermissionOverlay();
		SCR_DrawDemoBar ();
		if (!(cl.intermission_flags & INTERMISSION_NO_MENUS))
		{
			SCR_DrawConsole();
			M_Draw();
		}

		if (scr_drawloading)
			SCR_DrawLoading();
#endif	/* H2W */
	}
#if !defined(H2W)
	else if (scr_drawloading)
	{
		Draw_FadeScreen ();
		SCR_DrawLoading ();
	}
#endif	/* H2W */
	else
	{
		if (crosshair.integer && !cls.demoplayback)
			Draw_Crosshair();

		if (!cls.demoplayback)
		{
			SCR_DrawRam();
			SCR_DrawNet();
			SCR_DrawTurtle();
			SCR_DrawPause();
			Sbar_Draw();
		}
		SCR_DrawDemoBar ();
		GL_SetCanvas (CANVAS_DEFAULT);
		SCR_CheckDrawCenterString();
		SCR_DrawFPS();
		SCR_DrawClock();
		SCR_DrawSpeed();
		SCR_DrawDevStats();

		Plaque_Draw(plaquemessage, false);
		SCR_DrawConsole();
		M_Draw();

#if !defined(H2W)
		if (info_up)
		{
			UpdateInfoMessage();
			Info_Plaque_Draw(infomessage);
		}
#endif	/* H2W */
	}

	D_DisableBackBufferAccess ();	// for adapters that can't stay mapped
					// in for linear writes all the time
	//if (pconupdate)
	//	D_UpdateRects (pconupdate);

	V_UpdatePalette ();

//
// update one of three areas
//
	if (scr_copyeverything)
	{
		vrect.x = 0;
		vrect.y = 0;
		vrect.width = vid.width;
		vrect.height = vid.height;
		vrect.pnext = NULL;

		VID_Update (&vrect);
	}
	else if (scr_copytop)
	{
		vrect.x = 0;
		vrect.y = 0;
		vrect.width = vid.width;
		vrect.height = vid.height - sb_lines;
		vrect.pnext = NULL;

		VID_Update (&vrect);
	}
	else
	{
		vrect.x = scr_vrect.x;
		vrect.y = scr_vrect.y;
		vrect.width = scr_vrect.width;
		vrect.height = scr_vrect.height;
		vrect.pnext = NULL;

		VID_Update (&vrect);
	}
}


/*
==================
SCR_UpdateWholeScreen
==================
*/
void SCR_UpdateWholeScreen (void)
{
	scr_fullupdate = 0;
	SCR_UpdateScreen ();
}

