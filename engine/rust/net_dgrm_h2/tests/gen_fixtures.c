/* SPDX-License-Identifier: GPL-2.0-or-later
 * One driver per process. The control reference is a separate translation
 * unit (engine/hexen2/net_dgrm.c); the data slice has file-local counters. */
#define ORIGINAL 1
#ifdef CONTROL
#include "control_cases.c"
#else
#include "net_dgrm_original.c"
#include "data_cases.c"
#endif
