/* diff_harness.c -- bit-for-bit C vs Rust differential oracle for md5mesh.
 *
 * Compiles engine/h2shared/md5mesh.c under C_MD5_LoadMesh and links directly
 * against engine_rs (--features md5mesh), comparing:
 *   - struct sizes and key field offsets via _Static_assert
 *   - hunk bytes, out_mins/out_maxs, FS_LoadMallocFile path, Mod_LoadMeshSkin
 *     arguments, and CON_Printf routing flags + formatted output across
 *     test.{md5mesh,md5anim}, chain.{md5mesh,md5anim}, md5check seam/CRLF cases,
 *     multi-mesh/multi-frame/5+ weight normalization, bad parent indices,
 *     bounds/overflow/truncation, hunk/malloc/calloc failures, and randomized
 *     meshes + animations.
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 */

#include <limits.h>
#include <math.h>
#include <stdarg.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

typedef unsigned char byte;
typedef unsigned int GLuint;
typedef int qboolean;
typedef float vec_t;
typedef vec_t vec3_t[3];
#ifndef true
#define true 1
#endif
#ifndef false
#define false 0
#endif

#define MAX_QPATH	64
#define MAX_MAP_HULLS	8
#define MIPLEVELS	4
#define MAXLIGHTMAPS	4
#define NUM_AMBIENTS	4
#define MAX_VISEDICTS	16384

typedef struct cache_user_s { void *data; } cache_user_t;
typedef struct { int dummy; } dclipnode_t;
typedef struct { int dummy; } dmodel_t;
struct cvar_s;
typedef struct entity_s entity_t;
struct efrag_s;
struct dlightmark_s;
struct model_light_s;
struct bspxlightgrid_s;

#define q_min(a, b) ((a) < (b) ? (a) : (b))
#define q_max(a, b) ((a) > (b) ? (a) : (b))
#define VectorSet(v, x, y, z) do { (v)[0] = (x); (v)[1] = (y); (v)[2] = (z); } while (0)
#define VectorCopy(src, dst) do { (dst)[0] = (src)[0]; (dst)[1] = (src)[1]; (dst)[2] = (src)[2]; } while (0)
#define VectorClear(v) do { (v)[0] = 0; (v)[1] = 0; (v)[2] = 0; } while (0)
#define VectorSubtract(a, b, c) do { (c)[0] = (a)[0] - (b)[0]; (c)[1] = (a)[1] - (b)[1]; (c)[2] = (a)[2] - (b)[2]; } while (0)
#define VectorScale(a, s, b) do { (b)[0] = (a)[0] * (s); (b)[1] = (a)[1] * (s); (b)[2] = (a)[2] * (s); } while (0)
#define DotProduct(x, y) ((x)[0] * (y)[0] + (x)[1] * (y)[1] + (x)[2] * (y)[2])
#define VectorLength(a) sqrt(DotProduct((a), (a)))
#define CrossProduct(v1, v2, cross) \
	do { \
		(cross)[0] = (v1)[1] * (v2)[2] - (v1)[2] * (v2)[1]; \
		(cross)[1] = (v1)[2] * (v2)[0] - (v1)[0] * (v2)[2]; \
		(cross)[2] = (v1)[0] * (v2)[1] - (v1)[1] * (v2)[0]; \
	} while (0)

#define _PRINT_NORMAL	0
#define _PRINT_DEVEL	2

#include "gl_model.h"

/* Pin exact C struct layouts shared with engine/rust/src/md5mesh.rs. */
_Static_assert(sizeof(bonepose_t) == 48, "bonepose_t size");
_Static_assert(offsetof(bonepose_t, mat) == 0, "bonepose_t.mat");
_Static_assert(sizeof(boneinfo_t) == 76, "boneinfo_t size");
_Static_assert(offsetof(boneinfo_t, name) == 0, "boneinfo_t.name");
_Static_assert(offsetof(boneinfo_t, parent) == 32, "boneinfo_t.parent");
_Static_assert(offsetof(boneinfo_t, translate) == 36, "boneinfo_t.translate");
_Static_assert(offsetof(boneinfo_t, rotate) == 48, "boneinfo_t.rotate");
_Static_assert(offsetof(boneinfo_t, scale) == 64, "boneinfo_t.scale");
_Static_assert(sizeof(iqmvert_t) == 32, "iqmvert_t size");
_Static_assert(offsetof(iqmvert_t, xyz) == 0, "iqmvert_t.xyz");
_Static_assert(offsetof(iqmvert_t, norm) == 12, "iqmvert_t.norm");
_Static_assert(offsetof(iqmvert_t, st) == 16, "iqmvert_t.st");
_Static_assert(offsetof(iqmvert_t, weight) == 24, "iqmvert_t.weight");
_Static_assert(offsetof(iqmvert_t, idx) == 28, "iqmvert_t.idx");
_Static_assert(sizeof(trivertx_t) == 4, "trivertx_t size");
_Static_assert(sizeof(maliasframedesc_t) == 40, "maliasframedesc_t size");
_Static_assert(offsetof(maliasframedesc_t, firstpose) == 0, "maliasframedesc_t.firstpose");
_Static_assert(offsetof(maliasframedesc_t, numposes) == 4, "maliasframedesc_t.numposes");
_Static_assert(offsetof(maliasframedesc_t, interval) == 8, "maliasframedesc_t.interval");
_Static_assert(offsetof(maliasframedesc_t, frame) == 20, "maliasframedesc_t.frame");
_Static_assert(offsetof(maliasframedesc_t, name) == 24, "maliasframedesc_t.name");
_Static_assert(sizeof(aliashdr_t) == 3312, "aliashdr_t size");
_Static_assert(offsetof(aliashdr_t, ident) == 0, "aliashdr_t.ident");
_Static_assert(offsetof(aliashdr_t, version) == 4, "aliashdr_t.version");
_Static_assert(offsetof(aliashdr_t, scale) == 8, "aliashdr_t.scale");
_Static_assert(offsetof(aliashdr_t, scale_origin) == 20, "aliashdr_t.scale_origin");
_Static_assert(offsetof(aliashdr_t, numverts) == 60, "aliashdr_t.numverts");
_Static_assert(offsetof(aliashdr_t, numtris) == 64, "aliashdr_t.numtris");
_Static_assert(offsetof(aliashdr_t, numframes) == 68, "aliashdr_t.numframes");
_Static_assert(offsetof(aliashdr_t, synctype) == 72, "aliashdr_t.synctype");
_Static_assert(offsetof(aliashdr_t, numposes) == 84, "aliashdr_t.numposes");
_Static_assert(offsetof(aliashdr_t, poseverts) == 88, "aliashdr_t.poseverts");
_Static_assert(offsetof(aliashdr_t, posedata) == 92, "aliashdr_t.posedata");
_Static_assert(offsetof(aliashdr_t, commands) == 96, "aliashdr_t.commands");
_Static_assert(offsetof(aliashdr_t, poseverttype) == 100, "aliashdr_t.poseverttype");
_Static_assert(offsetof(aliashdr_t, numbones) == 104, "aliashdr_t.numbones");
_Static_assert(offsetof(aliashdr_t, boneinfo) == 108, "aliashdr_t.boneinfo");
_Static_assert(offsetof(aliashdr_t, bindpose) == 112, "aliashdr_t.bindpose");
_Static_assert(offsetof(aliashdr_t, boneposedata) == 116, "aliashdr_t.boneposedata");
_Static_assert(offsetof(aliashdr_t, triangledata) == 120, "aliashdr_t.triangledata");
_Static_assert(offsetof(aliashdr_t, mesh_skin) == 124, "aliashdr_t.mesh_skin");
_Static_assert(offsetof(aliashdr_t, gl_texturenum) == 192, "aliashdr_t.gl_texturenum");
_Static_assert(offsetof(aliashdr_t, gpu_mesh) == 3264, "aliashdr_t.gpu_mesh");
_Static_assert(offsetof(aliashdr_t, frames) == 3272, "aliashdr_t.frames");

