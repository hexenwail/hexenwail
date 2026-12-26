/* SPDX-License-Identifier: GPL-2.0-or-later
 * Copyright (C) 2026 Hexenwail contributors.
 * Included by process.c for recording only. Each original owns main.
 */
#ifdef H2W
#include "original_hwsv.c"
#elif defined(SERVERONLY)
#include "original_h2ded.c"
#else
#include "original_client.c"
#endif
