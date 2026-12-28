/* r_partscript.c -- r_particledesc: scripted particle effects (#1304 R1)
 *
 * Copyright (C) 2026  Contributors of the uHexen2 project
 *
 * This program is free software; you can redistribute it and/or modify
 * it under the terms of the GNU General Public License as published by
 * the Free Software Foundation; either version 2 of the License, or (at
 * your option) any later version.
 */

/*
 * The engine half of the scripted particle system; partscript.c is the
 * engine-free half (parser, spawn, step).
 *
 * r_particledesc names FTEQW particles/<name>.cfg files and DarkPlaces'
 * effectinfo.txt. An effect a config defines replaces the built-in
 * effect of the same name; anything it does not define stays built in.  The
 * names are FTEQW's, as its Hexen II config (engine/partcfgs/h2part.cfg)
 * uses them:
 *
 *   R_RunParticleEffect     pe_<colour>, then pe_default
 *   R_RunParticleEffect2/3/4  pe2_<type>_<colour>, then pe2_<type> (pe3_, pe4_)
 *   R_RocketTrail           tr_rocket ... tr_bloodshot (ps_trail_names below)
 *   R_ParticleExplosion     te_explosion
 *   R_ParticleExplosion2    te_explosion2
 *   R_BlobExplosion         te_tarexplosion
 *   R_LavaSplash            te_lavasplash
 *   R_TeleportSplash        te_teleport
 *   R_ColoredParticleExplosion  te_coloredexplosion_<colour>, te_coloredexplosion
 *   R_RainEffect            te_rain_<colour>, then te_rain
 *   R_SnowEffect            te_snow
 *   TE_GUNSHOT / TE_SPIKE / ...  te_gunshot, te_spike, te_superspike,
 *                           te_wizspike, te_knightspike (cl_tent.rs)
 *   HexenWorld's tents      te_gunshot, te_blood, te_lightningblood
 *
 * The generic fallbacks (pe_default, peN_<type>, te_rain, ...) are tinted
 * with the palette colour the game asked for, as FTEQW tints them.
 *
 * r_particledesc "" (the default) loads nothing: r_partscript_live stays 0,
 * every hook in r_part.c is one test of it, and no random number, particle
 * or draw call is spent, so the built-in effects render as they did before
 * this file existed.
 */

#include "quakedef.h"
#include "partscript.h"
#if defined(WEBSOFT)
#include "r_local.h"	/* D_DrawParticle */
#endif
#ifdef GLQUAKE
#include "gl_shader.h"
#include "gl_pipeline.h"
#include "gl_vbo.h"
#include "gl_texbind.h"
#include "gl_postprocess.h"
#include "img_load.h"
#endif

#define PS_POOL		32768	/* scripted particles; allocated only while a config is live */
#define PS_MAX_DESC	8	/* config names in r_particledesc */

int		r_partscript_live;

static cvar_t	r_particledesc = {"r_particledesc", "", CVAR_ARCHIVE};

static ps_config_t	*ps_cfg;
static ps_particle_t	*ps_pool;
static ps_state_t	ps_st;
static char		ps_loaded_gamedir[MAX_OSPATH];
static int		ps_trail[rt_purify + 1];

/* R_RocketTrail's rt_* types, FTEQW's names for them (r_part.c's
 * P_DefaultTrail, MFH2_*).  rt_rocket_trail is Hexen II's EF_ROCKET, which
 * its gamecode puts on spider gibs among others; FTEQW kept the name. */
static const char *const ps_trail_names[rt_purify + 1] =
{
	"tr_rocket",		/* rt_rocket_trail */
	"tr_grenade",		/* rt_smoke */
	"tr_blood",		/* rt_blood */
	"tr_wizspike",		/* rt_tracer */
	"tr_slightblood",	/* rt_slight_blood */
	"tr_knightspike",	/* rt_tracer2 */
	"tr_vorespike",		/* rt_voor_trail */
	"tr_fireball",		/* rt_fireball */
	"tr_ice",		/* rt_ice */
	"tr_spit",		/* rt_spit */
	"tr_spell",		/* rt_spell */
	"tr_vorpmissile",	/* rt_vorpal */
	"tr_setstaff",		/* rt_setstaff */
	"tr_magicmissile",	/* rt_magicmissile */
	"tr_boneshard",		/* rt_boneshard */
	"tr_scarab",		/* rt_scarab */
	"tr_acidball",		/* rt_acidball */
	"tr_bloodshot",		/* rt_bloodshot */
	"tr_grensmoke",		/* rt_grensmoke, HexenWorld */
	"tr_purify"		/* rt_purify, HexenWorld */
};

/* ------------------------------------------------------------------ */
/* Textures (GL)                                                       */
/* ------------------------------------------------------------------ */

#ifdef GLQUAKE
#define PS_MAX_TEXTURES	64
#define PS_BUILTIN_TEX	32

typedef struct
{
	char	name[PS_PATH_LEN];
	int	premul, nearest;
	int	state;		/* 0 untried, 1 loaded, 2 missing (uses a built-in) */
	GLuint	tex;
} ps_texture_t;

enum { PS_TEX_WHITE, PS_TEX_BALL, PS_TEX_FUZZY, PS_TEX_BEAM };

static ps_texture_t	ps_textures[PS_MAX_TEXTURES];
static int		ps_numtextures;
static GLuint		ps_builtin[8];		/* four shapes, straight and premultiplied */
static qboolean		ps_textures_dirty;	/* resolve before the next draw */

