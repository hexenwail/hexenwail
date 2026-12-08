/* SPDX-License-Identifier: GPL-2.0-or-later
 *
 * c_ref_init.c -- the C original of sv_main.c's SV_Init, Max_Edicts_f,
 * SV_Protocol_f, SV_Edicts and Sv_Edicts_f, as one translation unit, for the
 * differential harness.  run_init_harness.sh compiles it with -DSV_FIXTURE
 * naming sv_main_init_h2.c, and with every ported function renamed to c_*,
 * so it and the Rust link into one binary.  Its callees are not renamed: they
 * are init_harness.c's recorders (and the engine's own COM_CheckParm,
 * extracted from engine/h2shared/common.c), the same ones the Rust calls.
 *
 * As in the other slices' c_ref.c: the fixture is sv_main.c's text moved
 * verbatim, `static` included, and `static` is defined away around the
 * include and nowhere else, so the three formerly static functions link to
 * the harness like the rest.  Nothing in the fixture has a function-local
 * static.
 *
 * The cvars sv_main.c defines itself, and the globals SV_Init writes, have no
 * header declaration (sv_main.c did not need one); they are declared here,
 * before the fixture, and defined by init_harness.c.
 */

#include "quakedef.h"

extern	cvar_t	sv_sound_distance, sv_update_player, sv_update_monsters;
extern	cvar_t	sv_update_missiles, sv_update_misc, sv_netsort, hexenwail_version;
extern	cvar_t	max_edicts, sv_maxdatagram, sv_cheats, sv_ce_scale, sv_ce_max_size;
extern	char	localmodels[MAX_MODELS][8];
extern	qboolean	sv_protocol_userset;

#define static
#include SV_FIXTURE
#undef static