/* --- malloc / calloc failure injection via linker --wrap --------------- */
extern void *__real_malloc (size_t size);
extern void *__real_calloc (size_t count, size_t size);

static int alloc_fail_target = 0; /* 1-based allocation index to fail; 0 = disabled */
static int alloc_counter = 0;

void *__wrap_malloc (size_t size)
{
	if (alloc_fail_target > 0)
	{
		alloc_counter++;
		if (alloc_counter == alloc_fail_target)
			return NULL;
	}
	return __real_malloc (size);
}

void *__wrap_calloc (size_t count, size_t size)
{
	if (alloc_fail_target > 0)
	{
		alloc_counter++;
		if (alloc_counter == alloc_fail_target)
			return NULL;
	}
	return __real_calloc (count, size);
}

/* --- side-effect capture for C and Rust runs --------------------------- */
typedef struct {
	int		print_count;
	unsigned int	print_flags[8];
	char		print_text[8][512];

	int		hunk_calls;
	int		hunk_size;
	byte		*hunk_buf;
	int		fail_hunk;
	byte		poison_byte;

	int		fs_calls;
	char		fs_path[128];
	const char	*anim_override; /* NULL => return NULL from FS_LoadMallocFile */

	int		skin_calls;
	const void	*skin_hdr;
	char		skin_model[128];
	char		skin_shader[128];
} capture_t;

static capture_t *active_cap = NULL;

static void cap_reset (capture_t *cap, const char *anim_text, int fail_hunk, byte poison_byte)
{
	free (cap->hunk_buf);
	memset (cap, 0, sizeof(*cap));
	cap->anim_override = anim_text;
	cap->fail_hunk = fail_hunk;
	cap->poison_byte = poison_byte;
}

static void cap_con_vprintf (unsigned int flags, const char *fmt, va_list ap)
{
	if (!active_cap || active_cap->print_count >= 8)
		return;
	active_cap->print_flags[active_cap->print_count] = flags;
	vsnprintf (active_cap->print_text[active_cap->print_count],
		   sizeof(active_cap->print_text[0]), fmt, ap);
	active_cap->print_count++;
}

void CON_Printf (unsigned int flags, const char *fmt, ...)
{
	va_list ap;
	va_start (ap, fmt);
	cap_con_vprintf (flags, fmt, ap);
	va_end (ap);
}

void *Hunk_Alloc (int size)
{
	if (!active_cap)
		return NULL;
	active_cap->hunk_calls++;
	active_cap->hunk_size = size;
	if (active_cap->fail_hunk || size <= 0)
		return NULL;
	active_cap->hunk_buf = (byte *)__real_malloc ((size_t)size);
	if (!active_cap->hunk_buf)
		return NULL;
	memset (active_cap->hunk_buf, active_cap->poison_byte, (size_t)size);
	return active_cap->hunk_buf;
}

byte *FS_LoadMallocFile (const char *path, unsigned int *path_id)
{
	size_t n;
	byte *buf;
	(void)path_id;
	if (!active_cap)
		return NULL;
	active_cap->fs_calls++;
	snprintf (active_cap->fs_path, sizeof(active_cap->fs_path), "%s", path ? path : "");
	if (!active_cap->anim_override)
		return NULL;
	n = strlen (active_cap->anim_override);
	/* Use __real_malloc so alloc failure tests target loader allocations cleanly. */
	buf = (byte *)__real_malloc (n + 1);
	if (!buf)
		return NULL;
	memcpy (buf, active_cap->anim_override, n + 1);
	return buf;
}

void Mod_LoadMeshSkin (aliashdr_t *hdr, const char *modelname, const char *shader)
{
	if (!active_cap)
		return;
	active_cap->skin_calls++;
	active_cap->skin_hdr = hdr;
	snprintf (active_cap->skin_model, sizeof(active_cap->skin_model), "%s",
		  modelname ? modelname : "");
	snprintf (active_cap->skin_shader, sizeof(active_cap->skin_shader), "%s",
		  shader ? shader : "");
}

/* --- string helpers for compiling C reference md5mesh.c ---------------- */
static size_t c_strlcpy (char *dst, const char *src, size_t size)
{
	size_t srclen = strlen (src);
	if (size > 0)
	{
		size_t copy = srclen < size - 1 ? srclen : size - 1;
		memcpy (dst, src, copy);
		dst[copy] = '\0';
	}
	return srclen;
}

static int c_snprintf (char *dst, size_t size, const char *fmt, ...)
{
	int n;
	va_list ap;
	va_start (ap, fmt);
	n = vsnprintf (dst, size, fmt, ap);
	va_end (ap);
	return n;
}

