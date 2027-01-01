/* SPDX-License-Identifier: GPL-2.0-or-later
 * Copyright (C) 2026 Hexenwail contributors.
 * One definition per server, or in a standalone VM/command replay host.
 * The union differs by protocol, but the type is always the first word.
 */
_Static_assert (offsetof (struct EffectT, type) == 0 && sizeof (sv.Effects[0].type) == sizeof (int),
		"effect type word");
_Static_assert (sizeof (sv.Effects) / sizeof (sv.Effects[0]) == 256 && MAX_EFFECTS == 256,
		"effect indices fill a byte");

const struct {
	byte *base;
	size_t stride;
} SvEffectPool = { (byte *) sv.Effects, sizeof (sv.Effects[0]) };
