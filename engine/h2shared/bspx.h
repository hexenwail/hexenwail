/* bspx.h -- the BSPX lump directory that follows a BSP's own lumps
 *
 * Copyright (C) 2026  Contributors of the uHexen2 project
 *
 * This program is free software; you can redistribute it and/or modify
 * it under the terms of the GNU General Public License as published by
 * the Free Software Foundation; either version 2 of the License, or (at
 * your option) any later version.
 */

/*
 * BSPX (FTEQW specs/bspx.txt; written by ericw-tools' light -bspx and
 * friends) appends a directory of named lumps after the last standard lump:
 *
 *	char	id[4];		"BSPX"
 *	uint32	numlumps;
 *	struct { char name[24]; uint32 fileofs, filelen; } lumps[numlumps];
 *
 * at the first 4-aligned offset past the end of every standard lump.  Every
 * offset is from the start of the file.  Unknown lumps are ignored.
 *
 * Everything here reads the file a byte at a time, little-endian, so it is
 * alignment- and host-order-safe, and nothing here writes to the file.  It
 * has no engine dependencies, so tools/test_bspx.py compiles it alone.
 */

#ifndef BSPX_H
#define BSPX_H

#define BSPX_NAMELEN	24
#define BSPX_ENTRYSIZE	(BSPX_NAMELEN + 8)

typedef struct
{
	const unsigned char	*base;		/* the file */
	long			filesize;
	const unsigned char	*dir;		/* first directory entry, NULL for none */
	int			numlumps;
} bspx_t;

typedef enum
{
	BSPX_NONE,	/* no directory: a plain BSP */
	BSPX_OK,
	BSPX_BAD	/* a "BSPX" id whose directory runs off the file; ignored */
} bspx_status_t;

/* Find the directory.  lumps/numlumps are the standard header's lumps,
 * already in host order.  On anything but BSPX_OK, bx is left empty and every
 * BSPX_FindLump on it returns NULL. */
bspx_status_t BSPX_Setup (bspx_t *bx, const void *base, long filesize,
			  const int *lumps /* fileofs, filelen pairs */, int numlumps);

/* The first lump called name, and its length.  NULL, with *size 0, when there
 * is none or it is empty.  The returned bytes lie wholly inside the file. */
const unsigned char *BSPX_FindLump (const bspx_t *bx, const char *name, long *size);

/* Little-endian reads from a lump, at any alignment. */
unsigned int BSPX_ReadU32 (const unsigned char *p);
unsigned short BSPX_ReadU16 (const unsigned char *p);
float BSPX_ReadFloat (const unsigned char *p);

/* RGBLIGHTING: the samples a .lit would hold, without its 8-byte header.
 * monolen is the length of the BSP's own LIGHTING lump.  The lump must hold
 * exactly three bytes per mono sample; with no mono lump (light -novanilla)
 * any whole number of samples is taken.
 * Returns the sample count and sets *rgb; 0 when there is no lump; -1 when
 * there is one of the wrong size, which the caller reports and ignores. */
long BSPX_RGBLighting (const bspx_t *bx, long monolen, const unsigned char **rgb);

/* A mono sample from RGB ones: the largest channel, which is what
 * ericw-tools writes to the LIGHTING lump beside its RGB data (ltface.cc,
 * "This must be max()"), so a map lit -novanilla reads in a mono renderer as
 * the same map lit with both would. */
void BSPX_RGBToMono (const unsigned char *rgb, unsigned char *mono, long numsamples);

#endif	/* BSPX_H */