#define Con_Printf(...)		CON_Printf(_PRINT_NORMAL, __VA_ARGS__)
#define Con_DPrintf(...)	CON_Printf(_PRINT_DEVEL, __VA_ARGS__)
#define q_strlcpy		c_strlcpy
#define q_snprintf		c_snprintf
#define MD5_LoadMesh		C_MD5_LoadMesh

#include "../../../h2shared/md5mesh.c"

#undef MD5_LoadMesh
#undef q_strlcpy
#undef q_snprintf
#undef Con_Printf
#undef Con_DPrintf

/* --- test utilities ---------------------------------------------------- */
static int cases_checked = 0;

static char *read_text_file (const char *path)
{
	FILE *f = fopen (path, "rb");
	long sz;
	char *buf;
	if (!f) { perror (path); exit (2); }
	fseek (f, 0, SEEK_END);
	sz = ftell (f);
	fseek (f, 0, SEEK_SET);
	buf = (char *)__real_malloc ((size_t)sz + 1);
	if (!buf || fread (buf, 1, (size_t)sz, f) != (size_t)sz)
	{
		fprintf (stderr, "failed to read %s\n", path);
		exit (2);
	}
	buf[sz] = '\0';
	fclose (f);
	return buf;
}

static void compare_load_full (
	const char *label,
	const char *modelname,
	const char *mesh_text,
	const char *anim_text,
	int pass_mins,
	int pass_maxs,
	int fail_hunk,
	int fail_alloc_at,
	byte poison_byte)
{
	capture_t c_cap = {0}, r_cap = {0};
	vec3_t c_mins = { 123.5f, -45.25f, 9.0f };
	vec3_t c_maxs = { -11.0f, 22.0f, -33.0f };
	vec3_t r_mins = { 123.5f, -45.25f, 9.0f };
	vec3_t r_maxs = { -11.0f, 22.0f, -33.0f };
	aliashdr_t *c_hdr, *r_hdr;
	int size = (int)strlen (mesh_text) + 1;
	int i;

	cap_reset (&c_cap, anim_text, fail_hunk, poison_byte);
	active_cap = &c_cap;
	alloc_counter = 0;
	alloc_fail_target = fail_alloc_at;
	c_hdr = C_MD5_LoadMesh (modelname, (const byte *)mesh_text, size,
				pass_mins ? c_mins : NULL,
				pass_maxs ? c_maxs : NULL);
	alloc_fail_target = 0;

	cap_reset (&r_cap, anim_text, fail_hunk, poison_byte);
	active_cap = &r_cap;
	alloc_counter = 0;
	alloc_fail_target = fail_alloc_at;
	r_hdr = MD5_LoadMesh (modelname, (const byte *)mesh_text, size,
			      pass_mins ? r_mins : NULL,
			      pass_maxs ? r_maxs : NULL);
	alloc_fail_target = 0;
	active_cap = NULL;

	if ((c_hdr == NULL) != (r_hdr == NULL))
	{
		fprintf (stderr, "FAIL [%s]: nullness mismatch C=%p Rust=%p\n",
			 label, (void *)c_hdr, (void *)r_hdr);
		exit (1);
	}
	if (c_cap.fs_calls != r_cap.fs_calls || strcmp (c_cap.fs_path, r_cap.fs_path) != 0)
	{
		fprintf (stderr, "FAIL [%s]: FS_LoadMallocFile mismatch C=(%d,'%s') Rust=(%d,'%s')\n",
			 label, c_cap.fs_calls, c_cap.fs_path, r_cap.fs_calls, r_cap.fs_path);
		exit (1);
	}
	if (c_cap.hunk_calls != r_cap.hunk_calls || c_cap.hunk_size != r_cap.hunk_size)
	{
		fprintf (stderr, "FAIL [%s]: Hunk_Alloc mismatch C=(%d,%d) Rust=(%d,%d)\n",
			 label, c_cap.hunk_calls, c_cap.hunk_size, r_cap.hunk_calls, r_cap.hunk_size);
		exit (1);
	}
	if (c_cap.skin_calls != r_cap.skin_calls ||
	    strcmp (c_cap.skin_model, r_cap.skin_model) != 0 ||
	    strcmp (c_cap.skin_shader, r_cap.skin_shader) != 0 ||
	    (c_cap.skin_calls > 0 && (c_cap.skin_hdr != c_hdr || r_cap.skin_hdr != r_hdr)))
	{
		fprintf (stderr, "FAIL [%s]: Mod_LoadMeshSkin mismatch C=(%d,'%s','%s') Rust=(%d,'%s','%s')\n",
			 label, c_cap.skin_calls, c_cap.skin_model, c_cap.skin_shader,
			 r_cap.skin_calls, r_cap.skin_model, r_cap.skin_shader);
		exit (1);
	}
	if (c_cap.print_count != r_cap.print_count)
	{
		fprintf (stderr, "FAIL [%s]: print count C=%d Rust=%d\n",
			 label, c_cap.print_count, r_cap.print_count);
		for (i = 0; i < c_cap.print_count; i++)
			fprintf (stderr, "  C[%d](%u): %s", i, c_cap.print_flags[i], c_cap.print_text[i]);
		for (i = 0; i < r_cap.print_count; i++)
			fprintf (stderr, "  R[%d](%u): %s", i, r_cap.print_flags[i], r_cap.print_text[i]);
		exit (1);
	}
	for (i = 0; i < c_cap.print_count; i++)
	{
		if (c_cap.print_flags[i] != r_cap.print_flags[i] ||
		    strcmp (c_cap.print_text[i], r_cap.print_text[i]) != 0)
		{
			fprintf (stderr, "FAIL [%s]: print[%d] mismatch\n  C(%u): %s  R(%u): %s\n",
				 label, i, c_cap.print_flags[i], c_cap.print_text[i],
				 r_cap.print_flags[i], r_cap.print_text[i]);
			exit (1);
		}
	}
	if (memcmp (c_mins, r_mins, sizeof(vec3_t)) != 0 ||
	    memcmp (c_maxs, r_maxs, sizeof(vec3_t)) != 0)
	{
		fprintf (stderr, "FAIL [%s]: bounds mismatch C=(%g,%g,%g)..(%g,%g,%g) R=(%g,%g,%g)..(%g,%g,%g)\n",
			 label, c_mins[0], c_mins[1], c_mins[2], c_maxs[0], c_maxs[1], c_maxs[2],
			 r_mins[0], r_mins[1], r_mins[2], r_maxs[0], r_maxs[1], r_maxs[2]);
		exit (1);
	}
	if (c_hdr != NULL)
	{
		for (i = 0; i < c_cap.hunk_size; i++)
		{
			if (c_cap.hunk_buf[i] != r_cap.hunk_buf[i])
			{
				fprintf (stderr, "FAIL [%s]: hunk byte[%d] (of %d) C=0x%02x != Rust=0x%02x\n",
					 label, i, c_cap.hunk_size, c_cap.hunk_buf[i], r_cap.hunk_buf[i]);
				exit (1);
			}
		}
	}

	free (c_cap.hunk_buf);
	free (r_cap.hunk_buf);
	cases_checked++;
}

