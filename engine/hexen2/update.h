/* update.h -- native client release notifications.
 * Copyright (C) 2026 Hexenwail contributors
 * SPDX-License-Identifier: GPL-2.0-or-later
 */
#ifndef UPDATE_H
#define UPDATE_H

void Update_Init (void);
void Update_Poll (void);
void Update_Shutdown (void);
void Update_Toggle (void);
void Update_OpenReleases (void);
qboolean Update_Enabled (void);
const char *Update_Available (void);
const char *Update_Status (void);

#endif
