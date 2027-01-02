/*
 * img_dds.c -- Raw RGB(A) DDS and pre-compressed DDS/KTX replacements.
 *
 * A high-res replacement pack decoded to RGBA costs 4 bytes per texel plus a
 * third again for the mip chain: a single 2048x2048 texture is ~21 MB of VRAM,
 * and every PNG in the pack is also being inflated on the CPU at map load.
 * Handing the driver a block-compressed payload instead cuts that by 4x (BC2 /
 * BC3) or 8x (BC1), skips the decode entirely, and brings the pack's own mip
 * chain along so the engine does not have to build one.
 *
 * Nothing here touches GL state -- these functions only parse a container into
 * an imgreplace_t.  The upload lives in gl_draw.c (GL_LoadReplacement).
 *
 * Only single-face, non-array 2D textures are supported. Legacy raw DDS
 * supplies decoded pixels like a PNG; compressed files keep their mip chain.
 *
 * uhexen2-0vgo.5
 *
 * Copyright (C) 2026 uHexen2 project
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

#include "quakedef.h"
#include "img_load.h"

/* The GL_COMPRESSED_* internal formats this file maps onto live in glquake.h,
 * which the upload side (gl_draw.c) needs too. */

/*
=================
IMG_ReadU32

DDS is little-endian by definition and KTX declares its endianness in the
header (we only accept little-endian, see IMG_LoadKTX).  Assembling the value
by hand keeps this correct on a big-endian host without dragging byte-swap
macros through every field read.
=================
*/
static unsigned int IMG_ReadU32 (const byte *p)
{
	return  (unsigned int) p[0]        |
	       ((unsigned int) p[1] <<  8) |
	       ((unsigned int) p[2] << 16) |
	       ((unsigned int) p[3] << 24);
}

/*
=================
IMG_BlockBytes

Bytes per compressed block for a supported format, or 0 if we do not
handle it.  Doubles as the format whitelist: anything returning 0 is rejected
before it can reach the driver.
=================
*/
static int IMG_BlockBytes (unsigned int glformat)
{
	switch (glformat)
	{
	case GL_COMPRESSED_RGB_S3TC_DXT1_EXT:
	case GL_COMPRESSED_RGBA_S3TC_DXT1_EXT:
	case GL_COMPRESSED_RED_RGTC1:
		return 8;

	case GL_COMPRESSED_RGBA_S3TC_DXT3_EXT:
	case GL_COMPRESSED_RGBA_S3TC_DXT5_EXT:
	case GL_COMPRESSED_RG_RGTC2:
	case GL_COMPRESSED_RGBA_BPTC_UNORM:
	case GL_COMPRESSED_SRGB_ALPHA_BPTC_UNORM:
		return 16;
	}

	if (ASTC_IsFormat (glformat))
		return ASTC_BLOCK_BYTES;

	return 0;
}

/*
=================
IMG_FormatHasAlpha

Whether sampling this format can return alpha below 1.0.  Drives TEX_ALPHA on
the resulting texture, which in turn decides the swizzle GL_Upload32's RGBA
path sets by hand (see the GL_TEXTURE_SWIZZLE_A comment in gl_draw.c).
=================
*/
static qboolean IMG_FormatHasAlpha (unsigned int glformat)
{
	switch (glformat)
	{
	case GL_COMPRESSED_RGBA_S3TC_DXT1_EXT:
	case GL_COMPRESSED_RGBA_S3TC_DXT3_EXT:
	case GL_COMPRESSED_RGBA_S3TC_DXT5_EXT:
	case GL_COMPRESSED_RGBA_BPTC_UNORM:
	case GL_COMPRESSED_SRGB_ALPHA_BPTC_UNORM:
		return true;
	}

	if (ASTC_IsFormat (glformat))
		return true;

	return false;
}

