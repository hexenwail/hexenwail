/* SPDX-License-Identifier: GPL-2.0-or-later
 * Copyright (C) 2026 Hexenwail contributors.
 * Compile the listen host’s renderer bindings against the replay services.
 */
#include "quakedef.h"
#include "cl_entities.h"
#include "texteff.h"
/* Standalone relink omits the demo module and its persistent state. */
client_static_t cls;
cvar_t cl_nolerp, r_lerpmove, r_dlight_profiles;
#include "schedule.h"
