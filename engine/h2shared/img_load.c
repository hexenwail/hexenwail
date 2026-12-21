/*
 * img_load.c - External image loading (PNG, TGA, JPG, PCX)
 *
 * Supports loading external textures to override internal BSP textures.
 * DDS and KTX are parsed in img_dds.c. At a given path the order is
 * compressed DDS, compressed KTX, raw DDS, PNG, TGA, JPG, PCX.
 * Search order for a world texture is
 *
 *     textures/<mapname>/<texname>.{dds,ktx,png,tga,jpg,pcx}
 *     textures/<mapname>/textures/<texname>.{dds,ktx,png,tga,jpg,pcx}
 *     textures/<texname>.{dds,ktx,png,tga,jpg,pcx}
 *     <texname>.{dds,ktx,png,tga,jpg,pcx}
 *
 * Copyright (C) 2025 uHexen2 project
 */

#include "quakedef.h"
#include "img_load.h"

/* Without a cap a PNG or JPEG header can claim up to 2^24 per side, and
 * stb allocates for it before reading a pixel.  IMG_MAX_DECODE_DIM is set in
 * img_load.h: 8192 on desktop, where gl_sky.c loads 8K PNG skybox faces
 * through IMG_LoadPNG, 4096 in the browser.  #785. */
#define STBI_MAX_DIMENSIONS	IMG_MAX_DECODE_DIM
#define STB_IMAGE_IMPLEMENTATION
#include "stb_image.h"

/* stb_image takes the encoded length as an int, and the whole file is read
 * into memory before it decodes.  256 MiB is already the size of the largest
 * RGBA image the desktop dimension cap admits (8192x8192x4); a larger encoded
 * replacement cannot yield a usable texture and only risks the allocation. */
#define IMG_MAX_STB_FILE_SIZE	(256 * 1024 * 1024)

static byte *IMG_LoadSTB (const char *filename, int *width, int *height, int *has_alpha);

/*
=================
IMG_LoadPCX

Load an 8-bit PCX file and convert to 32-bit RGBA.
Palette index 255 is treated as transparent (alpha = 0).
Returns allocated buffer, caller must free.
=================
*/
byte *IMG_LoadPCX (const char *filename, int *width, int *height)
{
	fshandle_t	fh;
	byte	*rawdata;
	byte	*palette;
	byte	*rgba;
	int		y, i;
	int		x_min, y_min, x_max, y_max;
	int		size, bytes_per_scanline;
	byte	pixel;
	int	run_length;
	int		src;

	size = FS_OpenFileHandle_Silent (filename, &fh, NULL);
	if (size < 0)
		return NULL;

	if (size < 128 + 769)	// minimum: header + 1 pixel + palette
	{
		FS_fclose(&fh);
		return NULL;
	}

	rawdata = (byte *) malloc (size);
	if (!rawdata)
	{
		FS_fclose(&fh);
		return NULL;
	}

	FS_fread(rawdata, 1, size, &fh);
	FS_fclose(&fh);

	// Verify PCX header
	if (rawdata[0] != 0x0A)
	{
		free (rawdata);
		return NULL;
	}

	// Get dimensions
	x_min = rawdata[4] | (rawdata[5] << 8);
	y_min = rawdata[6] | (rawdata[7] << 8);
	x_max = rawdata[8] | (rawdata[9] << 8);
	y_max = rawdata[10] | (rawdata[11] << 8);

	*width = x_max - x_min + 1;
	*height = y_max - y_min + 1;
	bytes_per_scanline = rawdata[66] | (rawdata[67] << 8);

	if (*width <= 0 || *height <= 0 || *width > 4096 || *height > 4096)
	{
		free (rawdata);
		return NULL;
	}

	// Find palette (256-color VGA palette is at end-768, preceded by 0x0C)
	palette = NULL;
	if (size >= 769)
	{
		if (rawdata[size - 769] == 0x0C)
			palette = &rawdata[size - 768];
		else if (size > 769 && rawdata[size - 768] == 0x0C)
			palette = &rawdata[size - 767];
	}

	// If no embedded palette, use the game's palette
	if (!palette)
		palette = (byte *)d_8to24table;	// Use the global palette table

	// Allocate output buffer
	rgba = (byte *) malloc (*width * *height * 4);
	if (!rgba)
	{
		free (rawdata);
		return NULL;
	}

	// Decode RLE image data
	src = 128;	// PCX data starts after 128-byte header

	for (y = 0; y < *height; y++)
	{
		int	x = 0;

		while (x < bytes_per_scanline && src < size - 768)
		{
			pixel = rawdata[src++];

			if ((pixel & 0xC0) == 0xC0)	// RLE run
			{
				run_length = pixel & 0x3F;
				if (src >= size - 768)
					break;
				pixel = rawdata[src++];

				for (i = 0; i < run_length && x < *width; i++)
				{
					int dst_offset = (y * *width + x) * 4;
					if (pixel == 255 && palette != (byte *)d_8to24table)
					{
						// Transparent pixel (index 255)
						rgba[dst_offset + 0] = 0;
						rgba[dst_offset + 1] = 0;
						rgba[dst_offset + 2] = 0;
						rgba[dst_offset + 3] = 0;
					}
					else
					{
						// Use palette color
						unsigned int palcolor;
						if (palette == (byte *)d_8to24table)
							palcolor = d_8to24table[pixel];
						else
						{
							// Embedded palette (RGB bytes)
							int pal_idx = pixel * 3;
							if (pal_idx + 2 < 768)
							{
								rgba[dst_offset + 0] = palette[pal_idx + 0];
								rgba[dst_offset + 1] = palette[pal_idx + 1];
								rgba[dst_offset + 2] = palette[pal_idx + 2];
								rgba[dst_offset + 3] = (pixel == 255) ? 0 : 255;
								x++;
								continue;
							}
							else
								palcolor = d_8to24table[pixel];
						}
						rgba[dst_offset + 0] = (palcolor >> 0) & 0xFF;
						rgba[dst_offset + 1] = (palcolor >> 8) & 0xFF;
						rgba[dst_offset + 2] = (palcolor >> 16) & 0xFF;
						rgba[dst_offset + 3] = (pixel == 255) ? 0 : 255;
					}
					x++;
				}
			}
			else	// Literal pixel
			{
				if (x < *width)
				{
					int dst_offset = (y * *width + x) * 4;
					if (pixel == 255 && palette != (byte *)d_8to24table)
					{
						rgba[dst_offset + 0] = 0;
						rgba[dst_offset + 1] = 0;
						rgba[dst_offset + 2] = 0;
						rgba[dst_offset + 3] = 0;
					}
					else
					{
						unsigned int palcolor;
						if (palette == (byte *)d_8to24table)
							palcolor = d_8to24table[pixel];
						else
						{
							int pal_idx = pixel * 3;
							if (pal_idx + 2 < 768)
							{
								rgba[dst_offset + 0] = palette[pal_idx + 0];
								rgba[dst_offset + 1] = palette[pal_idx + 1];
								rgba[dst_offset + 2] = palette[pal_idx + 2];
								rgba[dst_offset + 3] = (pixel == 255) ? 0 : 255;
								x++;
								continue;
							}
							else
								palcolor = d_8to24table[pixel];
						}
						rgba[dst_offset + 0] = (palcolor >> 0) & 0xFF;
						rgba[dst_offset + 1] = (palcolor >> 8) & 0xFF;
						rgba[dst_offset + 2] = (palcolor >> 16) & 0xFF;
						rgba[dst_offset + 3] = (pixel == 255) ? 0 : 255;
					}
				}
				x++;
			}
		}

		// Skip to next scanline if needed
		while (x < bytes_per_scanline && src < size - 768)
		{
			pixel = rawdata[src++];
			if ((pixel & 0xC0) == 0xC0)
			{
				src++;	// skip the value byte
				x += (pixel & 0x3F);
			}
			else
				x++;
		}
	}

	free (rawdata);
	return rgba;
}

