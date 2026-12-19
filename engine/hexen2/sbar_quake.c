/*
 * sbar_quake.c -- Quake's status bar, for a player running Quake's player
 * code (#997)
 *
 * Ported from Ironwail's Quake/sbar.c, origin/master
 * d5979e289c788f24df5ede727a41386c864ca731 (2026-12-08): the classic HUD --
 * Sbar_LoadPics, Sbar_DrawInventory, Sbar_DrawFrags, Sbar_FacePic,
 * Sbar_AmmoPic, Sbar_ArmorPic, Sbar_Draw's HUD_CLASSIC branch, the solo and
 * deathmatch scoreboards and the intermission and finale overlays -- with
 * the finale text from gl_screen.c's SCR_DrawCenterString.
 *
 * Deviations, all because this is Hexen II's client:
 * - The art comes from the mounted Quake PAK's gfx.wad and its gfx/ .lmp
 *   pictures, which the filesystem serves under quake/ so they can never
 *   shadow Hexen II's.  Text uses Quake's conchars from the same wad.
 * - The id1 HUD only: no hipnotic or rogue art (those mission packs are not
 *   a Hexenwail mode), and no QuakeWorld or modern HUD styles yet.
 * - Hexenwail's CANVAS_SBAR is 193 lines tall, for Hexen II's inventory, so
 *   Quake's 48-line bar sits in its bottom 48 lines (SBQ_Y).
 * - Overlong level names are cut, not scrolled: Hexenwail has no 2D clip
 *   rectangle for Sbar_DrawScrollString.
 * - No sb_updates: every renderer here redraws the HUD each frame.
 * - What turns it on is STAT_QUAKEHUD, not a game directory: see
 *   quake_stats.h.
 *
 * Copyright (C) 1996-2001 Id Software, Inc.
 * Copyright (C) 2002-2009 John Fitzgibbons and others
 * Copyright (C) 2010-2014 QuakeSpasm developers
 *
 * This program is free software; you can redistribute it and/or
 * modify it under the terms of the GNU General Public License
 * as published by the Free Software Foundation; either version 2
 * of the License, or (at your option) any later version.
 *
 * This program is distributed in the hope that it will be useful,
 * but WITHOUT ANY WARRANTY; without even the implied warranty of
 * MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.
 *
 * See the GNU General Public License for more details.
 *
 * You should have received a copy of the GNU General Public License
 * along with this program; if not, write to the Free Software
 * Foundation, Inc., 51 Franklin Street, Fifth Floor, Boston, MA  02110-1301  USA
 */

#include "quakedef.h"
#include "quake_stats.h"

#define	STAT_MINUS		10	/* num frame for '-' stats digit */

/* Quake's bar is 48 lines (the 24-line inventory over the 24-line sbar);
 * Ironwail's Sbar_DrawPic adds 24 to put y = 0 at the top of the sbar. */
#define	SBQ_LINES		48
#define	SBQ_Y(y)		((y) + 24 + (UI_SBAR_CANVAS_HEIGHT - SBQ_LINES))

/* What scr_printspeed defaults to in Quake: characters per second of the
 * finale text. */
#define	SBQ_PRINTSPEED		8

static qpic_t	*sb_nums[2][11];
static qpic_t	*sb_colon, *sb_slash;
static qpic_t	*sb_ibar;
static qpic_t	*sb_sbar;
static qpic_t	*sb_scorebar;

static qpic_t	*sb_weapons[7][8];	/* 0 is active, 1 is owned, 2-6 are flashes */
static qpic_t	*sb_ammo[4];
static qpic_t	*sb_sigil[4];
static qpic_t	*sb_armor[3];
static qpic_t	*sb_items[32];

static qpic_t	*sb_faces[7][2];	/* 0 is gibbed, 1 is dead, 2-6 are alive */
					/* 0 is static, 1 is temporary animation */
static qpic_t	*sb_face_invis;
static qpic_t	*sb_face_quad;
static qpic_t	*sb_face_invuln;
static qpic_t	*sb_face_invis_invuln;
static qpic_t	*sb_disc;
static qpic_t	*sb_conchars;

static qpic_t	*sb_complete, *sb_inter, *sb_ranking, *sb_finale;

/* Everything Draw_MakeQuakePic handed out, for SbarQ_Init to free. */
#define	SBQ_MAXPICS		128
static qpic_t	*sbq_pics[SBQ_MAXPICS];
static int	sbq_numpics;

static byte	*sbq_wad;
static long	sbq_wadsize;
static byte	sbq_palette[768];

static enum { SBQ_UNTRIED, SBQ_READY, SBQ_FAILED } sbq_state;
static qboolean	sbq_was_active;
static int	sbq_lines_used = -1;

static qboolean	sbq_showscores;

static char	sbq_finale_text[1024];
static double	sbq_finale_start;

static int	fragsort[MAX_CLIENTS];
static int	scoreboardlines;

/*
===============================================================================

ART

===============================================================================
*/

