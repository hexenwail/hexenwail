/* SPDX-License-Identifier: GPL-2.0-or-later
 * Copyright (C) 1996-1997  Id Software, Inc.
 * Copyright (C) 1997-1998  Raven Software Corp.
 * Copyright (C) 2026 Hexenwail contributors.
 */

#ifndef H2_RENDER_FRAME_H
#define H2_RENDER_FRAME_H

/* Operation codes are private to the synchronous C dispatch loops and
 * rust/src/render_frame.rs. No pointer is retained between operations. */
typedef enum {
	RF_START, RF_WARMUP, RF_RELINK, RF_WATER_ALPHA, RF_NULL_WORLD, RF_TIME_LAST, RF_TIME_NOW,
	RF_SAVE_COUNTERS, RF_RESET_COUNTERS, RF_PROFILE_BEGIN, RF_FINISH, RF_CLEAR_COLOR, RF_CLEAR,
	RF_CLEAR_STENCIL, RF_PROFILE_WORLD, RF_SCENE, RF_PROFILE_WORLD_END, RF_WATER_FRAME,
	RF_CHOOSE_WATER, RF_STASH, RF_BEGIN_WATER, RF_REFLECT_WATER, RF_ADD_WATER_VIEWER,
	RF_REFLECT_SCENE, RF_WATER_NO_DEPTH, RF_WATER_TRANS, RF_WATER_ALL, RF_WATER_TRANS_END,
	RF_WANT_REFRACT, RF_REFRACT, RF_REFRACT_SCENE, RF_END_WATER, RF_RESTORE_WATER,
	RF_RESTORE_FRUSTUM, RF_RESTORE_WORLD, RF_RESTORE_GRID, RF_RESTORE_FOG, RF_UNSTASH,
	RF_PROFILE_PARTICLES, RF_OPAQUE, RF_CAPTURE, RF_NO_DEPTH, RF_PROFILE_WATER, RF_BEGIN_OIT,
	RF_PARTICLES, RF_TRANS_FIRST, RF_WATER_TRANSLUCENT, RF_PROFILE_TRANS, RF_TRANS_LAST,
	RF_NEXT_PASS, RF_END_OIT, RF_GLOWS, RF_CORONAS, RF_PROFILE_VM, RF_VIEW_MODEL,
	RF_PROFILE_MIRROR, RF_BOXES, RF_LIGHTS, RF_SKELETONS, RF_TRIS, RF_POINTS, RF_REFLECT_MIRROR,
	RF_ADD_MIRROR_VIEWER, RF_MIRROR_DEPTH, RF_MIRROR_SCENE, RF_MIRROR_CAPTURE,
	RF_MIRROR_NO_DEPTH, RF_MIRROR_PARTICLES, RF_MIRROR_FIRST, RF_MIRROR_ALL, RF_MIRROR_LAST,
	RF_RESTORE_MIRROR, RF_MIRROR_FOG, RF_RESTORE_TINT, RF_VIEW_DEPTH, RF_RESTORE_MATRICES,
	RF_MIRROR_FRUSTUM, RF_MIRROR_WORLD, RF_MIRROR_GRID, RF_MIRROR_TEXTURE, RF_PROFILE_END,
	RF_SHADOW_DEBUG, RF_BLEND, RF_TIMES, RF_DONE,
} rf_op_t;

typedef struct {
	int no_refresh, world, speeds, whole_frame, finish, stencil, reversed, clear_color;
	int mirror, result, entities, refracting, empty, trans_water;
	float alpha, mirror_alpha, depth_min, depth_max;
} rf_view_t;

rf_op_t R_GLFrameNext (rf_op_t previous, rf_view_t *view);

typedef struct {
	int x, y, width, height;
	float far_clip, deform;
} rf_projection_t;

void R_FrameProjection (rf_projection_t *projection, int width, int height,
			int target_w, int target_h, int js_display, int submerged);
enum { RF_NORMAL, RF_FLIP_X, RF_FLIP_Y };
int R_ProjectionFlip (int mirror, int horizontal, int water, int refract);
void R_ReflectViewer (int chase, int model, int nodraw, void *viewer,
		      void *visible, int *count, int capacity);

typedef enum {
	RFSC_START, RFSC_CLAMP, RFSC_ANIMATE, RFSC_CAMERA, RFSC_LEAF, RFSC_TINT, RFSC_BLEND,
	RFSC_WORLD_FRAME, RFSC_FRUSTUM, RFSC_SETUP_GL, RFSC_GRID, RFSC_OBLIQUE, RFSC_SHADOW_PREPARE,
	RFSC_SHADOW_DRAW, RFSC_STYLES, RFSC_FOG, RFSC_MARK_LEAVES, RFSC_ENABLE_FOG, RFSC_WORLD,
	RFSC_DECALS, RFSC_CAPTURE, RFSC_SKY, RFSC_SOUND, RFSC_ENTITIES, RFSC_SSAO, RFSC_DISABLE_FOG,
	RFSC_DLIGHTS, RFSC_DONE,
} rfsc_op_t;

rfsc_op_t R_GLSceneNext (rfsc_op_t previous, int clients, int reflected, int water);

