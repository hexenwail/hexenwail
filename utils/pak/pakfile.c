/* pakfile.c -- pakfile common lib.
 * Copyright (C) 1996-2001 Id Software, Inc.
 * Copyright (C) 2010 Ozkan Sezer <sezero@users.sourceforge.net>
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

#include "q_stdinc.h"
#include "compiler.h"
#include "arch_def.h"
#include "cmdlib.h"
#include "util_io.h"
#include "q_endian.h"
#include "pathutil.h"
#include "pak.h"
#include "crc.h"

//======================================================================

pack_t *LoadPackFile (const char *packfile)
{
	dpackheader_t	header;
	dpackfile_t	entry;
	pack_t		*pack;
	FILE		*packhandle;
	long		filesize;
	int		i;

	packhandle = SafeOpenRead (packfile);
	if (fread (&header, sizeof(header), 1, packhandle) != 1)
		COM_Error ("Cannot read packfile header in %s.", packfile);
	if (header.id[0] != 'P' || header.id[1] != 'A' ||
	    header.id[2] != 'C' || header.id[3] != 'K')
	{
		COM_Error ("%s is not a packfile.", packfile);
	}

	header.dirofs = LittleLong (header.dirofs);
	header.dirlen = LittleLong (header.dirlen);

	if (fseek (packhandle, 0, SEEK_END) != 0 || (filesize = ftell (packhandle)) < 0)
		COM_Error ("Cannot determine size of %s.", packfile);
	if (header.dirofs < (int)sizeof(header) || header.dirlen < 0 ||
	    header.dirlen % sizeof(entry) != 0 || header.dirofs > filesize - header.dirlen)
		COM_Error ("Invalid directory in %s (offset %i, length %i, file size %li).",
				packfile, header.dirofs, header.dirlen, filesize);
	if (!header.dirlen)
		COM_Error ("%s has no files.", packfile);
	if (fseek (packhandle, header.dirofs, SEEK_SET) != 0)
		COM_Error ("Cannot seek to directory in %s.", packfile);

	pack = (pack_t *) SafeMalloc (sizeof(pack_t));
	pack->filename = packfile;
	pack->filesize = filesize;
	pack->handle = packhandle;
	// Readers do not impose the engine's MAX_FILES_IN_PACK limit.
	pack->numfiles = header.dirlen / sizeof(entry);
	pack->files = (pakfiles_t *) SafeMalloc (pack->numfiles * sizeof(pakfiles_t));

	CRC_Init (&pack->crc);
	for (i = 0; i < pack->numfiles; i++)
	{
		pakfiles_t *file = &pack->files[i];

		if (fread (&entry, sizeof(entry), 1, packhandle) != 1)
			COM_Error ("Cannot read directory entry %i in %s.", i, packfile);
		CRC_ProcessBlock ((byte *)&entry, &pack->crc, sizeof(entry));

		// A full-width name has no terminator on disk.
		memcpy (file->name, entry.name, sizeof(entry.name));
		file->name[sizeof(entry.name)] = '\0';
		file->filepos = LittleLong (entry.filepos);
		file->filelen = LittleLong (entry.filelen);
		if (!file->name[0] || file->filepos < 0 || file->filelen < 0 ||
		    file->filepos > filesize - file->filelen)
			COM_Error ("Invalid directory entry %i in %s.", i, packfile);
	}

	return pack;
}
