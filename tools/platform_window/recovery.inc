/* SPDX-License-Identifier: GPL-2.0-or-later
 * Frozen gl_vidsdl.c, see oracle.inc for full notices.
 * Copyright (C) 1996-1997 Id Software, Inc.
 * Copyright (C) 1997-1998 Raven Software Corp.
 * Copyright (C) 2004-2005 Steven Atkinson <stevenaaus@yahoo.com>
 * Copyright (C) 2005-2016 O.Sezer <sezero@users.sourceforge.net> */
static void VID_ChangeVideoMode (int newmode)
{
	int	temp;

	if (!window)
		return;

	temp = scr_disabled_for_loading;
	scr_disabled_for_loading = true;

	// restore gamma, reset gamma function pointers
	VID_ShutdownGamma();
	CDAudio_Pause ();
	BGM_Pause ();
	S_ClearBuffer ();

	// Shut down GPU resources before destroying GL context
	GL_PostProcess_Shutdown();
	R_FreeWorldVBO();
	R_FreeSkyStencilVBO();
	R_FreeWorldCull();
	R_HiZ_Shutdown ();
	GL_ImmInvalidateState();
	GL_VBO_Shutdown();
	R_GPU_Particles_Shutdown();
	R_LightCluster_Shutdown();	/* before the shader manager: GL reuses program names */
	R_SSAO_Shutdown ();	/* GitHub #188; GL reuses program names */
	R_WaterReflect_Shutdown ();	/* GitHub #30 */
	R_Shadow_Shutdown ();	/* GitHub #97; likewise */
	GL_Shaders_Shutdown();
	R_Uniforms_Shutdown();
	R_TexBind_Shutdown();
#ifndef USE_GLES
	GL_DeleteFrameResources ();
#endif

	/* Caches that outlive the context and own GL names of their own.  Order
	 * matters: the skybox cache holds gltexture_t * into TexMgr's pool, and
	 * TexMgr_ContextLost empties that pool.  Neither deletes a name -- the
	 * context is about to take them all, and the new one reissues the same
	 * low numbers (issue #205). */
	Sky_ContextLost();
	TexMgr_ContextLost();
	GL_AliasGPUMeshes_ContextLost();
	R_ProfileContextLost();

	// Unload all textures and reset texture counts
	D_ClearOpenGLTextures(0);
	memset (lightmap_textures, 0, sizeof(lightmap_textures));

	// reset all opengl function pointers
	GL_ResetFunctions();

	// Avoid re-registering commands and re-allocating memory
	draw_reinit = true;

	// temporarily disable input devices
	IN_DeactivateMouse();
	IN_ShowMouse ();

	// Kill device and rendering contexts
	SDL_GL_DestroyContext(glcontext);
	SDL_DestroyWindow(window);
	SDL_QuitSubSystem(SDL_INIT_VIDEO);	// also unloads the opengl driver

	// re-init sdl_video, set the mode and re-init opengl
	Con_ResetReport (CON_REPORT_GL);
	if (!SDL_InitSubSystem(SDL_INIT_VIDEO))
		Sys_Error ("Couldn't init video: %s", SDL_GetError());
#ifdef GL_DLSYM
	if (!GL_OpenLibrary(gl_library))
		Sys_Error ("Unable to load GL library %s", (gl_library != NULL) ? gl_library : SDL_GetError());
#endif
	VID_SetMode (newmode);

	// Reload graphics wad file (Draw_PicFromWad writes glpic_t data (sizes,
	// texnums) right on top of the original pic data, so the pic data will
	// be dirty after gl textures are loaded the first time; we need to load
	// a clean version)
	W_LoadWadFile ("gfx.wad");

	// Initialize extensions and default OpenGL parameters
	GL_Init();
	VID_InitGamma();

	/* Re-upload the notexture/nulltexture placeholders and re-point
	 * r_notexture_mip at the new name (issue #205). */
	TexMgr_Init();

	// Reload pre-map pics, fonts, console, etc
	Draw_Init();
	SCR_Init();
	// R_Init() stuff:
	R_InitParticleTexture();
	R_InitExtraTextures ();
	Sbar_Init();
	/* The static set is complete here; the map's textures and the font
	 * overrides come after it (#785). */
	Draw_CheckStaticSet ("VID_ChangeVideoMode");
	vid.recalc_refdef = 1;

	IN_ReInit ();
	ClearAllStates ();
	CDAudio_Resume ();
	BGM_Resume ();

	// Reload model textures and player skins
	Mod_ReloadTextures();
	/* Reload the active skybox off disk: its pixels lived only in the dead
	 * context, so unlike the model textures there is nothing in memory to
	 * re-upload.  After Mod_ReloadTextures, which re-runs R_InitSky and so
	 * re-makes the scrolling sky this may replace. */
	Sky_ContextRestored();
	// rebuild the lightmaps
	GL_BuildLightmaps();
	/* If a level is loaded, rebuild world VBO and GPU cull state — the
	 * old GL handles died with the context. Without this, cull dispatch
	 * fires every frame against stale buffers/programs. */
	if (cl.worldmodel)
	{
		R_BuildWorldVBO ();
		R_BuildSkyStencilVBO ();
#ifndef USE_GLES
		R_BuildWorldCull ();
#endif
	}
	/* The font/conback overrides go last, after every static and the map's
	 * own textures, so none of them lands inside the static set (see
	 * Draw_ApplyExternalFonts).  #785 */
	Draw_ApplyExternalFonts ();
	/* The TextEff images likewise, and for the same reason.  #808 */
	R_TextEff_Apply ();
	// finished reloading all images
	draw_reinit = false;
	scr_disabled_for_loading = temp;
	// apply our gamma
	VID_ShiftPalette(NULL);
}
void	VID_Shutdown (void)
{
	GL_PostProcess_Shutdown();
	VID_ShutdownGamma();

	/* Save window position for next session */
	if (window && modestate == MS_WINDOWED)
	{
		int wx, wy;
		SDL_GetWindowPosition(window, &wx, &wy);
		Cvar_SetValueQuick(&vid_window_x, wx);
		Cvar_SetValueQuick(&vid_window_y, wy);
	}

	if (glcontext)
		SDL_GL_DestroyContext(glcontext);
#ifdef USE_SDL_GPU
	RG_Shutdown ();	/* releases the window before it is destroyed below */
#endif

	for (int i = 0; i < MCURSOR_COUNT; i++)
	{
		if (vid_cursors[i])
			SDL_DestroyCursor(vid_cursors[i]);
		vid_cursors[i] = NULL;
	}

	if (window)
		SDL_DestroyWindow(window);

	SDL_QuitSubSystem(SDL_INIT_VIDEO);
}