/*
=================
IMG_LoadTGA

Load a TGA file: uncompressed 24/32-bit here, every other type via stb_image.
Returns allocated buffer, caller must free.
=================
*/
byte *IMG_LoadTGA (const char *filename, int *width, int *height, int *has_alpha)
{
	fshandle_t	fh;
	byte	*data;
	byte	*rgba = NULL;
	int		x, y;
	int		id_len, cmap_type, image_type;
	int		img_w, img_h;
	int		bpp, descriptor;
	int		pixel_size;
	int		flip_vert;
	size_t	pixel_bytes;
	long	size;

	size = FS_OpenFileHandle_Silent (filename, &fh, NULL);
	if (size < 0)
		return NULL;

	if (size < 18)
	{
		FS_fclose(&fh);
		return NULL;
	}

	// Read TGA header
	id_len = FS_fgetc(&fh);
	cmap_type = FS_fgetc(&fh);
	image_type = FS_fgetc(&fh);

	// Skip colormap spec (5 bytes) and origin (4 bytes) = 9 bytes total
	FS_fseek(&fh, 9, SEEK_CUR);

	// Now at byte 12: width, height, bpp, descriptor
	img_w = FS_fgetc(&fh); img_w |= FS_fgetc(&fh) << 8;
	img_h = FS_fgetc(&fh); img_h |= FS_fgetc(&fh) << 8;
	bpp = FS_fgetc(&fh);
	descriptor = FS_fgetc(&fh);

	if (img_w <= 0 || img_h <= 0)
	{
		FS_fclose(&fh);
		return NULL;
	}

	*width = img_w;
	*height = img_h;

	/* Uncompressed 24/32-bit truecolour with no colour map is decoded
	 * below.  Anything else -- above all type 10, run-length truecolour, but
	 * also 15/16-bit, grey, colour-mapped, or a type 2 file that carries a
	 * colour map the loop below would read as pixels -- goes to stb_image,
	 * which reads every TGA variant.  620 of the 1522 TGAs in the jsHexen2
	 * retexture pack are type 10, and rejecting them here left those
	 * surfaces on their embedded art with no message.  #785. */
	if (image_type != 2 || cmap_type != 0 || (bpp != 24 && bpp != 32))
	{
		FS_fclose(&fh);
		return IMG_LoadSTB (filename, width, height, has_alpha);
	}

	/* The 4096 cap belongs to this raw decoder and its two full-image
	 * allocations.  It must not run before the routing above: stb_image has
	 * its own dimension cap (IMG_MAX_DECODE_DIM), and applying 4096 first
	 * made large RLE/grey/16-bit/colour-mapped TGAs silently fall back to
	 * embedded art even where stb could decode them. */
	if (img_w > 4096 || img_h > 4096)
	{
		FS_fclose(&fh);
		return NULL;
	}

	pixel_size = bpp / 8;
	flip_vert = !(descriptor & 0x20);	// bit 5 = top-to-bottom

	pixel_bytes = (size_t)img_w * (size_t)img_h * (size_t)pixel_size;
	data = (byte *) malloc (pixel_bytes);
	if (!data)
	{
		FS_fclose(&fh);
		return NULL;
	}

	// Skip image ID and colormap if present
	if (id_len > 0)
		FS_fseek(&fh, id_len, SEEK_CUR);

	/* A truncated file must fail here.  Converting whatever malloc left in
	 * the unread tail would upload uninitialized heap as texture pixels. */
	if (FS_fread(data, 1, pixel_bytes, &fh) != pixel_bytes)
	{
		free (data);
		FS_fclose(&fh);
		return NULL;
	}
	FS_fclose(&fh);

	// Convert to RGBA
	rgba = (byte *) malloc (img_w * img_h * 4);
	if (!rgba)
	{
		free (data);
		return NULL;
	}

	*has_alpha = (bpp == 32);

	for (y = 0; y < img_h; y++)
	{
		int	src_y = flip_vert ? (img_h - 1 - y) : y;

		for (x = 0; x < img_w; x++)
		{
			int	src_offset = (src_y * img_w + x) * pixel_size;
			int	dst_offset = (y * img_w + x) * 4;

			rgba[dst_offset + 0] = data[src_offset + 2];	// BGR -> RGB
			rgba[dst_offset + 1] = data[src_offset + 1];
			rgba[dst_offset + 2] = data[src_offset + 0];
			rgba[dst_offset + 3] = (bpp == 32) ? data[src_offset + 3] : 255;
		}
	}

	free (data);
	return rgba;
}

