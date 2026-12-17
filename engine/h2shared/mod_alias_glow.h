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

/* jsHexen2 1.21.01 XL profiles, independent of the sprite glow presets.
 * Resolve once at model load, not for every visible entity every frame.
 * Match families, but keep the extension boundary on ball, akarrow and
 * shard: ballista, akarrow2 and shardice have different lights. */
static const model_light_t *Mod_LightProfile (const char *name)
{
	static const model_light_t
		XL_REDLIGHT       = {{1.00f, 0.15f, 0.05f}, 250, 30, false},
		XL_GREENLIGHT     = {{0.10f, 0.90f, 0.10f}, 250, 30, false},
		XL_BLUELIGHT      = {{0.20f, 0.10f, 1.00f}, 250, 30, false},
		XL_FIRELIGHT      = {{0.90f, 0.25f, 0.00f}, 250, 20, false},
		XL_EXPLODELIGHT   = {{1.00f, 0.40f, 0.05f}, 280, 10, false},
		XL_DARKREDLIGHT   = {{1.00f, 0.20f, 0.05f}, 125,  0, false},
		XL_DARKGREENLIGHT = {{0.00f, 0.80f, 0.30f}, 125,  0, false},
		XL_DARKBLUELIGHT  = {{0.00f, 0.20f, 0.80f}, 125,  0, false},
		XL_FLASHLIGHT     = {{1.00f, 0.50f, 0.40f}, 250,  0, false},
		XL_PURPLELIGHT    = {{0.60f, 0.10f, 0.70f}, 130,  0, false},
		XL_ORANGELIGHT    = {{0.90f, 0.35f, 0.05f}, 120,  0, false},
		XL_MAGICLIGHT     = {{0.20f, 0.15f, 1.00f}, 240, 20, false},
		XL_BONELIGHT      = {{0.80f, 0.20f, 0.00f}, 220, 20, false},
		XL_WEAPONLIGHT    = {{0.90f, 0.25f, 0.15f}, 220, 10, false},
		XL_ITEMLIGHT      = {{0.15f, 0.15f, 0.60f}, 150, 20, false},
		XL_TORCHLIGHT     = {{1.00f, 0.35f, 0.10f}, 110, 10, true};
	static const struct {
		const char *prefix;
		size_t len;
		const model_light_t *light;
	} rules[] = {
#define LIGHT(s, type) {s, sizeof(s) - 1, &XL_##type##LIGHT}
		/* Specific pickups precede the general artifact/item families. */
		LIGHT("w_", DARKRED), LIGHT("puzzle", DARKRED),
		LIGHT("i_bmana", DARKBLUE), LIGHT("i_gmana", DARKGREEN),
		LIGHT("i_btmana", DARKRED), LIGHT("i_hboost", DARKBLUE),
		LIGHT("a_hboost", PURPLE), LIGHT("a_", ITEM), LIGHT("i_", ITEM),
		LIGHT("eflmtrch", TORCH), LIGHT("rflmtrch", TORCH),
		LIGHT("cflmtrch", TORCH), LIGHT("mflmtrch", TORCH),
		LIGHT("castrch", TORCH), LIGHT("rometrch", TORCH),
		LIGHT("egtorch", TORCH), LIGHT("flame", TORCH),
		LIGHT("gemlight", TORCH), LIGHT("lantern", TORCH),
		LIGHT("candle", TORCH), LIGHT("newfire", TORCH),
		LIGHT("star", FLASH), LIGHT("arrowhit", FLASH),
		LIGHT("ballista", DARKRED), LIGHT("balbolt", DARKRED),
		LIGHT("vorpswip", DARKRED), LIGHT("assgren", DARKRED),
		LIGHT("spit", DARKGREEN), LIGHT("axblade", DARKBLUE),
		LIGHT("hamthrow", DARKBLUE), LIGHT("flaming", ORANGE),
		LIGHT("akarrow.", WEAPON), LIGHT("scrbstp1", WEAPON),
		LIGHT("akarrow2", MAGIC), LIGHT("shardice", MAGIC),
		LIGHT("bonelump", BONE), LIGHT("boneshot", BONE),
		LIGHT("skulshot", BONE), LIGHT("mumshot", EXPLODE),
		LIGHT("stsunsf3", EXPLODE), LIGHT("purfir1", EXPLODE),
		LIGHT("drgnball", FIRE), LIGHT("eidoball", FIRE),
		LIGHT("lavaball", FIRE), LIGHT("fireball", FIRE),
		LIGHT("vindsht", FIRE), LIGHT("spike", FIRE), LIGHT("faspell", FIRE),
		/* The reference spells Raven's scrbpbdy with an extra 'o'. */
		LIGHT("scrbpbdy", FIRE), LIGHT("scrbpbody", FIRE),
		LIGHT("fambeam", RED), LIGHT("famshot", RED), LIGHT("sucwp1p", RED),
		LIGHT("goop", RED), LIGHT("golemmis", RED), LIGHT("soulball", RED),
		LIGHT("tempmetr", RED), LIGHT("tornato", RED), LIGHT("birdm", RED),
		LIGHT("boss/star", RED), LIGHT("stmedgaz", GREEN), LIGHT("medhit", GREEN),
		LIGHT("pestshot", GREEN), LIGHT("sucwp2p", GREEN), LIGHT("snakearr", GREEN),
		LIGHT("ball.", BLUE), LIGHT("handfx", BLUE), LIGHT("lball", BLUE),
		LIGHT("stlghtng", BLUE), LIGHT("glowball", BLUE), LIGHT("stice", BLUE),
		LIGHT("iceshot1", BLUE), LIGHT("iceshot2", BLUE), LIGHT("budd_star", BLUE),
		LIGHT("shard.", BLUE), LIGHT("vorpsh", BLUE)
#undef LIGHT
	};
	size_t i;

	if (q_strncasecmp (name, "models/", 7))
		return NULL;
	for (i = 0; i < sizeof(rules) / sizeof(rules[0]); ++i)
		if (!q_strncasecmp (name + 7, rules[i].prefix, rules[i].len))
			return rules[i].light;
	return NULL;
}

static void Mod_SetAliasModelExtraFlags (qmodel_t *mod)
{
	mod->ex_flags = 0;
	mod->light_profile = Mod_LightProfile (mod->name);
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
		/* An explicit list entry keeps the native torch preset. */
		mod->light_profile = NULL;
	}

	mod->ex_flags |= XF_TORCH_GLOW;
	mod->glow_settings[COLOR_R] = 0.8f;
	mod->glow_settings[COLOR_G] = 0.4f;
	mod->glow_settings[COLOR_B] = 0.1f;
	mod->glow_settings[COLOR_A] = 1.0f;
	mod->glow_settings[LIGHT_STYLE] = 1; /* TORCH_STYLE */
}

#endif
