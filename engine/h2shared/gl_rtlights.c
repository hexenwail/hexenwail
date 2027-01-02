/* gl_rtlights.c -- the map's realtime lights: extraction and debug view
 *
 * Copyright (C) 2026  Contributors of the uHexen2 project
 *
 * This program is free software; you can redistribute it and/or modify
 * it under the terms of the GNU General Public License as published by
 * the Free Software Foundation; either version 2 of the License, or (at
 * your option) any later version.
 */

/*
 * GitHub #158, slice 1 (docs/design/realtime-lighting.md).  On every new
 * map, r_rtlights_parse.c reads the entity lump into the lights the light
 * compiler baked; this file drops the ones whose origin is in solid (they lit
 * nothing in the bake either, since every ray from them starts blocked) and
 * keeps the rest for the realtime pass to come.
 *
 * Nothing here changes how a frame looks unless r_rtlights_show is set:
 *   1  a marker per light, its colour times its lightstyle's current value,
 *      so a flickering torch flickers and a switched-off light goes dim
 *   2  plus each light's reach (three great circles) and a spotlight's cone
 *   3  as 2, through walls
 * r_rtlights_list prints the set.
 *
 * Slice 2 adds the light manager: R_RTLights_Select hands the light cluster
 * (gl_lightcluster.c) this frame's active set, and r_rtworld turns the
 * realtime world term in world_dlight.inc on.  A light is active when its
 * lightstyle is not off, a leaf its sphere touches is in the view's PVS, and
 * its sphere meets the view frustum; past the cluster's room, the ones that
 * reach least far relative to distance after fading drop, counted in
 * r_rtworld_stats.
 *
 * Built for both GL tiers (desktop and GLES / WebGL2): extraction is CPU
 * work and the markers are GL_Imm lines.  WEBSOFT does not compile this
 * file, and nothing outside the GL renderer names anything in it.
 */

#include "quakedef.h"
#include "gl_pipeline.h"
#include "gl_shader.h"
#include "gl_vbo.h"
#include "r_rtlights.h"
#include "r_rtlights_edit.h"
#include "gl_lightcluster.h"
#include "gl_shadow.h"

cvar_t	r_rtlights_show = {"r_rtlights_show", "0", CVAR_NONE};
cvar_t	r_rtworld = {"r_rtworld", "0", CVAR_ARCHIVE};
cvar_t	r_rtworld_lightmaps = {"r_rtworld_lightmaps", "0", CVAR_ARCHIVE};
cvar_t	r_rtworld_stats = {"r_rtworld_stats", "0", CVAR_NONE};
/* "yaw pitch light [r g b]", _sun_mangle's order: a sun for a map that has
 * none, or another one for a map that has.  Empty, the map's own (#158 slice
 * 4).  Not archived: it is a departure from the map's bake, for one session. */
cvar_t	r_rtsun = {"r_rtsun", "", CVAR_NONE};
/* In-game .rtlights editor (DarkPlaces/FTEQW command set, GitHub #1304 L2). */
static cvar_t	r_editlights = {"r_editlights", "0", CVAR_NONE};
static cvar_t	r_editlights_cursordistance = {"r_editlights_cursordistance", "1024", CVAR_ARCHIVE};
static cvar_t	r_editlights_cursorpushback = {"r_editlights_cursorpushback", "0", CVAR_ARCHIVE};
static cvar_t	r_editlights_cursorpushoff = {"r_editlights_cursorpushoff", "4", CVAR_ARCHIVE};
static cvar_t	r_editlights_cursorgrid = {"r_editlights_cursorgrid", "4", CVAR_ARCHIVE};

static rtlight_t	rtl_lights[RTL_MAX_LIGHTS];
static rtworld_t	rtl_world;
static int		rtl_numlights;
static int		rtl_insolid;	/* parsed, then dropped: origin in solid */
static const qmodel_t	*rtl_model;	/* the world the set was built for */

/* Editor state: selected light index, lock toggle, crosshair cursor, clipboard. */
static int		rtl_edit_selected = -1;
static qboolean		rtl_edit_locked;
static vec3_t		rtl_edit_cursor;
static qboolean		rtl_edit_cursor_valid;
static rtlight_t	rtl_edit_clipboard;
static qboolean		rtl_edit_has_clipboard;

/* Which leaves each light's sphere touches: rtl_leafbytes bytes per light, in
 * Mod_LeafPVS's layout (bit i is leaf i + 1), so the PVS test is a byte AND. */
static byte		*rtl_leafbits;
static int		rtl_leafbytes;
static const mleaf_t	*rtl_pvsleaf;

/* The last selection's counts, for r_rtworld_stats. */
static int		rtl_stat_off, rtl_stat_pvs, rtl_stat_frustum, rtl_stat_kept, rtl_stat_dropped;
static int		rtl_stat_empty, rtl_stat_faded;

int R_RTLights_Count (void)
{
	return (rtl_model && rtl_model == cl.worldmodel) ? rtl_numlights : 0;
}

const rtlight_t *R_RTLights_Get (int i)
{
	if (i < 0 || i >= R_RTLights_Count ())
		return NULL;
	return &rtl_lights[i];
}

const rtworld_t *R_RTLights_World (void)
{
	return &rtl_world;
}

/* Is a light's origin in solid, as light.exe's TestLine sees it
 * (utils/light/trace.c)?  Not Mod_PointInLeaf: TestLine sends a point within
 * ON_EPSILON (0.1) behind a plane to the front, and wall torches sit exactly
 * on their wall's plane, so the engine's strict `d > 0` would drop lights the
 * bake used. */
#define RTL_ON_EPSILON	0.1f

static mleaf_t *RTL_OriginLeaf (const qmodel_t *model, const float p[3])
{
	mnode_t	*node = model->nodes + model->hulls[0].firstclipnode;

	while (node->contents >= 0)
	{
		const mplane_t	*plane = node->plane;
		float		d = DotProduct (p, plane->normal) - plane->dist;

		node = node->children[d > -RTL_ON_EPSILON ? 0 : 1];
	}
	return (mleaf_t *)node;
}

/* Every non-solid leaf the sphere (o, r) touches, as light.exe's reach is a
 * sphere and the PVS is per leaf.  Conservative: a leaf counts when the
 * sphere crosses any plane on the way to it. */
