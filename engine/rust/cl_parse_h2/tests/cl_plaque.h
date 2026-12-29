/* SPDX-License-Identifier: GPL-2.0-or-later */
/* cl_plaque.h -- svc_plaque one-based string lookup shared by H2 and HW */
#ifndef CL_PLAQUE_H
#define CL_PLAQUE_H

static inline void CL_ReadPlaque (void)
{
	int index = MSG_ReadShort ();

	if (index > 0 && index <= host_string_count)
		SCR_SetPlaqueMessage (Host_GetString (index - 1));
	else
		SCR_SetPlaqueMessage ("");
}

#endif /* CL_PLAQUE_H */