static void PS_MakeBuiltin (int slot)
{
	static byte	data[PS_BUILTIN_TEX][PS_BUILTIN_TEX][4];
	unsigned int	seed = 0x1304u;
	int		x, y;
	int		which = slot % 4;

	if (which == PS_TEX_WHITE)
	{
		ps_builtin[slot] = gl_solid_white_texture;
		return;
	}
	for (y = 0; y < PS_BUILTIN_TEX; y++)
	{
		for (x = 0; x < PS_BUILTIN_TEX; x++)
		{
			float	dx = (x + 0.5f) / PS_BUILTIN_TEX * 2 - 1;
			float	dy = (y + 0.5f) / PS_BUILTIN_TEX * 2 - 1;
			float	d = sqrtf (dx * dx + dy * dy), a;

			if (which == PS_TEX_BEAM)
				a = 1.0f - fabsf (dy);		/* a soft band along s */
			else
				a = 1.0f - d;
			if (which == PS_TEX_FUZZY)
			{
				seed = seed * 1103515245u + 12345u;
				a *= 0.55f + 0.45f * ((seed >> 16) & 255) / 255.0f;
			}
			a = (a < 0) ? 0 : (a > 1) ? 1 : a;
			a = a * a * (3 - 2 * a);		/* smoothstep: no hard rim */
			data[y][x][3] = (byte) (a * 255 + 0.5f);
			data[y][x][0] = data[y][x][1] = data[y][x][2] = slot < 4 ? 255 : data[y][x][3];
		}
	}
	ps_builtin[slot] = GL_LoadTexture (va ("partscript:builtin:%d", slot),
					    (byte *) data, PS_BUILTIN_TEX, PS_BUILTIN_TEX,
					    TEX_ALPHA | TEX_RGBA | TEX_LINEAR);
}

/* FTEQW's fallback for a texture it cannot load: whole-image coordinates on
 * a texture of its own, picked by type and name (P_LoadTexture). */
static int PS_BuiltinFor (const ps_effect_t *e)
{
	if (e->type == PS_TYPE_SPARK)
		return PS_TEX_WHITE;
	if (e->type == PS_TYPE_BEAM)
		return PS_TEX_BEAM;
	if (e->type == PS_TYPE_SPARKFAN)
		return PS_TEX_WHITE;
	if (strstr (e->texname, "glow") || strstr (e->texname, "ball") || e->type == PS_TYPE_TEXTUREDSPARK)
		return PS_TEX_BALL;
	return PS_TEX_FUZZY;
}

static void PS_LoadTextureFile (ps_texture_t *t)
{
	char		base[PS_PATH_LEN], *dot, *slash;
	byte		*rgba;
	int		w, h, i;
	qboolean	has_alpha;

	q_strlcpy (base, t->name, sizeof(base));
	dot = strrchr (base, '.');
	slash = strrchr (base, '/');
	if (dot && (!slash || dot > slash))
		*dot = 0;	/* IMG_LoadExternalTexture tries the extensions itself */
	t->state = 2;
	if (!base[0])
		return;
	rgba = IMG_LoadExternalTexture (base, &w, &h, &has_alpha);
	if (!rgba)
	{
		Con_DPrintf ("r_particledesc: no texture %s, using a built-in one\n", t->name);
		return;
	}
	if (t->premul)
	{
		for (i = 0; i < w * h; i++)
		{
			byte	*px = rgba + i * 4;
			px[0] = (byte) (px[0] * px[3] / 255);
			px[1] = (byte) (px[1] * px[3] / 255);
			px[2] = (byte) (px[2] * px[3] / 255);
		}
	}
	/* The texture cache doesn't distinguish filtering flags. A slot has
	 * just one owner until the next reload, and keeps the key < MAX_QPATH. */
	t->tex = GL_LoadTexture (va ("partscript:file:%d:%d", (int) (t - ps_textures), t->nearest), rgba, w, h,
				 TEX_ALPHA | TEX_RGBA | (t->nearest ? TEX_NEAREST : TEX_LINEAR));
	free (rgba);
	t->state = t->tex ? 1 : 2;
}

/* Point every effect at its texture, loading what is new.  From the update,
 * never mid-scene: a texture upload binds behind the bind shadow's back. */
