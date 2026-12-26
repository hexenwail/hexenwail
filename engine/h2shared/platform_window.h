/* SPDX-License-Identifier: GPL-2.0-or-later
 * Window policy ABI. SDL handles and all potentially aborting calls stay in C.
 * Matches engine/rust/src/platform_window.rs. */
#ifndef H2_PLATFORM_WINDOW_H
#define H2_PLATFORM_WINDOW_H

/* 128 distinct reported sizes plus one reusable user slot. */
typedef struct { int width, height; } vid_size_t;
typedef struct {
	vid_size_t modes[129], maximum, drawable, adopted;
	int count, num_standard, enumerated, user, fallback, current, scaled;
	int browser, offscreen, force;
} vid_window_t;

typedef struct {
	int fs, width, height, conwidth, samples, sync, library;
} vid_options_t;

typedef struct {
	vid_size_t requested;
	int mode, unavailable, track_width;
} vid_initial_t;

typedef struct {
	vid_size_t dimensions;
	int store_width;
} vid_console_t;

typedef struct {
	vid_size_t dimensions;
	float aspect;
} vid_canvas_t;

typedef struct {
	vid_size_t request;
	int mode, fullscreen, refresh, changed, warn;
} vid_update_t;

typedef struct {
	int gpu_available, gpu_only, gpu_requested, gpu_tried, named_library, initialized;
	int gles, borderless, fullscreen, x, y;
} vid_backend_t;

typedef struct {
	int opengl, borderless, resizable, center, probe, major, minor;
	vid_size_t minimum;
} vid_create_t;

typedef struct { int mode, fs, samples, aspect; } vid_selection_t;
typedef struct { vid_size_t size; int mode, fs; } vid_snapshot_t;
typedef struct { int fullscreen, desktop, config; } vid_mirror_t;

typedef enum {
	VID_FS_IGNORE, VID_FS_BROWSER, VID_FS_OFFSCREEN, VID_FS_LEAVE,
	VID_FS_DESKTOP, VID_FS_EXCLUSIVE
} vid_fullscreen_t;
typedef enum {
	VID_BACKEND_READY, VID_TRY_GL, VID_TRY_GPU, VID_NO_GL, VID_NO_GPU, VID_NEITHER
} vid_backend_result_t;
typedef enum {
	VID_LOCKED, VID_NO_CHANGE, VID_INVALID, VID_SYNC, VID_RECREATE, VID_IN_PLACE, VID_LEAVE_FIRST
} vid_restart_t;
typedef enum {
	VID_TOGGLE_NONE, VID_TOGGLE_PAGE, VID_TOGGLE_ADOPT, VID_TOGGLE_ENTER, VID_TOGGLE_EXIT
} vid_toggle_t;
typedef enum {
	VID_START, VID_RESTART, VID_EXIT, VID_SUSPEND, VID_FREE_GL, VID_SAVE_POSITION,
	VID_DROP_CONTEXT, VID_DROP_DEVICE, VID_DROP_CURSORS, VID_DROP_WINDOW, VID_STOP_VIDEO,
	VID_INIT_VIDEO, VID_OPEN_GL, VID_CONFIGURE, VID_CREATE, VID_INITIALIZE_RENDERER, VID_RESTORE_RENDERER,
	VID_RESTORE_WORLD, VID_RESUME, VID_DONE
} vid_stage_t;

typedef struct {
	int window, windowed, context, gpu, video, dynamic, world;
} vid_resources_t;

typedef struct { int mode, set_mode; vid_restart_t action; } vid_restart_plan_t;

typedef void (*vid_display_reader_t) (int, vid_size_t *, float *);
void hw_window_collect (vid_window_t *, int, vid_display_reader_t);
void hw_window_prepare (vid_window_t *, int, const char *, int);
const vid_size_t *hw_window_standard (const vid_window_t *);
vid_options_t hw_window_options (int);
int hw_window_desktop (const vid_window_t *, int, vid_size_t);
vid_initial_t hw_window_initial (vid_window_t *, const vid_options_t *, vid_size_t, int, int, int, int);
int hw_window_width (vid_window_t *, int, int, float);
vid_console_t hw_window_console (vid_window_t *, int, vid_size_t, int, int, float);
vid_size_t hw_window_step_width (vid_window_t *, int, int, int);
float hw_window_autoscale (const vid_window_t *, int);
vid_canvas_t hw_window_canvas (vid_size_t, float, float);
float hw_window_aspect (const vid_window_t *, float, vid_size_t);
int hw_window_changed (int, int, int, int);
vid_mirror_t hw_window_mirror (int, int, int, int);
int hw_window_reconcile (int, int);
int hw_window_mode_valid (const vid_window_t *, int);
vid_update_t hw_window_sync (const vid_window_t *, int, int, float);
vid_update_t hw_window_adopt (vid_window_t *, int, int, int, vid_size_t, vid_size_t, float);
vid_update_t hw_window_resize (vid_window_t *, int, int, int, int, int, vid_size_t, int);
int hw_window_vsync (int, int, int);
const char *hw_window_driver (const char *);
vid_fullscreen_t hw_window_fullscreen (const vid_window_t *, int, int);
int hw_window_best (vid_size_t, float, int, vid_display_reader_t);
vid_create_t hw_window_create (const vid_window_t *, const vid_backend_t *);
vid_backend_result_t hw_window_backend (vid_backend_t *, int, int);
vid_stage_t hw_window_stage (vid_stage_t, vid_stage_t, const vid_resources_t *);
vid_restart_plan_t hw_window_restart (vid_window_t *, int, int, vid_size_t, int, int, int);
vid_restart_t hw_window_test (const vid_window_t *, int, int, int, vid_snapshot_t *);
int hw_window_confirm (const vid_window_t *, int, const vid_snapshot_t *);
vid_toggle_t hw_window_toggle (const vid_window_t *, vid_selection_t *, int, int, int, int, int);
int hw_window_pending (const vid_window_t *, const vid_selection_t *, int, int);
void hw_window_filter (const vid_window_t *, vid_selection_t *, int, int);
const char *hw_window_aspect_name (int);
int hw_window_samples (int, int, int);
int hw_window_step_sync (int, int);
int hw_window_cursor (int, int, int, int);
int hw_window_mouse (int, int, int);
#endif
