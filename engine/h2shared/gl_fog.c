/*
Copyright (C) 1996-2001 Id Software, Inc.
Copyright (C) 2002-2009 John Fitzgibbons and others
Copyright (C) 2007-2008 Kristian Duske
Copyright (C) 2010-2014 QuakeSpasm developers

This program is free software; you can redistribute it and/or
modify it under the terms of the GNU General Public License
as published by the Free Software Foundation; either version 2
of the License, or (at your option) any later version.

This program is distributed in the hope that it will be useful,
but WITHOUT ANY WARRANTY; without even the implied warranty of
MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.

See the GNU General Public License for more details.

You should have received a copy of the GNU General Public License
along with this program; if not, write to the Free Software
Foundation, Inc., 59 Temple Place - Suite 330, Boston, MA  02111-1307, USA.
*/
//gl_fog.c -- global and brush-triggered view fog

#include "quakedef.h"
#include "mathlib.h"
#include "gl_shader.h"
#include "gl_uniforms.h"
#include "gl_fogvolume.h"

extern float skyfog;	/* gl_sky.c: r_skyfog, or the worldspawn key */

//==============================================================================
//
//  GLOBAL FOG
//
//==============================================================================

#define DEFAULT_DENSITY 0.0
#define DEFAULT_GRAY 0.3

float fog_density;
float fog_red;
float fog_green;
float fog_blue;

float old_density;
float old_red;
float old_green;
float old_blue;

float fade_time; //duration of fade
float fade_done; //time when fade will be done

/* The overrides are per view. They never replace worldspawn, console or
 * server state above, even while an authored fade is in progress. */
static cvar_t gl_fogenable = {"gl_fogenable", "0", CVAR_ARCHIVE};
static cvar_t gl_underwaterfog = {"gl_underwaterfog", "0", CVAR_ARCHIVE};
static cvar_t gl_fogautocolor = {"gl_fogautocolor", "1", CVAR_ARCHIVE};
static cvar_t gl_fogstart = {"gl_fogstart", "800", CVAR_ARCHIVE};
static cvar_t r_vfog = {"r_vfog", "1", CVAR_ARCHIVE};

typedef struct {
	int model;
	vec3_t origin;
	float density;
	vec3_t color;
} fog_volume_t;

static fog_volume_t fog_volumes[MAX_MODELS];
static int num_fog_volumes;
static qboolean fog_eye_valid;
static vec3_t fog_eye;
static const fog_volume_t *fog_eye_volume;

typedef struct {
	cvar_t red, green, blue, end;
} fog_profile_t;

enum { FOG_AIR, FOG_WATER, FOG_LAVA, FOG_SLIME };
static fog_profile_t fog_profiles[] = {
	{{"gl_fogred", "0.5", CVAR_ARCHIVE}, {"gl_foggreen", "0.5", CVAR_ARCHIVE},
	 {"gl_fogblue", "0.5", CVAR_ARCHIVE}, {"gl_fogend", "3000", CVAR_ARCHIVE}},
	{{"gl_waterfogred", "0.22", CVAR_ARCHIVE}, {"gl_waterfoggreen", "0.45", CVAR_ARCHIVE},
	 {"gl_waterfogblue", "0.52", CVAR_ARCHIVE}, {"gl_waterfogdistance", "1400", CVAR_ARCHIVE}},
	{{"gl_lavafogred", "1", CVAR_ARCHIVE}, {"gl_lavafoggreen", "0.3", CVAR_ARCHIVE},
	 {"gl_lavafogblue", "0", CVAR_ARCHIVE}, {"gl_lavafogdistance", "400", CVAR_ARCHIVE}},
	{{"gl_slimefogred", "0.1", CVAR_ARCHIVE}, {"gl_slimefoggreen", "0.4", CVAR_ARCHIVE},
	 {"gl_slimefogblue", "0.15", CVAR_ARCHIVE}, {"gl_slimefogdistance", "500", CVAR_ARCHIVE}}
};

