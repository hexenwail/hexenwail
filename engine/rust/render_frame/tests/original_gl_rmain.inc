/* SPDX-License-Identifier: GPL-2.0-or-later
 * Frozen hexen2/gl_rmain.c frame drivers (before the Rust port).
 * Copyright (C) 1996-1997  Id Software, Inc.
 * Copyright (C) 1997-1998  Raven Software Corp.
 */
static void R_SetupFrame (void)
{

	if (cl.maxclients > 1)
		Cvar_SetQuick (&r_fullbright, "0");

	R_AnimateLight ();

	r_framecount++;

	VectorCopy (r_refdef.vieworg, r_origin);

	AngleVectors (r_refdef.viewangles, vpn, vright, vup);

	if (!r_waterpass)
	{
		r_oldviewleaf = r_viewleaf;
		r_viewleaf = Mod_PointInLeaf (r_origin, cl.worldmodel);

		V_SetContentsColor (r_viewleaf->contents);
		V_CalcBlend ();
	}

	R_SetupWorldFrame ();

	r_cache_thrash = false;

}

#define NEARCLIP	4

static void R_ProfileShadowTimestamp (qboolean end);
static double	rprof_cpu_shadow;

static void R_SetupGL (void)
{
	int	x, x2, y2, y, w, h;

	GL_SetAlphaThreshold(0.01f);

	x  =  r_refdef.vrect.x * glwidth/vid.width;
	x2 = (r_refdef.vrect.x + r_refdef.vrect.width) * glwidth/vid.width;
	y  = (vid.height - r_refdef.vrect.y) * glheight/vid.height;
	y2 = (vid.height - (r_refdef.vrect.y + r_refdef.vrect.height)) * glheight/vid.height;

	if (x > 0)
		x--;
	if (x2 < glwidth)
		x2++;
	if (y2 < 0)
		y2--;
	if (y < glheight)
		y++;

	w = x2 - x;
	h = y - y2;

	if (r_waterpass)
		R_WaterReflect_Viewport (glx + x, gly + y2, w, h);
	else
		R_SetViewport (glx + x, gly + y2, w, h);

	{
		GLdouble xmax = NEARCLIP * tan(r_refdef.fov_x * M_PI / 360.0);
		GLdouble ymax = NEARCLIP * tan(r_refdef.fov_y * M_PI / 360.0);

		GLdouble zfar = gl_farclip.value;
		if (zfar < 4096.0) zfar = 4096.0;
		else if (zfar > 262144.0) zfar = 262144.0;

		if (r_js_display.integer && waterscreendeform.value > 0 &&
		    (r_viewleaf->contents == CONTENTS_WATER || r_viewleaf->contents == CONTENTS_SLIME ||
		     r_viewleaf->contents == CONTENTS_LAVA))
			JS_DeformProjection (cl.time, waterscreendeform.value, r_refdef.fov_y,
					     NEARCLIP, &xmax, &ymax);
		GL_MatrixMode(GL_MAT_PROJECTION);
		GL_LoadIdentity();
		GL_Frustum(-xmax, xmax, -ymax, ymax, NEARCLIP, zfar);
	}

	if (mirror)
	{
		if (mirror_plane->normal[2])
			GL_Scalef(1, -1, 1);
		else
			GL_Scalef(-1, 1, 1);
		R_SetCullFace (GL_BACK);
	}
	else if (r_waterpass && !R_WaterReflect_RefractPass ())
	{

		GL_Scalef(1, -1, 1);
		R_SetCullFace (GL_BACK);
	}
	else
		R_SetCullFace (GL_FRONT);

	GL_MatrixMode(GL_MAT_MODELVIEW);
	GL_LoadIdentity();
	GL_Rotatef(-90, 1, 0, 0);
	GL_Rotatef(90, 0, 0, 1);
	GL_Rotatef(-r_refdef.viewangles[2], 1, 0, 0);
	GL_Rotatef(-r_refdef.viewangles[0], 0, 1, 0);
	GL_Rotatef(-r_refdef.viewangles[1], 0, 0, 1);
	GL_Translatef(-r_refdef.vieworg[0], -r_refdef.vieworg[1], -r_refdef.vieworg[2]);

	GL_GetModelview(r_world_matrix);

	if (gl_cull.integer)
		R_SetCull (true);
	else
		R_SetCull (false);

	R_SetBlend (false);
	R_SetDepthTest (true);

	R_LightCluster_Update ();
	R_LightCluster_BindForWorld ();
	R_LightCluster_BindForAlias ();

	if (r_waterpass)
		R_WaterReflect_Oblique ();

	if (!mirror && !r_waterpass)
	{
		double t0 = (r_speeds.integer >= 2) ? Sys_DoubleTime () : 0;
		R_Shadow_Prepare ();
		if (r_speeds.integer >= 2)
			rprof_cpu_shadow = Sys_DoubleTime () - t0;
		R_ProfileShadowTimestamp (false);
		R_Shadow_Draw ();
		R_ProfileShadowTimestamp (true);
	}

	R_LightStyles_FrameSetup ();
}