static void PS_ResolveTextures (void)
{
	int	i, j;

	ps_textures_dirty = false;
	for (i = 0; i < ps_cfg->numeffects; i++)
	{
		ps_effect_t	*e = &ps_cfg->effects[i];

		e->texture = -1;
		if (!(e->flags & PS_F_LOADED) || e->type == PS_TYPE_INVISIBLE)
			continue;
		for (j = 0; j < ps_numtextures; j++)
			if (!strcmp (ps_textures[j].name, e->texname) && ps_textures[j].premul == !!e->premul &&
			    ps_textures[j].nearest == e->nearest)
				break;
		if (j == ps_numtextures)
		{
			if (ps_numtextures == PS_MAX_TEXTURES)
			{
				Con_DPrintf ("r_particledesc: more than %d textures, %s uses a built-in one\n",
					     PS_MAX_TEXTURES, e->texname);
				j = -1;
			}
			else
			{
				memset (&ps_textures[j], 0, sizeof(ps_textures[j]));
				q_strlcpy (ps_textures[j].name, e->texname, sizeof(ps_textures[j].name));
				ps_textures[j].premul = !!e->premul;
				ps_textures[j].nearest = e->nearest;
				ps_numtextures++;
			}
		}
		if (j >= 0 && ps_textures[j].state == 0)
			PS_LoadTextureFile (&ps_textures[j]);
		if (j >= 0 && ps_textures[j].state == 1)
		{
			e->texture = j;
			continue;
		}
		/* missing: FTEQW draws the whole of a built-in texture instead */
		e->s1 = e->t1 = 0;
		e->s2 = e->t2 = 1;
		e->randsmax = 1;
		/* A command can spawn before the first update after a reload. */
		for (j = e->first; j >= 0; j = ps_pool[j].next)
		{
			ps_pool[j].s1 = ps_pool[j].t1 = 0;
			ps_pool[j].s2 = ps_pool[j].t2 = 1;
		}
		j = PS_BuiltinFor (e) + (e->premul ? 4 : 0);
		e->texture = -2 - j;
		if (!ps_builtin[j])
			PS_MakeBuiltin (j);
	}
}

void R_PartScript_TexturesPurged (void)
{
	/* the purge took every texture loaded after startup, ours included */
	ps_numtextures = 0;
	memset (ps_builtin, 0, sizeof(ps_builtin));
	ps_textures_dirty = true;
}
#endif	/* GLQUAKE */

/* ------------------------------------------------------------------ */
/* Loading                                                             */
/* ------------------------------------------------------------------ */

static void PS_Warn (void *ctx, int line, const char *msg)
{
	Con_DPrintf ("%s:%d: %s\n", (const char *) ctx, line, msg);
}

static void PS_Unload (void)
{
	r_partscript_live = 0;
	free (ps_pool);
	ps_pool = NULL;
	free (ps_cfg);
	ps_cfg = NULL;
	memset (&ps_st, 0, sizeof(ps_st));
#ifdef GLQUAKE
	/* Reprobe missing or edited sprites too. GL_LoadTexture caches uploads. */
	ps_numtextures = 0;
	ps_textures_dirty = true;
#endif
}

/* A config name is a file under particles/, nothing above it. */
static qboolean PS_SafeName (const char *name)
{
	if (!name[0] || name[0] == '/' || name[0] == '\\' || strstr (name, "..") || strchr (name, ':'))
		return false;
	return true;
}

static int PS_InWater (const float org[3])
{
	int	contents;

	if (!cl.worldmodel)
		return 0;
	contents = Mod_PointInLeaf ((float *) org, cl.worldmodel)->contents;
	return contents == CONTENTS_WATER || contents == CONTENTS_SLIME || contents == CONTENTS_LAVA;
}

static void R_PartScript_Load (void)
{
	const char	*desc = r_particledesc.string;
	char		names[PS_MAX_DESC][MAX_QPATH];
	int		nnames = 0, i, loaded = 0;

	PS_Unload ();
	q_strlcpy (ps_loaded_gamedir, FS_GetGamedir (), sizeof(ps_loaded_gamedir));

	while (*desc && nnames < PS_MAX_DESC)
	{
		size_t	n = 0;

		while (*desc == ' ' || *desc == '\t' || *desc == ',')
			desc++;
		if (!*desc)
			break;
		while (desc[n] && desc[n] != ' ' && desc[n] != '\t' && desc[n] != ',')
			n++;
		if (n < sizeof(names[0]))
		{
			memcpy (names[nnames], desc, n);
			names[nnames][n] = 0;
			/* FTEQW's names for "no script": the built-in effects */
			if (q_strcasecmp (names[nnames], "classic") && q_strcasecmp (names[nnames], "none"))
				nnames++;
		}
		desc += n;
	}
	if (!nnames)
		return;

	ps_cfg = (ps_config_t *) malloc (sizeof(*ps_cfg));
	if (!ps_cfg)
		return;
	PS_Init (ps_cfg, host_basepal);
	for (i = 0; i < nnames; i++)
	{
		char		path[MAX_QPATH];
		byte		*buf;
		size_t		len;
		int		blocks, info, pathlen;
		size_t		nl = strlen (names[i]);

		if (!PS_SafeName (names[i]))
		{
			Con_Printf ("r_particledesc: bad config name \"%s\"\n", names[i]);
			continue;
		}
		info = !q_strcasecmp (names[i], "effectinfo") || !q_strcasecmp (names[i], "effectinfo.txt");
		if (info)
			q_strlcpy (path, "effectinfo.txt", sizeof(path));
		else
		{
			const char *ext = nl > 4 && !q_strcasecmp (names[i] + nl - 4, ".cfg") ? "" : ".cfg";

			pathlen = q_snprintf (path, sizeof(path), "particles/%s%s", names[i], ext);
			if (pathlen < 0 || (size_t) pathlen >= sizeof(path))
			{
				Con_Printf ("r_particledesc: config name too long: %s\n", names[i]);
				continue;
			}
		}
		buf = FS_LoadMallocFile (path, NULL);
		if (!buf)
		{
			Con_Printf ("r_particledesc: %s not found\n", path);
			continue;
		}
		len = (fs_filesize > 0) ? (size_t) fs_filesize : 0;
		if (info)
		{
			byte	*font = FS_LoadMallocFile ("particles/particlefont.txt", NULL);
			size_t	fontlen = (font && fs_filesize > 0) ? (size_t) fs_filesize : 0;

			blocks = PS_ParseEffectInfo (ps_cfg, (const char *) buf, len,
						     (const char *) font, fontlen, PS_Warn, path);
			free (font);
		}
		else
			blocks = PS_Parse (ps_cfg, (const char *) buf, len, PS_Warn, path);
		free (buf);
		Con_DPrintf ("r_particledesc: %s, %d effects\n", path, blocks);
		loaded += blocks;
	}
	PS_Finish (ps_cfg);

	if (!loaded)
	{
		PS_Unload ();
		return;
	}
	ps_pool = (ps_particle_t *) malloc (PS_POOL * sizeof(*ps_pool));
	if (!ps_pool)
	{
		Con_Printf ("r_particledesc: no memory for %d particles\n", PS_POOL);
		PS_Unload ();
		return;
	}
	PS_StateInit (&ps_st, ps_cfg, ps_pool, PS_POOL, 0x1304u);
	ps_st.inwater = PS_InWater;
	ps_st.time = cl.time;
	for (i = 0; i <= rt_purify; i++)
		ps_trail[i] = PS_Find (ps_cfg, ps_trail_names[i]);
#ifdef GLQUAKE
	ps_textures_dirty = true;
#endif
	r_partscript_live = 1;
	Con_Printf ("r_particledesc: %d scripted effects", loaded);
	if (ps_cfg->ignored_keywords || ps_cfg->unknown_keywords || ps_cfg->dropped_effects || ps_cfg->unterminated)
		Con_Printf (" (%d unsupported keywords, %d unknown, %d effects dropped, %d unclosed blocks;"
			    " developer 1 lists them)", ps_cfg->ignored_keywords, ps_cfg->unknown_keywords,
			    ps_cfg->dropped_effects, ps_cfg->unterminated);
	Con_Printf ("\n");
}

