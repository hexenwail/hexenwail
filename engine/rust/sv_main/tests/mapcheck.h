/* SPDX-License-Identifier: GPL-2.0-or-later */
/* Original status values for the spawn generator and threshold probe. */
typedef enum
{
	MAPCHECK_FAILED,
	MAPCHECK_PARTIAL,
	MAPCHECK_OK,
	MAPCHECK_NA		/* passes because it does not apply here */
} mapcheck_t;