/*
=================
IMG_FormatSupported

Whether this GL context can accept the format.  The four families ship
independently: S3TC and ASTC are queried by extension, while RGTC and BPTC are
core from GL 3.0 and 4.2 but absent on the ES tier.  gl_vidsdl.c probes all
four at context creation.
=================
*/
static qboolean IMG_FormatSupported (unsigned int glformat)
{
	switch (glformat)
	{
	case GL_COMPRESSED_RGB_S3TC_DXT1_EXT:
	case GL_COMPRESSED_RGBA_S3TC_DXT1_EXT:
	case GL_COMPRESSED_RGBA_S3TC_DXT3_EXT:
	case GL_COMPRESSED_RGBA_S3TC_DXT5_EXT:
		return gl_have_s3tc;

	case GL_COMPRESSED_RED_RGTC1:
	case GL_COMPRESSED_RG_RGTC2:
		return gl_have_rgtc;

	case GL_COMPRESSED_RGBA_BPTC_UNORM:
	case GL_COMPRESSED_SRGB_ALPHA_BPTC_UNORM:
		return gl_have_bptc;
	}

	if (ASTC_IsFormat (glformat))
		return gl_have_astc;

	return false;
}

/*
=================
IMG_MipBytes

Payload size of one mip level.  Block formats round the dimensions up to a
whole block, so a 1x1 level still costs a full block -- getting this wrong
walks off the end of the file, which is why it is factored out.  S3TC, RGTC,
and BPTC all use 4x4 blocks; ASTC footprints vary from 4x4 to 12x12.
=================
*/
static size_t IMG_MipBytes (unsigned int glformat, int w, int h, int blockbytes)
{
	int	bw = 4, bh = 4;
	size_t	cols, rows;

	ASTC_BlockDims (glformat, &bw, &bh);
	cols = (size_t)((w + bw - 1) / bw);
	rows = (size_t)((h + bh - 1) / bh);

	if (cols < 1) cols = 1;
	if (rows < 1) rows = 1;

	return cols * rows * (size_t)blockbytes;
}

/*
=================
IMG_BuildMipChain

Fill in the mip tables and read the packed DDS chain directly into its
final buffer. The handle is positioned immediately after the header(s).

Returns false if the declared mip chain does not fit in the file -- a
truncated or lying header must not become an out-of-bounds read.
=================
*/
static qboolean IMG_BuildMipChain (imgreplace_t *out, fshandle_t *file, size_t remaining,
				   int nummips, int blockbytes)
{
	int	i;
	int	w = out->width;
	int	h = out->height;
	size_t	total = 0;

	if (nummips < 1)
		nummips = 1;
	if (nummips > IMG_MAX_MIPS)
		nummips = IMG_MAX_MIPS;

	/* First pass: lay out the chain and check it fits. */
	for (i = 0; i < nummips; i++)
	{
		size_t	sz = IMG_MipBytes (out->glformat, w, h, blockbytes);

		out->mipw[i] = w;
		out->miph[i] = h;
		out->mipofs[i] = total;
		out->mipsize[i] = sz;
		total += sz;

		if (w == 1 && h == 1 && i + 1 < nummips)
		{
			/* Header claims more levels than the chain can hold.
			 * Trust the geometry, not the count. */
			nummips = i + 1;
			break;
		}

		w >>= 1; if (w < 1) w = 1;
		h >>= 1; if (h < 1) h = 1;
	}

	if (total > remaining)
		return false;

	out->blocks = (byte *) malloc (total);
	if (!out->blocks)
		return false;

	if (FS_fread (out->blocks, 1, total, file) != total)
	{
		free (out->blocks);
		return false;
	}
	out->nummips = nummips;
	return true;
}

/*
=================
IMG_ReadWholeFile

Slurp a file through the quake filesystem (so pak members work).  Returns the
malloc'd contents and writes the length to *outsize, or NULL.
=================
*/
static byte *IMG_ReadWholeFile (const char *filename, size_t *outsize)
{
	fshandle_t	fh;
	byte	*data;
	long	size;

	/* FS_OpenFileHandle: a KTX replacement shipped in a deflated .pk3
	 * entry has no FILE * to read from.  uhexen2-pzha. */
	size = FS_OpenFileHandle_Silent (filename, &fh, NULL);
	if (size <= 0)
	{
		if (size == 0)
			FS_fclose (&fh);
		return NULL;
	}

	data = (byte *) malloc ((size_t)size);
	if (!data)
	{
		FS_fclose(&fh);
		return NULL;
	}

	if (FS_fread(data, 1, (size_t)size, &fh) != (size_t)size)
	{
		FS_fclose(&fh);
		free (data);
		return NULL;
	}

	FS_fclose(&fh);
	*outsize = (size_t)size;
	return data;
}