/*
=================
IMG_LoadSTB

Load any format stb_image decodes (PNG, JPEG) into RGBA.  stb sniffs the
format from the bytes, so the extension only decides which file is opened.
Returns allocated buffer, caller must free.
=================
*/
static byte *IMG_LoadSTB (const char *filename, int *width, int *height, int *has_alpha)
{
	int		channels;
	byte	*rgba;
	fshandle_t	fh;
	byte	*file_data;
	long	size;

	size = FS_OpenFileHandle_Silent (filename, &fh, NULL);
	if (size < 0)
		return NULL;
	if (size == 0 || size > IMG_MAX_STB_FILE_SIZE)
	{
		FS_fclose(&fh);
		return NULL;
	}

	file_data = (byte *) malloc ((size_t)size);
	if (!file_data)
	{
		FS_fclose(&fh);
		return NULL;
	}

	if (FS_fread(file_data, 1, (size_t)size, &fh) != (size_t)size)
	{
		free (file_data);
		FS_fclose(&fh);
		return NULL;
	}
	FS_fclose(&fh);

	rgba = stbi_load_from_memory (file_data, (int)size, width, height, &channels, 4);
	free (file_data);

	if (!rgba)
		return NULL;

	/* channels is the file's own count.  stb 2.30 already counts a tRNS
	 * colour key as an alpha channel (RGB+tRNS reports 4, grey+tRNS 2),
	 * so keyed PNGs get TEX_ALPHA; imgcheck pins that.  #785 */
	*has_alpha = (channels == 4 || channels == 2);
	return rgba;
}

byte *IMG_LoadPNG (const char *filename, int *width, int *height, int *has_alpha)
{
	return IMG_LoadSTB (filename, width, height, has_alpha);
}

/* jsHexen2 packs ship their menu art (gfx/menu/conback, gfx/cport*) and a
 * few effect maps as JPEG.  #785. */
byte *IMG_LoadJPG (const char *filename, int *width, int *height, int *has_alpha)
{
	return IMG_LoadSTB (filename, width, height, has_alpha);
}

/*
=================
IMG_SafeName

Sanitize a texture name for filesystem use: '*' marks liquid textures in the
BSP (e.g. *lowlight) but is not a legal Windows filename character, so it
becomes '#' per Quake convention.
=================
*/
static qboolean IMG_SafeName (char *dst, size_t dstsize, const char *name)
{
	int	i;

	/* A BSP or shader supplies this name. In particular, never let the
	 * bare-name fallback walk outside the gamedir. */
	if (!*name || *name == '/' || strpbrk (name, "\\:") || strstr (name, "../") ||
	    q_strlcpy (dst, name, dstsize) >= dstsize)
		return false;
	for (i = 0; dst[i]; i++)
	{
		if (dst[i] == '*')
			dst[i] = '#';
	}
	return true;
}

/*
=================
IMG_MapBaseName

Reduce a model path ("maps/demo1.bsp") to the bare map name ("demo1") used as
the per-map override directory.  Returns false when there is nothing usable,
in which case the caller simply skips the per-map candidate.
=================
*/
static qboolean IMG_MapBaseName (char *dst, size_t dstsize, const char *modelname)
{
	const char	*slash, *dot;
	size_t		len;

	if (!modelname || !*modelname)
		return false;

	slash = strrchr (modelname, '/');
	slash = slash ? slash + 1 : modelname;

	dot = strrchr (slash, '.');
	len = dot ? (size_t)(dot - slash) : strlen (slash);

	if (len < 1 || len >= dstsize)
		return false;

	memcpy (dst, slash, len);
	dst[len] = '\0';
	return strcmp (dst, ".") && strcmp (dst, "..") && !strpbrk (dst, "\\:");
}

/* Both components are bounded by MAX_QPATH, including for loose paths
 * too long to be stored in a PAK. Reserve the extension as well. */
#define IMG_PATH_SIZE	(2 * MAX_QPATH + sizeof("textures//textures/.png"))
#define IMG_MAX_CANDIDATES	4

static char	img_mapname[MAX_QPATH];
static qboolean	img_mapdir, img_nested;
static qboolean	img_map_external;
static unsigned int img_mapdirs;

static qboolean IMG_MapSubdir (const char *dir)
{
	char	path[IMG_PATH_SIZE];

	q_snprintf (path, sizeof(path), "textures/%s/%s", img_mapname, dir);
	if (FS_DirectoryExists (path))
		return true;
	if (!img_nested)
		return false;
	q_snprintf (path, sizeof(path), "textures/%s/textures/%s", img_mapname, dir);
	return FS_DirectoryExists (path);
}

/* Most installs have no per-map directory. Check once when loading the
 * world (also on vid_restart), not per material, skin, or animation slot.
 * An archive need not ship explicit directory entries. */