static void R_PartScript_Changed (cvar_t *var)
{
	(void) var;
	R_PartScript_Load ();
}

static void R_PartScript_Reload_f (void)
{
	R_PartScript_Load ();
}

/* `r_partlist': what the live configs define, and which hooks they take */
static void R_PartScript_List_f (void)
{
	int	i, n = 0;

	if (!r_partscript_live)
	{
		Con_Printf ("no scripted particles (r_particledesc is \"%s\")\n", r_particledesc.string);
		return;
	}
	for (i = 0; i < ps_cfg->numeffects; i++)
	{
		const ps_effect_t	*e = &ps_cfg->effects[i];
		int			live = 0, links = 0, k, c;

		if (!(e->flags & PS_F_LOADED) || (e->flags & PS_F_CHAINLINK))
			continue;
		/* the effect and the blocks its assoc chain runs with it */
		for (c = i; c >= 0 && links < PS_MAX_ASSOC_DEPTH; c = ps_cfg->effects[c].assoc, links++)
			for (k = ps_cfg->effects[c].first; k >= 0 && live < PS_POOL; k = ps_pool[k].next)
				live++;
		Con_Printf ("%-24s %5d live, %d block%s\n", e->name, live, links, links == 1 ? "" : "s");
		n++;
	}
	Con_Printf ("%d effects, %d particles live, %u refused (pool %d)\n",
		    n, ps_st.active, ps_st.spawn_refused, PS_POOL);
}

void R_PartScript_Init (void)
{
	Cvar_RegisterVariable (&r_particledesc);
	Cvar_SetCallback (&r_particledesc, R_PartScript_Changed);
	Cmd_AddCommand ("r_partreload", R_PartScript_Reload_f);
	Cmd_AddCommand ("r_partlist", R_PartScript_List_f);
}

void R_PartScript_Clear (void)
{
	/* A mod switch can supply a config missing in the previous game. */
	if (r_particledesc.string[0] && strcmp (ps_loaded_gamedir, FS_GetGamedir ()))
	{
		R_PartScript_Load ();
		return;
	}
	if (r_partscript_live)
		PS_Clear (&ps_st);
}

/* ------------------------------------------------------------------ */
/* The hooks r_part.c calls                                            */
/* ------------------------------------------------------------------ */

static float PS_TrailInterval (void)
{
	return cl.paused ? 0.0f : (float) host_frametime;
}

qboolean R_PartScript_Effect (const char *name, const vec3_t org, const vec3_t dir, float count, int color)
{
	int	e;

	if (!r_partscript_live)
		return false;
	e = PS_Find (ps_cfg, name);
	if (e < 0)
		return false;
	ps_st.time = cl.time;
	PS_RunEffect (&ps_st, e, org, dir, count, color);
	return true;
}

/* "<prefix>_<colour>", else "<prefix>" tinted with the colour. */
static int PS_FindTinted (const char *prefix, int color, int *override)
{
	char	name[PS_NAME_LEN];
	int	e;

	q_snprintf (name, sizeof(name), "%s_%d", prefix, color);
	*override = -1;
	e = PS_Find (ps_cfg, name);
	if (e < 0)
	{
		e = PS_Find (ps_cfg, prefix);
		*override = color;
	}
	return e;
}

qboolean R_PartScript_ColorEffect (const char *prefix, const vec3_t org, const vec3_t dir, float count, int color)
{
	int	e, override;

	if (!r_partscript_live)
		return false;
	e = PS_FindTinted (prefix, color, &override);
	if (e < 0)
		return false;
	ps_st.time = cl.time;
	PS_RunEffect (&ps_st, e, org, dir, count, override);
	return true;
}