/* DDS pixel-format flags we care about */
#define DDPF_ALPHAPIXELS	0x00000001
#define DDPF_FOURCC		0x00000004
#define DDPF_RGB		0x00000040
#define DDSD_PITCH		0x00000008
#define DDSD_DEPTH		0x00800000

/* DDS caps2 bits that mark shapes we refuse */
#define DDSCAPS2_CUBEMAP	0x00000200
#define DDSCAPS2_VOLUME		0x00200000

#define DDS_FOURCC(a,b,c,d)	((unsigned int)(a) | ((unsigned int)(b) << 8) | \
				 ((unsigned int)(c) << 16) | ((unsigned int)(d) << 24))

/*
=================
IMG_DXGIToGL

Map the DXGI format of a DX10-extended DDS onto a GL internal format.
Returns 0 for anything we do not handle.  The _SRGB variants deliberately fall
onto the plain UNORM enums: the engine's lightmap pipeline works in whatever
space the source art is authored in, and silently switching one texture to
sRGB decode would make it disagree with every neighbouring surface.
=================
*/
static unsigned int IMG_DXGIToGL (unsigned int dxgi)
{
	switch (dxgi)
	{
	case 70: case 71: case 72:	/* BC1_TYPELESS / _UNORM / _UNORM_SRGB */
		return GL_COMPRESSED_RGBA_S3TC_DXT1_EXT;
	case 73: case 74: case 75:	/* BC2 */
		return GL_COMPRESSED_RGBA_S3TC_DXT3_EXT;
	case 76: case 77: case 78:	/* BC3 */
		return GL_COMPRESSED_RGBA_S3TC_DXT5_EXT;
	case 79: case 80:		/* BC4_TYPELESS / _UNORM */
		return GL_COMPRESSED_RED_RGTC1;
	case 82: case 83:		/* BC5_TYPELESS / _UNORM */
		return GL_COMPRESSED_RG_RGTC2;
	case 97: case 98: case 99:	/* BC7_TYPELESS / _UNORM / _UNORM_SRGB */
		return GL_COMPRESSED_RGBA_BPTC_UNORM;
	}

	return 0;
}

qboolean IMG_OpenDDS (const char *filename, imgdds_t *dds)
{
	long size = FS_OpenFileHandle_Silent (filename, &dds->file, &dds->path_id);

	if (size < 0)
		return false;
	if ((size_t)size < sizeof(dds->header) ||
	    FS_fread (dds->header, 1, sizeof(dds->header), &dds->file) != sizeof(dds->header) ||
	    IMG_ReadU32 (dds->header) != DDS_FOURCC('D','D','S',' ') ||
	    IMG_ReadU32 (dds->header + 4) != 124)
	{
		FS_fclose (&dds->file);
		return false;
	}
	dds->compressed = (IMG_ReadU32 (dds->header + 80) & DDPF_FOURCC) != 0;
	return true;
}

/* A DDS channel is a contiguous bit field in a little-endian pixel. */
typedef struct
{
	unsigned int shift, max;
} imgchannel_t;

static byte IMG_DDSChannel (unsigned int pixel, imgchannel_t channel)
{
	unsigned int v = (pixel >> channel.shift) & channel.max;

	if (channel.max == 255)
		return (byte)v;
	return (byte)((v * 255ULL + channel.max / 2) / channel.max);
}

/* Decode only the base level. Limit the pitch as well as both dimensions
 * before any allocation; a header must not control a whole-file read. */