static const lumpinfo_t *SbarQ_FindLump (const char *name)
{
	const wadinfo_t	*header = (const wadinfo_t *) sbq_wad;
	const lumpinfo_t	*lump;
	int		i, numlumps;

	numlumps = LittleLong (header->numlumps);
	lump = (const lumpinfo_t *) (sbq_wad + LittleLong (header->infotableofs));
	for (i = 0; i < numlumps; i++, lump++)
	{
		if (!q_strncasecmp (lump->name, name, sizeof(lump->name)))
			return lump;
	}
	return NULL;
}

/* The lump's bytes, or NULL if it is missing, compressed or not inside the
 * file. */
static const byte *SbarQ_LumpData (const char *name, int *size)
{
	const lumpinfo_t	*lump = SbarQ_FindLump (name);
	int		pos, len;

	if (!lump || lump->compression != CMP_NONE)
		return NULL;
	pos = LittleLong (lump->filepos);
	len = LittleLong (lump->disksize);
	if (pos < 0 || len < 0 || pos > sbq_wadsize || len > sbq_wadsize - pos)
		return NULL;
	*size = len;
	return sbq_wad + pos;
}

/* A qpic laid out in memory -- width, height, pixels -- from a lump or an
 * lmp, byte-swapped and bounds-checked.  Freed by the caller. */
static qpic_t *SbarQ_ParsePic (const byte *data, int size)
{
	qpic_t	*pic;
	int	w, h;

	if (size < 8)
		return NULL;
	w = LittleLong (((const int *) data)[0]);
	h = LittleLong (((const int *) data)[1]);
	if (w <= 0 || h <= 0 || w > 4096 || h > 4096 || w * h > size - 8)
		return NULL;
	pic = (qpic_t *) malloc (sizeof(qpic_t) + w * h);
	if (!pic)
		return NULL;
	pic->width = w;
	pic->height = h;
	memcpy (pic->data, data + 8, w * h);
	return pic;
}

static qpic_t *SbarQ_Upload (const char *name, const qpic_t *src)
{
	qpic_t	*pic;

	if (!src || sbq_numpics == SBQ_MAXPICS)
		return NULL;
	pic = Draw_MakeQuakePic (va("quake:%s", name), src, sbq_palette);
	sbq_pics[sbq_numpics++] = pic;
	return pic;
}

static qpic_t *SbarQ_WadPic (const char *name)
{
	const byte	*data;
	qpic_t		*src, *pic;
	int		size;

	data = SbarQ_LumpData (name, &size);
	if (!data)
		return NULL;
	src = SbarQ_ParsePic (data, size);
	pic = SbarQ_Upload (name, src);
	free (src);
	return pic;
}

static qpic_t *SbarQ_FilePic (const char *name)
{
	char		path[MAX_QPATH];
	unsigned int	path_id;
	byte		*data;
	qpic_t		*src, *pic;

	q_snprintf (path, sizeof(path), "quake/gfx/%s.lmp", name);
	data = FS_LoadMallocFile (path, &path_id);
	if (!data)
		return NULL;
	src = (path_id == 0) ? SbarQ_ParsePic (data, (int) fs_filesize) : NULL;
	free (data);
	pic = SbarQ_Upload (name, src);
	free (src);
	return pic;
}

/* Quake's conchars lump is a bare 128x128 block with 0 transparent; make
 * it a pic with 255 transparent, as Quake's Draw_Init does. */
static qpic_t *SbarQ_Charset (void)
{
	const byte	*data;
	qpic_t		*src, *pic;
	int		size, i;

	data = SbarQ_LumpData ("conchars", &size);
	if (!data || size < 128 * 128)
		return NULL;
	src = (qpic_t *) malloc (sizeof(qpic_t) + 128 * 128);
	if (!src)
		return NULL;
	src->width = src->height = 128;
	for (i = 0; i < 128 * 128; i++)
		src->data[i] = data[i] ? data[i] : 255;
	pic = SbarQ_Upload ("conchars", src);
	free (src);
	return pic;
}

static qboolean SbarQ_LoadWad (void)
{
	unsigned int	path_id;
	byte		*pal;
	const wadinfo_t	*header;
	int		numlumps, ofs;

	pal = FS_LoadMallocFile ("gfx/quakepal.lmp", &path_id);
	if (!pal || path_id != 0 || fs_filesize != (long) sizeof(sbq_palette))
	{
		free (pal);
		return false;
	}
	memcpy (sbq_palette, pal, sizeof(sbq_palette));
	free (pal);

	sbq_wad = FS_LoadMallocFile ("quake/gfx.wad", &path_id);
	if (!sbq_wad)
		return false;
	sbq_wadsize = fs_filesize;
	if (path_id != 0 || sbq_wadsize < (long) sizeof(wadinfo_t))
		return false;
	header = (const wadinfo_t *) sbq_wad;
	if (memcmp (header->identification, "WAD2", 4))
		return false;
	numlumps = LittleLong (header->numlumps);
	ofs = LittleLong (header->infotableofs);
	if (numlumps < 0 || ofs < 0 || ofs > sbq_wadsize ||
	    numlumps > (sbq_wadsize - ofs) / (long) sizeof(lumpinfo_t))
		return false;
	return true;
}

/* Sbar_LoadPics.  Every picture the id1 HUD draws; any missing one and the
 * Quake HUD stays off rather than drawing holes. */