qboolean R_PartScript_RunParticleEffect (const vec3_t org, const vec3_t dir, int color, int count)
{
	int	e, override = -1;

	if (!r_partscript_live)
		return false;
	/* svc_particle's 255 sentinel requests a rocket explosion, not 1024
	 * repetitions of the generic puff. Leave the stock explosion intact
	 * when the script only supplies pe_default. */
	if (count == 1024)
		return R_PartScript_Effect ("te_explosion", org, NULL, 1, -1);
	e = PS_Find (ps_cfg, va ("pe_%d", color));
	if (e < 0)
	{
		e = PS_Find (ps_cfg, "pe_default");
		override = color;
	}
	if (e < 0)
		return false;
	ps_st.time = cl.time;
	PS_RunEffect (&ps_st, e, org, dir, (float) count, override);
	return true;
}

/* Each particle in a volume gets its own random position or velocity.
 * Clamp the request before converting it to an integer. */
static int PS_VolumeCount (int count, float *per)
{
	float	n;

	if (count <= 0)
		return 0;
	if (*per <= 0)
		*per = 1;
	n = count * *per;
	*per = 1.0f / *per;
	return n < PS_MAX_SPAWN ? (int) n : PS_MAX_SPAWN;
}

/* R_RunParticleEffect2/3/4, FTEQW's PScript_RunParticleEffect2/3/4: count
 * times the effect's own count, one particle each, each with its own
 * random velocity drawn from the box the game gave.  kind 2: dmin..dmax;
 * 3: -box..box per axis; 4: -radius..radius. */
qboolean R_PartScript_RunParticleEffectN (int kind, const vec3_t org, const vec3_t a, const vec3_t b,
					  float radius, int color, int effect, int count)
{
	char	prefix[16];
	int	e, override, i, j, n;
	float	per;

	if (!r_partscript_live)
		return false;
	q_snprintf (prefix, sizeof(prefix), "pe%d_%d", kind, effect);
	e = PS_FindTinted (prefix, color, &override);
	if (e < 0)
		return false;
	ps_st.time = cl.time;
	per = ps_cfg->effects[e].count;
	n = PS_VolumeCount (count, &per);
	for (i = 0; i < n && ps_st.freelist >= 0; i++)
	{
		vec3_t	vel;

		for (j = 0; j < 3; j++)
		{
			/* ps_st's own generator: rand () would move the built-in
			 * effects' sequence whenever a script is live */
			float	num = PS_Random (&ps_st);

			if (kind == 2)
				vel[j] = a[j] + (b[j] - a[j]) * num;
			else if (kind == 3)
				vel[j] = a[j] * num * 2 - a[j];
			else
				vel[j] = radius * num * 2 - radius;
		}
		PS_RunEffect (&ps_st, e, org, vel, per, override);
	}
	return true;
}

qboolean R_PartScript_Trail (const vec3_t start, const vec3_t end, int type)
{
	if (!r_partscript_live || type < 0 || type > rt_purify || ps_trail[type] < 0)
		return false;
	ps_st.time = cl.time;
	PS_RunTrail (&ps_st, ps_trail[type], start, end, PS_TrailInterval (), -1);
	return true;
}

/* FTEQW's P_RunParticleWeather: count spawns at random points in the box. */
qboolean R_PartScript_Weather (const char *prefix, const vec3_t mins, const vec3_t maxs, const vec3_t dir,
			       int count, int color)
{
	int	e, override = -1, i, j, n;
	float	per;

	if (!r_partscript_live)
		return false;
	if (color >= 0)
		e = PS_FindTinted (prefix, color, &override);
	else
		e = PS_Find (ps_cfg, prefix);
	if (e < 0)
		return false;
	ps_st.time = cl.time;
	per = ps_cfg->effects[e].count;
	n = PS_VolumeCount (count, &per);
	for (i = 0; i < n && ps_st.freelist >= 0; i++)
	{
		vec3_t	org;

		for (j = 0; j < 3; j++)
		{
			float	num = PS_Random (&ps_st);
			org[j] = mins[j] + num * (maxs[j] - mins[j]);
		}
		PS_RunEffect (&ps_st, e, org, dir, per, override);
	}
	return true;
}

void R_PartScript_Update (float frametime)
{
	if (!r_partscript_live)
		return;
	PS_Update (&ps_st, (float) cl.time, frametime);
#ifdef GLQUAKE
	if (ps_textures_dirty)
		PS_ResolveTextures ();
#endif
}

/* ------------------------------------------------------------------ */
/* Drawing                                                             */
/* ------------------------------------------------------------------ */

#ifdef GLQUAKE

typedef struct
{
	float	xyz[3];
	float	st[2];
	float	rgba[4];
} ps_vert_t;

static vec3_t	ps_visible;	/* the normal a visible triangle has: vup x vright */
static qboolean	ps_showtris;

static const float ps_white[4] = {1, 1, 1, 1};

/* One triangle, wound the way this engine draws a visible face.  The engine
 * culls GL_FRONT (GL_Init) and the built-in billboard (org, org+up,
 * org+right) is what it keeps, so a triangle is turned to match that one's
 * normal rather than trusted: a spark's or a beam's corners come from cross
 * products whose sign depends on where the particle is going. */