typedef enum {
	RFSF_START, RFSF_HUNK_ERROR, RFSF_GLOBALS_ERROR, RFSF_RELINK, RFSF_TIME_LAST, RFSF_TIME_NOW,
	RFSF_SETUP, RFSF_PICK, RFSF_MARK, RFSF_LOW_PRECISION, RFSF_NULL_WORLD, RFSF_SOUND_BEFORE,
	RFSF_OPAQUE, RFSF_SOUND_AFTER, RFSF_TIME_ENTITIES, RFSF_ENTITIES, RFSF_TRANSLUCENT,
	RFSF_TIME_VIEW_MODEL, RFSF_VIEW_MODEL, RFSF_TIME_PARTICLES, RFSF_PARTICLES,
	RFSF_END_PARTICLES, RFSF_WARP, RFSF_COLOR, RFSF_GRAPH, RFSF_ALIAS_STATS, RFSF_TIMES,
	RFSF_DSPEEDS, RFSF_SURF_OUT, RFSF_EDGE_OUT, RFSF_HIGH_PRECISION, RFSF_DONE,
} rfsf_op_t;

typedef struct {
	int hunk, globals, world, speeds, dspeeds, graph, whole_frame, pick;
	int translucent, allow, warp, stats, report_surfaces, surfaces, report_edges, edges;
} rf_soft_t;

rfsf_op_t R_SoftFrameNext (rfsf_op_t previous, const rf_soft_t *frame);

typedef enum {
	RFSS_START, RFSS_CHEATS, RFSS_SURFACES, RFSS_EDGES, RFSS_AMBIENT, RFSS_REMOTE, RFSS_CHECK,
	RFSS_ANIMATE, RFSS_CAMERA, RFSS_LEAF, RFSS_WARP, RFSS_RESIZE, RFSS_RESTORE_VIEW,
	RFSS_TRANSFORM, RFSS_SAVE_BASE, RFSS_SKY, RFSS_INDEXES, RFSS_RESET, RFSS_SETUP, RFSS_DONE,
} rfss_op_t;

typedef struct {
	int clients, surfaces, edges, ambient, local, water_warp, underwater, warp, changed;
	int width, height, max_width, max_height, lines;
	float aspect;
} rf_setup_t;

rfss_op_t R_SoftSetupNext (rfss_op_t previous, rf_setup_t *setup);

typedef enum {
	SCRF_START, SCRF_MINIMIZED, SCRF_RESET, SCRF_DUE, SCRF_END_BATCH, SCRF_READY, SCRF_LIVE,
	SCRF_BEGIN_TIME, SCRF_BEGIN, SCRF_BEGIN_POST, SCRF_ZOOM, SCRF_REFDEF, SCRF_BACK_BUFFER,
	SCRF_CHECK_CENTER, SCRF_PAGES, SCRF_CLEAR_ALL, SCRF_CLEAR_TOP, SCRF_SETUP_CONSOLE,
	SCRF_UNMAP, SCRF_RESET_PICK, SCRF_QUAKE, SCRF_LOCK, SCRF_VIEW, SCRF_UNLOCK, SCRF_END3D,
	SCRF_HI_Z, SCRF_SET2D, SCRF_TILE_CLEAR, SCRF_MAP_OVERLAY, SCRF_OVERLAY, SCRF_DIALOG_BAR,
	SCRF_DIALOG_CANVAS, SCRF_DIALOG_FADE, SCRF_NOTIFY, SCRF_INTERMISSION, SCRF_BACKDROP,
	SCRF_FADE, SCRF_LOADING, SCRF_BLOOD, SCRF_CROSSHAIR, SCRF_RAM, SCRF_NET, SCRF_TURTLE,
	SCRF_PAUSE, SCRF_POINT_LABEL, SCRF_CENTER, SCRF_HUD, SCRF_STATUS, SCRF_DEMO, SCRF_CANVAS,
	SCRF_SOFT_CENTER, SCRF_INFO, SCRF_READOUTS, SCRF_FIELDS, SCRF_STATS, SCRF_DEFAULT,
	SCRF_PLAQUE, SCRF_CONSOLE, SCRF_MENU, SCRF_OBJECTIVES, SCRF_UNMAP_OVERLAY, SCRF_PALETTE,
	SCRF_END_POST, SCRF_SCREENSHOT, SCRF_PRESENT_TIME, SCRF_PRESENT, SCRF_STARTUP, SCRF_WARMUP,
	SCRF_FRAME_DONE, SCRF_RESTORE, SCRF_LIVE_MAP, SCRF_LIVE_LOADING, SCRF_LIVE_UNMAP,
	SCRF_LIVE_UPDATE, SCRF_UPDATE_ALL, SCRF_UPDATE_TOP, SCRF_UPDATE_VIEW, SCRF_DONE,
} scrf_op_t;

typedef struct {
	int gl, gles, fullscreen, blocked, skip, result, active, dedicated, initialized, console;
	int live, startup, recalc, need_full, plaque, full, top, pages;
	int intermission, dialog, loading, world, signed_on, crosshair, demo;
	int fps, clock, speed, fields, shot, copy_all, copy_top;
} rf_screen_t;

scrf_op_t SCR_FrameNext (scrf_op_t previous, rf_screen_t *screen);
int SCR_FrameTimeout (int disabled, int in_tick, double realtime, double disabled_time);
int SCR_FrameDue (int active, double now, double start, double next, double *draw_start);
void SCR_FrameCompleted (double now, double draw_start, double *drawn, double *cost,
			 int *frames, double *next);

#endif