static qboolean SbarQ_LoadPics (void)
{
	static const char *const weapons[7] =
	{
		"shotgun", "sshotgun", "nailgun", "snailgun",
		"rlaunch", "srlaunch", "lightng"
	};
	static const char *const ammo[4] =
	{
		"sb_shells", "sb_nails", "sb_rocket", "sb_cells"
	};
	static const char *const items[6] =
	{
		"sb_key1", "sb_key2", "sb_invis", "sb_invuln", "sb_suit", "sb_quad"
	};
	int	i, j;
	qboolean	ok = true;

#define	NEED(p)	do { if (!(p)) ok = false; } while (0)

	for (i = 0; i < 10; i++)
	{
		NEED (sb_nums[0][i] = SbarQ_WadPic (va("num_%i", i)));
		NEED (sb_nums[1][i] = SbarQ_WadPic (va("anum_%i", i)));
	}
	NEED (sb_nums[0][10] = SbarQ_WadPic ("num_minus"));
	NEED (sb_nums[1][10] = SbarQ_WadPic ("anum_minus"));
	NEED (sb_colon = SbarQ_WadPic ("num_colon"));
	NEED (sb_slash = SbarQ_WadPic ("num_slash"));

	for (i = 0; i < 7; i++)
	{
		NEED (sb_weapons[0][i] = SbarQ_WadPic (va("inv_%s", weapons[i])));
		NEED (sb_weapons[1][i] = SbarQ_WadPic (va("inv2_%s", weapons[i])));
		for (j = 0; j < 5; j++)
			NEED (sb_weapons[2+j][i] = SbarQ_WadPic (va("inva%i_%s", j+1, weapons[i])));
	}

	for (i = 0; i < 4; i++)
		NEED (sb_ammo[i] = SbarQ_WadPic (ammo[i]));
	for (i = 0; i < 3; i++)
		NEED (sb_armor[i] = SbarQ_WadPic (va("sb_armor%i", i+1)));
	for (i = 0; i < 6; i++)
		NEED (sb_items[i] = SbarQ_WadPic (items[i]));
	for (i = 0; i < 4; i++)
		NEED (sb_sigil[i] = SbarQ_WadPic (va("sb_sigil%i", i+1)));

	/* face1 is full health, face5 the worst. */
	for (i = 0; i < 5; i++)
	{
		NEED (sb_faces[4-i][0] = SbarQ_WadPic (va("face%i", i+1)));
		NEED (sb_faces[4-i][1] = SbarQ_WadPic (va("face_p%i", i+1)));
	}
	NEED (sb_face_invis = SbarQ_WadPic ("face_invis"));
	NEED (sb_face_invuln = SbarQ_WadPic ("face_invul2"));
	NEED (sb_face_invis_invuln = SbarQ_WadPic ("face_inv2"));
	NEED (sb_face_quad = SbarQ_WadPic ("face_quad"));

	NEED (sb_sbar = SbarQ_WadPic ("sbar"));
	NEED (sb_ibar = SbarQ_WadPic ("ibar"));
	NEED (sb_scorebar = SbarQ_WadPic ("scorebar"));
	NEED (sb_disc = SbarQ_WadPic ("disc"));
	NEED (sb_conchars = SbarQ_Charset ());

	NEED (sb_complete = SbarQ_FilePic ("complete"));
	NEED (sb_inter = SbarQ_FilePic ("inter"));
	NEED (sb_ranking = SbarQ_FilePic ("ranking"));
	NEED (sb_finale = SbarQ_FilePic ("finale"));
#undef	NEED

	return ok;
}

static void SbarQ_FreeArt (void)
{
	int	i;

	for (i = 0; i < sbq_numpics; i++)
		free (sbq_pics[i]);
	sbq_numpics = 0;
	free (sbq_wad);
	sbq_wad = NULL;
	sbq_wadsize = 0;
}

/*
===============
SbarQ_Init

From Sbar_Init, which runs at startup and again whenever the renderer's
textures were thrown away (vid_restart, a game change): the pictures made
before are dead, so drop them and load afresh the next time they are wanted.
===============
*/
static void SbarQ_ShowScores_f (void)
{
	sbq_showscores = true;
}

static void SbarQ_DontShowScores_f (void)
{
	sbq_showscores = false;
}

void SbarQ_Init (void)
{
	static qboolean	registered;

	SbarQ_FreeArt ();
	sbq_state = SBQ_UNTRIED;
	sbq_lines_used = -1;

	if (!registered)
	{
		/* Quake's own scoreboard key; Hexen II's +showdm and +showinfo
		 * open the same scoreboard (Sbar_ScoresHeld). */
		Cmd_AddCommand ("+showscores", SbarQ_ShowScores_f);
		Cmd_AddCommand ("-showscores", SbarQ_DontShowScores_f);
		registered = true;
	}
}

/*
===============
SbarQ_TexturesPurged

From D_ClearOpenGLTextures.  The art is loaded on first use, after host.c set
gl_texlevel, so every map change that purges the late textures deletes it
with them; keeping the pictures would draw whatever the next map's textures
got those names.  Drop them and load afresh on the next draw, as the menu's
cached pictures are.  The software renderer owns its pictures and never
calls this.
===============
*/
void SbarQ_TexturesPurged (void)
{
	SbarQ_FreeArt ();
	sbq_state = SBQ_UNTRIED;
}

