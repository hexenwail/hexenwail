/* SPDX-License-Identifier: GPL-2.0-or-later
 * C storage boundary for engine/rust/src/cl_content/texture.rs.
 * Copyright (C) 2026 Hexenwail contributors.
 */
#ifndef CL_TEXTURE_H
#define CL_TEXTURE_H

struct texture_s;

typedef struct {
	const unsigned char *data;
	char name[16];
	unsigned int width, height;
	int offsets[4]; /* relative to first byte after the disk header */
	int pixels, available, repaired, sky, wal;
} cl_miptex_t;

enum {
	CL_TEX_OK, CL_TEX_MISSING, CL_TEX_OUTSIDE, CL_TEX_UNALIGNED,
	CL_TEX_OVERSIZE, CL_TEX_BAD_WAL, CL_TEX_WAL_VERSION
};

typedef struct {
	int index, total, min, max, next, alternate;
} cl_texframe_t;

int CL_TextureCount (const unsigned char *data, int len, int *count);
int CL_TextureRead (const unsigned char *data, int len, int index, int *offset, cl_miptex_t *out);
int CL_TextureWal (const unsigned char *data, long len, int *version, cl_miptex_t *out);
void CL_TexturePalette (const unsigned char *src, const unsigned char *dst, unsigned char *map);
void CL_TexturePixels (const cl_miptex_t *mip, unsigned char *out, const unsigned char *map);
int CL_TextureAnimation (struct texture_s *const *textures, int count, cl_texframe_t frames[20]);

enum { CL_LIT_OK, CL_LIT_PRIORITY, CL_LIT_CORRUPT, CL_LIT_VERSION, CL_LIT_SIZE };

typedef struct {
	int status, version;
	long samples;
} cl_qlit_t;

typedef struct {
	const unsigned char *data;
	int samples, bytes, packed, color, blend, bad_rgb, bad_packed;
} cl_light_t;

cl_qlit_t CL_LightSidecar (const unsigned char *data, long size, unsigned path, unsigned map_path, long expected);
cl_light_t CL_LightPlan (const void *bspx, int mono, int mode, int software);
void CL_LightBlend (unsigned char *rgb, const unsigned char *white, int samples);
void CL_LightRead (const cl_light_t *plan, const unsigned char *white, unsigned char *out);

#endif
