/* SPDX-License-Identifier: GPL-2.0-or-later */
#ifndef BSP_PALETTE_H
#define BSP_PALETTE_H

/* -quakemaps stays mounted below data1 for the whole session. Never
 * replace host_basepal: even a Quake world contains Hexen II models. */
static const byte *Mod_QuakePalette (unsigned int path_id)
{
	static byte rgb[256*3];
	static qboolean loaded;
	unsigned int source;
	FILE *file;
	long size;

	if (path_id != 0)
		return NULL;
	if (!loaded)
	{
		size = FS_OpenFile_Silent ("gfx/quakepal.lmp", &file, &source);
		if (size != sizeof(rgb) || source != 0 || fread(rgb, 1, sizeof(rgb), file) != sizeof(rgb))
		{
			if (file)
				fclose (file);
			Host_Error ("-quakemaps needs gfx/palette.lmp (768 bytes) in the Quake PAK");
		}
		fclose (file);
		loaded = true;
	}
	return rgb;
}
#endif