/*
===============
SbarQ_Active

The server says this player runs Quake's player code, and the art for its
HUD is there.  Called every frame, so it also notices the HUD switching on
or off -- a Quake map after a Hexen II one, or back -- and has the view
resized for the other bar.
===============
*/
/* The art, loaded on first use */
static qboolean SbarQ_ArtReady (void)
{
	if (sbq_state == SBQ_UNTRIED)
	{
		if (SbarQ_LoadWad () && SbarQ_LoadPics ())
			sbq_state = SBQ_READY;
		else
		{
			Con_Printf ("Quake HUD unavailable: the mounted Quake PAK lacks gfx.wad or its pictures\n");
			SbarQ_FreeArt ();
			sbq_state = SBQ_FAILED;
		}
	}
	return sbq_state == SBQ_READY;
}

qboolean SbarQ_Active (void)
{
	qboolean	active = false;

	if (cl.stats[STAT_QUAKEHUD])
		active = SbarQ_ArtReady ();

	if (active != sbq_was_active)
	{
		sbq_was_active = active;
		vid.recalc_refdef = true;
	}
	return active;
}

/*
===============
SbarQ_Screens

Quake's intermission and finale screens: only where Quake's world sent the
intermission.  The Quake player on Hexen II's maps keeps Hexen II's screens,
which CL_SetupIntermission prepared.  And Quake's finale text where the
Quake maps mode's Shub-Niggurath died (#1275), over Hexen II's HUD:
SbarQ_FinaleQuakeMaps took it only with the art there.
===============
*/
qboolean SbarQ_Screens (void)
{
	if (cl.quake_finale && cl.intermission == 2)
		return true;
	return SbarQ_Active () && cl.stats[STAT_QUAKEHUD] == QHUD_QUAKE;
}

/*
===============
SbarQ_Lines

How many status-bar canvas lines Quake's bar keeps the 3D view out of
(Ironwail SCR_CalcRefdef): none when it is translucent or hidden.
===============
*/
static int SbarQ_ComputeLines (void)
{
	if (scr_viewsize.integer >= 120 || cl.intermission || scr_sbaralpha.value < 1)
		return 0;
	if (scr_viewsize.integer >= 110)
		return 24;
	return SBQ_LINES;
}

int SbarQ_Lines (void)
{
	sbq_lines_used = SbarQ_ComputeLines ();
	return sbq_lines_used;
}

/*
===============
SbarQ_StatChanged

From svc_updatestat.  CL_ParseClientdata's bookkeeping in Quake: the time
each item bit arrived, which the inventory flashes from.
===============
*/
void SbarQ_StatChanged (int stat, int oldval, int newval)
{
	int	j;

	if (stat == STAT_ITEMS && oldval != newval)
	{
		for (j = 0; j < 32; j++)
		{
			if ((newval & (1u << j)) && !(oldval & (1u << j)))
				cl.item_gettime[j] = cl.time;
		}
		cl.items = newval;
	}
}

/*
===============
SbarQ_Intermission / SbarQ_Finale

svc_intermission and svc_finale as Quake sends them (Ironwail
CL_ParseServerMessage): the first carries nothing, the second the text.
===============
*/
void SbarQ_Intermission (void)
{
	cl.intermission = 1;
	cl.completed_time = (int) cl.time;
	vid.recalc_refdef = true;
}

void SbarQ_Finale (const char *text)
{
	cl.intermission = 2;
	cl.completed_time = (int) cl.time;
	vid.recalc_refdef = true;
	q_strlcpy (sbq_finale_text, text, sizeof(sbq_finale_text));
	sbq_finale_start = cl.time;
}

/* svc_finale from the Quake maps mode's Shub-Niggurath (#1275), where the
 * HUD is Hexen II's: Quake's finale screen, drawn with the Quake PAK's
 * art.  Without it, the text is centerprinted, and the view stays the
 * game's, since Hexen II's intermission screen has no picture for it. */
void SbarQ_FinaleQuakeMaps (const char *text)
{
	if (!SbarQ_ArtReady ())
	{
		char	buf[sizeof(sbq_finale_text)], *c;

		/* '@' is Hexen II's centerprint line break (#1239) */
		q_strlcpy (buf, text, sizeof(buf));
		for (c = buf; *c; c++)
			if (*c == '\n')
				*c = '@';
		if (*buf)
			SCR_CenterPrint (buf);
		return;
	}
	cl.quake_finale = true;
	SbarQ_Finale (text);
}

/*
===============================================================================

DRAWING

===============================================================================
*/

static void Sbar_DrawPic (int x, int y, qpic_t *pic)
{
	Draw_TransPicCropped (x, SBQ_Y(y), pic);
}

static void Sbar_DrawPicAlpha (int x, int y, qpic_t *pic, float alpha)
{
	if (alpha >= 1)
		Draw_TransPicCropped (x, SBQ_Y(y), pic);
	else if (alpha > 0)
		Draw_AlphaPic (x, SBQ_Y(y), pic, alpha);
}

static void SbarQ_Char (int x, int y, int num)
{
	Draw_PicCharacter (x, y, sb_conchars, num);
}

static void SbarQ_String (int x, int y, const char *str)
{
	for ( ; *str; str++, x += 8)
		SbarQ_Char (x, y, (byte) *str);
}