unsigned int IMG_SetTextureMap (const char *worldname)
{
	char	path[IMG_PATH_SIZE];

	/* Streamed replacements must follow the same HD setting as textures
	 * loaded immediately. A new map or texture rebuild samples it again. */
	img_map_external = r_external_textures.integer != 0;
	img_mapname[0] = '\0';
	img_mapdir = img_nested = false;
	img_mapdirs = 0;
	if (!IMG_MapBaseName (img_mapname, sizeof(img_mapname), worldname))
		return 0;
	q_snprintf (path, sizeof(path), "textures/%s", img_mapname);
	img_mapdir = FS_DirectoryExists (path);
	if (!img_mapdir)
		return 0;
	img_nested = IMG_MapSubdir ("textures");
	if (IMG_MapSubdir ("models"))
		img_mapdirs |= IMG_MAP_MODELS;
	if (IMG_MapSubdir ("TextEff"))
		img_mapdirs |= IMG_MAP_TEXTEFF;
	return img_mapdirs;
}

/* ASCII, so it needs nothing from common.c. */
static qboolean IMG_DirPrefixNoCase (const char *s, const char *dir)
{
	for ( ; *dir; s++, dir++)
	{
		int	a = (*s >= 'A' && *s <= 'Z') ? *s + ('a' - 'A') : *s;

		if (a != *dir)
			return false;
	}
	return true;
}

/* Keep modern model, effect and UI paths first. Legacy packs also nest
 * those entire paths under the same roots as BSP textures. */
static int IMG_BuildCandidates (const char *name, const char *modelname,
				char paths[IMG_MAX_CANDIDATES][IMG_PATH_SIZE])
{
	char	safename[MAX_QPATH], mapname[MAX_QPATH];
	const char *map = img_mapname;
	qboolean model, effect, direct, permap = img_mapdir, nested = img_nested;
	int	n = 0;

	if (!IMG_SafeName (safename, sizeof(safename), name))
		return 0;
	model = IMG_DirPrefixNoCase (safename, "models/");
	effect = IMG_DirPrefixNoCase (safename, "texteff/");
	direct = model || effect || IMG_DirPrefixNoCase (safename, "gfx/") ||
		 IMG_DirPrefixNoCase (safename, "particles/");
	if (direct)
		q_strlcpy (paths[n++], safename, IMG_PATH_SIZE);

	if (modelname)
	{
		/* A separate brush model can own a different per-BSP pool. */
		if (!IMG_MapBaseName (mapname, sizeof(mapname), modelname))
			permap = nested = false;
		else if (strcmp (mapname, img_mapname))
		{
			map = mapname;
			permap = nested = true;
		}
	}
	else if ((model && !(img_mapdirs & IMG_MAP_MODELS)) ||
		 (effect && !(img_mapdirs & IMG_MAP_TEXTEFF)))
		permap = nested = false;

	if (permap)
		q_snprintf (paths[n++], IMG_PATH_SIZE, "textures/%s/%s", map, safename);
	if (nested)
		q_snprintf (paths[n++], IMG_PATH_SIZE, "textures/%s/textures/%s", map, safename);
	q_snprintf (paths[n++], IMG_PATH_SIZE, "textures/%s", safename);
	if (!direct)
		q_strlcpy (paths[n++], safename, IMG_PATH_SIZE);
	return n;
}

/*
=================
IMG_CompressedFits

Whether any level of the chain is small enough for this GPU to accept.

Block data cannot be resampled the way GL_Upload32 rescales RGBA, so the only
way to fit an oversized compressed texture is to start further down its mip
chain.  A container that ships one huge level and no mips has nowhere to go:
uploading it would fail with GL_INVALID_VALUE and leave the surface black.
Rejecting it here instead lets resolution carry on to the decoded image in the
same directory, which can be rescaled.
=================
*/
static qboolean IMG_CompressedFits (const imgreplace_t *r)
{
	int	i;

	for (i = 0; i < r->nummips; i++)
	{
		if (r->mipw[i] <= gl_max_size && r->miph[i] <= gl_max_size)
			return true;
	}

	return false;
}

enum { IMG_DDS, IMG_KTX, IMG_PNG, IMG_TGA, IMG_JPG, IMG_PCX, IMG_FORMATS };
static const char img_ext[IMG_FORMATS][5] = { ".dds", ".ktx", ".png", ".tga", ".jpg", ".pcx" };

static qboolean IMG_AcceptCompressed (const char *path, imgreplace_t *out)
{
	if (IMG_CompressedFits (out))
		return true;
	Con_DPrintf ("%s: no mip level fits %d texels, ignoring\n", path, (int)gl_max_size);
	IMG_FreeReplacement (out);
	return false;
}

static qboolean IMG_TryKTX (const char *path, imgreplace_t *out)
{
	return IMG_LoadKTX (path, out) && IMG_AcceptCompressed (path, out);
}

static qboolean IMG_TryFile (char *path, int format, qboolean allow_compressed, imgreplace_t *out)
{
	int	alpha;

	switch (format)
	{
	case IMG_DDS:
	{
		imgdds_t dds;
		qboolean loaded;

		if (!IMG_OpenDDS (path, &dds))
			return false;
		/* Resolve a raw DDS after a supported KTX at this exact priority.
		 * Keep the handle open so a deflated DDS is inflated only once. */
		if (!dds.compressed && allow_compressed)
		{
			unsigned int id;
			char *ext = strrchr (path, '.');

			memcpy (ext, img_ext[IMG_KTX], sizeof(img_ext[IMG_KTX]));
			if (FS_FileExists (path, &id) && id == dds.path_id &&
			    IMG_TryKTX (path, out))
			{
				FS_fclose (&dds.file);
				return true;
			}
			memcpy (ext, img_ext[IMG_DDS], sizeof(img_ext[IMG_DDS]));
		}
		loaded = (!dds.compressed || allow_compressed) && IMG_LoadDDS (path, &dds, out);
		FS_fclose (&dds.file);
		return loaded && (!dds.compressed || IMG_AcceptCompressed (path, out));
	}
	case IMG_KTX:
		return IMG_TryKTX (path, out);
	case IMG_PNG:
		out->rgba = IMG_LoadPNG (path, &out->width, &out->height, &alpha);
		break;
	case IMG_TGA:
		out->rgba = IMG_LoadTGA (path, &out->width, &out->height, &alpha);
		break;
	case IMG_JPG:
		out->rgba = IMG_LoadJPG (path, &out->width, &out->height, &alpha);
		break;
	default:
		out->rgba = IMG_LoadPCX (path, &out->width, &out->height);
		alpha = 1;	/* PCX index 255 */
		break;
	}
	if (!out->rgba)
		return false;
	out->has_alpha = alpha ? true : false;
	return true;
}