static void RTL_MarkLeaves (const qmodel_t *model, const mnode_t *node,
			    const float o[3], float r, byte *bits)
{
	while (node->contents >= 0)
	{
		float	d = DotProduct (o, node->plane->normal) - node->plane->dist;

		if (d >= r)
			node = node->children[0];
		else if (d <= -r)
			node = node->children[1];
		else
		{
			RTL_MarkLeaves (model, node->children[1], o, r, bits);
			node = node->children[0];
		}
	}
	if (node->contents != CONTENTS_SOLID)
	{
		int	leaf = (int)((const mleaf_t *)node - model->leafs) - 1;

		if (leaf >= 0)
			bits[leaf >> 3] |= (byte)(1 << (leaf & 7));
	}
}

/* A corona needs the source's own leaf. Shading can also reach other
 * leaves the sphere intersects, but never outside the source's PVS. */
static void RTL_LightLeaves (rtlight_t *light, byte *bits)
{
	mleaf_t		*leaf = &cl.worldmodel->leafs[light->leaf + 1];
	const byte	*lpvs = Mod_LeafPVS (leaf, cl.worldmodel);
	int		j;

	RTL_MarkLeaves (cl.worldmodel, cl.worldmodel->nodes + cl.worldmodel->hulls[0].firstclipnode,
			light->origin, light->radius, bits);
	for (j = 0; j < rtl_leafbytes; j++)
		bits[j] &= lpvs[j];
}

static void RTL_LoadSidecar (const qmodel_t *model)
{
	char		path[MAX_QPATH];
	unsigned int	path_id;
	byte		*text;

	COM_StripExtension (model->name, path, sizeof(path));
	if (q_strlcat (path, ".rtlights", sizeof(path)) >= sizeof(path))
		return;
	text = FS_LoadMallocFile (path, &path_id);
	if (!text)
		return;
	if (path_id >= model->path_id)
	{
		int imported = RTL_ImportLights ((char *)text, rtl_lights, RTL_MAX_LIGHTS, &rtl_world);

		if (rtl_world.badrows)
			Con_Printf ("%s:%d: skipped %d malformed light row(s)%s\n",
				    path, rtl_world.firstbad, rtl_world.badrows,
				    imported ? "" : "; using BSP lights");
		if (imported)
			Con_Diagf (MAP, "Light source: %s\n", path);
	}
	free (text);
}

typedef enum { RTL_AUTO, RTL_BSP, RTL_NONE } rtl_source_t;

static void RTL_LoadLights (rtl_source_t source)
{
	int	i, kept;

	rtl_pvsleaf = NULL;
	rtl_edit_selected = -1;
	rtl_edit_locked = false;
	rtl_edit_cursor_valid = false;
	free (rtl_leafbits);
	rtl_leafbits = NULL;
	rtl_leafbytes = 0;
	rtl_numlights = 0;
	rtl_insolid = 0;
	rtl_model = NULL;
	memset (&rtl_world, 0, sizeof(rtl_world));
	/* A BSP with an empty entity lump can still have a .rtlights file. */
	if (!cl.worldmodel)
		return;

	RTL_ParseEntities (cl.worldmodel->entities, cl.worldmodel->haslit,
			   rtl_lights, RTL_MAX_LIGHTS, &rtl_world);
	if (source == RTL_AUTO)
		RTL_LoadSidecar (cl.worldmodel);
	else if (source == RTL_NONE)
		rtl_world.numlights = rtl_world.overflow = 0;

	for (i = kept = 0; i < rtl_world.numlights; i++)
	{
		mleaf_t *leaf = RTL_OriginLeaf (cl.worldmodel, rtl_lights[i].origin);
		if (leaf->contents == CONTENTS_SOLID)
		{
			rtl_insolid++;
			continue;
		}
		if (kept != i)
			rtl_lights[kept] = rtl_lights[i];
		/* Keep the compiler's leaf for wall lights, even on the split plane. */
		rtl_lights[kept].leaf = (int)(leaf - cl.worldmodel->leafs) - 1;
		kept++;
	}
	rtl_numlights = rtl_world.numlights = kept;
	rtl_model = cl.worldmodel;

	rtl_leafbytes = (cl.worldmodel->numleafs + 7) >> 3;
	if (rtl_numlights && rtl_leafbytes)
	{
		rtl_leafbits = (byte *) calloc ((size_t)rtl_numlights, (size_t)rtl_leafbytes);
		if (!rtl_leafbits)
			Sys_Error ("R_RTLights_NewMap: no memory for %d lights' leaves", rtl_numlights);
		for (i = 0; i < rtl_numlights; i++)
			RTL_LightLeaves (&rtl_lights[i], rtl_leafbits + i * rtl_leafbytes);
	}

	/* jsh2color coloured every plain light of a map it wrote a .lit for:
	 * from the textures it lit (tyrlite.c TestLightThread), or 255 225 200
	 * when none did, and the lump records neither.  The .lit under each
	 * light does: its hue there is the bake's, so the light takes it,
	 * brightest channel 1.  ericw-tools leaves a plain light white, and its
	 * .lit under one reads white too (karma2's valley, lake and columbia:
	 * all 14 such lights come back 1 1 1), so this runs on any .lit: the
	 * lump cannot tell the two compilers apart. */
	if (cl.worldmodel->haslit)
	{
		for (i = 0; i < rtl_numlights; i++)
		{
			rtlight_t	*l = &rtl_lights[i];
			float		m;

			if (l->flags & (RTL_COLORED | RTL_TORCHCOLOR | RTL_DARK))
				continue;
			R_LightPointColor (l->origin, NULL);
			m = q_max (lightcolor[0], q_max (lightcolor[1], lightcolor[2]));
			if (m <= 0.0f)
				continue;
			l->color[0] = lightcolor[0] / m;
			l->color[1] = lightcolor[1] / m;
			l->color[2] = lightcolor[2] / m;
			l->flags |= RTL_LITTINT;
		}
	}

	if (rtl_world.flags & RTW_STYLE_OVERFLOW)
		Con_Printf ("rtlights: %s exhausted automatic light styles %d-%d; "
			    "additional BSP switches may not control their lights\n",
			    cl.worldmodel->name, RTL_FIRST_SWITCH_STYLE, RTL_MAX_STYLE);
	if (rtl_world.flags & RTW_TRUNCATED)
		Con_Printf ("rtlights: %s has more than %d entities; later lights, targets "
			    "and shadow casters ignored\n", cl.worldmodel->name, RTL_MAX_ENTITIES);
	if (rtl_world.overflow)
		Con_Printf ("rtlights: %d lights past the %d kept, ignored\n",
			    rtl_world.overflow, RTL_MAX_LIGHTS);
	Con_Diagf (MAP, "Real-time lighting: %s lights, %s map entities\n",
		   Con_Count (rtl_numlights), Con_Count (rtl_world.numentities));
	if (rtl_insolid)
		Con_Diagf (MAP, "Lights inside solid geometry ignored: %s\n", Con_Count (rtl_insolid));
}

