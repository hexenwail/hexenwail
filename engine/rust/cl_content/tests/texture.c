/* SPDX-License-Identifier: GPL-2.0-or-later
 * Copyright (C) 2026 Hexenwail contributors.
 * BSP texture, animation and lighting cases through the engine ABI.
 */
#include <assert.h>
#include <string.h>
#include "cl_texture.h"
#include "bspx.h"

typedef unsigned char byte;

static void put (byte *p, unsigned value)
{
	p[0] = value;
	p[1] = value >> 8;
	p[2] = value >> 16;
	p[3] = value >> 24;
}

static void miptex (void)
{
	byte lump[4 + 522 * 4] = {0}, *header = lump + 13;
	byte wal[64 + 340] = {0}, *data = header + 40;
	byte src[768] = {0}, dst[768] = {0}, remap[256], pixels[340] = {0};
	int count, bad, version, size = 13 + 40 + 4;
	cl_miptex_t mip;

	put (lump, 522);
	assert (CL_TextureCount (lump, sizeof(lump), &count) == 1 && count == 522);
	assert (!CL_TextureCount (lump, sizeof(lump) - 1, &count));
	assert (CL_TextureCount (lump, 3, &count) < 0);
	put (lump, -1);
	assert (!CL_TextureCount (lump, sizeof(lump), &count));
	put (lump, 2);
	put (lump + 4, -1);
	assert (CL_TextureRead (lump, size, 0, &bad, &mip) == CL_TEX_MISSING);
	put (lump + 4, -2);
	assert (CL_TextureRead (lump, size, 0, &bad, &mip) == CL_TEX_OUTSIDE && bad == -2);
	put (lump + 4, size - 39);
	assert (CL_TextureRead (lump, size, 0, &bad, &mip) == CL_TEX_OUTSIDE && bad == size - 39);

	/* Unaligned header, short tail; repair only the two overrunning levels. */
	put (lump + 8, 13);
	memcpy (header, "sky_0123456789ab", 16);
	put (header + 16, 17);
	put (header + 20, 16);
	assert (CL_TextureRead (lump, size, 1, &bad, &mip) == CL_TEX_UNALIGNED);
	put (header + 16, 0xfffffff0u);
	assert (CL_TextureRead (lump, size, 1, &bad, &mip) == CL_TEX_OVERSIZE);
	put (header + 16, 16);
	put (header + 24, 40);
	put (header + 28, -1);
	put (header + 32, 41);
	put (header + 36, 377);
	data[0] = 0; data[1] = 7; data[2] = 255; data[3] = 8;
	assert (CL_TextureRead (lump, size, 1, &bad, &mip) == CL_TEX_OK);
	assert (mip.sky && !mip.wal && mip.width == 16 && mip.height == 16);
	assert (!memcmp (mip.name, header, 16) && mip.pixels == 340 && mip.available == 4);
	assert (mip.repaired == 10 && mip.offsets[0] == 0 && mip.offsets[1] == 256 &&
		mip.offsets[2] == 1 && mip.offsets[3] == 336);
	CL_TexturePixels (&mip, pixels, NULL);
	assert (!memcmp (pixels, data, 4) && !pixels[4] && !pixels[339]);

	/* Equal distances prefer the lower palette index; keys are reserved. */
	src[7*3] = 50;
	dst[0] = dst[255*3] = 50;
	dst[12*3] = 49;
	dst[13*3] = 51;
	CL_TexturePalette (src, dst, remap);
	CL_TexturePixels (&mip, pixels, remap);
	assert (pixels[0] == 0 && pixels[1] == 12 && pixels[2] == 255 && pixels[3] == 1);

	memcpy (wal, "HWAL", 4);
	put (wal + 4, 2);
	assert (CL_TextureWal (wal, 7, &version, &mip) == CL_TEX_BAD_WAL);
	assert (CL_TextureWal (wal, sizeof(wal), &version, &mip) == CL_TEX_WAL_VERSION && version == 2);
	put (wal + 4, 1);
	memcpy (wal + 8, "replacement", 11);
	put (wal + 40, 0xfffffff0u);
	put (wal + 44, 0xfffffff0u);
	assert (CL_TextureWal (wal, sizeof(wal), &version, &mip) == CL_TEX_UNALIGNED);
	put (wal + 40, 16);
	put (wal + 44, 16);
	put (wal + 48, 64);
	put (wal + 52, 320);
	put (wal + 56, 384);
	put (wal + 60, -1);
	wal[64] = 7;
	assert (CL_TextureWal (wal, sizeof(wal)-1, &version, &mip) == CL_TEX_UNALIGNED);
	assert (mip.data == data && !mip.wal);
	assert (CL_TextureWal (wal, sizeof(wal), &version, &mip) == CL_TEX_OK);
	assert (mip.sky && mip.wal && !strcmp (mip.name, "replacement"));
	assert (mip.offsets[0] == 0 && mip.offsets[3] == 336 && mip.repaired == 8);
	CL_TexturePixels (&mip, pixels, remap);
	assert (pixels[0] == 7 && !pixels[1]);
}