static qboolean IMG_ReadRawDDS (imgdds_t *dds, unsigned int width, unsigned int height,
				imgreplace_t *out)
{
	const byte *header = dds->header;
	unsigned int flags = IMG_ReadU32 (header + 8);
	unsigned int pf = IMG_ReadU32 (header + 80);
	unsigned int bits = IMG_ReadU32 (header + 88);
	qboolean alpha = (pf & DDPF_ALPHAPIXELS) != 0;
	unsigned int x, y, i, used = 0, bytes, tight, pitch;
	imgchannel_t channels[4];
	byte *rgba;

	if (width > IMG_MAX_DECODE_DIM || height > IMG_MAX_DECODE_DIM ||
	    (flags & DDSD_DEPTH) || IMG_ReadU32 (header + 24) > 1 ||
	    IMG_ReadU32 (header + 76) != 32 ||
	    (pf != DDPF_RGB && pf != (DDPF_RGB | DDPF_ALPHAPIXELS)) ||
	    (bits != 32 && (bits != 24 || alpha)))
		return false;

	bytes = bits / 8;
	tight = width * bytes;
	pitch = (flags & DDSD_PITCH) ? IMG_ReadU32 (header + 20) : tight;
	if (pitch < tight || pitch > IMG_MAX_DECODE_DIM * 4 ||
	    pitch > ((size_t)dds->file.length - sizeof(dds->header)) / height)
		return false;

	for (i = 0; i < (alpha ? 4u : 3u); i++)
	{
		unsigned int mask = IMG_ReadU32 (header + 92 + i * 4);

		if (!mask || (mask & used) || (bits == 24 && mask > 0xffffff))
			return false;
		used |= mask;
		channels[i].shift = 0;
		while (!(mask & 1))
		{
			mask >>= 1;
			channels[i].shift++;
		}
		if (mask & (mask + 1))
			return false;
		channels[i].max = mask;
	}

	rgba = (byte *) malloc ((size_t)width * height * 4);
	if (!rgba)
		return false;
	for (y = 0; y < height; y++)
	{
		byte *dst = rgba + (size_t)y * width * 4;
		/* Read against the right edge of this output row, so expanding
		 * 24-bit pixels in place never overwrites unread input. */
		byte *src = dst + width * 4 - tight;

		if (FS_fread (src, 1, tight, &dds->file) != tight ||
		    (pitch != tight && FS_fseek (&dds->file, pitch - tight, SEEK_CUR) != 0))
		{
			free (rgba);
			return false;
		}
		for (x = 0; x < width; x++, src += bytes, dst += 4)
		{
			unsigned int pixel = bytes == 4 ? IMG_ReadU32 (src) :
					     (unsigned int)(src[0] | (src[1] << 8) | (src[2] << 16));
			dst[0] = IMG_DDSChannel (pixel, channels[0]);
			dst[1] = IMG_DDSChannel (pixel, channels[1]);
			dst[2] = IMG_DDSChannel (pixel, channels[2]);
			dst[3] = alpha ? IMG_DDSChannel (pixel, channels[3]) : 255;
		}
	}
	memset (out, 0, sizeof(*out));
	out->width = (int)width;
	out->height = (int)height;
	out->has_alpha = alpha;
	out->rgba = rgba;
	return true;
}