void R_RTLights_NewMap (void)
{
	RTL_LoadLights (RTL_AUTO);
}

static void R_EditLights_Reload_f (void)
{
	rtl_source_t	source;

	if (Cmd_Argc () == 1)
		source = RTL_AUTO;
	else if (Cmd_Argc () == 2 && !q_strcasecmp (Cmd_Argv (1), "bsp"))
		source = RTL_BSP;
	else if (Cmd_Argc () == 2 && !q_strcasecmp (Cmd_Argv (1), "none"))
		source = RTL_NONE;
	else
	{
		Con_Printf ("usage: r_editlights_reload [bsp|none]\n");
		return;
	}
	if (cls.state != ca_active || !rtl_model || rtl_model != cl.worldmodel)
	{
		Con_Printf ("rtlights: no map\n");
		return;
	}

	/* Shadow slots are keyed by light index, not origin. */
	R_Shadow_NewMap ();
	RTL_LoadLights (source);
	Con_Printf ("rtlights: %d point lights active\n", rtl_numlights);
}

/* Recompute per-light PVS leaf bitsets and reset cached shadow slots after
 * adding, removing, moving or resizing any light in the editor. */
static void RTL_RebuildLeafBits (void)
{
	int	i;

	rtl_pvsleaf = NULL;
	free (rtl_leafbits);
	rtl_leafbits = NULL;
	rtl_leafbytes = 0;
	if (!cl.worldmodel || rtl_model != cl.worldmodel)
		return;
	rtl_world.numlights = rtl_numlights;
	rtl_leafbytes = (cl.worldmodel->numleafs + 7) >> 3;
	if (rtl_numlights && rtl_leafbytes)
	{
		rtl_leafbits = (byte *) calloc ((size_t)rtl_numlights, (size_t)rtl_leafbytes);
		if (!rtl_leafbits)
			Sys_Error ("RTL_RebuildLeafBits: no memory for %d lights' leaves", rtl_numlights);
		for (i = 0; i < rtl_numlights; i++)
		{
			mleaf_t *leaf = RTL_OriginLeaf (cl.worldmodel, rtl_lights[i].origin);
			rtl_lights[i].leaf = (int)(leaf - cl.worldmodel->leafs) - 1;
			if (rtl_lights[i].leaf >= 0 && rtl_lights[i].leaf < cl.worldmodel->numleafs)
				RTL_LightLeaves (&rtl_lights[i], rtl_leafbits + i * rtl_leafbytes);
		}
	}
	R_Shadow_NewMap ();
}

static qboolean RTL_EditorHaveMap (void)
{
	if (cls.state != ca_active || !cl.worldmodel || rtl_model != cl.worldmodel)
	{
		Con_Printf ("r_editlights: no active map\n");
		return false;
	}
	return true;
}

static void RTL_UpdateEditorCursor (void)
{
	hull_t	*hull;
	trace_t	trace;
	vec3_t	end, pos;
	float	dist, pushback, pushoff;

	if (!cl.worldmodel || rtl_model != cl.worldmodel)
	{
		rtl_edit_cursor_valid = false;
		return;
	}
	dist = r_editlights_cursordistance.value;
	if (dist < 16.0f) dist = 16.0f;
	if (dist > 8192.0f) dist = 8192.0f;
	pushback = r_editlights_cursorpushback.value;
	pushoff = r_editlights_cursorpushoff.value;

	hull = &cl.worldmodel->hulls[0];
	VectorMA (r_origin, dist, vpn, end);
	memset (&trace, 0, sizeof(trace));
	trace.fraction = 1.0f;
	trace.allsolid = true;
	VectorCopy (end, trace.endpos);
	SV_RecursiveHullCheck (hull, hull->firstclipnode, 0.0f, 1.0f, r_origin, end, &trace);

	VectorCopy (trace.endpos, pos);
	if (pushback != 0.0f)
		VectorMA (pos, -pushback, vpn, pos);
	if (trace.fraction < 1.0f && pushoff != 0.0f)
		VectorMA (pos, pushoff, trace.plane.normal, pos);
	RTL_SnapOrigin (rtl_edit_cursor, pos, r_editlights_cursorgrid.value);
	rtl_edit_cursor_valid = true;

	if (rtl_edit_locked)
	{
		if (rtl_edit_selected < 0 || rtl_edit_selected >= rtl_numlights)
		{
			rtl_edit_selected = -1;
			rtl_edit_locked = false;
		}
	}
	else
	{
		rtl_edit_selected = RTL_PickLight (rtl_lights, rtl_numlights, r_origin, vpn, dist);
	}
}

static int RTL_EditorTarget (void)
{
	if (!RTL_EditorHaveMap ())
		return -1;
	if (!rtl_edit_cursor_valid)
		RTL_UpdateEditorCursor ();
	if (rtl_edit_selected < 0 || rtl_edit_selected >= rtl_numlights)
	{
		Con_Printf ("r_editlights: no light selected (aim at a light or use r_editlights_spawn)\n");
		return -1;
	}
	return rtl_edit_selected;
}

static void R_EditLights_Help_f (void)
{
	Con_Printf (
		"r_editlights 1                          - enable interactive .rtlights editor\n"
		"r_editlights_spawn                      - spawn a light at the editor cursor\n"
		"r_editlights_remove                     - delete the selected light\n"
		"r_editlights_move [x y z]               - move selected light to cursor or xyz\n"
		"r_editlights_edit <prop> <val...>       - edit selected light property\n"
		"r_editlights_editall <prop> <val...>    - edit property on every light\n"
		"r_editlights_toggleshadow               - toggle shadow casting on selected light\n"
		"r_editlights_togglecorona               - toggle corona on selected light\n"
		"r_editlights_copyinfo / _pasteinfo      - copy/paste attributes between lights\n"
		"r_editlights_lock                       - lock/unlock selection\n"
		"r_editlights_clear                      - remove all lights on this map\n"
		"r_editlights_importlightentitiesfrommap - reload lights from BSP entity lump\n"
		"r_editlights_reload [bsp|none]          - reload .rtlights sidecar or BSP lights\n"
		"r_editlights_save                       - save maps/<map>.rtlights\n"
		"Properties: origin, originx/y/z, move, movex/y/z, radius, radiusscale,\n"
		"  color, colorscale, style, shadows, noshadow, corona, coronasize,\n"
		"  angles, fov, fademin, fademax\n");
}