/* jsHexen2 1.21.01 palette. More specific prefixes precede the hub. */
static const float *Fog_MapColor (const char *map)
{
	static const struct { const char *prefix; vec3_t rgb; } colors[] = {
		{"demo2",    {0.30f, 0.14f, 0.10f}},
		{"demo",     {0.28f, 0.20f, 0.16f}},
		{"village2", {0.36f, 0.10f, 0.00f}},
		{"village3", {0.34f, 0.26f, 0.24f}},
		{"village4", {0.26f, 0.28f, 0.36f}},
		{"village5", {0.24f, 0.16f, 0.06f}},
		{"village",  {0.32f, 0.12f, 0.06f}},
		{"meso1",    {0.10f, 0.06f, 0.00f}},
		{"meso9",    {0.26f, 0.10f, 0.00f}},
		{"meso",     {0.40f, 0.30f, 0.20f}},
		{"egypt3",   {0.20f, 0.15f, 0.05f}},
		{"egypt",    {0.40f, 0.24f, 0.00f}},
		{"romeric",  {0.32f, 0.34f, 0.40f}},
		{"keep",     {0.30f, 0.36f, 0.46f}},
		{"tibet",    {0.36f, 0.32f, 0.40f}},
		{"ca",       {0.12f, 0.14f, 0.08f}},
		{"rider",    {0.40f, 0.24f, 0.06f}},
		{"eidolon",  {0.16f, 0.06f, 0.02f}},
		{"tower",    {0.05f, 0.04f, 0.15f}}
	};
	size_t i;
	for (i = 0; i < sizeof(colors) / sizeof(colors[0]); ++i)
		if (!q_strncasecmp(map, colors[i].prefix, strlen(colors[i].prefix)))
			return colors[i].rgb;
	return NULL;
}

static const float *map_fog_color;

/* Current view. A positive start selects linear fog and makes density
 * the reciprocal of the visible interval, shared by all draw paths. */
float	r_fog_start;
float	r_fog_density;
float	r_fog_color[3];

/*
=============
Fog_Update

update internal variables
=============
*/
void Fog_Update (float density, float red, float green, float blue, float time)
{
	//save previous settings for fade
	if (time > 0)
	{
		//check for a fade in progress
		if (fade_done > cl.time)
		{
			float f;

			f = (fade_done - cl.time) / fade_time;
			old_density = f * old_density + (1.0 - f) * fog_density;
			old_red = f * old_red + (1.0 - f) * fog_red;
			old_green = f * old_green + (1.0 - f) * fog_green;
			old_blue = f * old_blue + (1.0 - f) * fog_blue;
		}
		else
		{
			old_density = fog_density;
			old_red = fog_red;
			old_green = fog_green;
			old_blue = fog_blue;
		}
	}

	fog_density = density;
	fog_red = red;
	fog_green = green;
	fog_blue = blue;
	fade_time = time;
	fade_done = cl.time + time;
}

/* The menu edits the same map value as "fog", not the transient fade
 * or the inverse distance of a linear override. */
float Fog_GetDensity (void)
{
	return fog_density;
}

/*
=============
Fog_ParseServerMessage

handle an SVC_FOG message from server
=============
*/
void Fog_ParseServerMessage (void)
{
	float density, red, green, blue, time;

	density = MSG_ReadByte() / 255.0;
	red = MSG_ReadByte() / 255.0;
	green = MSG_ReadByte() / 255.0;
	blue = MSG_ReadByte() / 255.0;
	time = q_max(0.0, MSG_ReadShort() / 100.0);

	Con_Tracef ("Fog: density %.3f, RGB (%.2f, %.2f, %.2f), fade %.1f s\n",
		    density, red, green, blue, time);
	Fog_Update (density, red, green, blue, time);
}