static void PS_Tri (const ps_vert_t *a, const ps_vert_t *b, const ps_vert_t *c, const glprogram_t *prog)
{
	vec3_t		e1, e2, n;
	const ps_vert_t	*v[3];
	int		i;

	VectorSubtract (b->xyz, a->xyz, e1);
	VectorSubtract (c->xyz, a->xyz, e2);
	CrossProduct (e1, e2, n);
	v[0] = a;
	if (DotProduct (n, ps_visible) >= 0)
	{
		v[1] = b;
		v[2] = c;
	}
	else
	{
		v[1] = c;
		v[2] = b;
	}
	if (GL_ImmCount () >= GL_IMM_MAX_VERTS - 3)
	{
		GL_ImmEnd (GL_TRIANGLES, prog);
		GL_ImmBegin ();
	}
	for (i = 0; i < 3; i++)
	{
		GL_ImmColoredVertex (v[i]->xyz, v[i]->st, ps_showtris ? ps_white : v[i]->rgba);
	}
}

static void PS_Quad (const ps_vert_t q[4], const glprogram_t *prog)
{
	PS_Tri (&q[0], &q[1], &q[2], prog);
	PS_Tri (&q[0], &q[2], &q[3], prog);
}

/* Vertex colour as FTEQW hands it over: premultiplied when the effect asks,
 * and never a negative alpha (a float target would subtract it). */
static void PS_Colour (const ps_effect_t *e, const float in[4], float out[4])
{
	float	a = (in[3] < 0) ? 0 : in[3];

	if (e->premul)
	{
		if (a > 1)
			a = 1;
		out[0] = in[0] * a;
		out[1] = in[1] * a;
		out[2] = in[2] * a;
		/* spart_frag discards alpha < .01 before blending. Premultiplied
		 * add keeps coverage here and uses ONE,ONE instead of zero alpha. */
		out[3] = a;
	}
	else
	{
		out[0] = in[0];
		out[1] = in[1];
		out[2] = in[2];
		out[3] = a;
	}
}

static void PS_SetBlend (const ps_effect_t *e)
{
	switch (e->blend)
	{
	case PS_BLEND_BLENDCOLOUR:	R_SetBlendFunc (GL_SRC_COLOR, GL_ONE_MINUS_SRC_COLOR); break;
	case PS_BLEND_ADDA:		R_SetBlendFunc (GL_SRC_ALPHA, GL_ONE); break;
	case PS_BLEND_ADDC:		R_SetBlendFunc (GL_SRC_COLOR, GL_ONE); break;
	case PS_BLEND_SUBTRACT:		R_SetBlendFunc (GL_SRC_ALPHA, GL_ONE_MINUS_SRC_COLOR); break;
	case PS_BLEND_INVMODA:		R_SetBlendFunc (GL_ZERO, GL_ONE_MINUS_SRC_ALPHA); break;
	case PS_BLEND_INVMODC:		R_SetBlendFunc (GL_ZERO, GL_ONE_MINUS_SRC_COLOR); break;
	case PS_BLEND_PREMUL:		R_SetBlendFunc (GL_ONE, e->premul == 2 ? GL_ONE : GL_ONE_MINUS_SRC_ALPHA); break;
	default:			R_SetBlendFunc (GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA); break;
	}
}

static GLuint PS_EffectTexture (const ps_effect_t *e)
{
	if (e->texture >= 0)
		return ps_textures[e->texture].tex;
	if (e->texture <= -2 && ps_builtin[-2 - e->texture])
		return ps_builtin[-2 - e->texture];
	return gl_solid_white_texture;
}