static void R_EditLights_Clear_f (void)
{
	if (!RTL_EditorHaveMap ())
		return;
	rtl_numlights = 0;
	rtl_edit_selected = -1;
	rtl_edit_locked = false;
	RTL_RebuildLeafBits ();
	Con_Printf ("r_editlights: cleared all lights\n");
}

static void R_EditLights_ImportBSP_f (void)
{
	if (!RTL_EditorHaveMap ())
		return;
	R_Shadow_NewMap ();
	RTL_LoadLights (RTL_BSP);
	Con_Printf ("r_editlights: imported %d lights from BSP\n", rtl_numlights);
}

static void R_EditLights_Spawn_f (void)
{
	rtlight_t	*l;
	mleaf_t		*leaf;

	if (!RTL_EditorHaveMap ())
		return;
	if (rtl_numlights >= RTL_MAX_LIGHTS)
	{
		Con_Printf ("r_editlights: light limit (%d) reached\n", RTL_MAX_LIGHTS);
		return;
	}
	RTL_UpdateEditorCursor ();
	leaf = RTL_OriginLeaf (cl.worldmodel, rtl_edit_cursor);
	if (CONTENTS_SOLID == leaf->contents)
	{
		Con_Printf ("r_editlights: cursor is in solid, cannot spawn\n");
		return;
	}
	l = &rtl_lights[rtl_numlights];
	RTL_InitDefaultLight (l, rtl_edit_cursor);
	l->entnum = rtl_numlights + 1;
	rtl_edit_selected = rtl_numlights;
	rtl_numlights++;
	RTL_RebuildLeafBits ();
	Con_Printf ("r_editlights: spawned light #%d at %.1f %.1f %.1f (%d total)\n",
		    rtl_edit_selected, l->origin[0], l->origin[1], l->origin[2], rtl_numlights);
}

static void R_EditLights_Remove_f (void)
{
	int	idx = RTL_EditorTarget ();

	if (idx < 0)
		return;
	if (idx + 1 < rtl_numlights)
		memmove (&rtl_lights[idx], &rtl_lights[idx + 1],
			 (size_t)(rtl_numlights - idx - 1) * sizeof(rtl_lights[0]));
	rtl_numlights--;
	rtl_edit_selected = -1;
	rtl_edit_locked = false;
	RTL_RebuildLeafBits ();
	Con_Printf ("r_editlights: removed light #%d (%d remaining)\n", idx, rtl_numlights);
}

static void R_EditLights_Move_f (void)
{
	int		idx = RTL_EditorTarget ();
	vec3_t		dest;
	mleaf_t		*leaf;

	if (idx < 0)
		return;
	if (Cmd_Argc () >= 4)
	{
		if (!RTL_EditParseFloat (Cmd_Argv (1), &dest[0]) ||
		    !RTL_EditParseFloat (Cmd_Argv (2), &dest[1]) ||
		    !RTL_EditParseFloat (Cmd_Argv (3), &dest[2]))
		{
			Con_Printf ("usage: r_editlights_move [x y z]\n");
			return;
		}
	}
	else
	{
		RTL_UpdateEditorCursor ();
		VectorCopy (rtl_edit_cursor, dest);
	}
	leaf = RTL_OriginLeaf (cl.worldmodel, dest);
	if (CONTENTS_SOLID == leaf->contents)
	{
		Con_Printf ("r_editlights: destination %.1f %.1f %.1f is in solid\n",
			    dest[0], dest[1], dest[2]);
		return;
	}
	VectorCopy (dest, rtl_lights[idx].origin);
	RTL_RebuildLeafBits ();
	Con_Printf ("r_editlights: moved light #%d to %.1f %.1f %.1f\n",
		    idx, dest[0], dest[1], dest[2]);
}

static void R_EditLights_Edit_f (void)
{
	int		idx, argc, i, spatial = 0;
	const char	*argv[8];
	char		err[128];

	if (Cmd_Argc () < 3)
	{
		Con_Printf ("usage: r_editlights_edit <property> <values...>\n");
		return;
	}
	idx = RTL_EditorTarget ();
	if (idx < 0)
		return;
	argc = Cmd_Argc () - 2;
	if (argc > 8)
		argc = 8;
	for (i = 0; i < argc; i++)
		argv[i] = Cmd_Argv (i + 2);
	if (!RTL_ApplyProperty (&rtl_lights[idx], Cmd_Argv (1), argc, argv,
				&spatial, err, sizeof(err)))
	{
		Con_Printf ("r_editlights_edit: %s\n", err);
		return;
	}
	if (spatial)
		RTL_RebuildLeafBits ();
	else
		R_Shadow_NewMap ();
}

static void R_EditLights_EditAll_f (void)
{
	int		argc, i, changed = 0, any_spatial = 0;
	const char	*argv[8];
	char		err[128];

	if (!RTL_EditorHaveMap ())
		return;
	if (Cmd_Argc () < 3)
	{
		Con_Printf ("usage: r_editlights_editall <property> <values...>\n");
		return;
	}
	argc = Cmd_Argc () - 2;
	if (argc > 8)
		argc = 8;
	for (i = 0; i < argc; i++)
		argv[i] = Cmd_Argv (i + 2);
	for (i = 0; i < rtl_numlights; i++)
	{
		int	spatial = 0;
		if (!RTL_ApplyProperty (&rtl_lights[i], Cmd_Argv (1), argc, argv,
					&spatial, err, sizeof(err)))
		{
			Con_Printf ("r_editlights_editall: %s\n", err);
			return;
		}
		if (spatial)
			any_spatial = 1;
		changed++;
	}
	if (any_spatial)
		RTL_RebuildLeafBits ();
	else if (changed)
		R_Shadow_NewMap ();
	Con_Printf ("r_editlights_editall: updated %d lights\n", changed);
}

static void R_EditLights_ToggleShadow_f (void)
{
	int	idx = RTL_EditorTarget ();

	if (idx < 0)
		return;
	rtl_lights[idx].flags ^= RTL_NOSHADOW;
	R_Shadow_NewMap ();
	Con_Printf ("r_editlights: light #%d shadows %s\n",
		    idx, (rtl_lights[idx].flags & RTL_NOSHADOW) ? "off" : "on");
}

