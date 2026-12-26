/* SPDX-License-Identifier: GPL-3.0-or-later */
#ifndef PLATFORM_LOADER_H
#define PLATFORM_LOADER_H

/* Only desktop clients resolve functions. SDL owns the loaded libraries;
 * the renderer owns the typed slots and delivers fatal errors after return. */
#ifndef USE_GLES
typedef struct {
	const char *name, *error;
	void *slot;
} gl_entry_t;

const char *hw_gl_open (const char *name, char *local, size_t size);
#ifdef USE_SDL_GPU
const char *hw_gl_probe (SDL_GLContext context, char *why, size_t size);
#endif
const char *hw_gl_bootstrap (SDL_GLContext context);
const char *hw_gl_core (const char *version, const gl_entry_t *entries, size_t count);
bool hw_gl_active_texture (void);
bool hw_gl_shaders (SDL_FunctionPointer *debug);
bool hw_gl_framebuffers (void);
void hw_gl_cache (SDL_FunctionPointer out[3]);
SDL_FunctionPointer hw_gl_threads (void);
#endif

#endif