static void Sbar_DrawCharacter (int x, int y, int num)
{
	SbarQ_Char (x, SBQ_Y(y), num);
}

static void Sbar_DrawString (int x, int y, const char *str)
{
	SbarQ_String (x, SBQ_Y(y), str);
}

/* Quake's palette colour index as a fill, so it reads the same on the 8bpp
 * renderer, whose palette is Hexen II's. */
static void SbarQ_Fill (int x, int y, int w, int h, int c)
{
	const byte	*rgb = sbq_palette + 3 * (c & 255);

	Draw_FillAlpha (x, y, w, h, rgb[0] / 255.0f, rgb[1] / 255.0f, rgb[2] / 255.0f, 1.0f);
}

static int Sbar_itoa (int num, char *buf)
{
	char	*str;
	int	pow10;
	int	dig;

	str = buf;

	if (num < 0)
	{
		*str++ = '-';
		num = -num;
	}

	for (pow10 = 10 ; num >= pow10 ; pow10 *= 10)
		;

	do
	{
		pow10 /= 10;
		dig = num/pow10;
		*str++ = '0'+dig;
		num -= dig*pow10;
	} while (pow10 != 1);

	*str = 0;

	return str-buf;
}

static void Sbar_DrawNum (int x, int y, int num, int digits, int color)
{
	char	str[12];
	char	*ptr;
	int	l, frame;

	/* -999: the minus sign plus three digits.  Quake capped only the top
	 * (johnfitz), and Sbar_itoa cannot negate INT_MIN. */
	num = q_max (-999, q_min (999, num));

	l = Sbar_itoa (num, str);
	ptr = str;
	if (l > digits)
		ptr += (l-digits);
	if (l < digits)
		x += (digits-l)*24;

	while (*ptr)
	{
		if (*ptr == '-')
			frame = STAT_MINUS;
		else
			frame = *ptr -'0';

		Sbar_DrawPic (x, y, sb_nums[color][frame]);
		x += 24;
		ptr++;
	}
}

static void Sbar_DrawSmallNum (int x, int y, int num)
{
	char	str[12];
	int	i;

	sprintf (str, "%3i", CLAMP (0, num, 999));
	for (i = 0; i < 3; i++)
		if (str[i] != ' ')
			Sbar_DrawCharacter (x + i*8, y, 18 + str[i] - '0');
}

static void Sbar_SortFrags (void)
{
	int	i, j, k;

	scoreboardlines = 0;
	for (i = 0; i < cl.maxclients && i < MAX_CLIENTS; i++)
	{
		if (cl.scores[i].name[0])
		{
			fragsort[scoreboardlines] = i;
			scoreboardlines++;
		}
	}

	for (i = 0; i < scoreboardlines; i++)
	{
		for (j = 0; j < scoreboardlines - 1 - i; j++)
		{
			if (cl.scores[fragsort[j]].frags < cl.scores[fragsort[j+1]].frags)
			{
				k = fragsort[j];
				fragsort[j] = fragsort[j+1];
				fragsort[j+1] = k;
			}
		}
	}
}

static int Sbar_ColorForMap (int m)
{
	return m + 8;
}

/* Ironwail's Mod_SanitizeMapDescription, as much of it as a fixed-width
 * charset needs: control characters would draw as glyphs. */
static void SbarQ_LevelName (char *out, size_t size)
{
	const char	*in = cl.levelname[0] ? cl.levelname : cl.mapname;
	size_t		n = 0;

	for ( ; *in && n + 1 < size; in++)
		out[n++] = ((byte) *in < 32) ? ' ' : *in;
	out[n] = 0;
}

static void Sbar_SoloScoreboard (void)
{
	char	str[256], name[sizeof(cl.levelname)];
	int	left, right, len;

	sprintf (str, "Kills: %i/%i", cl.stats[STAT_MONSTERS], cl.stats[STAT_TOTALMONSTERS]);
	left = 8 + strlen (str) * 8;
	Sbar_DrawString (8, 12, str);

	sprintf (str, "Secrets: %i/%i", cl.stats[STAT_SECRETS], cl.stats[STAT_TOTALSECRETS]);
	right = 312 - strlen (str) * 8;
	Sbar_DrawString (right, 12, str);

	/* QuakeSpasm customization: */
	q_snprintf (str, sizeof(str), "skill %i", (int)(skill.value + 0.5));
	Sbar_DrawString ((left + right) / 2 - strlen (str) * 4, 12, str);

	SbarQ_LevelName (name, sizeof(name));
	if (cl.levelname[0])
		q_snprintf (str, sizeof (str), "%s (%s)", name, cl.mapname);
	else
		q_strlcpy (str, name, sizeof(str));
	len = strlen (str);
	if (len > 40)
	{
		str[40] = 0;
		len = 40;
	}
	Sbar_DrawString (160 - len*4, 4, str);
}

static void SbarQ_DeathmatchOverlay (void);

static void Sbar_DrawScoreboard (void)
{
	Sbar_SoloScoreboard ();
	if (cl.gametype == GAME_DEATHMATCH)
		SbarQ_DeathmatchOverlay ();
}