/*
=================
IMG_LogReplacement

Name the file a texture actually came from.

An external image silently displaces whatever the BSP or MDL embedded, and
nothing downstream can say which file won -- so a bad pack presents exactly
like a renderer bug.  uhexen2-nqwl spent a full RenderDoc capture teardown
proving that a black slime surface was a near-black #lowlight6.tga sitting in
the game's own pack; this one line would have named it in seconds.

Con_DPrintf, so an ordinary session stays silent and a field tester can be
asked for a `developer 1` log instead of a capture.  Deliberately reports
only -- rejecting a replacement that "looks wrong" would be a heuristic
overriding legitimate authoring, and dark or low-res replacements are both
legal.  uhexen2-0q4f.
=================
*/
static void IMG_LogReplacement (const char *name, const char *path,
				int width, int height, qboolean compressed)
{
	Con_DPrintf ("IMG: \"%s\" replaced by %s (%dx%d%s)\n",
		     name, path, width, height, compressed ? ", compressed" : "");
}

/* Whether any searchpath has the directory a candidate sits in (#1225).  A
 * file can only exist where its directory does, so a candidate under a
 * directory no searchpath has is skipped instead of being probed in every
 * format, in every searchpath.  Asked of FS_DirectoryExists once per
 * directory per lookup batch, then remembered for the rest of the batch.
 * Only when the search runs inside a longer batch (a model, a loading
 * plaque): a "no" scans every archive's names, which pays for itself across a
 * load's hundreds of searches but not for one HUD pic, so a lone search
 * probes every candidate as before. */
#define IMG_DIRCACHE	64
static struct { char dir[IMG_PATH_SIZE]; qboolean exists; } img_dirs[IMG_DIRCACHE];
static int		img_numdirs;
static unsigned int	img_dirgen;
static qboolean		img_dirskip;	/* set around a search in an outer batch */

static qboolean IMG_CandidateDirExists (const char *path)
{
	char		dir[IMG_PATH_SIZE];
	const char	*slash = strrchr (path, '/');
	unsigned int	gen = FS_LookupBatchGeneration ();
	qboolean	exists;
	int		i;

	if (!img_dirskip || !gen || !slash)
		return true;
	q_strlcpy (dir, path, (size_t)(slash - path) + 1);
	if (gen != img_dirgen)
	{
		img_dirgen = gen;
		img_numdirs = 0;
	}
	for (i = 0; i < img_numdirs; i++)
	{
		if (!strcmp (img_dirs[i].dir, dir))
			return img_dirs[i].exists;
	}
	exists = FS_DirectoryExists (dir);
	if (img_numdirs < IMG_DIRCACHE)
	{
		q_strlcpy (img_dirs[img_numdirs].dir, dir, IMG_PATH_SIZE);
		img_dirs[img_numdirs++].exists = exists;
	}
	return exists;
}

/* Search by gamedir, then by layout, then by format. path_id is shared
 * by a gamedir's loose files and archives; normal VFS precedence decides
 * between copies of the same file. Only a layered install needs a stat
 * before decoding. Defer lower gamedirs' hits in stable priority order so
 * a mod's fallback can win without inflating or decoding the base art. */
static qboolean IMG_FindReplacement (const char *name, const char *modelname,
				     qboolean allow_compressed, imgreplace_t *out)
{
	struct hit { unsigned int id; int base, format; };
	struct hit deferred[IMG_MAX_CANDIDATES * IMG_FORMATS];
	char	paths[IMG_MAX_CANDIDATES][IMG_PATH_SIZE], *path;
	size_t	len[IMG_MAX_CANDIDATES];
	unsigned int top = FS_GetGamedirPathID ();
	int	n, i, j, format, count = 0;

	n = IMG_BuildCandidates (name, modelname, paths);
	for (i = 0; i < n; i++)
	{
		path = paths[i];
		len[i] = strlen (path);
		if (!IMG_CandidateDirExists (path))
			continue;
		for (format = IMG_DDS; format < IMG_FORMATS; format++)
		{
			if (format == IMG_KTX && !allow_compressed)
				continue;
			memcpy (path + len[i], img_ext[format], sizeof(img_ext[format]));
			if (top > 1)
			{
				unsigned int id;

				if (!FS_FileExists (path, &id))
					continue;
				if (id < top)
				{
					for (j = count++; j > 0 && deferred[j-1].id < id; j--)
						deferred[j] = deferred[j-1];
					deferred[j].id = id;
					deferred[j].base = i;
					deferred[j].format = format;
					continue;
				}
			}
			if (IMG_TryFile (path, format, allow_compressed, out))
				goto found;
		}
	}
	for (j = 0; j < count; j++)
	{
		i = deferred[j].base;
		format = deferred[j].format;
		path = paths[i];
		memcpy (path + len[i], img_ext[format], sizeof(img_ext[format]));
		if (IMG_TryFile (path, format, allow_compressed, out))
			goto found;
	}
	memset (out, 0, sizeof(*out));
	return false;

found:
	if (name[0] == '{')
		out->has_alpha = true;
	IMG_LogReplacement (name, path, out->width, out->height, out->blocks != NULL);
	return true;
}