static void R_RenderScene (void)
{
	double t0;
#define RPROF_CPU_BEGIN()	(t0 = (r_speeds.integer >= 2) ? Sys_DoubleTime() : 0)
#define RPROF_CPU_END(slot)	do { if (r_speeds.integer >= 2) (slot) = Sys_DoubleTime() - t0; } while (0)

	R_SetupFrame ();

	R_SetFrustum ();

	R_SetupGL ();

	Fog_SetupFrame ();

	RPROF_CPU_BEGIN();
	R_MarkLeaves ();
	RPROF_CPU_END(rprof_cpu_marklv);

	Fog_EnableGFog ();

	RPROF_CPU_BEGIN();
	R_DrawWorld ();
	R_DrawDecals ();
	RPROF_CPU_END(rprof_cpu_drawworld);

	if (!r_waterpass)
		R_SSAO_CaptureWorld ();

	RPROF_CPU_BEGIN();
	Sky_DrawSky ();
	RPROF_CPU_END(rprof_cpu_sky);

	S_ExtraUpdate ();

	RPROF_CPU_BEGIN();
	R_DrawEntitiesOnList ();
	RPROF_CPU_END(rprof_cpu_ents);

	if (!r_waterpass)
		R_SSAO_Apply ();

	Fog_DisableGFog ();

	RPROF_CPU_BEGIN();
	R_RenderDlights ();
	RPROF_CPU_END(rprof_cpu_dlights);

#undef RPROF_CPU_BEGIN
#undef RPROF_CPU_END
}

static void R_Clear (void)
{
	const GLenum dfunc = gl_clipcontrol_able ? GL_GEQUAL : GL_LEQUAL;

	if (r_mirroralpha.value != 1.0)
	{
		if (gl_clear.integer)
			R_ClearBuffers (GL_COLOR_BUFFER_BIT | GL_DEPTH_BUFFER_BIT);
		else
			R_ClearBuffers (GL_DEPTH_BUFFER_BIT);

		if (gl_clipcontrol_able)
		{
			gldepthmin = 0.5f;
			gldepthmax = 1.0f;
		}
		else
		{
			gldepthmin = 0.0f;
			gldepthmax = 0.5f;
		}
		R_SetDepthFunc (dfunc);
	}
	else
	{
		if (gl_clear.integer)
			R_ClearBuffers (GL_COLOR_BUFFER_BIT | GL_DEPTH_BUFFER_BIT);
		else
			R_ClearBuffers (GL_DEPTH_BUFFER_BIT);
		gldepthmin = 0;
		gldepthmax = 1;
		R_SetDepthFunc (dfunc);
	}

	R_SetDepthRange (gldepthmin, gldepthmax);

	if (have_stencil)
	{
		R_SetClearStencil (0);
		R_ClearBuffers (GL_STENCIL_BUFFER_BIT);
	}
}

static void R_AddReflectedViewer (void)
{
	entity_t *ent = &cl_entities[cl.viewentity];

	if (!chase_active.integer && ent->model && !(ent->effects & EF_NODRAW) &&
	    cl_numvisedicts < MAX_VISEDICTS)
		cl_visedicts[cl_numvisedicts++] = ent;
}