static void PS_DrawEffect (const ps_effect_t *e, const glprogram_t *prog, float ppx)
{
	vec3_t		pup, pright;
	int		i;

	VectorScale (vup, 1.5f, pup);
	VectorScale (vright, 1.5f, pright);

	for (i = e->first; i >= 0; i = ps_pool[i].next)
	{
		const ps_particle_t	*p = &ps_pool[i];
		ps_vert_t		q[4];
		float			rgba[4], depth;
		int			k;

		depth = (p->org[0] - r_origin[0]) * vpn[0] + (p->org[1] - r_origin[1]) * vpn[1] +
			(p->org[2] - r_origin[2]) * vpn[2];
		PS_Colour (e, p->rgba, rgba);
		if (e->type != PS_TYPE_NORMAL)
			for (k = 0; k < 4; k++)
				memcpy (q[k].rgba, rgba, sizeof(rgba));

		switch (e->type)
		{
		case PS_TYPE_NORMAL:
			{
				float	s = PS_BillboardScale (e, p, depth);
				float	x = sinf (p->angle) * s, y = cosf (p->angle) * s;

				for (k = 0; k < 3; k++)
				{
					q[0].xyz[k] = p->org[k] - x * pright[k] - y * pup[k];
					q[1].xyz[k] = p->org[k] - y * pright[k] + x * pup[k];
					q[2].xyz[k] = p->org[k] + x * pright[k] + y * pup[k];
					q[3].xyz[k] = p->org[k] + y * pright[k] - x * pup[k];
				}
				q[0].st[0] = p->s1; q[0].st[1] = p->t1;
				q[1].st[0] = p->s1; q[1].st[1] = p->t2;
				q[2].st[0] = p->s2; q[2].st[1] = p->t2;
				q[3].st[0] = p->s2; q[3].st[1] = p->t1;
				/* Unlike a beam, a rotated billboard always winds from
				 * up toward right. The shared 012,023 indices reproduce
				 * PS_Quad's triangles without emitting two corners twice. */
				if (GL_ImmCount () > GL_IMM_MAX_VERTS - 4)
				{
					GL_ImmEnd (GL_QUADS, prog);
					GL_ImmBegin ();
				}
				for (k = 0; k < 4; k++)
					GL_ImmColoredVertex (q[k].xyz, q[k].st, ps_showtris ? ps_white : rgba);
			}
			break;

		case PS_TYPE_TEXTUREDSPARK:
			{
				vec3_t	movedir, o2, v, cr;
				float	halfscale = p->scale * 0.5f;
				float	length = VectorLength (p->vel);

				if (length <= 0)
					break;
				VectorScale (p->vel, 1.0f / length, movedir);
				if (e->stretch < 0)
					length = -e->stretch;
				else
					length *= e->stretch;
				if (length < halfscale * e->minstretch)
					length = halfscale * e->minstretch;

				VectorMA (p->org, -length, movedir, o2);
				VectorSubtract (r_origin, o2, v);
				CrossProduct (v, p->vel, cr);
				VectorNormalize (cr);
				halfscale = fabsf (p->scale);
				VectorMA (o2, -halfscale / 2, cr, q[0].xyz);
				VectorMA (o2, halfscale / 2, cr, q[1].xyz);

				VectorMA (p->org, length, movedir, o2);
				VectorSubtract (r_origin, o2, v);
				CrossProduct (v, p->vel, cr);
				VectorNormalize (cr);
				VectorMA (o2, p->scale * 0.5f, cr, q[2].xyz);
				VectorMA (o2, -p->scale * 0.5f, cr, q[3].xyz);

				q[0].st[0] = p->s1; q[0].st[1] = p->t1;
				q[1].st[0] = p->s1; q[1].st[1] = p->t2;
				q[2].st[0] = p->s2; q[2].st[1] = p->t2;
				q[3].st[0] = p->s2; q[3].st[1] = p->t1;
				PS_Quad (q, prog);
			}
			break;

		case PS_TYPE_SPARK:
			{
				/* FTEQW draws a GL line from org back along vel / 10, its tail
				 * faded out.  A line is one pixel at any depth, so this is a
				 * ribbon one target pixel across at the particle's depth. */
				vec3_t	tail, d, v, cr;
				float	w = 0.5f * ppx * (depth > 1 ? depth : 1);

				VectorMA (p->org, -0.1f, p->vel, tail);
				VectorSubtract (p->org, tail, d);
				if (DotProduct (d, d) <= 0)
					break;
				VectorSubtract (r_origin, p->org, v);
				CrossProduct (v, d, cr);
				if (VectorNormalize (cr) <= 0)
					break;
				VectorMA (p->org, -w, cr, q[0].xyz);
				VectorMA (p->org, w, cr, q[1].xyz);
				VectorMA (tail, w, cr, q[2].xyz);
				VectorMA (tail, -w, cr, q[3].xyz);
				q[2].rgba[3] = q[3].rgba[3] = 0;
				q[0].st[0] = p->s1; q[0].st[1] = p->t1;
				q[1].st[0] = p->s1; q[1].st[1] = p->t1;
				q[2].st[0] = p->s2; q[2].st[1] = p->t2;
				q[3].st[0] = p->s2; q[3].st[1] = p->t2;
				PS_Quad (q, prog);
			}
			break;

		case PS_TYPE_SPARKFAN:
			{
				vec3_t	o2, v, cr;
				float	s = depth;

				s = (s * p->scale) * e->invscalefactor + p->scale * (e->scalefactor * 250);
				s = (s < 20) ? 0.05f : 0.05f + s * 0.0001f;
				VectorMA (p->org, -s, p->vel, o2);
				VectorSubtract (r_origin, o2, v);
				CrossProduct (v, p->vel, cr);
				if (VectorNormalize (cr) <= 0)
					break;
				VectorCopy (p->org, q[0].xyz);
				VectorMA (o2, -p->scale, cr, q[1].xyz);
				VectorMA (o2, p->scale, cr, q[2].xyz);
				q[0].st[0] = p->s1; q[0].st[1] = p->t1;
				q[1].st[0] = p->s1; q[1].st[1] = p->t2;
				q[2].st[0] = p->s2; q[2].st[1] = p->t1;
				PS_Tri (&q[0], &q[1], &q[2], prog);
			}
			break;

		case PS_TYPE_BEAM:
			{
				/* a ribbon from the particle this one joins to this one */
				const ps_particle_t	*o;
				vec3_t			dir, v, cr;
				float			ts;

				if (p->prev < 0)
					break;
				o = &ps_pool[p->prev];
				if (o->effect < 0 || o->serial != p->prevserial)
					break;
				VectorSubtract (p->org, o->org, dir);
				if (VectorNormalize (dir) <= 0)
					break;

				VectorSubtract (r_origin, p->org, v);
				VectorNormalize (v);
				CrossProduct (dir, v, cr);
				VectorNormalize (cr);
				ts = p->beamdist * p->angle + ps_st.time * p->rotationspeed;
				VectorMA (p->org, -p->scale, cr, q[0].xyz);
				VectorMA (p->org, p->scale, cr, q[1].xyz);
				q[0].st[0] = ts; q[0].st[1] = o->t1;
				q[1].st[0] = ts; q[1].st[1] = o->t2;

				VectorSubtract (r_origin, o->org, v);
				VectorNormalize (v);
				CrossProduct (dir, v, cr);
				VectorNormalize (cr);
				ts = o->beamdist * o->angle + ps_st.time * o->rotationspeed;
				VectorMA (o->org, o->scale, cr, q[2].xyz);
				VectorMA (o->org, -o->scale, cr, q[3].xyz);
				q[2].st[0] = ts; q[2].st[1] = o->t2;
				q[3].st[0] = ts; q[3].st[1] = o->t1;
				PS_Colour (e, o->rgba, q[2].rgba);
				memcpy (q[3].rgba, q[2].rgba, sizeof(q[2].rgba));
				PS_Quad (q, prog);
			}
			break;

		default:
			break;
		}
	}
}