/* One search, its many misses answered from one look at each directory. */
static qboolean IMG_FindReplacementBatched (const char *name, const char *modelname,
					    qboolean allow_compressed, imgreplace_t *out)
{
	qboolean	found;

	img_dirskip = FS_LookupBatchGeneration () != 0;
	FS_LookupBatchBegin ();
	found = IMG_FindReplacement (name, modelname, allow_compressed, out);
	FS_LookupBatchEnd ();
	img_dirskip = false;
	return found;
}

qboolean IMG_LoadReplacement (const char *name, const char *modelname,
			      qboolean allow_compressed, imgreplace_t *out)
{
	memset (out, 0, sizeof(*out));

	/* A '{' name is alpha-tested by definition, so it never wants a
	 * block-compressed source whatever the caller passed.  uhexen2-r7zu. */
	if (name[0] == '{')
		allow_compressed = false;

	/* This gate was r_texture_external, which used to cover only the Quake II
	 * .wal loader that h2config.h #undefs -- a dead cvar whose name promised
	 * exactly the feature people ask about, defaulting to 0.  uhexen2-dbnh
	 * gave it teeth and raised the default, but it was CVAR_ARCHIVE, so every
	 * config.cfg already holding the old meaningless 0 silently lost every
	 * replacement texture in that gamedir.  Renamed here, because an archived
	 * value cannot be told apart from a deliberate one.  uhexen2-yz1b */
	if (!(img_mapname[0] ? img_map_external : r_external_textures.integer))
	{
		/* Say so, once.  The predecessor of this cvar spent seven months
		 * silently refusing every replacement pack on installs whose
		 * config.cfg had archived a then-meaningless 0, and the absence of
		 * any message is what made that expensive to diagnose rather than
		 * the value itself.  uhexen2-yz1b */
		static qboolean	told = false;

		if (!told)
		{
			told = true;
			Con_Printf ("r_external_textures is 0: replacement textures are disabled,\n"
				    "  so models and world textures will use their embedded art.\n"
				    "  Set r_external_textures 1 to load an installed HD pack.\n");
		}
		return false;
	}

	return IMG_FindReplacementBatched (name, modelname, allow_compressed, out);
}

/*
=================
IMG_ReplacementHasSoftAlpha

True when a decoded replacement carries an authored translucency ramp rather
than a cutout mask.

The test is deliberately narrow, because getting it wrong in the permissive
direction turns a cutout into a blended surface and changes how it sorts.  A
cutout -- foliage, a grate, a fence -- is mostly solid interior with a thin
antialiased rim, so it has a large population at alpha 255.  An authored
translucent skin has the opposite shape: most texels partially transparent and
essentially nothing fully opaque.  Requiring both conditions separates them
with a wide margin rather than a tuned cutoff.  SoT's mist reads 85% partial /
0% opaque; a cutout reads a few percent partial against a solid core.

Compressed containers are not inspected -- there are no texels to count until
the codec runs -- so those keep the cutout treatment they had.  In practice the
caller has already declined compression for anything it means to alpha-test.
uhexen2-5zv5.
=================
*/
qboolean IMG_ReplacementHasSoftAlpha (const imgreplace_t *r)
{
	int	i, n, partial = 0, opaque = 0;

	if (!r || !r->rgba || !r->has_alpha)
		return false;

	n = r->width * r->height;
	if (n <= 0)
		return false;

	for (i = 0; i < n; i++)
	{
		byte a = r->rgba[i*4 + 3];
		if (a == 255)
			opaque++;
		else if (a != 0)
			partial++;
	}

	return (partial * 10 >= n) && (opaque * 20 <= n);
}

/*
=================
IMG_LoadReplacementGlow

Resolve the fullbright sidecar for a texture.

The engine's own fullbright masks come from palette indices >= vid.fullbright,
which an RGBA replacement no longer has -- so once a texture is replaced, its
glow can only come from a companion file.  Without this, dropping a HD pack in
puts out every torch, rune and monster eye in the game (uhexen2-0vgo.1).

_glow is our name; _luma is what FTE and DarkPlaces packs ship.  Both are
accepted so an existing pack works unmodified.  (jsHexen2 has no glow
sidecar at all: its 1.21 binary references neither suffix.  #785.)
=================
*/
qboolean IMG_LoadReplacementGlow (const char *name, const char *modelname, imgreplace_t *out)
{
	char	buf[MAX_QPATH];

	/* Compression stays allowed on a glow sidecar even when its parent is
	 * alpha-tested: the mask is sampled for an ADDITIVE pass, never for an
	 * alpha test, so a block-interpolated edge dims a fringe rather than
	 * punching a ragged hole in the silhouette.  uhexen2-r7zu. */
	q_snprintf (buf, sizeof(buf), "%s_glow", name);
	if (IMG_LoadReplacement (buf, modelname, true, out))
		return true;

	q_snprintf (buf, sizeof(buf), "%s_luma", name);
	return IMG_LoadReplacement (buf, modelname, true, out);
}

/*
=================
IMG_HeightToNormal

Convert a decoded greyscale height map in place into a tangent-space normal
map, keeping the height in the alpha channel.

This exists because _bump ships a HEIGHT field, not a normal, and the shader
wants a normal.  DarkPlaces does the same conversion at load
(Mod_LoadTextures -> the "bumpmap" branch) rather than asking pack authors to
pre-convert, and packs in the wild rely on that -- a _bump-only pack is common
because height maps are what a painter naturally produces.

Central-difference rather than a full Sobel: the 3x3 Sobel's diagonal taps buy
nothing on a field that is already a low-frequency height, and the 4-tap form
keeps this O(n) with two texel reads per axis.  Wrap-around addressing, because
a world texture tiles -- clamping would put a seam of flat normal down two
edges of every wall.

The alpha channel keeps the original height.  DarkPlaces documents that
convention (darkplaces.txt:212-235: "_norm ... alpha channel may carry bumpmap
height for offset/relief mapping"), so preserving it here means a later offset
or relief mapping pass needs no second sidecar, and a real _norm file that
already carries height in alpha takes the same path.
=================
*/
/* Height-to-normal gradient gain.  A central difference over adjacent texels
 * gets weaker as a height map gets bigger -- the same relief spread over more
 * texels means a smaller step between neighbours -- so the raw slope alone
 * produces almost-flat normals on the 512px maps packs actually ship.
 * DarkPlaces solves it with r_shadow_bumpscale_bumpmap, default 4; matching
 * that number is what makes a DP-authored _bump look here the way its author
 * saw it.  Relief strength stays adjustable at runtime through
 * r_normalmap_intensity, which scales the decoded normal in the shader --
 * doing it there rather than here means the knob is live instead of needing
 * a map reload to re-convert. */