static float	r_base_world_matrix[16];

static void R_Mirror (void)
{
	float		d;
	msurface_t	*s;
	vec3_t		vieworg, viewangles, origin, forward, right, up;
	mleaf_t		*viewleaf;
	cshift_t	contents;
	float		blend[4];

	if (!mirror)
		return;

	memcpy (r_base_world_matrix, r_world_matrix, sizeof(r_base_world_matrix));
	VectorCopy (r_refdef.vieworg, vieworg);
	VectorCopy (r_refdef.viewangles, viewangles);
	VectorCopy (r_origin, origin);
	VectorCopy (vpn, forward);
	VectorCopy (vright, right);
	VectorCopy (vup, up);
	viewleaf = r_viewleaf;
	contents = cl.cshifts[CSHIFT_CONTENTS];
	memcpy (blend, v_blend, sizeof(blend));

	d = DotProduct (r_refdef.vieworg, mirror_plane->normal) - mirror_plane->dist;
	VectorMA (r_refdef.vieworg, -2*d, mirror_plane->normal, r_refdef.vieworg);

	d = DotProduct (vpn, mirror_plane->normal);
	VectorMA (vpn, -2*d, mirror_plane->normal, vpn);

	r_refdef.viewangles[0] = -asin (vpn[2])/M_PI*180;
	r_refdef.viewangles[1] = atan2 (vpn[1], vpn[0])/M_PI*180;
	r_refdef.viewangles[2] = -r_refdef.viewangles[2];

	R_AddReflectedViewer ();

	if (gl_clipcontrol_able)
	{
		gldepthmin = 0.0f;
		gldepthmax = 0.5f;
	}
	else
	{
		gldepthmin = 0.5f;
		gldepthmax = 1.0f;
	}
	R_SetDepthRange (gldepthmin, gldepthmax);
	R_SetDepthFunc (gl_clipcontrol_able ? GL_GEQUAL : GL_LEQUAL);

	R_RenderScene ();

	GL_SoftDepth_Capture (false);

	R_SetDepthMask (false);

	R_DrawParticles ();

	R_DrawTransEntitiesOnList (true);

	R_DrawWaterSurfaces (WATER_PHASE_ALL);

	R_DrawTransEntitiesOnList (false);

	VectorCopy (vieworg, r_refdef.vieworg);
	VectorCopy (viewangles, r_refdef.viewangles);
	VectorCopy (origin, r_origin);
	VectorCopy (forward, vpn);
	VectorCopy (right, vright);
	VectorCopy (up, vup);
	r_viewleaf = viewleaf;
	Fog_SetupFrame ();
	cl.cshifts[CSHIFT_CONTENTS] = contents;
	memcpy (v_blend, blend, sizeof(blend));

	if (gl_clipcontrol_able)
	{
		gldepthmin = 0.5f;
		gldepthmax = 1.0f;
	}
	else
	{
		gldepthmin = 0.0f;
		gldepthmax = 0.5f;
	}
	R_SetDepthRange (gldepthmin, gldepthmax);
	R_SetDepthFunc (gl_clipcontrol_able ? GL_GEQUAL : GL_LEQUAL);

	R_SetBlend (true);
	GL_MatrixMode(GL_MAT_PROJECTION);
	if (mirror_plane->normal[2])
		GL_Scalef (1,-1,1);
	else
		GL_Scalef (-1,1,1);
	R_SetCullFace (GL_FRONT);
	GL_MatrixMode(GL_MAT_MODELVIEW);

	GL_LoadMatrixf (r_base_world_matrix);

	memcpy (r_world_matrix, r_base_world_matrix, sizeof(r_world_matrix));
	R_SetFrustum ();
	R_SetupWorldFrame ();
	R_LightCluster_Update ();
	R_LightCluster_BindForWorld ();
	R_LightCluster_BindForAlias ();

	R_SetBlendFunc (GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA);
	GL_ImmColor4f (1.0f, 1.0f, 1.0f, r_mirroralpha.value);

	GL_SetForceOpaqueAlpha (0.0f);
	s = cl.worldmodel->textures[mirrortexturenum]->texturechain;
	for ( ; s ; s = s->texturechain)
		R_RenderBrushPoly (&r_worldentity, s, true);
	cl.worldmodel->textures[mirrortexturenum]->texturechain = NULL;
	GL_ImmColor4f (1.0f, 1.0f, 1.0f, 1.0f);
	R_SetBlend (false);
}

