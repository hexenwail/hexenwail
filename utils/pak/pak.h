/* pak.h
 * Copyright (C) 1996-1997  Id Software, Inc.
 *
 * This program is free software; you can redistribute it and/or modify
 * it under the terms of the GNU General Public License as published by
 * the Free Software Foundation; either version 2 of the License, or (at
 * your option) any later version.
 *
 * This program is distributed in the hope that it will be useful, but
 * WITHOUT ANY WARRANTY; without even the implied warranty of
 * MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.
 *
 * See the GNU General Public License for more details.
 *
 * You should have received a copy of the GNU General Public License along
 * with this program; if not, write to the Free Software Foundation, Inc.,
 * 51 Franklin Street, Fifth Floor, Boston, MA  02110-1301  USA
 */

#ifndef QUAKE_PAK_H
#define QUAKE_PAK_H

#include "pakfile.h"

typedef struct
{
	char	name[PAK_PATH_LENGTH + 1];
	int		filepos, filelen;
} pakfiles_t;

typedef struct pack_s
{
	const char	*filename;	// borrowed from argv
	long	filesize;
	FILE	*handle;
	unsigned short	crc;
	int		numfiles;
	pakfiles_t	*files;
} pack_t;

pack_t *LoadPackFile (const char *packfile);

#endif	/* QUAKE_PAK_H */
