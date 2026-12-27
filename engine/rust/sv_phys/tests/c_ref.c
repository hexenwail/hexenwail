/* SPDX-License-Identifier: GPL-2.0-or-later
 *
 * Compile one unmodified sv_phys.c slice named by SV_FIXTURE. The base
 * and pusher generators use its normal names with the lower layers from
 * the production archive; other consumers can rename the functions.
 *
 * As in the earlier slices' c_ref.c: the fixtures are sv_phys.c's text moved
 * verbatim, `static` included, and `static` is defined away around the
 * include and nowhere else, so the renamed statics link like the functions.
 */

#include "quakedef.h"

/* sv_phys.c's cvars, which stay sv_phys.c's storage; the harness defines them */
extern	cvar_t	sv_maxvelocity;
#ifndef H2W
extern	cvar_t	sv_gravity;
extern	cvar_t	sv_gameplayfix_elevators;
extern	cvar_t	sv_nostep;
extern	cvar_t	sv_freezenonclients;
#endif

#define static
const char *Phys_WaterSound (void);	/* phys_target.c */
#include SV_FIXTURE
#undef static