static void R_EditLights_ToggleCorona_f (void)
{
	int	idx = RTL_EditorTarget ();

	if (idx < 0)
		return;
	rtl_lights[idx].corona = (rtl_lights[idx].corona > 0.0f) ? 0.0f : RTL_CORONA_SOURCE;
	Con_Printf ("r_editlights: light #%d corona %.2f\n", idx, rtl_lights[idx].corona);
}

static void R_EditLights_CopyInfo_f (void)
{
	int	idx = RTL_EditorTarget ();

	if (idx < 0)
		return;
	rtl_edit_clipboard = rtl_lights[idx];
	rtl_edit_has_clipboard = true;
	Con_Printf ("r_editlights: copied attributes from light #%d\n", idx);
}

static void R_EditLights_PasteInfo_f (void)
{
	int	idx = RTL_EditorTarget ();

	if (idx < 0)
		return;
	if (!rtl_edit_has_clipboard)
	{
		Con_Printf ("r_editlights: clipboard empty (use r_editlights_copyinfo first)\n");
		return;
	}
	RTL_CopyLightInfo (&rtl_lights[idx], &rtl_edit_clipboard);
	RTL_RebuildLeafBits ();
	Con_Printf ("r_editlights: pasted attributes to light #%d\n", idx);
}

static void R_EditLights_Lock_f (void)
{
	if (!RTL_EditorHaveMap ())
		return;
	if (rtl_edit_locked)
	{
		rtl_edit_locked = false;
		Con_Printf ("r_editlights: unlocked selection\n");
		return;
	}
	RTL_UpdateEditorCursor ();
	if (rtl_edit_selected < 0 || rtl_edit_selected >= rtl_numlights)
	{
		Con_Printf ("r_editlights: no light under cursor to lock\n");
		return;
	}
	rtl_edit_locked = true;
	Con_Printf ("r_editlights: locked light #%d\n", rtl_edit_selected);
}

static void R_EditLights_Save_f (void)
{
	char	path[MAX_QPATH], fullpath[MAX_OSPATH];
	char	row[256];
	char	*buf;
	size_t	cap, len = 0;
	int	i, err = 0, written = 0;

	if (!RTL_EditorHaveMap ())
		return;
	COM_StripExtension (cl.worldmodel->name, path, sizeof(path));
	if (q_strlcat (path, ".rtlights", sizeof(path)) >= sizeof(path))
	{
		Con_Printf ("r_editlights_save: map path too long\n");
		return;
	}
	FS_MakePath_BUF (FS_USERDIR, &err, fullpath, sizeof(fullpath), path);
	if (err || FS_CreatePath (fullpath) != 0)
	{
		Con_Printf ("r_editlights_save: unable to create directory for %s\n", path);
		return;
	}

	cap = (size_t)(rtl_numlights + 1) * 192;
	buf = (char *) malloc (cap);
	if (!buf)
	{
		Con_Printf ("r_editlights_save: out of memory\n");
		return;
	}
	for (i = 0; i < rtl_numlights; i++)
	{
		size_t	n = RTL_FormatLight (&rtl_lights[i], row, sizeof(row));
		if (!n)
			continue;
		if (len + n + 1 > cap)
		{
			char	*nbuf;
			cap = (cap + n + 1) * 2;
			nbuf = (char *) realloc (buf, cap);
			if (!nbuf)
			{
				free (buf);
				Con_Printf ("r_editlights_save: out of memory\n");
				return;
			}
			buf = nbuf;
		}
		memcpy (buf + len, row, n);
		len += n;
		written++;
	}
	buf[len] = '\0';

	if (FS_WriteFile (path, buf, len) != 0)
		Con_Printf ("r_editlights_save: failed to write %s\n", path);
	else
		Con_Printf ("r_editlights_save: saved %d lights to %s\n", written, path);
	free (buf);
}

int R_RTLights_BrushCasts (const char *name)
{
	return rtl_model != NULL && rtl_model == cl.worldmodel && RTL_BrushCasts (&rtl_world, name);
}

int R_RTLights_Shading (void)
{
	return r_rtworld.integer != 0 && !r_fullbright.integer &&
	       rtl_model != NULL && rtl_model == cl.worldmodel;
}

float R_RTLights_LightmapScale (void)
{
	float	v = r_rtworld_lightmaps.value;

	return v < 0.0f ? 0.0f : (v > 1.0f ? 1.0f : v);
}

int R_RTLights_Sun (float tosun[3], float color[3], float *anglescale)
{
	float	m[3], c[3] = {1.0f, 1.0f, 1.0f}, light, dir[3], s;
	int	i, n;

	if (!R_RTLights_Shading ())
		return 0;
	if (r_rtsun.string[0])
	{
		n = sscanf (r_rtsun.string, "%f %f %f %f %f %f", &m[0], &m[1], &light, &c[0], &c[1], &c[2]);
		/* IS_NAN also catches infinity under -ffast-math. Keep invalid
		 * angles out of the shadow cascade transforms. */
		if (n < 3 || IS_NAN (m[0]) || IS_NAN (m[1]) || IS_NAN (light))
			return 0;
		if (n < 6)
			c[0] = c[1] = c[2] = 1.0f;
		else if (c[0] > 1.0f || c[1] > 1.0f || c[2] > 1.0f)
			for (i = 0; i < 3; i++)
				c[i] /= 255.0f;
		m[0] *= (float)(M_PI / 180.0);
		m[1] *= (float)(M_PI / 180.0);
		dir[0] = cosf (m[0]) * cosf (m[1]);
		dir[1] = sinf (m[0]) * cosf (m[1]);
		dir[2] = sinf (m[1]);
		*anglescale = rtl_world.sun_anglescale;
	}
	else
	{
		if (!(rtl_world.flags & RTW_SUN))
			return 0;
		light = rtl_world.sunlight;
		for (i = 0; i < 3; i++)
		{
			dir[i] = rtl_world.sun_dir[i];
			c[i] = rtl_world.sun_color[i];
		}
		*anglescale = rtl_world.sun_anglescale;
	}
	if (light <= 0.0f)
		return 0;
	/* What the compiler wrote, light * angle term * colour, scaled by
	 * rangescale like every light, then by style 0 as the engine scales
	 * every style-0 luxel. */
	s = light * RTL_RANGESCALE * (float)d_lightstylevalue[0] * (1.0f / 256.0f);
	for (i = 0; i < 3; i++)
	{
		tosun[i] = -dir[i];
		color[i] = s * c[i];
		if (IS_NAN (color[i]))
			return 0;
	}
	return 1;
}