/* Both renderers' texture_t start with the same name. */
struct texture_s { char name[16]; };

static void cycles (void)
{
	struct texture_s names[] = {{"+1fire"}, {"+Afire"}, {"+0fire\0junk"}, {"+0Fire"}, {"+bfire"}};
	struct texture_s *table[] = {names, NULL, names+1, names+2, names+3, names+4};
	cl_texframe_t frames[20];
	assert (CL_TextureAnimation (table, 6, frames) == 4);
	assert (frames[0].index == 3 && frames[0].next == 0 && frames[0].alternate == 2);
	assert (frames[1].index == 0 && frames[1].next == 3 && frames[1].alternate == 2);
	assert (frames[1].total == 4 && frames[1].min == 2 && frames[1].max == 4);
	assert (frames[2].index == 2 && frames[2].next == 5 && frames[2].alternate == 3);
	assert (frames[3].index == 5 && frames[3].next == 2 && frames[3].alternate == 3);
	names[4].name[1] = 'C';
	assert (CL_TextureAnimation (table, 6, frames) == -3); /* missing alternate 1 */
	names[4].name[1] = 'K';
	assert (CL_TextureAnimation (table, 6, frames) == -1);
	table[3] = NULL;
	assert (CL_TextureAnimation (table, 5, frames) == -2); /* missing 0 */
	assert (CL_TextureAnimation (table+2, 3, frames) == 1);
	assert (!frames[0].next && frames[0].alternate == -1 && frames[0].total == 2);
}

static void lighting (void)
{
	bspx_t bx = {0};
	byte white[] = {12, 0, 255};
	byte lit[] = {'Q','L','I','T', 1,0,0,0, 0,0,0, 9,1,0, 255,0,0};
	byte out[9];
	cl_light_t plan = CL_LightPlan (&bx, 3, 1, 0);
	assert (plan.bytes == 9 && plan.samples == 3 && !plan.color);
	CL_LightRead (&plan, white, out);
	assert (!memcmp (out, (byte[]){12,12,12,0,0,0,255,255,255}, 9));
	plan = CL_LightPlan (&bx, 3, 0, 1);
	assert (plan.bytes == 3 && plan.samples == 3);
	CL_LightRead (&plan, white, out);
	assert (!memcmp (out, white, 3));
	assert (CL_LightSidecar (lit, 7, 2, 2, 0).status == CL_LIT_CORRUPT);
	assert (CL_LightSidecar (lit, sizeof(lit), 2, 3, 3).status == CL_LIT_PRIORITY);
	assert (CL_LightSidecar (lit, sizeof(lit), 2, 2, 1).status == CL_LIT_SIZE);
	assert (CL_LightSidecar (lit, sizeof(lit), 2, 2, 0).samples == 3);
	CL_LightBlend (lit + 8, white, 3);
	assert (!memcmp (lit+8, (byte[]){12,12,12,9,8,8,255,23,23}, 9));
}

int main (void)
{
	miptex ();
	cycles ();
	lighting ();
	return 0;
}