#define IMG_BUMPSCALE	4.0f

static void IMG_HeightToNormal (byte *rgba, int width, int height, float scale)
{
	byte	*out;
	int	x, y;

	if (width < 2 || height < 2)
		return;		/* no gradient to take */

	out = (byte *) malloc ((size_t)width * height * 4);
	if (!out)
		return;		/* leave the height map alone rather than half-convert */

	for (y = 0; y < height; y++)
	{
		int	yn = (y - 1 + height) % height;
		int	yp = (y + 1) % height;

		for (x = 0; x < width; x++)
		{
			int	xn = (x - 1 + width) % width;
			int	xp = (x + 1) % width;
			const byte *l = rgba + (((size_t)y  * width + xn) * 4);
			const byte *r = rgba + (((size_t)y  * width + xp) * 4);
			const byte *u = rgba + (((size_t)yn * width + x ) * 4);
			const byte *d = rgba + (((size_t)yp * width + x ) * 4);
			const byte *c = rgba + (((size_t)y  * width + x ) * 4);
			byte	*o = out + (((size_t)y * width + x) * 4);
			float	hl, hr, hu, hd, nx, ny, nz, inv;

			/* Rec.601 luma.  A height map is normally already grey,
			 * but a pack that saved one as a colour PNG must not
			 * come out with a different relief per channel. */
			hl = (0.299f*l[0] + 0.587f*l[1] + 0.114f*l[2]) * (1.0f/255.0f);
			hr = (0.299f*r[0] + 0.587f*r[1] + 0.114f*r[2]) * (1.0f/255.0f);
			hu = (0.299f*u[0] + 0.587f*u[1] + 0.114f*u[2]) * (1.0f/255.0f);
			hd = (0.299f*d[0] + 0.587f*d[1] + 0.114f*d[2]) * (1.0f/255.0f);

			/* Gradient points downhill, so the surface normal takes
			 * its negation in X and Y.  scale sets how pronounced
			 * the relief is; 1.0 keeps the raw slope. */
			nx = -(hr - hl) * scale;
			ny = -(hd - hu) * scale;
			nz = 1.0f;

			inv = 1.0f / sqrt (nx*nx + ny*ny + nz*nz);
			nx *= inv; ny *= inv; nz *= inv;

			/* Encode [-1,1] -> [0,255]. */
			o[0] = (byte) q_max (0, q_min (255, (int)((nx * 0.5f + 0.5f) * 255.0f + 0.5f)));
			o[1] = (byte) q_max (0, q_min (255, (int)((ny * 0.5f + 0.5f) * 255.0f + 0.5f)));
			o[2] = (byte) q_max (0, q_min (255, (int)((nz * 0.5f + 0.5f) * 255.0f + 0.5f)));
			o[3] = (byte) q_max (0, q_min (255, (int)((0.299f*c[0] + 0.587f*c[1] + 0.114f*c[2]) + 0.5f)));
		}
	}

	memcpy (rgba, out, (size_t)width * height * 4);
	free (out);
}

/*
=================
IMG_LoadReplacementNormal

Resolve the normal-map sidecar for a texture: <name>_norm, else <name>_bump
converted from height.

The precedence is not ours to choose.  DarkPlaces documents it
(darkplaces.txt:212-235) and FTE follows it: _norm is a real normal map and
wins outright; _bump is a height map and is "not loaded if a normal map is
present".  Every pack in the wild was authored against that rule, so probing
_bump first -- or merging the two -- would render existing packs wrong.

_norm takes the compressed path.  Block compression of a normal map is
lossier than of a diffuse (the codec interpolates X and Y independently and
the result is no longer unit length), but the shader renormalises, and
declining a DDS the pack deliberately shipped would cost four times the VRAM
to second-guess the author.  _bump cannot: the height-to-normal conversion
needs texels, and a block payload has none until the driver has it.
=================
*/
qboolean IMG_LoadReplacementNormal (const char *name, const char *modelname, imgreplace_t *out)
{
	char	buf[MAX_QPATH];

	q_snprintf (buf, sizeof(buf), "%s_norm", name);
	if (IMG_LoadReplacement (buf, modelname, true, out))
		return true;

	q_snprintf (buf, sizeof(buf), "%s_bump", name);
	if (!IMG_LoadReplacement (buf, modelname, false, out))
		return false;

	/* allow_compressed was false, so this is decoded RGBA by construction.
	 * Assert the invariant rather than trusting it: a future change to
	 * IMG_LoadReplacement that returned blocks here would otherwise walk
	 * a NULL rgba. */
	if (!out->rgba)
	{
		IMG_FreeReplacement (out);
		return false;
	}

	IMG_HeightToNormal (out->rgba, out->width, out->height, IMG_BUMPSCALE);
	out->has_alpha = true;		/* alpha now carries height */
	return true;
}