void R_RTLights_MinLight (float out[3])
{
	/* The compiler raised each style-0 luxel to minlight, in its own units
	 * before rangescale; the engine then scales style 0 like any luxel. */
	float	m = 0.0f;
	int	c;

	if (rtl_world.flags & RTW_MINLIGHT)
		m = rtl_world.minlight * RTL_RANGESCALE * (float)d_lightstylevalue[0] * (1.0f / 256.0f);
	if (m > 255.0f * 2.0f)
		m = 255.0f * 2.0f;
	for (c = 0; c < 3; c++)
		out[c] = m * rtl_world.minlight_color[c];
}

typedef struct {
	int	light;
	double	score;
} rtlrank_t;

static qboolean RTL_Better (const rtlrank_t *a, const rtlrank_t *b)
{
	if (a->score != b->score)
		return a->score > b->score;
	return a->light < b->light;
}

/* Keep the weakest selected light at the root. Move the worse child
 * up until the replacement belongs in the hole. */
static void RTL_Sift (rtlrank_t *rank, int size, int hole, rtlrank_t replacement)
{
	int child;

	while ((child = 2 * hole + 1) < size)
	{
		if (child + 1 < size && RTL_Better (&rank[child], &rank[child+1]))
			child++;
		if (!RTL_Better (&replacement, &rank[child]))
			break;
		rank[hole] = rank[child];
		hole = child;
	}
	rank[hole] = replacement;
}

static qboolean RTL_LeafSetsOverlap (const byte *a, const byte *b, int bytes)
{
	/* Most rejected lights scan the entire row. Test 128 leaves per
	 * branch without requiring alignment or reading into the next row. */
	while (bytes >= 16)
	{
		uint64_t x[2], y[2];
		memcpy (x, a, sizeof (x));
		memcpy (y, b, sizeof (y));
		if ((x[0] & y[0]) | (x[1] & y[1]))
			return true;
		a += 16;
		b += 16;
		bytes -= 16;
	}
	while (bytes >= 4)
	{
		uint32_t x, y;
		/* Rows are byte-packed; neither start need be word aligned. */
		memcpy (&x, a, sizeof (x));
		memcpy (&y, b, sizeof (y));
		if (x & y)
			return true;
		a += 4;
		b += 4;
		bytes -= 4;
	}
	while (bytes-- > 0)
		if (*a++ & *b++)
			return true;
	return false;
}

int R_RTLights_Select (const rtlight_t **out, int max)
{
	static rtlrank_t	rank[RTL_MAX_LIGHTS];
	static byte	visible[RTL_MAX_LIGHTS];
	qboolean	use_pvs = false;
	int		i, j, n = 0;

	rtl_stat_off = rtl_stat_pvs = rtl_stat_frustum = rtl_stat_kept = rtl_stat_dropped = 0;
	rtl_stat_empty = rtl_stat_faded = 0;
	if (!R_RTLights_Shading () || max < 0 || (!max && !r_rtworld_stats.integer))
		return 0;
	if (!r_novis.integer && r_viewleaf && rtl_leafbits)
	{
		use_pvs = true;
		/* Both leaf sets are fixed until the next light load. Cache only
		 * their intersection, never the shared decompression buffer.
		 * Include switched-off lights so style changes need no rebuild. */
		if (rtl_pvsleaf != r_viewleaf)
		{
			const byte *pvs = Mod_LeafPVS (r_viewleaf, cl.worldmodel);
			for (i = 0; i < rtl_numlights; i++)
				visible[i] = RTL_LeafSetsOverlap (rtl_leafbits + i * rtl_leafbytes, pvs, rtl_leafbytes);
			rtl_pvsleaf = r_viewleaf;
		}
	}

	for (i = 0; i < rtl_numlights; i++)
	{
		rtlight_t	*l = &rtl_lights[i];
		double		dist;

		if (d_lightstylevalue[l->style] <= 0)
		{
			rtl_stat_off++;
			continue;
		}
		if (!RTL_HasOutput (l))
		{
			rtl_stat_empty++;
			continue;
		}
		if (use_pvs && !visible[i])
		{
			rtl_stat_pvs++;
			continue;
		}
		for (j = 0; j < 4; j++)
			if (DotProduct (l->origin, frustum[j].normal) - frustum[j].dist <= -l->radius)
				break;
		if (j < 4)
		{
			rtl_stat_frustum++;
			continue;
		}
		dist = RTL_ViewDistance (l->origin, r_origin);
		l->viewfade = RTL_DistanceFade (l, dist);
		if (l->viewfade <= 0.0f)
		{
			rtl_stat_faded++;
			continue;
		}
		/* Dynamic lights filled the grid. Count only lights that survived
		 * culling, without building or sorting a list we cannot use. */
		if (!max)
		{
			rtl_stat_dropped++;
			continue;
		}
		rank[n].light = i;
		/* Don't let float rounding turn distinct coverage ratios into index ties. */
		rank[n].score = (double)l->radius * l->viewfade / (dist > 1.0f ? dist : 1.0f);
		n++;
	}

	if (n > max)
	{
		/* Only overflow frames use score order. Heapify the available
		 * slots, reject weaker candidates in one comparison, then drain
		 * worst to best so the GPU sees the same strongest-first order. */
		for (i = max / 2 - 1; i >= 0; i--)
			RTL_Sift (rank, max, i, rank[i]);
		for (i = max; i < n; i++)
			if (RTL_Better (&rank[i], &rank[0]))
				RTL_Sift (rank, max, 0, rank[i]);
		for (i = max - 1; i > 0; i--)
		{
			rtlrank_t worst = rank[0];
			RTL_Sift (rank, i, 0, rank[i]);
			rank[i] = worst;
		}
		rtl_stat_dropped = n - max;
		n = max;
	}
	for (i = 0; i < n; i++)
		out[i] = &rtl_lights[rank[i].light];
	rtl_stat_kept = n;

	if (r_rtworld_stats.integer)
		Con_Printf ("rtworld: %d lights, %d active, %d dropped past the cap; "
			    "culled %d style off, %d PVS, %d frustum, %d no output, %d faded\n",
			    rtl_numlights, rtl_stat_kept, rtl_stat_dropped,
			    rtl_stat_off, rtl_stat_pvs, rtl_stat_frustum, rtl_stat_empty, rtl_stat_faded);
	return n;
}

