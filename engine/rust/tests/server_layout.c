/* SPDX-License-Identifier: GPL-2.0-or-later
 * Copyright (C) 2026 Hexenwail contributors.
 * Compile the actual adapter in the replay, with its private table type
 * visible here. Size alone misses movement between equally sized fields.
 */
#include <stddef.h>
#include <stdio.h>

#define LAYOUT(type, symbol, a, b, c, d) \
	extern const size_t symbol[6]; \
	static const size_t *const rust_layout = symbol; \
	static const size_t c_layout[] = { sizeof (type), _Alignof (type), \
		offsetof (type, a), offsetof (type, b), offsetof (type, c), offsetof (type, d) }; \
	static const char *const labels[] = { "size", "alignment", #a, #b, #c, #d }

#if defined(SV_EFFECT_H2_LAYOUT)
#include "../sv_effect_h2_target.c"
LAYOUT (sv_effect_h2_facts_t, SvEffectH2_RustLayout, fields, rain_flags, reliable_datagram, raven_112);
#elif defined(SV_SPAWN_HW_LAYOUT)
#include "../sv_spawn_hw_target.c"
LAYOUT (sv_spawn_hw_facts_t, SvSpawnHw_RustLayout, datagram, g_self, client_spawn_parms, frame_time);
#elif defined(SV_UCMD_HW_LAYOUT)
#include "../sv_ucmd_hw_target.c"
LAYOUT (sv_ucmd_hw_facts_t, SvUcmdHw_RustLayout, g_time, client_size, max_lightstyles, max_ospath);
#elif defined(SV_CCMDS_HW_LAYOUT)
#include "../sv_ccmds_hw_target.c"
LAYOUT (sv_ccmds_hw_facts_t, SvCcmdsHw_RustLayout, g_time, client_size, max_ospath, st_attacker);
#else
#error Select a server replay adapter
#endif

int ServerLayoutMatches (void)
{
	for (size_t i = 0; i < sizeof (c_layout) / sizeof (c_layout[0]); ++i)
	{
		if (c_layout[i] != rust_layout[i])
		{
			fprintf (stderr, "server facts %s: C %zu, Rust %zu\n", labels[i], c_layout[i], rust_layout[i]);
			return 0;
		}
	}
	return 1;
}
