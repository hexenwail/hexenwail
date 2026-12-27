/* SPDX-License-Identifier: GPL-2.0-or-later
 * Reassemble the original net_main.c routines for the two observers. Keep
 * them in a separate translation unit from the driver scripts and clocks. */
#include "../../net_main_h2/tests/net_main_original.c"
extern cvar_t net_messagetimeout;
#ifdef SERVERONLY
#define listening true
#else
extern qboolean net_listening;
#define listening net_listening
#endif
#define dfunc net_drivers[net_driverlevel]
#include "../../net_lifecycle_h2/tests/original.c"
#include "net_dispatch_original.c"
