/* SPDX-License-Identifier: GPL-2.0-or-later
 * Copyright (C) 2026 Hexenwail contributors.
 * Compile the real client driver including its file-local relink entry.
 */
#include "../../../hexen2/cl_main.c"
/* Standalone relink omits the demo module and its persistent state. */
client_static_t cls;
#include "schedule.h"
