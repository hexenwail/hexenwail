/*
 * img_load.h - External image loading interface
 */

#ifndef __IMG_LOAD_H
#define __IMG_LOAD_H

#include "quakedef.h"

/* Upper bound on mip levels carried by a block-compressed container.
 * 16 covers 32768x32768, far past anything gl_max_size will accept. */
#define IMG_MAX_MIPS	16

/* Largest raw DDS or PNG/JPEG (STBI_MAX_DIMENSIONS) side to decode. A worst
 * case 8192x8192 decode peaks above 512 MiB, which the browser build's 2 GB
 * heap cannot spare, so the web gets the 4096 that TGA and PCX already use.
 * #ifndef so a test can build the other value. */
#ifndef IMG_MAX_DECODE_DIM
#if defined(__EMSCRIPTEN__)
#define IMG_MAX_DECODE_DIM	4096
#else
#define IMG_MAX_DECODE_DIM	8192
#endif
#endif

/* Set the BSP whose directory also supplies model and effect fallbacks.
 * NULL clears it. The return bits identify caches that can vary by map. */
#define IMG_MAP_MODELS		(1u << 0)
#define IMG_MAP_TEXTEFF		(1u << 1)
unsigned int IMG_SetTextureMap (const char *worldname);

/*
 * A replacement image resolved from disk.  Exactly one of rgba / blocks is
 * non-NULL: rgba for decoded images, blocks for a pre-compressed DDS or
 * KTX container whose block payload is handed to the driver untouched.
 *
 * Free with IMG_FreeReplacement(), never free() the members directly.
 */
typedef struct imgreplace_s
{
	int		width, height;		/* dimensions of mip 0 */
	qboolean	has_alpha;

	byte		*rgba;			/* width*height*4, or NULL */

	byte		*blocks;		/* all mips back to back, or NULL */
	unsigned int	glformat;		/* GL internal format for blocks */
	int		nummips;		/* levels present in blocks */
	int		mipw[IMG_MAX_MIPS];
	int		miph[IMG_MAX_MIPS];
	size_t		mipofs[IMG_MAX_MIPS];	/* offset into blocks */
	size_t		mipsize[IMG_MAX_MIPS];
} imgreplace_t;

/*
 * Resolve within the highest-priority gamedir first. Prefer a per-map
 * override over the shared pool, and compressed over decoded in each.
 * modelname is the owning BSP's path (e.g. "maps/demo1.bsp"); NULL uses
 * the current world for the legacy per-map fallbacks.
 *
 * Pass allow_compressed = false for a texture the engine will alpha-test.
 * BC1/BC3/BC7 interpolate alpha inside each 4x4 block, so a cutout mask comes
 * back out of the codec with intermediate values along every edge and the
 * alpha test cuts a ragged line through them -- the fringing Ironwail 1011ff8
 * and 74d8e74 avoid by never compressing these.  The engine cannot re-encode
 * what the pack shipped, so the only lever is to decline the container and
 * take the decoded image instead; that decision has to happen here, because
 * this is the last point where the decoded alternative is still reachable.
 * A '{' fence name is recognized without being told.  uhexen2-r7zu.
 *
 * Returns false and clears *out when nothing usable is found.
 */
qboolean IMG_LoadReplacement (const char *name, const char *modelname,
			      qboolean allow_compressed, imgreplace_t *out);

/*
 * True when a decoded replacement carries an authored translucency ramp rather
 * than a cutout mask: most texels partially transparent and essentially none
 * fully opaque.  Lets an EF_HOLEY model whose replacement skin is really soft
 * escape the binarize-and-alpha-test cutout path.  False for compressed
 * containers, which have no texels to count yet.  uhexen2-5zv5.
 */
qboolean IMG_ReplacementHasSoftAlpha (const imgreplace_t *r);

/* Same, for the fullbright/glow sidecar of a texture: <name>_glow, then
 * <name>_luma.  Kept separate so callers do not have to build the suffix. */
qboolean IMG_LoadReplacementGlow (const char *name, const char *modelname, imgreplace_t *out);

/* Normal-map sidecar: <name>_norm, else <name>_bump converted from height.
 * The order is DarkPlaces' documented precedence (darkplaces.txt:212-235),
 * which FTE follows and every pack in the wild was authored against -- _norm
 * is a real normal map and wins outright, _bump is a height field and is only
 * consulted when no normal map exists.  On the _bump path the height is
 * converted in place and kept in the alpha channel. */
qboolean IMG_LoadReplacementNormal (const char *name, const char *modelname, imgreplace_t *out);

/* Prefer packed occlusion/roughness/metallic (_orm) to a legacy _gloss
 * mask. *orm is true only when the packed map was loaded. */
qboolean IMG_LoadReplacementSpecular (const char *name, const char *modelname,
				     imgreplace_t *out, qboolean *orm);

/* Sprite frame: models/<sprite>_<framenum>, the .spr extension dropped.
 * Group members are framenum*100+i.  Decoded only. */
qboolean IMG_LoadSpriteFrameReplacement (const char *modelname, int framenum, imgreplace_t *out);

/* Classic sky layers: <skyname>_solid and <skyname>_alpha, per-map then
 * shared.  True only when both resolve; on false neither is allocated. */
qboolean IMG_LoadSkyReplacement (const char *skyname, const char *modelname,
				 imgreplace_t *solid, imgreplace_t *alpha);

/* Mean 0..1 colour of the texels with non-zero alpha; false for a compressed
 * image or a fully transparent one (the r_fastsky fill of a replaced sky). */
qboolean IMG_AverageOpaqueColor (const imgreplace_t *r, float rgb[3]);

void IMG_FreeReplacement (imgreplace_t *r);

/* Load external texture with automatic format detection (raw DDS/PNG/TGA/JPG/PCX).
 * Returns allocated RGBA buffer, caller must free().
 * Retained for the 2D/HUD and particle callers, which never want a
 * block-compressed source. */
byte *IMG_LoadExternalTexture (const char *name, int *width, int *height, qboolean *has_alpha);

// Individual format loaders (also available for direct use)
byte *IMG_LoadPCX (const char *filename, int *width, int *height);
byte *IMG_LoadTGA (const char *filename, int *width, int *height, int *has_alpha);
byte *IMG_LoadPNG (const char *filename, int *width, int *height, int *has_alpha);
byte *IMG_LoadJPG (const char *filename, int *width, int *height, int *has_alpha);

/* Inspect just the DDS header before choosing between it and a compressed
 * KTX. On success the caller closes file after reading or declining it. */
typedef struct
{
	fshandle_t	file;
	unsigned int	path_id;
	qboolean	compressed;
	byte		header[128];
} imgdds_t;

qboolean IMG_OpenDDS (const char *filename, imgdds_t *dds);
qboolean IMG_LoadDDS (const char *filename, imgdds_t *dds, imgreplace_t *out);
qboolean IMG_LoadKTX (const char *filename, imgreplace_t *out);

#endif /* __IMG_LOAD_H */