static void Sbar_DrawInventory (void)
{
	int	i;
	float	time;
	int	flashon;

	Sbar_DrawPicAlpha (0, -24, sb_ibar, scr_sbaralpha.value);

// weapons
	for (i = 0; i < 7; i++)
	{
		if (cl.items & (IT_SHOTGUN<<i))
		{
			time = cl.item_gettime[i];
			flashon = (int)((cl.time - time)*10);
			if (flashon >= 10)
			{
				if (cl.stats[STAT_ACTIVEWEAPON] == (IT_SHOTGUN<<i))
					flashon = 1;
				else
					flashon = 0;
			}
			else
				flashon = (flashon%5) + 2;

			Sbar_DrawPic (i*24, -16, sb_weapons[flashon][i]);
		}
	}

// ammo counts
	for (i = 0; i < 4; i++)
		Sbar_DrawSmallNum (48*i + 10, -24, cl.stats[STAT_SHELLS+i]);

	flashon = 0;
// items
	for (i = 0; i < 6; i++)
	{
		if (cl.items & (1<<(17+i)))
		{
			time = cl.item_gettime[17+i];
			if (!(time && time > cl.time - 2 && flashon))
				Sbar_DrawPic (192 + i*16, -16, sb_items[i]);
		}
	}

// sigils
	for (i = 0; i < 4; i++)
	{
		if (cl.items & (1u<<(28+i)))
		{
			time = cl.item_gettime[28+i];
			if (!(time && time > cl.time - 2 && flashon))
				Sbar_DrawPic (320-32 + i*8, -16, sb_sigil[i]);
		}
	}
}

static void Sbar_DrawFrags (void)
{
	int	numscores, i, x, color;
	char	num[12];
	scoreboard_t	*s;

	Sbar_SortFrags ();

// draw the text
	numscores = q_min (scoreboardlines, 4);

	for (i = 0, x = 184; i < numscores; i++, x += 32)
	{
		s = &cl.scores[fragsort[i]];
		if (!s->name[0])
			continue;

	// top color
		color = s->colors & 0xf0;
		color = Sbar_ColorForMap (color);
		SbarQ_Fill (x + 10, SBQ_Y(-23), 28, 4, color);

	// bottom color
		color = (s->colors & 15)<<4;
		color = Sbar_ColorForMap (color);
		SbarQ_Fill (x + 10, SBQ_Y(-19), 28, 3, color);

	// number
		sprintf (num, "%3i", s->frags);
		Sbar_DrawCharacter (x + 12, -24, num[0]);
		Sbar_DrawCharacter (x + 20, -24, num[1]);
		Sbar_DrawCharacter (x + 28, -24, num[2]);

	// brackets
		if (fragsort[i] == cl.viewentity - 1)
		{
			Sbar_DrawCharacter (x + 6, -24, 16);
			Sbar_DrawCharacter (x + 32, -24, 17);
		}
	}
}

static qpic_t *Sbar_FacePic (void)
{
	int	f, anim;

	if ((cl.items & (IT_INVISIBILITY | IT_INVULNERABILITY))
			== (IT_INVISIBILITY | IT_INVULNERABILITY))
		return sb_face_invis_invuln;

	if (cl.items & IT_QUAD)
		return sb_face_quad;

	if (cl.items & IT_INVISIBILITY)
		return sb_face_invis;

	if (cl.items & IT_INVULNERABILITY)
		return sb_face_invuln;

	if (cl.stats[STAT_HEALTH] >= 100)
		f = 4;
	else
		f = cl.stats[STAT_HEALTH] / 20;
	if (f < 0)	// in case we ever decide to draw when health <= 0
		f = 0;

	anim = (cl.time <= cl.faceanimtime) ? 1 : 0;

	return sb_faces[f][anim];
}

static qpic_t *Sbar_AmmoPic (void)
{
	if (cl.items & IT_SHELLS)
		return sb_ammo[0];
	if (cl.items & IT_NAILS)
		return sb_ammo[1];
	if (cl.items & IT_ROCKETS)
		return sb_ammo[2];
	if (cl.items & IT_CELLS)
		return sb_ammo[3];
	return NULL;
}

static qpic_t *Sbar_ArmorPic (void)
{
	if (cl.items & IT_INVULNERABILITY)
		return sb_disc;
	if (cl.items & IT_ARMOR3)
		return sb_armor[2];
	if (cl.items & IT_ARMOR2)
		return sb_armor[1];
	if (cl.items & IT_ARMOR1)
		return sb_armor[0];
	return NULL;
}

/* The width of the bar, in CANVAS_DEFAULT units, for clearing beside it. */
static int SbarQ_DefaultCanvasWidth (void)
{
#if defined(GLQUAKE)
	int	w, h;

	SCR_SbarCanvasSize (&w, &h);
	return (int)((float) w * vid.width / glwidth + 0.5f);
#else
	return UI_CANVAS_WIDTH;
#endif
}