/*
=============
Fog_FogCommand_f

handle the 'fog' console command
=============
*/
void Fog_FogCommand_f (void)
{
	switch (Cmd_Argc())
	{
	default:
	case 1:
		Con_Printf("usage:\n");
		Con_Printf("   fog <density>\n");
		Con_Printf("   fog <red> <green> <blue>\n");
		Con_Printf("   fog <density> <red> <green> <blue>\n");
		Con_Printf("current values:\n");
		Con_Printf("   \"density\" is \"%f\"\n", fog_density);
		Con_Printf("   \"red\" is \"%f\"\n", fog_red);
		Con_Printf("   \"green\" is \"%f\"\n", fog_green);
		Con_Printf("   \"blue\" is \"%f\"\n", fog_blue);
		if (r_fog_start > 0)
			Con_Printf("linear override: %.1f to %.1f rgb=(%.2f, %.2f, %.2f)\n",
				r_fog_start, r_fog_start + 1.0f / r_fog_density,
				r_fog_color[0], r_fog_color[1], r_fog_color[2]);
		break;
	case 2:
		Fog_Update(q_max(0.0, atof(Cmd_Argv(1))),
				   fog_red,
				   fog_green,
				   fog_blue,
				   0.0);
		break;
	case 3: //TEST
		Fog_Update(q_max(0.0, atof(Cmd_Argv(1))),
				   fog_red,
				   fog_green,
				   fog_blue,
				   atof(Cmd_Argv(2)));
		break;
	case 4:
		Fog_Update(fog_density,
				   CLAMP(0.0, atof(Cmd_Argv(1)), 1.0),
				   CLAMP(0.0, atof(Cmd_Argv(2)), 1.0),
				   CLAMP(0.0, atof(Cmd_Argv(3)), 1.0),
				   0.0);
		break;
	case 5:
		Fog_Update(q_max(0.0, atof(Cmd_Argv(1))),
				   CLAMP(0.0, atof(Cmd_Argv(2)), 1.0),
				   CLAMP(0.0, atof(Cmd_Argv(3)), 1.0),
				   CLAMP(0.0, atof(Cmd_Argv(4)), 1.0),
				   0.0);
		break;
	case 6: //TEST
		Fog_Update(q_max(0.0, atof(Cmd_Argv(1))),
				   CLAMP(0.0, atof(Cmd_Argv(2)), 1.0),
				   CLAMP(0.0, atof(Cmd_Argv(3)), 1.0),
				   CLAMP(0.0, atof(Cmd_Argv(4)), 1.0),
				   atof(Cmd_Argv(5)));
		break;
	}
}

/* Static trigger brushes are in the client's BSP, even when the server
 * has no spawn function for them. Do not depend on server edict order,
 * a matching progs.dat, or the player touching the brush. */
static void Fog_ParseVolumes (const char *data)
{
	if (!strstr (data, "trigger_fog"))
		return;

	while ((data = COM_Parse (data)) != NULL && !strcmp (com_token, "{"))
	{
		fog_volume_t volume = {0};
		qboolean trigger = false, has_fog = false, valid_origin = true;
		char key[32], extra;

		while ((data = COM_Parse (data)) != NULL && strcmp (com_token, "}"))
		{
			q_strlcpy (key, com_token, sizeof(key));
			data = COM_Parse (data);
			if (!data)
				return;
			if (!strcmp (key, "classname"))
				trigger = !strcmp (com_token, "trigger_fog");
			else if (!strcmp (key, "model"))
			{
				char *end;
				long n = 0;
				if (com_token[0] == '*' && com_token[1] >= '0' && com_token[1] <= '9')
				{
					n = strtol (com_token + 1, &end, 10);
					if (*end || n >= cl.worldmodel->numsubmodels)
						n = 0;
				}
				volume.model = (int)n;
			}
			else if (!strcmp (key, "origin"))
			{
				float *p = volume.origin;
				valid_origin = sscanf (com_token, "%f %f %f %c", p, p+1, p+2, &extra) == 3 &&
					!IS_NAN (p[0]) && !IS_NAN (p[1]) && !IS_NAN (p[2]);
			}
			else if (!strcmp (key, "_fog"))
			{
				float *c = volume.color;
				has_fog = sscanf (com_token, "%f %f %f %f %c", &volume.density,
						  c, c+1, c+2, &extra) == 4 &&
					!IS_NAN (volume.density) && volume.density >= 0 &&
					!IS_NAN (c[0]) && !IS_NAN (c[1]) && !IS_NAN (c[2]);
			}
		}
		if (!data)
			return;
		if (!trigger)
			continue;
		if (!volume.model || !has_fog || !valid_origin)
		{
			Con_Printf ("Ignoring trigger_fog with invalid model, origin or _fog\n");
			continue;
		}
		if (num_fog_volumes == MAX_MODELS)
		{
			Con_Printf ("Too many trigger_fog brushes (limit %d)\n", MAX_MODELS);
			return;
		}
		fog_volumes[num_fog_volumes++] = volume;
	}
}

static const fog_volume_t *Fog_ViewVolume (void)
{
	int i;

	if (!num_fog_volumes)
		return NULL;
	if (fog_eye_valid && !memcmp (fog_eye, r_origin, sizeof(fog_eye)))
		return fog_eye_volume;
	VectorCopy (r_origin, fog_eye);
	fog_eye_valid = true;
	fog_eye_volume = NULL;

	/* Last matching brush wins, so a later room can override a hall. */
	for (i = num_fog_volumes - 1; i >= 0; --i)
	{
		const fog_volume_t *v = &fog_volumes[i];
		if (FogVolume_Contains (cl.worldmodel, v->model, v->origin, r_origin))
		{
			fog_eye_volume = v;
			break;
		}
	}
	return fog_eye_volume;
}

