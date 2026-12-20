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

/* LIGHTING_E5BGR9: same count contract as RGBLIGHTING, four bytes per
 * sample. Decode into the renderer's RGB bytes or one mono byte per sample. */
long BSPX_PackedLighting (const bspx_t *bx, long monolen, const unsigned char **packed);
void BSPX_UnpackLighting (const unsigned char *packed, unsigned char *out, long count, int mono);

/* A mono sample from RGB ones: the largest channel, which is what
 * ericw-tools writes to the LIGHTING lump beside its RGB data (ltface.cc,
 * "This must be max()"), so a map lit -novanilla reads in a mono renderer as
 * the same map lit with both would. */
void BSPX_RGBToMono (const unsigned char *rgb, unsigned char *mono, long numsamples);

/* The per-face lightmap lumps (#1304 L4), as FTEQW reads them
 * (gl_model.c Mod_LoadLighting, Mod_LoadFaces):
 *
 *	LMSHIFT		uint8 a face: log2 of the texture units between luxels,
 *			in place of vanilla's fixed 4 (16 units)
 *	LMOFFSET	int32 a face: where those luxels start in the lighting,
 *			in place of the face's own lightofs
 *	LMSTYLE16	uint16 * N a face, else LMSTYLE uint8 * N a face: the
 *			face's styles, in place of its own four
 *	DECOUPLED_LM	40 bytes a face: uint16 size[2], uint32 lightofs,
 *			float vecs[2][4], a lightmap on axes of the face's own
 *
 * Each must be exactly the size the face count makes it, or it is dropped;
 * an LMSHIFT of the wrong size drops LMOFFSET and the styles with it, since
 * they describe the lightmaps it would have scaled. */
#define BSPX_DECOUPLED_SIZE	40
#define BSPX_LM_DECOUPLED	-1	/* bspx_facelm_t.shift of a DECOUPLED_LM face */

typedef struct
{
	const unsigned char	*shifts;	/* LMSHIFT */
	const unsigned char	*offsets;	/* LMOFFSET */
	const unsigned char	*styles;	/* LMSTYLE16 or LMSTYLE */
	int			stylebytes;	/* 2 or 1 */
	int			stylesperface;
	const unsigned char	*decoupled;	/* DECOUPLED_LM */
} bspx_lmlumps_t;

/* A mask of the lumps that were there but the wrong size, and so dropped. */
#define BSPX_BAD_LMSHIFT	1
#define BSPX_BAD_LMOFFSET	2
#define BSPX_BAD_LMSTYLE	4
#define BSPX_BAD_DECOUPLED	8

/* Finds the lumps for a map of numfaces faces.  Returns the mask; lm says
 * which survived (all NULL for a map with none). */
int BSPX_LightmapLumps (const bspx_t *bx, long numfaces, bspx_lmlumps_t *lm);

/* What the lumps say about one face. */
typedef struct
{
	int		shift;		/* log2 texture units a luxel, or BSPX_LM_DECOUPLED */
	long long	lightofs;	/* first sample, -1 for none */
	int		size[2];	/* DECOUPLED_LM: luxels across and down */
	float		vecs[2][4];	/* DECOUPLED_LM: world -> luxel coordinates */
	int		hasstyles;	/* styles[] replaces the face's own */
	unsigned char	styles[4];	/* 255 ends the list */
} bspx_facelm_t;

/* face must be below the numfaces the lumps were found for; lightofs is the
 * face's own.  A face the lumps say nothing about comes back as vanilla:
 * shift 4, its own lightofs, hasstyles 0.  A style the engine cannot hold
 * (LMSTYLE16 above 254) ends the face's list, as 255 does: the samples for
 * the styles before it are where they would be either way. */
void BSPX_FaceLightmap (const bspx_lmlumps_t *lm, long face, int lightofs, bspx_facelm_t *out);

/* Software and server light queries use the original 16-unit grid. styles
 * starts with the face's own styles and changes only with a usable override. */
unsigned char *BSPX_MonoSamples (const bspx_lmlumps_t *lm, long face, int lightofs,
				unsigned char styles[4], const int extents[2],
				unsigned char *data, long samples);

#endif	/* BSPX_H */