/*
===============
SbarQ_Draw

Sbar_Draw's HUD_CLASSIC branch.  Returns the canvas lines the bar covers,
the way Sbar_Draw does for the debug readouts.
===============
*/
int SbarQ_Draw (void)
{
	qpic_t	*pic;

	if (scr_con_current == vid.height)
		return 0;		// console is full screen
	if (cl.intermission)
		return 0;		// never draw sbar during intermission

	trans_level = 0;
	/* scr_sbaralpha has no callback to resize the view; notice here. */
	if (SbarQ_ComputeLines () != sbq_lines_used)
		vid.recalc_refdef = true;

	/* Don't leave the rows beside the bar to whatever the last frame drew:
	 * the 3D view stops above it (johnfitz). */
	if (sb_lines)
	{
		int	w = SbarQ_DefaultCanvasWidth ();

		GL_SetCanvas (CANVAS_DEFAULT);
		if (vid.width > w)
		{
			Draw_TileClear (0, vid.height - sb_lines, (vid.width - w) / 2, sb_lines);
			Draw_TileClear ((vid.width - w) / 2 + w, vid.height - sb_lines,
					vid.width - w - (vid.width - w) / 2, sb_lines);
		}
	}

	GL_SetCanvas (CANVAS_SBAR);

	if (scr_viewsize.integer < 110)
	{
		Sbar_DrawInventory ();
		if (cl.maxclients != 1)
			Sbar_DrawFrags ();
	}

	if (sbq_showscores || Sbar_ScoresHeld () || cl.stats[STAT_HEALTH] <= 0)
	{
		Sbar_DrawPicAlpha (0, 0, sb_scorebar, scr_sbaralpha.value);
		Sbar_DrawScoreboard ();
	}
	else if (scr_viewsize.integer < 120)
	{
		Sbar_DrawPicAlpha (0, 0, sb_sbar, scr_sbaralpha.value);

	// armor
		if (cl.items & IT_INVULNERABILITY)
		{
			Sbar_DrawNum (24, 0, 666, 3, 1);
			Sbar_DrawPic (0, 0, sb_disc);
		}
		else
		{
			Sbar_DrawNum (24, 0, cl.stats[STAT_ARMOR], 3, cl.stats[STAT_ARMOR] <= 25);
			pic = Sbar_ArmorPic ();
			if (pic)
				Sbar_DrawPic (0, 0, pic);
		}

	// face
		Sbar_DrawPic (112, 0, Sbar_FacePic ());

	// health
		Sbar_DrawNum (136, 0, cl.stats[STAT_HEALTH], 3, cl.stats[STAT_HEALTH] <= 25);

	// ammo icon
		pic = Sbar_AmmoPic ();
		if (pic)
			Sbar_DrawPic (224, 0, pic);

		Sbar_DrawNum (248, 0, cl.stats[STAT_AMMO], 3, cl.stats[STAT_AMMO] <= 10);
	}

	if (scr_viewsize.integer >= 120 && !(sbq_showscores || Sbar_ScoresHeld () || cl.stats[STAT_HEALTH] <= 0))
		return 0;
	return scr_viewsize.integer < 110 ? SBQ_LINES : 24;
}

/*
===============================================================================

OVERLAYS (CANVAS_MENU: 320 wide, Quake's 200 lines centred in it as Ironwail
centres them)

===============================================================================
*/

static int SbarQ_MenuTop (void)
{
#if defined(GLQUAKE) || defined(WEBQUAKE)
	int	gw, gh;
	float	s;

	SCR_GuiSize (&gw, &gh);
	s = q_min (SCR_CalcUIScale (&scr_menuscale), (float) gw / 320.0f);
	return q_max (0, (int)((gh / s - 200) / 2));
#else
	return q_max (0, (vid.height - 200) / 2);
#endif
}

static void SbarQ_MenuPic (int x, int y, qpic_t *pic)
{
	Draw_TransPicCropped (x, SbarQ_MenuTop () + y, pic);
}

static qpic_t *Sbar_IntermissionPicForChar (char c, int color)
{
	if ((unsigned)(c - '0') < 10)
		return sb_nums[color][c - '0'];
	if (c == '/')
		return sb_slash;
	if (c == ':')
		return sb_colon;
	if (c == '-')
		return sb_nums[color][STAT_MINUS];
	return NULL;
}

static int Sbar_IntermissionTextWidth (const char *str, int color)
{
	int len = 0;
	while (*str)
	{
		qpic_t *pic = Sbar_IntermissionPicForChar (*str++, color);
		len += pic ? pic->width : 24;
	}
	return len;
}

static void Sbar_IntermissionText (int x, int y, const char *str, int color)
{
	while (*str)
	{
		qpic_t *pic = Sbar_IntermissionPicForChar (*str++, color);
		if (!pic)
			continue;
		SbarQ_MenuPic (x, y, pic);
		x += pic->width;
	}
}