void R_PartScript_Draw (qboolean showtris)
{
	const glprogram_t	*prog;
	qboolean		oit;
	GLint			vp[4];
	float			ppx;
	int			i;

	if (!r_partscript_live || !ps_st.active || !r_drawparticles.integer)
		return;

	oit = OIT_InPass ();
	ps_showtris = showtris;
	prog = showtris ? &gl_shader_flat : oit ? &gl_shader_particle_oit : &gl_shader_particle;
	CrossProduct (vup, vright, ps_visible);
	R_GetViewport (vp);
	ppx = (vp[3] > 0) ? 2.0f * tanf (r_refdef.fov_y * (float) M_PI / 360.0f) / (float) vp[3] : 0.0f;

	if (!showtris)
	{
		R_SetBlend (true);
		GL_SetAlphaThreshold (0.0f);
	}
	for (i = 0; i < ps_st.numactiveeffects; i++)
	{
		const ps_effect_t	*e = &ps_cfg->effects[ps_st.activeeffects[i]];

		if (!showtris)
		{
			R_BindTextureSlot (0, PS_EffectTexture (e));
			/* inside a WBOIT pass the per-buffer funcs belong to the pass;
			 * every blend mode accumulates as alpha there */
			if (!oit)
				PS_SetBlend (e);
		}
		GL_ImmBegin ();
		PS_DrawEffect (e, prog, ppx);
		GL_ImmEnd (e->type == PS_TYPE_NORMAL ? GL_QUADS : GL_TRIANGLES, prog);
	}
	if (showtris)
		return;
	GL_SetAlphaThreshold (0.01f);
	if (!oit)
	{
		R_SetBlendFunc (GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA);
		R_SetBlend (false);
	}
}

#else	/* !GLQUAKE: the 8bpp renderer */

/* Resolve only colours that visible effects use. Index 255 is transparent
 * and never selected, so index + 1 fits in a byte and zero means unseen. */
static int PS_PaletteIndex (int rgb)
{
	static byte	cache[32768];
	int		r, g, b, c, best = 0, bestd = 0x7fffffff;

	if (cache[rgb])
		return cache[rgb] - 1;

	r = (rgb >> 10) * 255 / 31;
	g = ((rgb >> 5) & 31) * 255 / 31;
	b = (rgb & 31) * 255 / 31;
	for (c = 0; c < 255; c++)
	{
		int	dr = r - host_basepal[c * 3 + 0];
		int	dg = g - host_basepal[c * 3 + 1];
		int	db = b - host_basepal[c * 3 + 2];
		int	d = dr * dr + dg * dg + db * db;

		if (d < bestd)
		{
			bestd = d;
			best = c;
			if (!d)
				break;
		}
	}
	cache[rgb] = (byte) (best + 1);
	return best;
}

/* The software renderer draws particles one palette colour each, opaque or
 * through the translucency table.  A scripted particle becomes the nearest
 * colour, translucent below alpha 0.6; additive ones scale by alpha first. */
void R_PartScript_DrawSoft (void)
{
	particle_t	tmp;
	int		ei;

	if (!r_partscript_live || !ps_st.active || !host_basepal)
		return;
	memset (&tmp, 0, sizeof(tmp));

	for (ei = 0; ei < ps_st.numactiveeffects; ei++)
	{
		const ps_effect_t	*e = &ps_cfg->effects[ps_st.activeeffects[ei]];
		qboolean		additive = (e->blend == PS_BLEND_ADDA || e->blend == PS_BLEND_ADDC || e->premul == 2);
		int			i;

		if (e->blend == PS_BLEND_INVMODA || e->blend == PS_BLEND_INVMODC)
			continue;
		for (i = e->first; i >= 0; i = ps_pool[i].next)
		{
			const ps_particle_t	*p = &ps_pool[i];
			float			a = p->rgba[3], k;
			int			r, g, b, c;

			if (a < 0.05f)
				continue;
			k = additive ? (a > 1 ? 1 : a) : 1.0f;
			r = (int) (fminf (1, fmaxf (0, p->rgba[0] * k)) * 31 + 0.5f);
			g = (int) (fminf (1, fmaxf (0, p->rgba[1] * k)) * 31 + 0.5f);
			b = (int) (fminf (1, fmaxf (0, p->rgba[2] * k)) * 31 + 0.5f);
			c = PS_PaletteIndex ((r << 10) | (g << 5) | b);
			if (additive || a < 0.6f)
				c += 256;
			VectorCopy (p->org, tmp.org);
			tmp.color = (float) c;
			D_DrawParticle (&tmp);
		}
	}
}

#endif	/* GLQUAKE */