/*
=================
IMG_LoadDDS

Parse a DDS container.  Layout: 4-byte magic, 124-byte DDS_HEADER, then either
the payload or -- when the pixel format's fourCC is 'DX10' -- a further 20-byte
DDS_HEADER_DXT10 first.
=================
*/
qboolean IMG_LoadDDS (const char *filename, imgdds_t *dds, imgreplace_t *out)
{
	const byte	*filedata = dds->header;
	size_t		remaining = (size_t)dds->file.length - sizeof(dds->header);
	unsigned int	flags, height, width, mipcount;
	unsigned int	pf_flags, pf_fourcc, caps2;
	unsigned int	glformat = 0;
	int		blockbytes;
	int		nummips;

	/* File offsets, not header-relative: the 124-byte DDS_HEADER starts at 4.
	 *   4 dwSize   8 dwFlags  12 dwHeight  16 dwWidth  20 dwPitchOrLinearSize
	 *  24 dwDepth 28 dwMipMapCount  32..75 dwReserved1[11]
	 *  76 ddspf (32 bytes: 76 dwSize, 80 dwFlags, 84 dwFourCC, 88 dwRGBBitCount,
	 *            92..107 masks)
	 * 108 dwCaps 112 dwCaps2 116 dwCaps3 120 dwCaps4 124 dwReserved2
	 * which puts the payload (or the DX10 header) at 128. */
	flags    = IMG_ReadU32 (filedata + 8);
	height   = IMG_ReadU32 (filedata + 12);
	width    = IMG_ReadU32 (filedata + 16);
	mipcount = IMG_ReadU32 (filedata + 28);

	pf_flags  = IMG_ReadU32 (filedata + 80);
	pf_fourcc = IMG_ReadU32 (filedata + 84);

	caps2 = IMG_ReadU32 (filedata + 112);

	if (width < 1 || height < 1 || width > 32768 || height > 32768)
		return false;

	/* Cube maps and volumes need upload paths we do not have. */
	if (caps2 & (DDSCAPS2_CUBEMAP | DDSCAPS2_VOLUME))
		return false;

	if (!dds->compressed)
		return IMG_ReadRawDDS (dds, width, height, out);

	switch (pf_fourcc)
	{
	case DDS_FOURCC('D','X','T','1'):
		/* BC1 always carries a punch-through alpha bit per block.  Honour
		 * what the file declares rather than always picking the RGBA enum:
		 * an opaque texture whose encoder happened to emit 3-colour blocks
		 * would otherwise sprout transparent texels. */
		glformat = (pf_flags & DDPF_ALPHAPIXELS) ?
			   GL_COMPRESSED_RGBA_S3TC_DXT1_EXT :
			   GL_COMPRESSED_RGB_S3TC_DXT1_EXT;
		break;
	case DDS_FOURCC('D','X','T','3'):
		glformat = GL_COMPRESSED_RGBA_S3TC_DXT3_EXT;
		break;
	case DDS_FOURCC('D','X','T','5'):
		glformat = GL_COMPRESSED_RGBA_S3TC_DXT5_EXT;
		break;
	case DDS_FOURCC('A','T','I','1'):
	case DDS_FOURCC('B','C','4','U'):
		glformat = GL_COMPRESSED_RED_RGTC1;
		break;
	case DDS_FOURCC('A','T','I','2'):
	case DDS_FOURCC('B','C','5','U'):
		glformat = GL_COMPRESSED_RG_RGTC2;
		break;
	case DDS_FOURCC('D','X','1','0'):
	{
		byte dx10[20];

		if (remaining < sizeof(dx10) ||
		    FS_fread (dx10, 1, sizeof(dx10), &dds->file) != sizeof(dx10))
			return false;
		/* DDS_HEADER_DXT10: dxgiFormat, resourceDimension, miscFlag,
		 * arraySize, miscFlags2 */
		glformat = IMG_DXGIToGL (IMG_ReadU32 (dx10));
		if (IMG_ReadU32 (dx10 + 4) != 3)	/* D3D10_RESOURCE_DIMENSION_TEXTURE2D */
			return false;
		if (IMG_ReadU32 (dx10 + 12) > 1)	/* arraySize */
			return false;
		remaining -= sizeof(dx10);
		break;
	}
	}

	if (!glformat)
		return false;

	blockbytes = IMG_BlockBytes (glformat);
	if (!blockbytes)
		return false;

	if (!IMG_FormatSupported (glformat))
	{
		Con_DPrintf ("%s: unsupported compressed format, ignoring\n", filename);
		return false;
	}

	/* DDSD_MIPMAPCOUNT is 0x20000; without it the count field is undefined. */
	nummips = (flags & 0x20000) ? (int)mipcount : 1;
	if (nummips < 1)
		nummips = 1;

	memset (out, 0, sizeof(*out));
	out->width = (int)width;
	out->height = (int)height;
	out->glformat = glformat;
	out->has_alpha = IMG_FormatHasAlpha (glformat);

	if (!IMG_BuildMipChain (out, &dds->file, remaining, nummips, blockbytes))
	{
		Con_DPrintf ("%s: truncated mip chain, ignoring\n", filename);
		memset (out, 0, sizeof(*out));
		return false;
	}

	if (developer.value >= 2)
		Con_Printf ("Loaded compressed texture: %s (%dx%d, %d mips)\n",
			    filename, out->width, out->height, out->nummips);
	return true;
}