static void SbarQ_DeathmatchOverlay (void)
{
	int	i, k, l;
	int	top, bottom;
	int	x, y, f;
	char	num[12];
	scoreboard_t	*s;
	int	y0;

	GL_SetCanvas (CANVAS_MENU);
	y0 = SbarQ_MenuTop ();

	SbarQ_MenuPic ((320-sb_ranking->width)/2, 8, sb_ranking);

// scores
	Sbar_SortFrags ();

// draw the text
	l = scoreboardlines;

	x = 80;
	y = 40;
	for (i = 0; i < l; i++)
	{
		k = fragsort[i];
		s = &cl.scores[k];
		if (!s->name[0])
			continue;

	// draw background
		top = s->colors & 0xf0;
		bottom = (s->colors & 15)<<4;
		top = Sbar_ColorForMap (top);
		bottom = Sbar_ColorForMap (bottom);

		SbarQ_Fill (x, y0 + y, 40, 4, top);
		SbarQ_Fill (x, y0 + y+4, 40, 4, bottom);

	// draw number
		f = s->frags;
		sprintf (num, "%3i",f);

		SbarQ_Char (x+8, y0 + y, num[0]);
		SbarQ_Char (x+16, y0 + y, num[1]);
		SbarQ_Char (x+24, y0 + y, num[2]);

		if (k == cl.viewentity - 1)
			SbarQ_Char (x - 8, y0 + y, 12);

	// draw name: M_Print's brown text
		{
			const char	*c;
			int		cx = x + 64;

			for (c = s->name; *c; c++, cx += 8)
				SbarQ_Char (cx, y0 + y, (byte) *c + 128);
		}

		y += 10;
	}

	GL_SetCanvas (CANVAS_SBAR);
}

void SbarQ_IntermissionOverlay (void)
{
	char	time[32];
	char	secrets[32];
	char	monsters[32];
	char	map[80];
	int	ltime, lsecrets, lmonsters;
	int	total;

	if (cl.gametype == GAME_DEATHMATCH)
	{
		SbarQ_DeathmatchOverlay ();
		return;
	}

	GL_SetCanvas (CANVAS_MENU);

	q_snprintf (time, sizeof (time), "%d:%02d", cl.completed_time / 60, cl.completed_time % 60);
	q_snprintf (secrets, sizeof (secrets), "%d/%2d", cl.stats[STAT_SECRETS], cl.stats[STAT_TOTALSECRETS]);
	q_snprintf (monsters, sizeof (monsters), "%d/%2d", cl.stats[STAT_MONSTERS], cl.stats[STAT_TOTALMONSTERS]);
	SbarQ_LevelName (map, sizeof (map));
	if ((int) strlen (map) > 40)
		map[40] = 0;

	ltime = Sbar_IntermissionTextWidth (time, 0);
	lsecrets = Sbar_IntermissionTextWidth (secrets, 0);
	lmonsters = Sbar_IntermissionTextWidth (monsters, 0);

	total = q_max (ltime, lsecrets);
	total = q_max (lmonsters, total);

	total += sb_inter->width + 24;
	total = q_min (320, total);
	SbarQ_MenuPic (160 - total / 2, 56, sb_inter);

	SbarQ_MenuPic (160 - sb_complete->width / 2, 8, sb_complete);
	/* COM_TintString: the level name in Quake's brown, as Ironwail draws it. */
	{
		const char	*c;
		int		x = 160 - (int) strlen (map) * 8 / 2;

		for (c = map; *c; c++, x += 8)
			SbarQ_Char (x, SbarQ_MenuTop () + 36, ((byte) *c) | 128);
	}

	Sbar_IntermissionText (160 + total / 2 - ltime, 64, time, 0);
	Sbar_IntermissionText (160 + total / 2 - lsecrets, 104, secrets, 0);
	Sbar_IntermissionText (160 + total / 2 - lmonsters, 144, monsters, 0);
}

/*
===============
SbarQ_FinaleOverlay

Sbar_FinaleOverlay, then the finale text typed out at Quake's print speed
(SCR_DrawCenterString with cl.intermission set): at most 40 columns, lines
broken only where the text breaks them.
===============
*/
void SbarQ_FinaleOverlay (void)
{
	const char	*start;
	int		l, j, x, y, lines, remaining, top;
	double		t;

	GL_SetCanvas (CANVAS_MENU);
	top = SbarQ_MenuTop ();
	SbarQ_MenuPic ((320 - sb_finale->width)/2, 16, sb_finale);

	if (Key_GetDest () != key_game)
		return;

	t = (cl.time - sbq_finale_start) * SBQ_PRINTSPEED;
	remaining = (t > 0) ? (t < 1e6 ? (int) t : 1000000) : 0;

	for (lines = 1, start = sbq_finale_text; *start; start++)
		if (*start == '\n')
			lines++;
	y = (lines <= 4) ? (int)(200 * 0.35) : 48;

	start = sbq_finale_text;
	do
	{
		for (l = 0; l < 40; l++)
			if (start[l] == '\n' || !start[l])
				break;
		x = (320 - l*8)/2;
		for (j = 0; j < l; j++, x += 8)
		{
			SbarQ_Char (x, top + y, (byte) start[j]);
			if (!remaining--)
				return;
		}
		y += 8;

		while (*start && *start != '\n')
			start++;
		if (!*start)
			break;
		start++;
	} while (1);
}

/*
===============
SbarQ_IntermissionScreen

SCR_UpdateScreen's intermission draw while Quake's HUD is active, in place
of Hexen II's SB_IntermissionOverlay: the level-complete tally, or once
svc_finale arrived, the episode text.
===============
*/
void SbarQ_IntermissionScreen (void)
{
	if (cl.intermission == 1)
		SbarQ_IntermissionOverlay ();
	else
		SbarQ_FinaleOverlay ();
	GL_SetCanvas (CANVAS_DEFAULT);
}
