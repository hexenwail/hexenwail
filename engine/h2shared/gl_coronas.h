/* gl_coronas.h -- r_coronas, flares on realtime and dynamic lights (#1304 L6)
 *
 * Copyright (C) 2026  Contributors of the uHexen2 project
 *
 * This program is free software; you can redistribute it and/or modify
 * it under the terms of the GNU General Public License as published by
 * the Free Software Foundation; either version 2 of the License, or (at
 * your option) any later version.
 */

#ifndef GL_CORONAS_H
#define GL_CORONAS_H

void	R_Coronas_Init (void);		/* cvars and r_coronas_info, from R_Init */
/* True while flares are on and occluded by depth, so GL_SoftDepth_Capture
 * copies the opaque depth for them, multisampled or not. */
qboolean R_Coronas_WantDepth (void);
/* True while flares are on: they stand in for gl_flashblend's bubbles, as
 * FTEQW's r_coronas overrides its flashblends. */
qboolean R_Coronas_Active (void);
/* The flares, onto the resolved scene after the glows (R_RenderView). */
void	R_DrawCoronas (void);

#endif	/* GL_CORONAS_H */