/*
=================
IMG_LoadKTX

Parse a KTX 1.1 container.  Unlike DDS, KTX stores the GL internal format
directly, so there is no format table -- but it also prefixes every level with
its own size and pads levels to 4 bytes, so the payload has to be repacked
rather than copied wholesale.
=================
*/
qboolean IMG_LoadKTX (const char *filename, imgreplace_t *out)
{
	static const byte ktx_magic[12] =
		{ 0xAB, 'K', 'T', 'X', ' ', '1', '1', 0xBB, '\r', '\n', 0x1A, '\n' };

	byte		*filedata;
	size_t		filesize = 0;
	unsigned int	endianness, gltype, glformat_in, glinternal;
	unsigned int	width, height, depth, arrayelems, faces, levels, kvbytes;
	size_t		cursor, total;
	int		blockbytes;
	int		i, w, h;

	filedata = IMG_ReadWholeFile (filename, &filesize);
	if (!filedata)
		return false;

	if (filesize < 64 || memcmp (filedata, ktx_magic, 12) != 0)
		goto fail;

	endianness = IMG_ReadU32 (filedata + 12);
	if (endianness != 0x04030201)
		goto fail;		/* byte-swapped KTX: vanishingly rare, not worth the code */

	gltype      = IMG_ReadU32 (filedata + 16);
	glformat_in = IMG_ReadU32 (filedata + 24);
	glinternal  = IMG_ReadU32 (filedata + 28);
	width       = IMG_ReadU32 (filedata + 36);
	height      = IMG_ReadU32 (filedata + 40);
	depth       = IMG_ReadU32 (filedata + 44);
	arrayelems  = IMG_ReadU32 (filedata + 48);
	faces       = IMG_ReadU32 (filedata + 52);
	levels      = IMG_ReadU32 (filedata + 56);
	kvbytes     = IMG_ReadU32 (filedata + 60);

	/* glType and glFormat are both zero exactly when the payload is
	 * compressed; anything else is an uncompressed KTX we do not want. */
	if (gltype != 0 || glformat_in != 0)
		goto fail;

	if (width < 1 || width > 32768 || height < 1 || height > 32768)
		goto fail;
	if (depth > 1 || arrayelems > 1 || faces != 1)
		goto fail;

	blockbytes = IMG_BlockBytes (glinternal);
	if (!blockbytes)
		goto fail;

	if (!IMG_FormatSupported (glinternal))
	{
		Con_DPrintf ("%s: unsupported compressed format, ignoring\n", filename);
		goto fail;
	}

	if (levels < 1)
		levels = 1;		/* 0 means "generate mips"; we just take level 0 */
	if (levels > IMG_MAX_MIPS)
		levels = IMG_MAX_MIPS;

	cursor = 64 + (size_t)kvbytes;
	if (cursor > filesize)
		goto fail;

	memset (out, 0, sizeof(*out));
	out->width = (int)width;
	out->height = (int)height;
	out->glformat = glinternal;
	out->has_alpha = IMG_FormatHasAlpha (glinternal);

	/* First pass: walk the level headers to size the repacked payload and
	 * confirm every level is actually present. */
	total = 0;
	w = (int)width;
	h = (int)height;
	for (i = 0; i < (int)levels; i++)
	{
		unsigned int	imagesize;
		size_t		expect = IMG_MipBytes (glinternal, w, h, blockbytes);

		if (cursor + 4 > filesize)
			goto fail;
		imagesize = IMG_ReadU32 (filedata + cursor);
		cursor += 4;

		if ((size_t)imagesize != expect || cursor + expect > filesize)
			goto fail;

		out->mipw[i] = w;
		out->miph[i] = h;
		out->mipofs[i] = total;
		out->mipsize[i] = expect;
		total += expect;

		cursor += expect;
		cursor = (cursor + 3) & ~(size_t)3;	/* mipPadding */

		if (w == 1 && h == 1)
		{
			levels = (unsigned int)(i + 1);
			break;
		}

		w >>= 1; if (w < 1) w = 1;
		h >>= 1; if (h < 1) h = 1;
	}

	out->blocks = (byte *) malloc (total);
	if (!out->blocks)
		goto fail;
	out->nummips = (int)levels;

	/* Second pass: copy each level into the packed buffer. */
	cursor = 64 + (size_t)kvbytes;
	for (i = 0; i < (int)levels; i++)
	{
		cursor += 4;
		memcpy (out->blocks + out->mipofs[i], filedata + cursor, out->mipsize[i]);
		cursor += out->mipsize[i];
		cursor = (cursor + 3) & ~(size_t)3;
	}

	free (filedata);

	if (developer.value >= 2)
		Con_Printf ("Loaded compressed texture: %s (%dx%d, %d mips)\n",
			    filename, out->width, out->height, out->nummips);
	return true;

fail:
	memset (out, 0, sizeof(*out));
	free (filedata);
	return false;
}