static void R_WaterReflect (void)
{
	static sortedent_t	trans[MAX_VISEDICTS], transwater[MAX_VISEDICTS];
	int		ntrans, ntranswater, numvisedicts, entities;
	float		height, scale, proj[16], world[16], blend[4];
	vec3_t		vieworg, viewangles, origin, forward, right, up;
	GLint		viewport[4];
	cshift_t	contents;

	R_WaterReflect_BeginFrame ();
	if (mirror || !R_WaterReflect_Choose (r_origin, &height, &scale, &entities))
		return;

	R_GetViewport (viewport);
	R_WaterReflect_Stash ();
	if (!R_WaterReflect_Begin ())
	{
		R_WaterReflect_Unstash ();
		return;
	}

	VectorCopy (r_refdef.vieworg, vieworg);
	VectorCopy (r_refdef.viewangles, viewangles);
	VectorCopy (r_origin, origin);
	VectorCopy (vpn, forward);
	VectorCopy (vright, right);
	VectorCopy (vup, up);
	contents = cl.cshifts[CSHIFT_CONTENTS];
	memcpy (blend, v_blend, sizeof(blend));
	GL_GetProjection (proj);
	memcpy (world, r_world_matrix, sizeof(world));
	numvisedicts = cl_numvisedicts;
	ntrans = cl_numtransvisedicts;
	ntranswater = cl_numtranswateredicts;
	memcpy (trans, cl_transvisedicts, ntrans * sizeof(trans[0]));
	memcpy (transwater, cl_transwateredicts, ntranswater * sizeof(transwater[0]));

	WaterReflect_MirrorView (vieworg, viewangles, height, r_refdef.vieworg, r_refdef.viewangles);
	r_waterpass_entities = entities;
	if (entities)
		R_AddReflectedViewer ();

	r_framecount--;
	R_RenderScene ();
	R_SetDepthMask (false);
	R_DrawTransEntitiesOnList (true);
	R_DrawWaterSurfaces (WATER_PHASE_ALL);
	R_DrawTransEntitiesOnList (false);

	if (R_WaterReflect_WantRefraction ())
	{
		VectorCopy (vieworg, r_refdef.vieworg);
		VectorCopy (viewangles, r_refdef.viewangles);
		cl_numvisedicts = numvisedicts;
		r_waterpass_entities = true;
		R_WaterReflect_BeginRefraction ();
		r_framecount--;
		R_RenderScene ();
		R_SetDepthMask (false);
		R_DrawTransEntitiesOnList (true);
		R_DrawWaterSurfaces (WATER_PHASE_ALL);
		R_DrawTransEntitiesOnList (false);
	}

	R_WaterReflect_End ();

	VectorCopy (vieworg, r_refdef.vieworg);
	VectorCopy (viewangles, r_refdef.viewangles);
	VectorCopy (origin, r_origin);
	VectorCopy (forward, vpn);
	VectorCopy (right, vright);
	VectorCopy (up, vup);
	cl.cshifts[CSHIFT_CONTENTS] = contents;
	memcpy (v_blend, blend, sizeof(blend));
	cl_numvisedicts = numvisedicts;
	cl_numtransvisedicts = ntrans;
	cl_numtranswateredicts = ntranswater;
	memcpy (cl_transvisedicts, trans, ntrans * sizeof(trans[0]));
	memcpy (cl_transwateredicts, transwater, ntranswater * sizeof(transwater[0]));

	R_SetViewport (viewport[0], viewport[1], viewport[2], viewport[3]);
	GL_MatrixMode (GL_MAT_PROJECTION);
	GL_LoadMatrixf (proj);
	GL_MatrixMode (GL_MAT_MODELVIEW);
	GL_LoadMatrixf (world);
	memcpy (r_world_matrix, world, sizeof(r_world_matrix));
	R_SetCullFace (GL_FRONT);
	R_SetDepthMask (true);

	R_SetFrustum ();
	R_SetupWorldFrame ();
	R_LightCluster_Update ();
	R_LightCluster_BindForWorld ();
	R_LightCluster_BindForAlias ();
	Fog_SetupFrame ();

	R_WaterReflect_Unstash ();
}

