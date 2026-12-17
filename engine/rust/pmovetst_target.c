/* SPDX-License-Identifier: GPL-2.0-or-later
 * Copyright (C) 2026 Hexenwail contributors.
 *
 * Borrow pmove.c's live query inputs without mirroring playermove_t or
 * assuming a common qmodel_t layout between the GL client and hwsv.
 */
#ifdef H2W_INTEGRATED
#include "../hexen2/quakedef.h"
#include "../hexenworld/shared/pmove.h"
#else
#include "quakedef.h"
#endif

const physent_t *const PM_Physents = pmove.physents;
const int *const PM_NumPhysent = &pmove.numphysent;
const qboolean *const PM_Crouched = &pmove.crouched;
const size_t PM_ModelHulls = offsetof (qmodel_t, hulls);
