/* SPDX-License-Identifier: GPL-2.0-or-later */
#ifndef BSP_LIQUID_H
#define BSP_LIQUID_H

/* Called for '*' textures. Mod names use case-sensitive substrings, also
 * used by GL for brush submodels without a liquid contents assignment. */
static inline qboolean Mod_HasWaterSubstring (const texture_t *tex)
{
	size_t i;

	for (i = 1; i + 3 <= sizeof(tex->name) && tex->name[i]; i++)
	{
		const char *s = tex->name + i;
		if (!memcmp (s, "ice", 3) || (i + 5 <= sizeof(tex->name) &&
		    (!memcmp (s, "water", 5) || !memcmp (s, "glass", 5))))
			return true;
	}
	return false;
}

/* Only these stock prefixes follow Water Alpha. Other turbulent textures
 * (notably *rtex346, the Castle gold pool) remain opaque by default. */
static inline qboolean Mod_TranslucentTurb (const texture_t *tex)
{
	return !q_strncasecmp (tex->name, "*lowlight", 9) ||
	       !q_strncasecmp (tex->name, "*rtex078", 8) ||
	       Mod_HasWaterSubstring (tex);
}

#endif
