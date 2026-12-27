/* SPDX-License-Identifier: GPL-2.0-or-later
 * Copyright (C) 2026 Hexenwail contributors.
 * Use cl_hw.c's native layouts, world and PlayerMove adapter. Only the
 * preserved original.inc and original_frame.inc supply prediction here. */
#include "cl_hw.c"
#include "reference.inc"

#define HWCL_PredReset C_HWCL_PredReset
#define HWCL_PredChoke C_HWCL_PredChoke
#define HWCL_PredWireCmd C_HWCL_PredWireCmd
#define HWCL_PredRecord C_HWCL_PredRecord
#define HWCL_PredAck C_HWCL_PredAck
#define HWCL_PredReach C_HWCL_PredReach
#define HWCL_PredSelectSolids C_HWCL_PredSelectSolids
#define HWCL_PredictFrame C_HWCL_PredictFrame
#define HWCL_PredictUsercmd C_HWCL_PredictUsercmd
#define HWCL_FrameMsec C_HWCL_FrameMsec
#include "session.h"

int main (void)
{
	exercise ("C");
	return 0;
}