static void compare_load (
	const char *label,
	const char *modelname,
	const char *mesh_text,
	const char *anim_text)
{
	compare_load_full (label, modelname, mesh_text, anim_text, 1, 1, 0, 0, 0xA5);
}

/* --- deterministic PRNG for randomized MD5 mesh + anim tests ----------- */
static uint32_t rng_state = 0x5D5F00D1u;
static uint32_t next_u32 (void)
{
	uint32_t x = rng_state;
	x ^= x << 13;
	x ^= x >> 17;
	x ^= x << 5;
	rng_state = x;
	return x;
}

static float rand_f32 (float lo, float hi)
{
	return lo + (hi - lo) * ((float)(next_u32 () & 0xFFFFu) / 65535.0f);
}

static void build_random_md5 (int nbones, int nverts, int ntris, int nframes,
			      char *mesh_buf, size_t mesh_cap,
			      char *anim_buf, size_t anim_cap)
{
	int parents[32];
	int flags[32];
	int starts[32];
	int numcomps = 0;
	int b, v, t, f, i;
	size_t mp = 0, ap = 0;
	int w_first[64], w_count[64];
	int total_weights = 0;
	int perm[512];

	mp += (size_t)snprintf (mesh_buf + mp, mesh_cap - mp,
				"MD5Version 10\ncommandline \"rand\"\nnumJoints %d\nnumMeshes 1\njoints {\n",
				nbones);
	for (b = 0; b < nbones; b++)
	{
		float tx = rand_f32 (-20.0f, 20.0f);
		float ty = rand_f32 (-20.0f, 20.0f);
		float tz = rand_f32 (-20.0f, 20.0f);
		float qx = rand_f32 (-0.5f, 0.5f);
		float qy = rand_f32 (-0.5f, 0.5f);
		float qz = rand_f32 (-0.5f, 0.5f);
		if (b == 0)
			parents[b] = -1;
		else if ((next_u32 () % 5u) == 0)
			parents[b] = -1;
		else
			parents[b] = (int)(next_u32 () % (unsigned int)b);
		mp += (size_t)snprintf (mesh_buf + mp, mesh_cap - mp,
					"\t\"bone_%d\" %d ( %.5f %.5f %.5f ) ( %.6f %.6f %.6f ) // cmt\n",
					b, parents[b], tx, ty, tz, qx, qy, qz);
	}
	mp += (size_t)snprintf (mesh_buf + mp, mesh_cap - mp, "}\n\nmesh {\n");
	if ((next_u32 () & 1u) != 0)
		mp += (size_t)snprintf (mesh_buf + mp, mesh_cap - mp,
					"\tshader \"models/rand/skin_%u\"\n", next_u32 () % 16u);

	for (v = 0; v < nverts; v++)
	{
		int nw = 1 + (int)(next_u32 () % 6); /* 1..6 weights -> exercises top-4 renormalization */
		if (v > 0 && (next_u32 () % 4u) == 0)
		{
			/* UV seam sharing previous vertex's weight range */
			w_first[v] = w_first[v - 1];
			w_count[v] = w_count[v - 1];
		}
		else
		{
			w_first[v] = total_weights;
			w_count[v] = nw;
			total_weights += nw;
		}
	}

	mp += (size_t)snprintf (mesh_buf + mp, mesh_cap - mp, "\tnumverts %d\n", nverts);
	for (v = 0; v < nverts; v++)
	{
		mp += (size_t)snprintf (mesh_buf + mp, mesh_cap - mp,
					"\tvert %d ( %.4f %.4f ) %d %d\n",
					v, rand_f32 (0.0f, 1.0f), rand_f32 (0.0f, 1.0f),
					w_first[v], w_count[v]);
	}

	mp += (size_t)snprintf (mesh_buf + mp, mesh_cap - mp, "\tnumtris %d\n", ntris);
	for (t = 0; t < ntris; t++)
	{
		int i0 = (int)(next_u32 () % (unsigned int)nverts);
		int i1 = (int)(next_u32 () % (unsigned int)nverts);
		int i2 = (int)(next_u32 () % (unsigned int)nverts);
		mp += (size_t)snprintf (mesh_buf + mp, mesh_cap - mp,
					"\ttri %d %d %d %d\n", t, i0, i1, i2);
	}

	for (i = 0; i < total_weights; i++)
		perm[i] = i;
	for (i = total_weights - 1; i > 0; i--)
	{
		int j = (int)(next_u32 () % (unsigned int)(i + 1));
		int tmp = perm[i]; perm[i] = perm[j]; perm[j] = tmp;
	}

	mp += (size_t)snprintf (mesh_buf + mp, mesh_cap - mp, "\tnumweights %d\n", total_weights);
	for (i = 0; i < total_weights; i++)
	{
		int wi = perm[i];
		int bi = (int)(next_u32 () % (unsigned int)nbones);
		float wf = rand_f32 (0.05f, 1.0f);
		mp += (size_t)snprintf (mesh_buf + mp, mesh_cap - mp,
					"\tweight %d %d %.6f ( %.4f %.4f %.4f )\n",
					wi, bi, wf,
					rand_f32 (-10.0f, 10.0f),
					rand_f32 (-10.0f, 10.0f),
					rand_f32 (-10.0f, 10.0f));
	}
	mp += (size_t)snprintf (mesh_buf + mp, mesh_cap - mp, "}\n");

	/* Build matching .md5anim */
	for (b = 0; b < nbones; b++)
	{
		int fl = (int)(next_u32 () & 63u);
		int cnt = 0, bit;
		flags[b] = fl;
		starts[b] = numcomps;
		for (bit = 0; bit < 6; bit++)
			if (fl & (1 << bit)) cnt++;
		numcomps += cnt;
	}

	ap += (size_t)snprintf (anim_buf + ap, anim_cap - ap,
				"MD5Version 10\nnumFrames %d\nnumJoints %d\nframeRate %d\nnumAnimatedComponents %d\n",
				nframes, nbones, 10 + (int)(next_u32 () % 50u), numcomps);
	ap += (size_t)snprintf (anim_buf + ap, anim_cap - ap, "hierarchy {\n");
	for (b = 0; b < nbones; b++)
	{
		ap += (size_t)snprintf (anim_buf + ap, anim_cap - ap,
					"\t\"bone_%d\" %d %d %d // p\n",
					b, parents[b], flags[b], starts[b]);
	}
	ap += (size_t)snprintf (anim_buf + ap, anim_cap - ap, "}\n");

	if ((next_u32 () % 4u) != 0)
	{
		ap += (size_t)snprintf (anim_buf + ap, anim_cap - ap, "bounds {\n");
		for (f = 0; f < nframes; f++)
		{
			float x0 = rand_f32 (-50.0f, 0.0f), x1 = rand_f32 (0.0f, 50.0f);
			float y0 = rand_f32 (-50.0f, 0.0f), y1 = rand_f32 (0.0f, 50.0f);
			float z0 = rand_f32 (-50.0f, 0.0f), z1 = rand_f32 (0.0f, 50.0f);
			ap += (size_t)snprintf (anim_buf + ap, anim_cap - ap,
						"\t( %.3f %.3f %.3f ) ( %.3f %.3f %.3f )\n",
						x0, y0, z0, x1, y1, z1);
		}
		ap += (size_t)snprintf (anim_buf + ap, anim_cap - ap, "}\n");
	}

	ap += (size_t)snprintf (anim_buf + ap, anim_cap - ap, "baseframe {\n");
	for (b = 0; b < nbones; b++)
	{
		ap += (size_t)snprintf (anim_buf + ap, anim_cap - ap,
					"\t( %.4f %.4f %.4f ) ( %.6f %.6f %.6f )\n",
					rand_f32 (-10.0f, 10.0f), rand_f32 (-10.0f, 10.0f), rand_f32 (-10.0f, 10.0f),
					rand_f32 (-0.5f, 0.5f), rand_f32 (-0.5f, 0.5f), rand_f32 (-0.5f, 0.5f));
	}
	ap += (size_t)snprintf (anim_buf + ap, anim_cap - ap, "}\n");

	for (f = 0; f < nframes; f++)
	{
		ap += (size_t)snprintf (anim_buf + ap, anim_cap - ap, "frame %d {\n\t", f);
		for (i = 0; i < numcomps; i++)
		{
			ap += (size_t)snprintf (anim_buf + ap, anim_cap - ap, "%.5f ",
						rand_f32 (-0.6f, 0.6f));
		}
		ap += (size_t)snprintf (anim_buf + ap, anim_cap - ap, "\n}\n");
	}
}