/*
=============
Fog_ParseWorldspawn

called at map load
=============
*/
void Fog_ParseWorldspawn (void)
{
	char key[128], value[4096];
	const char *data;

	//initially no fog
	num_fog_volumes = 0;
	fog_eye_valid = false;
	fog_density = DEFAULT_DENSITY;
	fog_red = DEFAULT_GRAY;
	fog_green = DEFAULT_GRAY;
	fog_blue = DEFAULT_GRAY;

	old_density = DEFAULT_DENSITY;
	old_red = DEFAULT_GRAY;
	old_green = DEFAULT_GRAY;
	old_blue = DEFAULT_GRAY;

	fade_time = 0.0;
	fade_done = 0.0;

	data = COM_Parse(cl.worldmodel->entities);
	if (!data)
		return; // error
	if (com_token[0] != '{')
		return; // error
	while (1)
	{
		data = COM_Parse(data);
		if (!data)
			return; // error
		if (com_token[0] == '}')
			break; // end of worldspawn
		if (com_token[0] == '_')
			q_strlcpy(key, com_token + 1, sizeof(key));
		else
			q_strlcpy(key, com_token, sizeof(key));
		while (key[0] && key[strlen(key)-1] == ' ') // remove trailing spaces
			key[strlen(key)-1] = 0;
		data = COM_Parse(data);
		if (!data)
			return; // error
		q_strlcpy(value, com_token, sizeof(value));

		if (!strcmp("fog", key))
		{
			sscanf(value, "%f %f %f %f", &fog_density, &fog_red, &fog_green, &fog_blue);
			Con_Diagf (MAP, "Map fog: density %.3f, RGB (%.2f, %.2f, %.2f)\n",
				   fog_density, fog_red, fog_green, fog_blue);
		}
	}
	Fog_ParseVolumes (data);
}

static void Fog_AuthoredFrame (void)
{
	const fog_volume_t *volume = r_vfog.integer ? Fog_ViewVolume () : NULL;
	float *c = r_fog_color;
	float density, f;
	int i;

	r_fog_start = 0;

	/* Overlay only this view. Global fades continue while inside. */
	if (volume)
	{
		density = volume->density;
		VectorCopy (volume->color, c);
	}
	else if (fade_done > cl.time)
	{
		f = (fade_done - cl.time) / fade_time;
		density = f * old_density + (1.0 - f) * fog_density;
		c[0] = f * old_red + (1.0 - f) * fog_red;
		c[1] = f * old_green + (1.0 - f) * fog_green;
		c[2] = f * old_blue + (1.0 - f) * fog_blue;
	}
	else
	{
		density = fog_density;
		c[0] = fog_red;
		c[1] = fog_green;
		c[2] = fog_blue;
	}
	/* QuakeSpasm's EXP2 scaling. */
	r_fog_density = density / 64.0f;

	/* Ironwail's clamp, after the fade.  The fog command clamps its colour,
	 * but the worldspawn "fog" key is sscanf'd raw, and out-of-range values
	 * would otherwise reach u_skyfog and the flat sky fog passes, which
	 * r_hdr's RGBA16F targets do not clamp. */
	for (i=0;i<3;i++)
		c[i] = CLAMP(0.0f, c[i], 1.0f);

	//find closest 24-bit RGB value, so solid-colored sky can match the fog perfectly
	for (i=0;i<3;i++)
		c[i] = (float)(Q_rint(c[i] * 255)) / 255.0f;
}

static void Fog_LinearFrame (int profile)
{
	const fog_profile_t *p = &fog_profiles[profile];
	float end = p->end.value;

	if (profile == FOG_AIR)
	{
		r_fog_start = fminf(4095, fmaxf(5, gl_fogstart.value));
		end = fminf(4096, end);
	}
	else
		r_fog_start = 5;
	/* Clamp the effective interval without changing the user's cvars. */
	r_fog_density = 1.0f / (fmaxf(r_fog_start + 1, end) - r_fog_start);

	if (profile == FOG_AIR && gl_fogautocolor.integer && map_fog_color)
		VectorCopy (map_fog_color, r_fog_color);
	else
	{
		r_fog_color[0] = fminf(1, fmaxf(0, p->red.value));
		r_fog_color[1] = fminf(1, fmaxf(0, p->green.value));
		r_fog_color[2] = fminf(1, fmaxf(0, p->blue.value));
	}
}