static void R_RTWorld_Changed (cvar_t *var)
{
	if (var->integer && !R_LightCluster_ShadesWorld ())
		Con_Printf ("r_rtworld: needs the clustered light path (desktop GL 4.3, "
			    "or -gpu, with r_lightclusters 1); the world stays baked\n");
}

static void R_RTLights_List_f (void)
{
	int	i;

	if (cls.state != ca_active || !rtl_model || rtl_model != cl.worldmodel)
	{
		Con_Printf ("rtlights: no map\n");
		return;
	}
	for (i = 0; i < rtl_numlights; i++)
	{
		const rtlight_t	*l = &rtl_lights[i];

		Con_Printf ("%4d %s %4d %-26s (%5.0f %5.0f %5.0f) light %4.0f style %3d "
			    "color %.2f %.2f %.2f",
			    i, !strcmp (l->classname, ".rtlights") ? "line" : "ent", l->entnum, l->classname,
			    l->origin[0], l->origin[1], l->origin[2],
			    l->light, l->style, l->color[0], l->color[1], l->color[2]);
		if (l->flags & RTL_SPOT)
			Con_Printf (" spot %.0f deg (%.2f %.2f %.2f)",
				    acos (l->spotcos) * (360.0 / M_PI),
				    l->spotdir[0], l->spotdir[1], l->spotdir[2]);
		if (l->formula != RTL_FORMULA_LINEAR || l->atten != 1.0f)
			Con_Printf (" delay %d wait %g", l->formula, l->atten);
		if (l->flags & RTL_DARK)
			Con_Printf (" dark");
		if (l->flags & RTL_NOSHADOW)
			Con_Printf (" noshadow");
		if (l->flags & RTL_LITTINT)
			Con_Printf (" lit-tint");
		if (l->fademin || l->fademax)
			Con_Printf (" fademin=%g fademax=%g", l->fademin, l->fademax);
		if (l->corona > 0.0f)
			Con_Printf (" corona %g coronasize %g", l->corona, l->coronasize);
		Con_Printf (" reach %.0f\n", l->radius);
	}
	Con_Printf ("rtlights: %d lights, %d in solid dropped, %d past the cap, "
		    "%d entities\n", rtl_numlights, rtl_insolid, rtl_world.overflow,
		    rtl_world.numentities);
	Con_Printf ("world: %s rules, minlight %g, sunlight %g dir (%.2f %.2f %.2f) "
		    "from %d sun lights%s\n",
		    (rtl_world.flags & RTW_MODERN) ? "tyrlite / ericw-tools" : "light.exe",
		    rtl_world.minlight, rtl_world.sunlight,
		    rtl_world.sun_dir[0], rtl_world.sun_dir[1], rtl_world.sun_dir[2],
		    rtl_world.numsuns,
		    (rtl_world.flags & RTW_EXTRAS) ?
		    ", plus baked lighting no entity describes (surface lights, bounce or a sun dome)" : "");
}

/* ------------------------------------------------------------------ */
/* r_rtlights_show                                                     */
/* ------------------------------------------------------------------ */

#define RTL_CIRCLE_SEGS		24
#define RTL_MARKER		8.0f
/* Worst case one light adds: a cross, a spot line, three circles, four
 * cone edges.  Flushing below this keeps a batch under GL_IMM_MAX_VERTS. */
#define RTL_LIGHT_VERTS		(6 + 2 + 3 * RTL_CIRCLE_SEGS * 2 + 4 * 2)

static void RTL_Line (const float a[3], const float b[3])
{
	GL_ImmVertex3f (a[0], a[1], a[2]);
	GL_ImmVertex3f (b[0], b[1], b[2]);
}

/* A circle of radius r around o in the plane spanned by unit u and v. */
static void RTL_Circle (const float o[3], const float u[3], const float v[3], float r)
{
	int	i, k;
	float	p0[3], p1[3];

	for (i = 0; i < RTL_CIRCLE_SEGS; i++)
	{
		float	a0 = (float)i * (2.0f * (float)M_PI / RTL_CIRCLE_SEGS);
		float	a1 = (float)(i + 1) * (2.0f * (float)M_PI / RTL_CIRCLE_SEGS);

		for (k = 0; k < 3; k++)
		{
			p0[k] = o[k] + r * (cosf (a0) * u[k] + sinf (a0) * v[k]);
			p1[k] = o[k] + r * (cosf (a1) * u[k] + sinf (a1) * v[k]);
		}
		RTL_Line (p0, p1);
	}
}

/* Two unit vectors perpendicular to unit d and to each other. */
static void RTL_Basis (const float d[3], float u[3], float v[3])
{
	float	axis[3] = {0, 0, 0}, len;

	axis[(fabsf (d[2]) < 0.9f) ? 2 : 0] = 1.0f;
	CrossProduct (d, axis, u);
	len = sqrtf (DotProduct (u, u));
	VectorScale (u, 1.0f / len, u);
	CrossProduct (d, u, v);
}

static void RTL_DrawLight (const rtlight_t *l, int mode)
{
	static const float	ax[3][3] = { {1, 0, 0}, {0, 1, 0}, {0, 0, 1} };
	float	a[3], b[3], s, r, g, bl;
	int	k;

	/* The lightstyle's value as the lightmap path reads it (8.8 fixed,
	 * 256 = full), so the marker follows the light's flicker and switch. */
	s = d_lightstylevalue[l->style] * (1.0f / 256.0f);
	if (s > 1.0f) s = 1.0f;
	s = 0.2f + 0.8f * s;
	if (l->flags & RTL_DARK)
	{
		r = 0.6f; g = 0.0f; bl = 0.8f;
	}
	else
	{
		r = l->color[0]; g = l->color[1]; bl = l->color[2];
	}
	GL_ImmColor4f (r * s, g * s, bl * s, 1.0f);

	for (k = 0; k < 3; k++)
	{
		int c;
		for (c = 0; c < 3; c++)
		{
			a[c] = l->origin[c] - ax[k][c] * RTL_MARKER;
			b[c] = l->origin[c] + ax[k][c] * RTL_MARKER;
		}
		RTL_Line (a, b);
	}
	if (l->flags & RTL_SPOT)
	{
		for (k = 0; k < 3; k++)
			b[k] = l->origin[k] + l->spotdir[k] * RTL_MARKER * 4.0f;
		RTL_Line (l->origin, b);
	}
	if (mode < 2)
		return;

	GL_ImmColor4f (r * s, g * s, bl * s, 0.35f);
	if (l->flags & RTL_SPOT)
	{
		/* Four edges of the cone, out to where the light runs out. */
		float	u[3], v[3], sn = sqrtf (q_max (0.0f, 1.0f - l->spotcos * l->spotcos));
		int	e;

		RTL_Basis (l->spotdir, u, v);
		for (e = 0; e < 4; e++)
		{
			float	cu = (e == 0) ? 1.0f : (e == 1) ? -1.0f : 0.0f;
			float	cv = (e == 2) ? 1.0f : (e == 3) ? -1.0f : 0.0f;

			for (k = 0; k < 3; k++)
				b[k] = l->origin[k] + l->radius *
				       (l->spotdir[k] * l->spotcos + (u[k] * cu + v[k] * cv) * sn);
			RTL_Line (l->origin, b);
		}
	}
	else
	{
		RTL_Circle (l->origin, ax[0], ax[1], l->radius);
		RTL_Circle (l->origin, ax[0], ax[2], l->radius);
		RTL_Circle (l->origin, ax[1], ax[2], l->radius);
	}
}