/*
=================
IMG_LoadReplacementSpecular

Packed occlusion, roughness and metallic share a sampler with legacy gloss.
Try the complete replacement search for each suffix, including compressed
containers. A name can fit _orm but not _gloss; never probe a partial suffix.
=================
*/
qboolean IMG_LoadReplacementSpecular (const char *name, const char *modelname,
				     imgreplace_t *out, qboolean *orm)
{
	char	buf[MAX_QPATH];

	*orm = false;
	if (q_snprintf (buf, sizeof(buf), "%s_orm", name) >= (int)sizeof(buf))
	{
		memset (out, 0, sizeof(*out));
		return false;
	}
	if (IMG_LoadReplacement (buf, modelname, true, out))
	{
		*orm = true;
		return true;
	}

	if (q_snprintf (buf, sizeof(buf), "%s_gloss", name) >= (int)sizeof(buf))
		return false;
	return IMG_LoadReplacement (buf, modelname, true, out);
}

/*
=================
IMG_LoadSpriteFrameReplacement

Resolve a replacement for one .spr frame: "models/bspark.spr" frame 3 is
models/bspark_3.<ext>.  A frame inside a group is numbered framenum*100+i by
Mod_LoadSpriteGroup, the GLQuake numbering jsHexen2 kept, so its packs name
group members the same way.

This is the jsHexen2 layout (#785), and it mirrors the alias skin naming --
the model path with its extension dropped, then _<index> -- so one rule
covers every models/ replacement a pack ships.  Decoded only: sprite frames
are alpha-tested, see IMG_LoadReplacement.
=================
*/
qboolean IMG_LoadSpriteFrameReplacement (const char *modelname, int framenum, imgreplace_t *out)
{
	char		name[MAX_QPATH];
	const char	*slash, *dot;
	size_t		len;

	slash = strrchr (modelname, '/');
	dot = strrchr (slash ? slash : modelname, '.');
	len = dot ? (size_t)(dot - modelname) : strlen (modelname);
	if (len >= sizeof(name))
	{
		memset (out, 0, sizeof(*out));
		return false;
	}

	memcpy (name, modelname, len);
	/* Reject a suffix that does not fit whole: probing the truncated name
	 * would look for a different frame's replacement. */
	if (q_snprintf (name + len, sizeof(name) - len, "_%i", framenum) >=
	    (int)(sizeof(name) - len))
	{
		memset (out, 0, sizeof(*out));
		return false;
	}
	return IMG_LoadReplacement (name, NULL, false, out);
}

/*
=================
IMG_LoadSkyReplacement

Resolve replacements for both layers of a classic scrolling sky:
<skyname>_solid behind and <skyname>_alpha in front, each through the usual
per-map-then-shared search, e.g. textures/village1/sky001_alpha.tga.

Both or neither.  A lone layer cannot be paired with half of the embedded
256x128 miptex without a scale mismatch between the two, and jsHexen2 -- whose
packs this layout comes from -- drops the pair the same way when either file
is missing.  Its packs rely on that together with the shared fallback: a
per-map directory may ship only the _alpha layer and take _solid from
textures/.  #785.

Decoded only: the layers are uploaded unmipped, like the embedded sky.
=================
*/
qboolean IMG_LoadSkyReplacement (const char *skyname, const char *modelname,
				 imgreplace_t *solid, imgreplace_t *alpha)
{
	char	buf[MAX_QPATH];

	memset (solid, 0, sizeof(*solid));
	memset (alpha, 0, sizeof(*alpha));

	/* Both suffixes are six bytes.  Reject a sky name they cannot join
	 * whole rather than probing a truncated layer name. */
	if (strlen (skyname) + strlen ("_solid") >= sizeof(buf))
		return false;

	q_snprintf (buf, sizeof(buf), "%s_solid", skyname);
	if (!IMG_LoadReplacement (buf, modelname, false, solid))
		return false;

	q_snprintf (buf, sizeof(buf), "%s_alpha", skyname);
	if (!IMG_LoadReplacement (buf, modelname, false, alpha))
	{
		IMG_FreeReplacement (solid);
		return false;
	}

	return true;
}

/*
=================
IMG_AverageOpaqueColor

Mean colour of the texels that are not fully transparent, 0..1 per channel:
the r_fastsky fill for a replaced sky front layer, the same statistic
R_InitSky takes from the embedded one (index 0 transparent).  False, with
rgb untouched, for a compressed image or one with no visible texel.
=================
*/
qboolean IMG_AverageOpaqueColor (const imgreplace_t *r, float rgb[3])
{
	double	sum[3] = { 0.0, 0.0, 0.0 };
	long	i, n, count = 0;

	if (!r->rgba)
		return false;

	n = (long) r->width * r->height;
	for (i = 0; i < n; i++)
	{
		const byte	*px = r->rgba + i * 4;

		if (px[3] == 0)
			continue;
		sum[0] += px[0];
		sum[1] += px[1];
		sum[2] += px[2];
		count++;
	}
	if (count == 0)
		return false;

	rgb[0] = (float)(sum[0] / (count * 255.0));
	rgb[1] = (float)(sum[1] / (count * 255.0));
	rgb[2] = (float)(sum[2] / (count * 255.0));
	return true;
}

/*
=================
IMG_FreeReplacement
=================
*/
void IMG_FreeReplacement (imgreplace_t *r)
{
	if (!r)
		return;

	if (r->rgba)
		free (r->rgba);
	if (r->blocks)
		free (r->blocks);

	memset (r, 0, sizeof(*r));
}

/*
=================
IMG_LoadExternalTexture

Decoded-only replacement lookup, for callers that cannot use a compressed
source: the 2D/HUD pics and the particle sprite, which are uploaded without
mipmaps and are exactly the surfaces block compression damages most.

Returns allocated RGBA buffer, caller must free after uploading to GL.
=================
*/
byte *IMG_LoadExternalTexture (const char *name, int *width, int *height, qboolean *has_alpha)
{
	imgreplace_t	rep = {0};
	qboolean	found;

	*has_alpha = false;
	found = IMG_FindReplacementBatched (name, NULL, false, &rep);
	if (!found)
		return NULL;
	*width = rep.width;
	*height = rep.height;
	*has_alpha = rep.has_alpha;
	return rep.rgba;
}
