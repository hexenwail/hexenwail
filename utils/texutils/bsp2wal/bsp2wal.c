/* bsp2wal.c
 * Copyright (C) 2007-2012 O.Sezer <sezero@users.sourceforge.net>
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
#include "pathutil.h"
#include "util_io.h"
#include "q_endian.h"
#include "byteordr.h"
#include "bspfile.h"
#include "hwal.h"
#include "filenames.h"

static char	workpath[1024];
static int	workpath_size;
static int		miponly;

//===========================================================================

static char *MakeWorkPath (char *infilename)
{
	char		*tmp;

	workpath_size = (int) sizeof(workpath);
	memset (workpath, 0, sizeof(workpath));
	tmp = FIND_LAST_DIRSEP(infilename);
	if (!tmp)
		tmp = workpath;
	else
	{
		tmp++;
		if (tmp - infilename > workpath_size)
			COM_Error("%s: insufficient buffer size", __thisfunc__);
		memcpy (workpath, infilename, tmp - infilename);
		workpath_size -= (tmp - infilename);
		tmp = workpath + (tmp - infilename);
	}
	if (workpath_size < (int)sizeof(WAL_EXT_DIRNAME) + 1)
		COM_Error("%s: insufficient buffer size", __thisfunc__);
	memcpy (tmp, WAL_EXT_DIRNAME, sizeof(WAL_EXT_DIRNAME));
	tmp += sizeof(WAL_EXT_DIRNAME) - 1;
	workpath_size -= (int)sizeof(WAL_EXT_DIRNAME) + 1;
	Q_mkdir (workpath);
	*tmp++ = DIR_SEPARATOR_CHAR;

	return tmp;
}

static int CompareOffsets (const void *a, const void *b)
{
	int x = *(const int *)a, y = *(const int *)b;
	return (x > y) - (x < y);
}

/* The directory is host-endian, but each texture is still little-endian.
 * Emit packed levels even if the compiler left gaps between them. */
static void WriteTexture (const byte *data, unsigned int size, char *tmp)
{
	miptex_t	mt;
	miptex_wal_t	wt = {0};
	unsigned int	width, height, offset, src[MIPLEVELS], bytes[MIPLEVELS];
	int		j;
	FILE		*f;

	if (size < sizeof(mt))
	{
		fprintf (stderr, "Skipping incomplete texture header\n");
		return;
	}
	memcpy (&mt, data, sizeof(mt));
	if (!mt.offsets[0])
	{
		printf ("Skipping %.16s: no embedded pixels\n", mt.name);
		return;
	}

	width = LittleLong (mt.width);
	height = LittleLong (mt.height);
	if (!width || !height || (width & 15) || (height & 15) || width > size / height)
	{
		fprintf (stderr, "Skipping %.16s: invalid dimensions %ux%u\n", mt.name, width, height);
		return;
	}

	offset = miponly ? sizeof(mt) : sizeof(wt);
	for (j = 0; j < MIPLEVELS; j++)
	{
		src[j] = LittleLong (mt.offsets[j]);
		bytes[j] = (width >> j) * (height >> j);
		if (src[j] < sizeof(mt) || src[j] > size - bytes[j])
		{
			fprintf (stderr, "Skipping %.16s: incomplete mip %i\n", mt.name, j);
			return;
		}
		mt.offsets[j] = LittleLong (offset);
		offset += bytes[j];
	}

	if (!mt.name[0] || q_snprintf (tmp, workpath_size, "%.16s.%s", mt.name,
				       miponly ? "mip" : "wal") >= workpath_size ||
	    strpbrk (tmp, "/\\:"))
	{
		fprintf (stderr, "Skipping invalid texture name %.16s\n", mt.name);
		return;
	}
	if (tmp[0] == '*')
		tmp[0] = WAL_REPLACE_ASTERIX;
	printf ("%15.16s (%4u x %-4u) -> %s\n", mt.name, width, height, workpath);
	f = SafeOpenWrite (workpath);
	if (miponly)
		SafeWrite (f, &mt, sizeof(mt));
	else
	{
		wt.ident = LittleLong (IDWALHEADER);
		wt.version = LittleLong (WALVERSION);
		memcpy (wt.name, mt.name, sizeof(mt.name));
		wt.width = mt.width;
		wt.height = mt.height;
		memcpy (wt.offsets, mt.offsets, sizeof(mt.offsets));
		SafeWrite (f, &wt, sizeof(wt));
	}
	for (j = 0; j < MIPLEVELS; j++)
		SafeWrite (f, data + src[j], bytes[j]);
	if (fclose (f))
		COM_Error ("Error closing %s", workpath);
}

static void WriteWALFile (char *bspfilename)
{
	int		i, start, end, directory;
	dmiptexlump_t	*m;
	char		*tmp;

	LoadBSPFile (bspfilename);

	printf ("Extracting MIPTEX data from %s...\n", bspfilename);

	if (!texdatasize)
		return;
	tmp = MakeWorkPath (bspfilename);

	m = (dmiptexlump_t *)dtexdata;
	/* Texture indices need not follow disk order. The next distinct offset
	 * bounds this record, not the end of the entire lump. We don't use
	 * texinfo after loading, so the directory itself can be sorted. */
	directory = (m->nummiptex + 1) * sizeof(int);
	qsort (m->dataofs, m->nummiptex, sizeof(int), CompareOffsets);
	end = texdatasize;
	for (i = m->nummiptex - 1; i >= 0; i--)
	{
		start = m->dataofs[i];
		if (start == -1 || start == end)
			continue;
		if (start < directory || start > end)
		{
			fprintf (stderr, "Skipping invalid texture offset %i\n", start);
			continue;
		}
		WriteTexture (dtexdata + start, end - start, tmp);
		end = start;
	}
}

static void print_help (void)
{
	printf ("BSP2WAL v1.0\n");
	printf ("Extracts embedded textures from bsp files, converts them into\n");
	printf ("HWAL format. The -miponly command line switch makes it skip\n");
	printf ("the conversion and write them directly in miptex format.\n");
	printf ("Usage: bsp2wal [-miponly] bspfile [bspfiles]\n");
}

int main (int argc, char **argv)
{
	int			i;
	char		source[1024];

	ValidateByteorder (BYTE_ORDER);

	for (i = 1 ; i < argc ; i++)
	{
		if (!strcmp(argv[i], "-miponly"))
			miponly = 1;
		else if (!strcmp(argv[i], "-h") || !strcmp(argv[i], "--help"))
		{
			print_help ();
			exit (0);
		}
		else if (argv[i][0] == '-')
		{
			print_help ();
			COM_Error ("Unknown option \"%s\"", argv[i]);
		}
		else
			break;
	}

	if (i == argc)
	{
		print_help ();
		COM_Error ("No input file specified.");
	}

	for ( ; i < argc ; i++)
	{
		printf ("---------------------\n");
		q_strlcpy (source, argv[i], sizeof(source));
		DefaultExtension (source, ".bsp", sizeof(source));

		WriteWALFile (source);
		printf ("---------------------\n");
	}

	return 0;
}