static void RTL_DrawEditorCursor (const float o[3], float r)
{
	static const float	ax[3][3] = { {1, 0, 0}, {0, 1, 0}, {0, 0, 1} };
	float			a[3], b[3];
	int			k, c;

	GL_ImmColor4f (0.2f, 1.0f, 0.4f, 1.0f);
	for (k = 0; k < 3; k++)
	{
		for (c = 0; c < 3; c++)
		{
			a[c] = o[c] - ax[k][c] * r;
			b[c] = o[c] + ax[k][c] * r;
		}
		RTL_Line (a, b);
	}
}

void R_RTLights_DrawDebug (void)
{
	int	i, mode = r_rtlights_show.integer;
	int	editing = r_editlights.integer != 0;

	if ((mode <= 0 && !editing) || cls.state != ca_active || !cl.worldmodel || rtl_model != cl.worldmodel)
		return;
	if (!editing && !R_RTLights_Count ())
		return;
	if (editing)
	{
		RTL_UpdateEditorCursor ();
		if (mode < 1)
			mode = 1;
	}

	R_SetDepthTest (mode < 3);
	R_SetBlend (true);
	R_SetBlendFunc (GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA);

	GL_ImmBegin ();
	for (i = 0; i < rtl_numlights; i++)
	{
		int	lmode = mode;

		if (GL_ImmCount () > GL_IMM_MAX_VERTS - RTL_LIGHT_VERTS - 16)
		{
			GL_ImmEnd (GL_LINES, &gl_shader_flat);
			GL_ImmBegin ();
		}
		if (editing && i == rtl_edit_selected)
		{
			/* Highlight selected light (cyan if locked, yellow if hovered)
			 * with full radius/cone wireframe so bounds are visible. */
			lmode = 2;
			RTL_DrawLight (&rtl_lights[i], lmode);
			GL_ImmColor4f (rtl_edit_locked ? 0.2f : 1.0f, 1.0f,
				       rtl_edit_locked ? 1.0f : 0.1f, 1.0f);
			{
				static const float ax[3][3] = { {1, 0, 0}, {0, 1, 0}, {0, 0, 1} };
				RTL_Circle (rtl_lights[i].origin, ax[0], ax[1], RTL_MARKER * 1.75f);
			}
		}
		else
			RTL_DrawLight (&rtl_lights[i], lmode);
	}
	if (editing && rtl_edit_cursor_valid)
	{
		if (GL_ImmCount () > GL_IMM_MAX_VERTS - 12)
		{
			GL_ImmEnd (GL_LINES, &gl_shader_flat);
			GL_ImmBegin ();
		}
		RTL_DrawEditorCursor (rtl_edit_cursor, RTL_MARKER * 1.25f);
	}
	GL_ImmEnd (GL_LINES, &gl_shader_flat);

	R_SetBlend (false);
	R_SetDepthTest (true);
}

void R_RTLights_Init (void)
{
	Cvar_RegisterVariable (&r_rtlights_show);
	Cvar_RegisterVariable (&r_rtworld);
	Cvar_RegisterVariable (&r_rtworld_lightmaps);
	Cvar_RegisterVariable (&r_rtworld_stats);
	Cvar_RegisterVariable (&r_rtsun);
	Cvar_RegisterVariable (&r_editlights);
	Cvar_RegisterVariable (&r_editlights_cursordistance);
	Cvar_RegisterVariable (&r_editlights_cursorpushback);
	Cvar_RegisterVariable (&r_editlights_cursorpushoff);
	Cvar_RegisterVariable (&r_editlights_cursorgrid);
	Cvar_SetCallback (&r_rtworld, R_RTWorld_Changed);
	Cmd_AddCommand ("r_rtlights_list", R_RTLights_List_f);
	Cmd_AddCommand ("r_editlights_reload", R_EditLights_Reload_f);
	Cmd_AddCommand ("r_editlights_help", R_EditLights_Help_f);
	Cmd_AddCommand ("r_editlights_clear", R_EditLights_Clear_f);
	Cmd_AddCommand ("r_editlights_importlightentitiesfrommap", R_EditLights_ImportBSP_f);
	Cmd_AddCommand ("r_editlights_spawn", R_EditLights_Spawn_f);
	Cmd_AddCommand ("r_editlights_remove", R_EditLights_Remove_f);
	Cmd_AddCommand ("r_editlights_move", R_EditLights_Move_f);
	Cmd_AddCommand ("r_editlights_edit", R_EditLights_Edit_f);
	Cmd_AddCommand ("r_editlights_editall", R_EditLights_EditAll_f);
	Cmd_AddCommand ("r_editlights_toggleshadow", R_EditLights_ToggleShadow_f);
	Cmd_AddCommand ("r_editlights_togglecorona", R_EditLights_ToggleCorona_f);
	Cmd_AddCommand ("r_editlights_copyinfo", R_EditLights_CopyInfo_f);
	Cmd_AddCommand ("r_editlights_pasteinfo", R_EditLights_PasteInfo_f);
	Cmd_AddCommand ("r_editlights_lock", R_EditLights_Lock_f);
	Cmd_AddCommand ("r_editlights_save", R_EditLights_Save_f);
}