int main (int argc, char **argv)
{
	const char *md5_dir;
	char path[512];
	char *test_mesh, *test_anim, *chain_mesh, *chain_anim;
	int fail_at, trial;

	if (argc < 2)
	{
		fprintf (stderr, "usage: %s <path-to-engine/tests/md5>\n", argv[0]);
		return 2;
	}
	md5_dir = argv[1];

	snprintf (path, sizeof(path), "%s/test.md5mesh", md5_dir);
	test_mesh = read_text_file (path);
	snprintf (path, sizeof(path), "%s/test.md5anim", md5_dir);
	test_anim = read_text_file (path);
	snprintf (path, sizeof(path), "%s/chain.md5mesh", md5_dir);
	chain_mesh = read_text_file (path);
	snprintf (path, sizeof(path), "%s/chain.md5anim", md5_dir);
	chain_anim = read_text_file (path);

	/* 1. Real fixtures: test & chain with anim, without anim, null bounds, hunk fail. */
	compare_load ("test_with_anim", "models/test/test.md5mesh", test_mesh, test_anim);
	compare_load ("test_no_anim", "models/test/test.md5mesh", test_mesh, NULL);
	compare_load ("chain_with_anim", "models/test/chain.md5mesh", chain_mesh, chain_anim);
	compare_load ("chain_no_anim", "models/test/chain.md5mesh", chain_mesh, NULL);
	compare_load_full ("chain_null_both", "models/test/chain.md5mesh", chain_mesh, chain_anim, 0, 0, 0, 0, 0x5A);
	compare_load_full ("chain_null_maxs", "models/test/chain.md5mesh", chain_mesh, chain_anim, 1, 0, 0, 0, 0x33);
	compare_load_full ("chain_null_mins", "models/test/chain.md5mesh", chain_mesh, chain_anim, 0, 1, 0, 0, 0xCC);
	compare_load_full ("chain_hunk_fail", "models/test/chain.md5mesh", chain_mesh, chain_anim, 1, 1, 1, 0, 0x00);

	/* 2. Exhaustive malloc/calloc failure injection across every allocation in MD5_LoadMesh + MD5_ParseAnim. */
	for (fail_at = 1; fail_at <= 16; fail_at++)
	{
		char lbl[64];
		snprintf (lbl, sizeof(lbl), "alloc_fail_%d", fail_at);
		compare_load_full (lbl, "models/test/chain.md5mesh", chain_mesh, chain_anim, 1, 1, 0, fail_at, 0x77);
	}

	/* 3. md5check CRLF seam mesh with out-of-order weights & shared weight range. */
	{
		static const char seam_mesh[] =
			"MD5Version 10\r\nnumJoints 1\r\nnumMeshes 1\r\njoints {\r\n"
			"\"root\" -1 ( 0 0 0 ) ( 0 0 0 )\r\n}\r\nmesh {\r\n"
			"numverts 4\r\n"
			"vert 0 ( 0 0 ) 0 1\r\nvert 1 ( 1 0 ) 1 1\r\n"
			"vert 2 ( 0 1 ) 2 1\r\nvert 3 ( 1 1 ) 0 1\r\n"
			"numtris 2\r\ntri 0 0 1 2\r\ntri 1 3 2 1\r\n"
			"numweights 3\r\nweight 2 0 1 ( 2 0 1 )\r\n"
			"weight 0 0 1 ( 2 0 0 )\r\nweight 1 0 1 ( 2 1 0 )\r\n}\r\n";
		compare_load ("crlf_seam", "models/test/seam.md5mesh", seam_mesh, NULL);
	}

	/* 4. Multi-mesh (first mesh only), shader in 2nd mesh ignored, 5+ weight normalization,
	 *    long names (>31 bone, >63 shader), quat ww <= 0, negative parent < -1. */
	{
		static const char multi_5w[] =
			"MD5Version 10\nnumJoints 6\nnumMeshes 2\njoints {\n"
			"\"this_bone_name_is_longer_than_thirty_two_characters_total\" -2 ( 0 0 0 ) ( 1 1 1 )\n"
			"\"b1\" 0 ( 1 0 0 ) ( 0 0 0 )\n"
			"\"b2\" 1 ( 2 0 0 ) ( 0 0.5 0 )\n"
			"\"b3\" 2 ( 3 0 0 ) ( 0 0 0.5 )\n"
			"\"b4\" 3 ( 4 0 0 ) ( 0.25 0.25 0.25 )\n"
			"\"b5\" 4 ( 5 0 0 ) ( -0.1 0.2 -0.3 )\n"
			"}\nmesh {\n"
			"numverts 3\n"
			"vert 0 ( 0 0 ) 0 6\n"
			"vert 1 ( 1 0 ) 6 5\n"
			"vert 2 ( 0 1 ) 11 1\n"
			"numtris 1\ntri 0 0 1 2\n"
			"numweights 12\n"
			"weight 0 0 0.10 ( 0 0 0 )\n"
			"weight 1 1 0.30 ( 1 0 0 )\n"
			"weight 2 2 0.25 ( 0 1 0 )\n"
			"weight 3 3 0.20 ( 0 0 1 )\n"
			"weight 4 4 0.12 ( 1 1 0 )\n"
			"weight 5 5 0.03 ( 0 1 1 )\n"
			"weight 6 0 0.333333 ( 2 0 0 )\n"
			"weight 7 1 0.333333 ( 2 1 0 )\n"
			"weight 8 2 0.333333 ( 2 0 1 )\n"
			"weight 9 3 0.000001 ( 2 1 1 )\n"
			"weight 10 4 -0.5 ( 9 9 9 )\n"
			"weight 11 5 1.0 ( 0 5 0 )\n"
			"}\nmesh {\n"
			"shader \"models/second_mesh_ignored\"\n"
			"numverts 1\n}\n";
		compare_load ("multi_mesh_5w_longname", "models/test/m5.md5mesh", multi_5w, NULL);
	}

	/* 5. Long shader (>63 chars) and unterminated shader quote. */
	{
		static const char long_shader[] =
			"numJoints 1\njoints {\n\"r\" -1 ( 0 0 0 ) ( 0 0 0 )\n}\nmesh {\n"
			"shader \"models/aaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaa\"\n"
			"numverts 3\nvert 0 ( 0 0 ) 0 1\nvert 1 ( 1 0 ) 0 1\nvert 2 ( 0 1 ) 0 1\n"
			"numtris 1\ntri 0 0 1 2\nnumweights 1\nweight 0 0 1 ( 1 2 3 )\n}\n";
		static const char bad_shader[] =
			"numJoints 1\njoints {\n\"r\" -1 ( 0 0 0 ) ( 0 0 0 )\n}\nmesh {\n"
			"shader \"unterminated\n"
			"numverts 3\nvert 0 ( 0 0 ) 0 1\nvert 1 ( 1 0 ) 0 1\nvert 2 ( 0 1 ) 0 1\n"
			"numtris 1\ntri 0 0 1 2\nnumweights 1\nweight 0 0 1 ( 1 2 3 )\n}\n";
		compare_load ("long_shader", "models/s.md5mesh", long_shader, NULL);
		compare_load ("bad_shader_quote", "models/s.md5mesh", bad_shader, NULL);
	}

	/* 6. Anim path edge cases: no dot, dot in dir, backslash after dot, too-long path, dot near 64. */
	compare_load ("path_no_ext", "models/test/chain", chain_mesh, chain_anim);
	compare_load ("path_dot_in_dir", "models/dir.v1/chain", chain_mesh, chain_anim);
	compare_load ("path_backslash_after_dot", "models/dir.v1\\chain", chain_mesh, chain_anim);
	compare_load ("path_len_64", "models/aaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaa.md5mesh", chain_mesh, chain_anim);
	compare_load ("path_dot_56", "models/aaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaa.m", chain_mesh, chain_anim);

	/* 7. Anim edge cases: numAnimatedComponents=0, frameRate missing/0/-5, missing bounds,
	 *    malformed bounds (fallback to rest-pose bbox), flags exceeding numcomps,
	 *    multi-frame bounds union, out-of-order frame, skeleton mismatch, bad parent. */
	{
		static const char anim_zero_comps[] =
			"numFrames 2\nnumJoints 3\nframeRate 0\nnumAnimatedComponents 0\n"
			"hierarchy {\n\"root\" -1 0 0\n\"mid\" 0 63 0\n\"tip\" 1 0 0\n}\n"
			"bounds {\n( -5 -2 -1 ) ( 4 8 2 )\n( -9 0 -3 ) ( 1 12 6 )\n}\n"
			"baseframe {\n( 0 0 0 ) ( 0 0 0 )\n( 0 0 10 ) ( 0 0 0 )\n( 0 0 10 ) ( 0 0 0 )\n}\n"
			"frame 0 { }\nframe 1 { }\n";
		static const char anim_no_bounds_no_rate[] =
			"numFrames 1\nnumJoints 3\nnumAnimatedComponents 3\n"
			"hierarchy {\n\"root\" -1 0 0\n\"mid\" 0 63 1\n\"tip\" 1 0 0\n}\n"
			"baseframe {\n( 0 0 0 ) ( 0 0 0 )\n( 0 0 10 ) ( 0 0 0 )\n( 0 0 10 ) ( 0 0 0 )\n}\n"
			"frame 0 { 1 2 3 }\n";
		static const char anim_malformed_bounds[] =
			"numFrames 2\nnumJoints 3\nframeRate -5\nnumAnimatedComponents 1\n"
			"hierarchy {\n\"root\" -1 0 0\n\"mid\" 0 1 0\n\"tip\" 1 0 0\n}\n"
			"bounds { ( -1 -2 -3 ) ( 1 2 3 ) ( 4 5 }\n"
			"baseframe {\n( 0 0 0 ) ( 0 0 0 )\n( 0 0 10 ) ( 0 0 0 )\n( 0 0 10 ) ( 0 0 0 )\n}\n"
			"frame 0 { 5.0 }\nframe 1 { 6.0 }\n";
		static const char anim_bad_frame_order[] =
			"numFrames 2\nnumJoints 3\nnumAnimatedComponents 0\n"
			"hierarchy {\n\"root\" -1 0 0\n\"mid\" 0 0 0\n\"tip\" 1 0 0\n}\n"
			"baseframe {\n( 0 0 0 ) ( 0 0 0 )\n( 0 0 10 ) ( 0 0 0 )\n( 0 0 10 ) ( 0 0 0 )\n}\n"
			"frame 0 { }\nframe 2 { }\n";
		static const char anim_bad_parent_mismatch[] =
			"numFrames 1\nnumJoints 3\nnumAnimatedComponents 0\n"
			"hierarchy {\n\"root\" -1 0 0\n\"mid\" -1 0 0\n\"tip\" 1 0 0\n}\n"
			"baseframe {\n( 0 0 0 ) ( 0 0 0 )\n( 0 0 10 ) ( 0 0 0 )\n( 0 0 10 ) ( 0 0 0 )\n}\n"
			"frame 0 { }\n";
		static const char anim_bad_joints[] =
			"numFrames 1\nnumJoints 2\nnumAnimatedComponents 0\n";
		static const char anim_bad_frames_0[] =
			"numFrames 0\nnumJoints 3\nnumAnimatedComponents 0\n";
		static const char anim_bad_frames_over[] =
			"numFrames 1025\nnumJoints 3\nnumAnimatedComponents 0\n";
		static const char anim_bad_comps_over[] =
			"numFrames 1\nnumJoints 3\nnumAnimatedComponents 19\n";
		static const char anim_bad_comps_neg[] =
			"numFrames 1\nnumJoints 3\nnumAnimatedComponents -1\n";
		static const char anim_bad_start_over[] =
			"numFrames 1\nnumJoints 3\nnumAnimatedComponents 2\n"
			"hierarchy {\n\"root\" -1 0 0\n\"mid\" 0 0 3\n\"tip\" 1 0 0\n}\n";
		static const char anim_truncated_frame[] =
			"numFrames 1\nnumJoints 3\nnumAnimatedComponents 3\n"
			"hierarchy {\n\"root\" -1 0 0\n\"mid\" 0 7 0\n\"tip\" 1 0 0\n}\n"
			"baseframe {\n( 0 0 0 ) ( 0 0 0 )\n( 0 0 10 ) ( 0 0 0 )\n( 0 0 10 ) ( 0 0 0 )\n}\n"
			"frame 0 { 1.0 2.0 }\n";

		compare_load ("anim_zero_comps", "models/test/chain.md5mesh", chain_mesh, anim_zero_comps);
		compare_load ("anim_no_bounds_no_rate", "models/test/chain.md5mesh", chain_mesh, anim_no_bounds_no_rate);
		compare_load ("anim_malformed_bounds", "models/test/chain.md5mesh", chain_mesh, anim_malformed_bounds);
		compare_load ("anim_bad_frame_order", "models/test/chain.md5mesh", chain_mesh, anim_bad_frame_order);
		compare_load ("anim_bad_parent_mismatch", "models/test/chain.md5mesh", chain_mesh, anim_bad_parent_mismatch);
		compare_load ("anim_bad_joints", "models/test/chain.md5mesh", chain_mesh, anim_bad_joints);
		compare_load ("anim_bad_frames_0", "models/test/chain.md5mesh", chain_mesh, anim_bad_frames_0);
		compare_load ("anim_bad_frames_over", "models/test/chain.md5mesh", chain_mesh, anim_bad_frames_over);
		compare_load ("anim_bad_comps_over", "models/test/chain.md5mesh", chain_mesh, anim_bad_comps_over);
		compare_load ("anim_bad_comps_neg", "models/test/chain.md5mesh", chain_mesh, anim_bad_comps_neg);
		compare_load ("anim_bad_start_over", "models/test/chain.md5mesh", chain_mesh, anim_bad_start_over);
		compare_load ("anim_truncated_frame", "models/test/chain.md5mesh", chain_mesh, anim_truncated_frame);
	}

	/* 8. Malformed / bad-parent / overflow / truncation .md5mesh cases. */
	{
		static const char *const bad_meshes[] = {
			"",
			"numJoints 0\n",
			"numJoints 129\n",
			"numJoints 1\n",
			"numJoints 1\njoints\n",
			"numJoints 1\njoints { root -1 ( 0 0 0 ) ( 0 0 0 ) }\n",
			"numJoints 1\njoints { \"root\" -1 ( 0 0 ) ( 0 0 0 ) }\n",
			"numJoints 1\njoints {\n\"root\" -1 ( 0 0 0 ) ( 0 0 0 )\n",
			"numJoints 1\njoints {\n\"root\" 0 ( 0 0 0 ) ( 0 0 0 )\n}\nmesh {\nnumverts 1\nvert 0 ( 0 0 ) 0 1\nnumtris 1\ntri 0 0 0 0\nnumweights 1\nweight 0 0 1 ( 0 0 0 )\n}\n",
			"numJoints 2\njoints {\n\"a\" -1 ( 0 0 0 ) ( 0 0 0 )\n\"b\" 1 ( 0 0 0 ) ( 0 0 0 )\n}\nmesh {\nnumverts 1\nvert 0 ( 0 0 ) 0 1\nnumtris 1\ntri 0 0 0 0\nnumweights 1\nweight 0 0 1 ( 0 0 0 )\n}\n",
			"numJoints 1\njoints {\n\"r\" -1 ( 0 0 0 ) ( 0 0 0 )\n}\nmesh {\nnumverts 0\n}\n",
			"numJoints 1\njoints {\n\"r\" -1 ( 0 0 0 ) ( 0 0 0 )\n}\nmesh {\nnumverts 4097\n}\n",
			"numJoints 1\njoints {\n\"r\" -1 ( 0 0 0 ) ( 0 0 0 )\n}\nmesh {\nnumverts 1\nvert 0 ( 0 0 ) -1 1\n}\n",
			"numJoints 1\njoints {\n\"r\" -1 ( 0 0 0 ) ( 0 0 0 )\n}\nmesh {\nnumverts 1\nvert 0 ( 0 0 ) 0 0\nnumtris 1\ntri 0 0 0 0\nnumweights 1\nweight 0 0 1 ( 0 0 0 )\n}\n",
			"numJoints 1\njoints {\n\"r\" -1 ( 0 0 0 ) ( 0 0 0 )\n}\nmesh {\nnumverts 1\nvert 0 ( 0 0 ) 0 129\nnumtris 1\ntri 0 0 0 0\nnumweights 200\n}\n",
			"numJoints 1\njoints {\n\"r\" -1 ( 0 0 0 ) ( 0 0 0 )\n}\nmesh {\nnumverts 1\nvert 0 ( 0 0 ) 0 1\nnumtris 0\n}\n",
			"numJoints 1\njoints {\n\"r\" -1 ( 0 0 0 ) ( 0 0 0 )\n}\nmesh {\nnumverts 1\nvert 0 ( 0 0 ) 0 1\nnumtris 8193\n}\n",
			"numJoints 1\njoints {\n\"r\" -1 ( 0 0 0 ) ( 0 0 0 )\n}\nmesh {\nnumverts 1\nvert 0 ( 0 0 ) 0 1\nnumtris 1\ntri 0 0 1 0\n}\n",
			"numJoints 1\njoints {\n\"r\" -1 ( 0 0 0 ) ( 0 0 0 )\n}\nmesh {\nnumverts 1\nvert 0 ( 0 0 ) 0 1\nnumtris 1\ntri 0 -1 0 0\n}\n",
			"numJoints 1\njoints {\n\"r\" -1 ( 0 0 0 ) ( 0 0 0 )\n}\nmesh {\nnumverts 1\nvert 0 ( 0 0 ) 0 1\nnumtris 1\ntri 0 0 0 0\nnumweights 0\n}\n",
			"numJoints 1\njoints {\n\"r\" -1 ( 0 0 0 ) ( 0 0 0 )\n}\nmesh {\nnumverts 1\nvert 0 ( 0 0 ) 0 1\nnumtris 1\ntri 0 0 0 0\nnumweights 65537\n}\n",
			"numJoints 1\njoints {\n\"r\" -1 ( 0 0 0 ) ( 0 0 0 )\n}\nmesh {\nnumverts 1\nvert 0 ( 0 0 ) 1 1\nnumtris 1\ntri 0 0 0 0\nnumweights 1\nweight 0 0 1 ( 0 0 0 )\n}\n",
			"numJoints 1\njoints {\n\"r\" -1 ( 0 0 0 ) ( 0 0 0 )\n}\nmesh {\nnumverts 1\nvert 0 ( 0 0 ) 0 2\nnumtris 1\ntri 0 0 0 0\nnumweights 2\nweight 0 0 1 ( 0 0 0 )\nweight 0 0 1 ( 0 0 0 )\n}\n",
			"numJoints 1\njoints {\n\"r\" -1 ( 0 0 0 ) ( 0 0 0 )\n}\nmesh {\nnumverts 1\nvert 0 ( 0 0 ) 0 1\nnumtris 1\ntri 0 0 0 0\nnumweights 1\nweight 0 1 1 ( 0 0 0 )\n}\n",
			"numJoints 1\njoints {\n\"r\" -1 ( 0 0 0 ) ( 0 0 0 )\n}\nmesh {\nnumverts 1\nvert 0 ( 0 0 ) 0 1\nnumtris 1\ntri 0 0 0 0\nnumweights 1\nweight 0 0 0.0 ( 0 0 0 )\n}\n",
			"numJoints 1\njoints {\n\"r\" -1 ( 0 0 0 ) ( 0 0 0 )\n}\nmesh {\nnumverts 1\nvert 0 ( 0 0 ) 0 1\nnumtris 1\ntri 0 0 0 0\nnumweights 1\nweight 0 0 -1.0 ( 0 0 0 )\n}\n",
		};
		size_t k;
		for (k = 0; k < sizeof(bad_meshes) / sizeof(bad_meshes[0]); k++)
		{
			char lbl[64];
			snprintf (lbl, sizeof(lbl), "bad_mesh_%zu", k);
			compare_load (lbl, "models/bad.md5mesh", bad_meshes[k], NULL);
		}
	}

	/* 9. Randomized valid meshes + anims. */
	{
		char *rmesh = (char *)__real_malloc (65536);
		char *ranim = (char *)__real_malloc (65536);
		if (!rmesh || !ranim) { perror ("malloc"); return 2; }
		for (trial = 0; trial < 32; trial++)
		{
			int nbones = 1 + (int)(next_u32 () % 10);
			int nverts = 3 + (int)(next_u32 () % 20);
			int ntris = 1 + (int)(next_u32 () % 24);
			int nframes = 1 + (int)(next_u32 () % 6);
			char lbl[64];
			build_random_md5 (nbones, nverts, ntris, nframes, rmesh, 65536, ranim, 65536);
			snprintf (lbl, sizeof(lbl), "random_%d_b%d_v%d_t%d_f%d", trial, nbones, nverts, ntris, nframes);
			compare_load_full (lbl, "models/rand.md5mesh", rmesh,
					   (trial % 5 == 0) ? NULL : ranim,
					   1, 1, 0, 0, (byte)(0x40 + trial));
		}
		free (rmesh);
		free (ranim);
	}

	free (test_mesh);
	free (test_anim);
	free (chain_mesh);
	free (chain_anim);

	printf ("PASS: md5mesh C vs Rust differential oracle (%d load scenarios)\n", cases_checked);
	return 0;
}
