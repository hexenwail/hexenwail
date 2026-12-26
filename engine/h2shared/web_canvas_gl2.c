/*
 * web_canvas_gl2.c -- bind the generated WebGL2 shaders and report errors.
 * The presenter in platform_web/canvas.rs owns the GL objects and uploads.
 *
 * Copyright (C) 2026  Hexenwail contributors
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

#include "quakedef.h"
#include "web_canvas.h"
#include "shaders_gen.h"	/* WEBCANVAS_BLIT_VERT / _FRAG -- engine/shaders/glonly */

extern const char *WebCanvas_Build (const char *vertex, const char *fragment,
					char *log, int logsize);

void WebCanvas_Init (void)
{
	char log[1024] = "";
	const char *failure = WebCanvas_Build (WEBCANVAS_BLIT_VERT, WEBCANVAS_BLIT_FRAG,
						log, sizeof(log));
	if (failure)
		Sys_Error ("web canvas %s: %s", failure, log);
}