void R_RenderView (void)
{
	if (r_norefresh.integer)
		return;
	GL_WarmupShaders (true);
	CL_VisEdictsForRender ();
	alias_light_count = -1;

	if (r_wateralpha.value < 0.1f) r_wateralpha.value = 0.1f;
	if (r_wateralpha.value > 1.0f) r_wateralpha.value = 1.0f;
	Mod_WaterAlphaFrame ();

	if (!r_worldentity.model || !cl.worldmodel)
		Sys_Error ("%s: NULL worldmodel", __thisfunc__);

	if (r_speeds.integer)
	{
		if (r_wholeframe.integer)
			r_time1 = r_lasttime1;
		else
			r_time1 = Sys_DoubleTime ();

		rprof_wpoly = c_brush_polys;
		rprof_epoly = c_alias_polys;
		rprof_texbinds = c_texbinds;
	}

	c_brush_polys = 0;
	c_alias_polys = 0;
	c_texbinds = 0;

	if (r_speeds.integer >= 2)
	{
		R_ProfileInit();

		R_ProfileReport();
		R_ProfileBeginFrame();
	}

	if (gl_finish.value)
	{
#ifdef USE_SDL_GPU
		if (R_GPU())
			RG_Finish ();
		else
#endif
			glFinish_fp ();
	}

	mirror = false;

	R_Clear ();

	if (r_speeds.integer >= 2) R_ProfileTimestamp(RPROF_WORLD);
	{
		double cpu_start = (r_speeds.integer >= 2) ? Sys_DoubleTime() : 0;
		R_RenderScene ();
		if (r_speeds.integer >= 2) rprof_cpu_world = Sys_DoubleTime() - cpu_start;
	}
	R_WaterReflect ();
	if (r_speeds.integer >= 2) R_ProfileTimestamp(RPROF_PARTICLES);

	R_DrawWaterSurfaces (WATER_PHASE_OPAQUE);

	GL_SoftDepth_Capture (R_Coronas_WantDepth ());

	R_SetDepthMask (false);

	if (r_speeds.integer >= 2) R_ProfileTimestamp(RPROF_WATER);

	OIT_BeginTranslucency();

	do
	{
		R_DrawParticles ();

		R_DrawTransEntitiesOnList (r_viewleaf->contents == CONTENTS_EMPTY);

		R_DrawWaterSurfaces (WATER_PHASE_TRANSLUCENT);
		if (r_speeds.integer >= 2) R_ProfileTimestamp(RPROF_TRANS);

		R_DrawTransEntitiesOnList (r_viewleaf->contents != CONTENTS_EMPTY);
	} while (OIT_NextPass ());

	OIT_EndTranslucency(GL_GetSceneFBO());

	R_DrawAllGlows();
	R_DrawCoronas ();

	if (r_speeds.integer >= 2) R_ProfileTimestamp(RPROF_VM);

	R_DrawViewModel();
	if (r_speeds.integer >= 2) R_ProfileTimestamp(RPROF_MIRROR);

	R_ShowBoundingBoxes ();

	R_RTLights_DrawDebug ();

	R_ShowSkeletons ();

	R_ShowTris ();

	R_ShowPointFile ();

	R_Mirror ();
	if (r_speeds.integer >= 2) { R_ProfileTimestamp(RPROF_COUNT); R_ProfileEndFrame(); }

	R_Shadow_DrawDebug ();

	R_PolyBlend ();

	if (r_speeds.integer == 1)
		R_PrintTimes ();
}
