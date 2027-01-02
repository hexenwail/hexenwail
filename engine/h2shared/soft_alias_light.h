/*
 * soft_alias_light.h -- software renderer alias model overbright policy
 * for gl_overbright_models parity (0 = Off, 1 = On, 2 = Full; GitHub #12).
 *
 * Pure C99 with no engine-header dependencies so both engine builds
 * (engine/hexen2/r_main.c) and standalone unit tests
 * (engine/tests/soft_overbright_models_test.c) share one implementation.
 *
 * Copyright (C) 1996-1997  Id Software, Inc.
 * Copyright (C) 1997-1998  Raven Software Corp.
 * Copyright (C) 2026  Hexenwail contributors
 *
 * This program is free software; you can redistribute it and/or modify
 * it under the terms of the GNU General Public License as published by
 * the Free Software Foundation; either version 2 of the License, or (at
 * your option) any later version.
 *
 * This program is distributed in the hope that it will be useful, but
 * WITHOUT ANY WARRANTY; without even the implied warranty of
 * MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
 * GNU General Public License for more details.
 *
 * You should have received a copy of the GNU General Public License along
 * with this program; if not, write to the Free Software Foundation, Inc.,
 * 51 Franklin Street, Fifth Floor, Boston, MA  02110-1301  USA
 */

#ifndef HX2_SOFT_ALIAS_LIGHT_H
#define HX2_SOFT_ALIAS_LIGHT_H

/*
 * Apply gl_overbright_models to software alias lighting (ambient, shade).
 *
 * Software 8bpp colormaps carry VID_GRADES=64 rows (row 0 = 2x overbright,
 * row 32 = 1x normal, row 63 = dark), and R_AliasSetupLighting converts
 * light[0] via (255 - light[0]) * VID_GRADES with vertex light clamped >= 0:
 *
 *   - mode <= 0 ("Off"): vanilla Hexen II cap -- clamp ambient to [0, 128]
 *     and shade to [0, 192 - ambient].
 *   - mode == 1 ("On", default): lift the 128/192 cap, clamping ambient and
 *     shade independently to [0, 255] so bright lightmaps and dynamic lights
 *     reach full colormap overbright (matching GL gl_overbright_models 1).
 *   - mode >= 2 ("Full"): double ambient and shade (* 2), clamped to
 *     [0, 255] so brightly lit models match overbright walls (matching GL
 *     gl_overbright_models 2) without signed overflow or colormap wrap.
 */
static inline void Soft_ApplyModelOverbright (int mode, int *ambient, int *shade)
{
	int	a, s;

	if (!ambient || !shade)
		return;

	a = *ambient;
	s = *shade;

	if (mode <= 0)
	{
		if (a > 128)
			a = 128;
		if (a < 0)
			a = 0;
		if (s < 0)
			s = 0;
		if (s > 192 - a)
			s = 192 - a;
	}
	else if (mode == 1)
	{
		if (a < 0)
			a = 0;
		else if (a > 255)
			a = 255;
		if (s < 0)
			s = 0;
		else if (s > 255)
			s = 255;
	}
	else
	{
		if (a <= 0)
			a = 0;
		else if (a >= 128)
			a = 255;
		else
			a *= 2;

		if (s <= 0)
			s = 0;
		else if (s >= 128)
			s = 255;
		else
			s *= 2;
	}

	*ambient = a;
	*shade = s;
}

#endif	/* HX2_SOFT_ALIAS_LIGHT_H */
