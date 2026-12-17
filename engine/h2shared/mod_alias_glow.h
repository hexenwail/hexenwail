/*
 * mod_alias_glow.h -- name-based lighting defaults shared by the alias loaders.
 *
 * Copyright (C) 1996-1997  Id Software, Inc.
 * Copyright (C) 1997-1998  Raven Software Corp.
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
#ifndef MOD_ALIAS_GLOW_H
#define MOD_ALIAS_GLOW_H

/*
=================
nameInList -- Ironwail (johnfitz)

Match a model name against a comma-separated list of model names.
=================
*/
static qboolean nameInList (const char *list, const char *name)
{
	const char *s = list;
	char tmp[MAX_QPATH];
	int  i;

	while (*s)
	{
		/* Copy up to the next comma or end of string. */
		i = 0;
		while (*s && *s != ',')
		{
			if (i < MAX_QPATH - 1)
				tmp[i++] = *s;
			s++;
		}
		tmp[i] = '\0';
		/* Quake convention is case-insensitive paths.  uhexen2-43f8: a
		 * flame model whose loaded name differs in case from the cvar
		 * list entry would silently miss MOD_NOLERP and morph through
		 * its (often non-topology-sharing) poses. */
		if (!q_strcasecmp (name, tmp))
			return true;
		while (*s == ',')
			s++;
	}
	return false;
}

/* The software renderer has no glow sprites, but must still recognize the
 * GL-only families: a listed mana or missile model must not become a torch
 * just because the player changed renderers. */
static qboolean Mod_MatchOtherGlow (qmodel_t *mod)
{
	static const struct {
		const char *prefix;
		size_t len;
		int flag;
		float r, g, b;
	} glows[] = {
#define PREFIX(s) "models/" s, sizeof("models/" s) - 1
		{PREFIX("i_bmana"),  XF_GLOW,         0.25f, 0.25f, 1.0f},
		{PREFIX("i_gmana"),  XF_GLOW,         0.25f, 1.0f,  0.25f},
		{PREFIX("i_btmana"), XF_GLOW,         1.0f,  0.25f, 0.25f},
		{PREFIX("drgnball"), XF_MISSILE_GLOW, 1.0f,  0.75f, 0.25f},
		{PREFIX("eidoball"), XF_MISSILE_GLOW, 1.0f,  0.55f, 0.25f},
		{PREFIX("lavaball"), XF_MISSILE_GLOW, 1.0f,  0.75f, 0.25f},
		{PREFIX("glowball"), XF_MISSILE_GLOW, 1.0f,  0.75f, 0.25f},
		{PREFIX("fireball"), XF_MISSILE_GLOW, 1.0f,  0.25f, 0.25f},
		{PREFIX("famshot"),  XF_MISSILE_GLOW, 0.2f,  0.8f,  0.2f},
		{PREFIX("pestshot"), XF_MISSILE_GLOW, 0.2f,  0.2f,  0.2f},
		{PREFIX("mumshot"),  XF_MISSILE_GLOW, 1.0f,  0.75f, 0.25f},
		{PREFIX("scrbstp1"), XF_MISSILE_GLOW, 1.0f,  0.75f, 0.05f},
		{PREFIX("scrbpbody"), XF_MISSILE_GLOW, 1.0f, 0.75f, 0.05f},
		{PREFIX("iceshot2"), XF_MISSILE_GLOW, 0.25f, 0.25f, 1.0f},
		{PREFIX("iceshot"),  XF_MISSILE_GLOW, 0.25f, 0.25f, 1.0f},
		{PREFIX("flaming"),  XF_MISSILE_GLOW, 1.0f,  0.75f, 0.55f},
		{PREFIX("sucwp1p"),  XF_MISSILE_GLOW, 8.0f,  0.2f,  0.2f},
		{PREFIX("sucwp2p"),  XF_MISSILE_GLOW, 0.2f,  0.8f,  0.2f},
		{PREFIX("goop"),     XF_MISSILE_GLOW, 1.0f,  0.8f,  0.2f},
		{PREFIX("purfir1"),  XF_MISSILE_GLOW, 1.0f,  0.75f, 0.25f},
		{PREFIX("golemmis"), XF_MISSILE_GLOW, 1.0f,  0.25f, 0.25f},
		/* The original shard rule matches the whole name, including NUL. */
		{"models/shard", sizeof("models/shard"), XF_MISSILE_GLOW, 1.0f, 0.25f, 0.25f},
		{PREFIX("shardice"), XF_MISSILE_GLOW, 0.25f, 0.25f, 1.0f},
		{PREFIX("snakearr"), XF_MISSILE_GLOW, 1.0f,  0.25f, 0.25f},
		{PREFIX("spit"),     XF_MISSILE_GLOW, 0.25f, 1.0f,  0.25f},
		{PREFIX("spike"),    XF_MISSILE_GLOW, 1.0f,  1.0f,  1.0f}
#undef PREFIX
	};
	size_t i;

	for (i = 0; i < sizeof(glows) / sizeof(glows[0]); i++)
	{
		if (q_strncasecmp (mod->name, glows[i].prefix, glows[i].len))
			continue;
#ifdef GLQUAKE
		mod->ex_flags = glows[i].flag;
		mod->glow_settings[COLOR_R] = glows[i].r;
		mod->glow_settings[COLOR_G] = glows[i].g;
		mod->glow_settings[COLOR_B] = glows[i].b;
		mod->glow_settings[COLOR_A] = 0.5f;
		mod->glow_settings[LIGHT_STYLE] = glows[i].flag == XF_GLOW ? 11 : 6; /* pulse : missile */
#endif
		return true;
	}
	return false;
}

static void Mod_SetAliasModelExtraFlags (qmodel_t *mod)
{
	mod->ex_flags = 0;
	if (!q_strncasecmp (mod->name, "models/eflmtrch", 15))
		mod->ex_flags = XF_TORCH_GLOW_EGYPT;
	else if (q_strncasecmp (mod->name, "models/rflmtrch", 15) &&
		 q_strncasecmp (mod->name, "models/cflmtrch", 15) &&
		 q_strncasecmp (mod->name, "models/castrch", 14) &&
		 q_strncasecmp (mod->name, "models/rometrch", 15) &&
		 q_strncasecmp (mod->name, "models/egtorch", 14) &&
		 q_strncasecmp (mod->name, "models/flame", 12))
	{
#ifdef WEBSOFT
		if (!r_dlight_model_list.string[0])
			return;
#endif
		/* The modder's list only adds otherwise unrecognized models. */
		if (Mod_MatchOtherGlow (mod) || !nameInList (r_dlight_model_list.string, mod->name))
			return;
	}

	mod->ex_flags |= XF_TORCH_GLOW;
	mod->glow_settings[COLOR_R] = 0.8f;
	mod->glow_settings[COLOR_G] = 0.4f;
	mod->glow_settings[COLOR_B] = 0.1f;
	mod->glow_settings[COLOR_A] = 1.0f;
	mod->glow_settings[LIGHT_STYLE] = 1; /* TORCH_STYLE */
}

#endif