/* Glows are composited on the CPU. Match the shaders' view depth for
 * linear fog and their radial distance for native EXP2 fog. */
float Fog_GlowVisibility (float distance, const vec3_t offset)
{
	float f;
	if (r_fog_start > 0)
	{
		f = 1 - (DotProduct(offset, vpn) - r_fog_start) * r_fog_density;
		return CLAMP(0.0f, f, 1.0f);
	}
	if (r_fog_density <= 0)
		return 1;
	f = r_fog_density * distance;
	return exp(-f * f);
}

/*
=============
Fog_SetupFrame

called at the beginning of each frame — updates globals read by shaders
=============
*/
void Fog_SetupFrame (void)
{
	int profile;
	switch (r_viewleaf->contents)
	{
	case CONTENTS_WATER: profile = FOG_WATER; break;
	case CONTENTS_LAVA:  profile = FOG_LAVA; break;
	case CONTENTS_SLIME: profile = FOG_SLIME; break;
	default:             profile = FOG_AIR; break;
	}
	if (profile == FOG_AIR ? gl_fogenable.integer : gl_underwaterfog.integer)
		Fog_LinearFrame (profile);
	else
		Fog_AuthoredFrame ();

	/* Ironwail's skyfogdata.  Here, not in Sky_DrawSky, which returns early
	 * on a map with no skybox: the scrolling sky's single-pass shader
	 * (ssky_layers) is the reader, drawn from R_DrawSkyChain inside
	 * R_DrawWorld.  Alpha 0 with fog off keeps that blend an exact no-op.
	 * GitHub #486. */
	R_SetSkyFog (r_fog_color[0], r_fog_color[1], r_fog_color[2],
		     r_fog_density > 0 ? CLAMP(0.0f, skyfog, 1.0f) : 0.0f);
}

/*
=============
Fog_EnableGFog / Fog_DisableGFog

No-ops — fog is now handled entirely in shaders via u_fog_density/u_fog_color
uniforms set by GL_ImmEnd from the r_fog_density/r_fog_color globals.
=============
*/
void Fog_EnableGFog (void)
{
}

void Fog_DisableGFog (void)
{
}

/*
=============
Fog_StartAdditive / Fog_StopAdditive

For additive blended draws, fog color should be black so fog
fades to black instead of the fog color. We just set r_fog_color
to black temporarily.
=============
*/
static vec3_t saved_fog_color;

void Fog_StartAdditive (void)
{
	if (r_fog_density > 0)
	{
		VectorCopy (r_fog_color, saved_fog_color);
		VectorClear (r_fog_color);
	}
}

void Fog_StopAdditive (void)
{
	if (r_fog_density > 0)
		VectorCopy (saved_fog_color, r_fog_color);
}

//==============================================================================
//
//  INIT
//
//==============================================================================

void Fog_NewMap (void)
{
	/* Both signon paths derive this from the client's world BSP. */
	map_fog_color = Fog_MapColor (cl.mapname);
	Fog_ParseWorldspawn ();
}

void Fog_Init (void)
{
	size_t i;
	Cvar_RegisterVariable (&r_vfog);
	Cvar_RegisterVariable (&gl_fogenable);
	Cvar_RegisterVariable (&gl_underwaterfog);
	Cvar_RegisterVariable (&gl_fogautocolor);
	Cvar_RegisterVariable (&gl_fogstart);
	for (i = 0; i < sizeof(fog_profiles) / sizeof(fog_profiles[0]); ++i)
	{
		Cvar_RegisterVariable (&fog_profiles[i].red);
		Cvar_RegisterVariable (&fog_profiles[i].green);
		Cvar_RegisterVariable (&fog_profiles[i].blue);
		Cvar_RegisterVariable (&fog_profiles[i].end);
	}
	Cmd_AddCommand ("fog",Fog_FogCommand_f);

	fog_density = DEFAULT_DENSITY;
	fog_red = DEFAULT_GRAY;
	fog_green = DEFAULT_GRAY;
	fog_blue = DEFAULT_GRAY;
}
