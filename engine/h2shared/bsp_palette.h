/* SPDX-License-Identifier: GPL-2.0-or-later */
#ifndef BSP_PALETTE_H
#define BSP_PALETTE_H

/* A Quake PAK sits below data1 while a Quake mode is on, and a game switch
 * can mount another or none (#1176), so the copy is keyed on the mount.
 * Never replace host_basepal: even a Quake world contains Hexen II models. */
static const byte *Mod_QuakePalette (unsigned int path_id)
{
	static byte rgb[256*3];
	static qboolean loaded;
	static unsigned int loaded_gen;
	unsigned int source;
	FILE *file;
	long size;

	if (path_id != 0)
		return NULL;
	if (loaded && loaded_gen != FS_QuakeGeneration ())
		loaded = false;
	if (!loaded)
	{
		size = FS_OpenFile_Silent ("gfx/quakepal.lmp", &file, &source);
		if (size != sizeof(rgb) || source != 0 || fread(rgb, 1, sizeof(rgb), file) != sizeof(rgb))
		{
			if (file)
				fclose (file);
			Host_Error ("Quake maps need gfx/palette.lmp (768 bytes) in the Quake PAK");
		}
		fclose (file);
		loaded = true;
		loaded_gen = FS_QuakeGeneration ();
	}
	return rgb;
}
#endif
