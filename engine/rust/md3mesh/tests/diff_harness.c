/* diff_harness.c -- bit-for-bit C vs Rust differential oracle for md3mesh.
 *
 * Compiles engine/h2shared/md3mesh.c under C_* renamed symbols and links
 * directly against engine_rs (--features md3mesh), comparing:
 *   - struct sizes and key field offsets via _Static_assert
 *   - MD3_DecodeNormal bit-for-bit across all 65,536 (lng, lat) pairs
 *   - MD3_LoadMesh hunk bytes, out_mins/out_maxs, Mod_LoadMeshSkin arguments,
 *     and CON_Printf routing flags + formatted output across quad.md3,
 *     multi-surface/multi-frame/malformed/overflow/clamped/truncated/random cases.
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

#ifndef M_PI
#define M_PI 3.14159265358979323846
#endif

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
#define VectorSet(v, x, y, z) do { (v)[0] = (x); (v)[1] = (y); (v)[2] = (z); } while (0)
#define VectorCopy(src, dst) do { (dst)[0] = (src)[0]; (dst)[1] = (src)[1]; (dst)[2] = (src)[2]; } while (0)

#define _PRINT_NORMAL	0
#define _PRINT_DEVEL	2

#include "gl_model.h"

/* Pin exact C struct layouts shared with engine/rust/src/md3mesh.rs. */
_Static_assert(sizeof(md3Header_t) == 108, "md3Header_t size");
_Static_assert(sizeof(md3Frame_t) == 56, "md3Frame_t size");
_Static_assert(sizeof(md3Surface_t) == 108, "md3Surface_t size");
_Static_assert(sizeof(md3Shader_t) == 68, "md3Shader_t size");
_Static_assert(sizeof(md3Triangle_t) == 12, "md3Triangle_t size");
_Static_assert(sizeof(md3St_t) == 8, "md3St_t size");
_Static_assert(sizeof(md3Vertex_t) == 8, "md3Vertex_t size");
_Static_assert(sizeof(trivertx_t) == 4, "trivertx_t size");
_Static_assert(sizeof(maliasframedesc_t) == 40, "maliasframedesc_t size");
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
_Static_assert(offsetof(aliashdr_t, mesh_skin) == 124, "aliashdr_t.mesh_skin");
_Static_assert(offsetof(aliashdr_t, gl_texturenum) == 192, "aliashdr_t.gl_texturenum");
_Static_assert(offsetof(aliashdr_t, gpu_mesh) == 3264, "aliashdr_t.gpu_mesh");
_Static_assert(offsetof(aliashdr_t, frames) == 3272, "aliashdr_t.frames");
_Static_assert(offsetof(maliasframedesc_t, firstpose) == 0, "maliasframedesc_t.firstpose");
_Static_assert(offsetof(maliasframedesc_t, numposes) == 4, "maliasframedesc_t.numposes");
_Static_assert(offsetof(maliasframedesc_t, interval) == 8, "maliasframedesc_t.interval");
_Static_assert(offsetof(maliasframedesc_t, frame) == 20, "maliasframedesc_t.frame");
_Static_assert(offsetof(maliasframedesc_t, name) == 24, "maliasframedesc_t.name");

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

	int		skin_calls;
	const void	*skin_hdr;
	char		skin_model[128];
	char		skin_shader[128];
} capture_t;

static capture_t *active_cap = NULL;

static void cap_reset (capture_t *cap, int fail_hunk, byte poison_byte)
{
	free (cap->hunk_buf);
	memset (cap, 0, sizeof(*cap));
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
	active_cap->hunk_buf = (byte *)malloc ((size_t)size);
	if (!active_cap->hunk_buf)
		return NULL;
	memset (active_cap->hunk_buf, active_cap->poison_byte, (size_t)size);
	return active_cap->hunk_buf;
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

/* --- endian & string helpers for compiling C reference md3mesh.c ------- */
static short c_little_short (short v)
{
	const uint16_t probe = 1;
	if (*(const uint8_t *)&probe == 1)
		return v;
	return (short)((((uint16_t)v & 0x00FFu) << 8) | (((uint16_t)v & 0xFF00u) >> 8));
}

static int c_little_long (int v)
{
	const uint16_t probe = 1;
	if (*(const uint8_t *)&probe == 1)
		return v;
	return (int)(
		(((uint32_t)v & 0x000000FFu) << 24) |
		(((uint32_t)v & 0x0000FF00u) << 8) |
		(((uint32_t)v & 0x00FF0000u) >> 8) |
		(((uint32_t)v & 0xFF000000u) >> 24));
}

static float c_little_float (float f)
{
	int bits;
	float out;
	memcpy (&bits, &f, sizeof(bits));
	bits = c_little_long (bits);
	memcpy (&out, &bits, sizeof(out));
	return out;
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
#define LittleShort		c_little_short
#define LittleLong		c_little_long
#define LittleFloat		c_little_float
#define q_snprintf		c_snprintf
#define MD3_LoadMesh		C_MD3_LoadMesh
#define MD3_DecodeNormal	C_MD3_DecodeNormal

#include "../../../h2shared/md3mesh.c"

#undef MD3_LoadMesh
#undef MD3_DecodeNormal
#undef LittleShort
#undef LittleLong
#undef LittleFloat
#undef q_snprintf
#undef Con_Printf
#undef Con_DPrintf

/* --- test utilities ---------------------------------------------------- */
static int cases_checked = 0;

static void write_i32 (byte *buf, size_t off, int32_t v)
{
	buf[off + 0] = (byte)((uint32_t)v & 0xFFu);
	buf[off + 1] = (byte)(((uint32_t)v >> 8) & 0xFFu);
	buf[off + 2] = (byte)(((uint32_t)v >> 16) & 0xFFu);
	buf[off + 3] = (byte)(((uint32_t)v >> 24) & 0xFFu);
}

static void write_i16 (byte *buf, size_t off, int16_t v)
{
	buf[off + 0] = (byte)((uint16_t)v & 0xFFu);
	buf[off + 1] = (byte)(((uint16_t)v >> 8) & 0xFFu);
}

static void write_f32 (byte *buf, size_t off, float v)
{
	int32_t bits;
	memcpy (&bits, &v, 4);
	write_i32 (buf, off, bits);
}

static int32_t read_i32 (const byte *buf, size_t off)
{
	return (int32_t)(
		((uint32_t)buf[off + 0]) |
		((uint32_t)buf[off + 1] << 8) |
		((uint32_t)buf[off + 2] << 16) |
		((uint32_t)buf[off + 3] << 24));
}

static void compare_load (
	const char *label,
	const char *modelname,
	const byte *data,
	int size,
	int pass_mins,
	int pass_maxs,
	int fail_hunk,
	byte poison_byte)
{
	capture_t c_cap = {0}, r_cap = {0};
	vec3_t c_mins = { 123.5f, -45.25f, 9.0f };
	vec3_t c_maxs = { -11.0f, 22.0f, -33.0f };
	vec3_t r_mins = { 123.5f, -45.25f, 9.0f };
	vec3_t r_maxs = { -11.0f, 22.0f, -33.0f };
	aliashdr_t *c_hdr, *r_hdr;
	int i;

	cap_reset (&c_cap, fail_hunk, poison_byte);
	active_cap = &c_cap;
	c_hdr = C_MD3_LoadMesh (modelname, data, size,
				pass_mins ? c_mins : NULL,
				pass_maxs ? c_maxs : NULL);

	cap_reset (&r_cap, fail_hunk, poison_byte);
	active_cap = &r_cap;
	r_hdr = MD3_LoadMesh (modelname, data, size,
			      pass_mins ? r_mins : NULL,
			      pass_maxs ? r_maxs : NULL);
	active_cap = NULL;

	if ((c_hdr == NULL) != (r_hdr == NULL))
	{
		fprintf (stderr, "FAIL [%s]: nullness mismatch C=%p Rust=%p\n",
			 label, (void *)c_hdr, (void *)r_hdr);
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
				fprintf (stderr, "FAIL [%s]: hunk byte[%d] C=0x%02x != Rust=0x%02x\n",
					 label, i, c_cap.hunk_buf[i], r_cap.hunk_buf[i]);
				exit (1);
			}
		}
	}

	free (c_cap.hunk_buf);
	free (r_cap.hunk_buf);
	cases_checked++;
}

static uint32_t rng_state = 0x5A17C0DEu;
static uint32_t next_u32 (void)
{
	uint32_t x = rng_state;
	x ^= x << 13;
	x ^= x >> 17;
	x ^= x << 5;
	rng_state = x;
	return x;
}

static byte *build_compact_many_tris (int nsurfaces, int tris_per_surf, int *out_size)
{
	int nverts = 3, nframes = 1;
	int ofs_frames = (int)sizeof(md3Header_t);
	int ofs_surfaces = ofs_frames + (int)sizeof(md3Frame_t);
	int payload_off = ofs_surfaces + nsurfaces * (int)sizeof(md3Surface_t);
	int tri_bytes = tris_per_surf * (int)sizeof(md3Triangle_t);
	int st_bytes = nverts * (int)sizeof(md3St_t);
	int vtx_bytes = nframes * nverts * (int)sizeof(md3Vertex_t);
	int total = payload_off + tri_bytes + st_bytes + vtx_bytes;
	byte *buf = (byte *)calloc (1, (size_t)total);
	int s;

	if (!buf) { perror ("calloc"); exit (2); }
	write_i32 (buf, 0, MD3_IDENT);
	write_i32 (buf, 4, MD3_VERSION);
	write_i32 (buf, 76, nframes);
	write_i32 (buf, 84, nsurfaces);
	write_i32 (buf, 92, ofs_frames);
	write_i32 (buf, 100, ofs_surfaces);
	write_i32 (buf, 104, total);

	for (s = 0; s < nsurfaces; s++)
	{
		size_t sb = (size_t)(ofs_surfaces + s * (int)sizeof(md3Surface_t));
		int rel = payload_off - (int)sb;
		write_i32 (buf, sb + 0, MD3_IDENT);
		write_i32 (buf, sb + 72, nframes);
		write_i32 (buf, sb + 76, 0);
		write_i32 (buf, sb + 80, nverts);
		write_i32 (buf, sb + 84, tris_per_surf);
		write_i32 (buf, sb + 88, rel);
		write_i32 (buf, sb + 92, 0);
		write_i32 (buf, sb + 96, rel + tri_bytes);
		write_i32 (buf, sb + 100, rel + tri_bytes + st_bytes);
		write_i32 (buf, sb + 104, (int)sizeof(md3Surface_t));
	}

	*out_size = total;
	return buf;
}

static byte *build_random_md3 (int nframes, int nsurfaces, int *out_size)
{
	int sverts[8], stris[8], sshaders[8], slen[8];
	int ofs_frames = (int)sizeof(md3Header_t);
	int ofs_surfaces = ofs_frames + nframes * (int)sizeof(md3Frame_t);
	int total = ofs_surfaces;
	byte *buf;
	int s, f, t, v, c;

	for (s = 0; s < nsurfaces; s++)
	{
		sverts[s] = 3 + (int)(next_u32 () % 7);
		stris[s] = 1 + (int)(next_u32 () % 6);
		sshaders[s] = (int)(next_u32 () % 3); /* 0, 1, or 2 */
		slen[s] = (int)sizeof(md3Surface_t)
			+ sshaders[s] * (int)sizeof(md3Shader_t)
			+ stris[s] * (int)sizeof(md3Triangle_t)
			+ sverts[s] * (int)sizeof(md3St_t)
			+ nframes * sverts[s] * (int)sizeof(md3Vertex_t);
		total += slen[s];
	}

	buf = (byte *)calloc (1, (size_t)total);
	if (!buf) { perror ("calloc"); exit (2); }
	write_i32 (buf, 0, MD3_IDENT);
	write_i32 (buf, 4, MD3_VERSION);
	write_i32 (buf, 76, nframes);
	write_i32 (buf, 84, nsurfaces);
	write_i32 (buf, 92, ofs_frames);
	write_i32 (buf, 100, ofs_surfaces);
	write_i32 (buf, 104, total);

	for (f = 0; f < nframes; f++)
	{
		size_t fb = (size_t)(ofs_frames + f * (int)sizeof(md3Frame_t));
		for (c = 0; c < 3; c++)
		{
			float lo = (float)((int)(next_u32 () % 200) - 100) * 0.25f;
			float hi = lo + (float)(1 + (next_u32 () % 100)) * 0.25f;
			write_f32 (buf, fb + (size_t)(c * 4), lo);
			write_f32 (buf, fb + 12 + (size_t)(c * 4), hi);
		}
		if ((next_u32 () & 3u) == 0)
		{
			/* Empty name with non-zero trailing garbage */
			buf[fb + 40] = '\0';
			memcpy (buf + fb + 41, "GARBAGE_TAIL_99", 15);
		}
		else if ((next_u32 () & 3u) == 1)
		{
			/* Unterminated 16-byte frame name */
			memset (buf + fb + 40, 'A' + (f % 26), 16);
		}
		else
		{
			snprintf ((char *)(buf + fb + 40), 16, "anim_%d", f);
		}
	}

	int sofs = ofs_surfaces;
	for (s = 0; s < nsurfaces; s++)
	{
		size_t sb = (size_t)sofs;
		int ofs_sh = (int)sizeof(md3Surface_t);
		int ofs_tr = ofs_sh + sshaders[s] * (int)sizeof(md3Shader_t);
		int ofs_st = ofs_tr + stris[s] * (int)sizeof(md3Triangle_t);
		int ofs_vt = ofs_st + sverts[s] * (int)sizeof(md3St_t);

		write_i32 (buf, sb + 0, MD3_IDENT);
		write_i32 (buf, sb + 72, nframes);
		write_i32 (buf, sb + 76, sshaders[s]);
		write_i32 (buf, sb + 80, sverts[s]);
		write_i32 (buf, sb + 84, stris[s]);
		write_i32 (buf, sb + 88, ofs_tr);
		write_i32 (buf, sb + 92, ofs_sh);
		write_i32 (buf, sb + 96, ofs_st);
		write_i32 (buf, sb + 100, ofs_vt);
		write_i32 (buf, sb + 104, slen[s]);

		if (sshaders[s] > 0)
		{
			size_t shb = sb + (size_t)ofs_sh;
			unsigned int mode = next_u32 () % 3u;
			if (mode == 0)
				buf[shb] = '\0'; /* empty shader -> later surface may provide one */
			else if (mode == 1)
				memset (buf + shb, 'X', 64); /* unterminated 64-byte shader */
			else
				snprintf ((char *)(buf + shb), 64, "models/rand/skin_%d", s);
		}

		for (t = 0; t < stris[s]; t++)
		{
			size_t tb = sb + (size_t)ofs_tr + (size_t)t * sizeof(md3Triangle_t);
			for (c = 0; c < 3; c++)
			{
				int idx;
				unsigned int roll = next_u32 () % 10u;
				if (roll == 0) idx = -1;
				else if (roll == 1) idx = sverts[s];
				else if (roll == 2) idx = INT_MAX;
				else idx = (int)(next_u32 () % (unsigned int)sverts[s]);
				write_i32 (buf, tb + (size_t)(c * 4), idx);
			}
		}

		for (v = 0; v < sverts[s]; v++)
		{
			size_t stb = sb + (size_t)ofs_st + (size_t)v * sizeof(md3St_t);
			write_f32 (buf, stb + 0, (float)(next_u32 () % 1000) / 1000.0f);
			write_f32 (buf, stb + 4, (float)(next_u32 () % 1000) / 1000.0f);
		}

		for (f = 0; f < nframes; f++)
		{
			for (v = 0; v < sverts[s]; v++)
			{
				size_t vb = sb + (size_t)ofs_vt
					+ (size_t)(f * sverts[s] + v) * sizeof(md3Vertex_t);
				write_i16 (buf, vb + 0, (int16_t)(next_u32 () & 0xFFFFu));
				write_i16 (buf, vb + 2, (int16_t)(next_u32 () & 0xFFFFu));
				write_i16 (buf, vb + 4, (int16_t)(next_u32 () & 0xFFFFu));
				buf[vb + 6] = (byte)(next_u32 () & 0xFFu);
				buf[vb + 7] = (byte)(next_u32 () & 0xFFu);
			}
		}

		sofs += slen[s];
	}

	*out_size = total;
	return buf;
}

int main (int argc, char **argv)
{
	const char *quad_path;
	FILE *f;
	long quad_size;
	byte *quad_buf;
	byte *mut;
	int ofs_s0;
	int lng, lat, trial;

	if (argc < 2)
	{
		fprintf (stderr, "usage: %s <path-to-quad.md3>\n", argv[0]);
		return 2;
	}
	quad_path = argv[1];

	/* 1. Exhaustive MD3_DecodeNormal bit-for-bit across all 65,536 (lng, lat) pairs. */
	for (lng = 0; lng < 256; lng++)
	{
		for (lat = 0; lat < 256; lat++)
		{
			md3Vertex_t v;
			vec3_t c_out, r_out;
			v.xyz[0] = (short)lng;
			v.xyz[1] = (short)lat;
			v.xyz[2] = (short)(lng ^ lat);
			v.normal[0] = (unsigned char)lng;
			v.normal[1] = (unsigned char)lat;
			C_MD3_DecodeNormal (&v, c_out);
			MD3_DecodeNormal (&v, r_out);
			if (memcmp (c_out, r_out, sizeof(vec3_t)) != 0)
			{
				fprintf (stderr,
					 "FAIL MD3_DecodeNormal(lng=%d, lat=%d): C=(%a,%a,%a) Rust=(%a,%a,%a)\n",
					 lng, lat, c_out[0], c_out[1], c_out[2], r_out[0], r_out[1], r_out[2]);
				return 1;
			}
		}
	}

	/* 2. Read real quad.md3 fixture. */
	f = fopen (quad_path, "rb");
	if (!f) { perror (quad_path); return 2; }
	fseek (f, 0, SEEK_END);
	quad_size = ftell (f);
	fseek (f, 0, SEEK_SET);
	quad_buf = (byte *)malloc ((size_t)quad_size);
	if (!quad_buf || fread (quad_buf, 1, (size_t)quad_size, f) != (size_t)quad_size)
	{
		fprintf (stderr, "failed to read %s\n", quad_path);
		return 2;
	}
	fclose (f);
	ofs_s0 = read_i32 (quad_buf, 100);

	/* 3. quad.md3 normal, poisoned hunk, null bounds, hunk failure, and truncations. */
	compare_load ("quad_valid", "models/test/quad.md3", quad_buf, (int)quad_size, 1, 1, 0, 0xA5);
	compare_load ("quad_null_both", "models/test/quad.md3", quad_buf, (int)quad_size, 0, 0, 0, 0x5A);
	compare_load ("quad_null_maxs", "models/test/quad.md3", quad_buf, (int)quad_size, 1, 0, 0, 0x33);
	compare_load ("quad_null_mins", "models/test/quad.md3", quad_buf, (int)quad_size, 0, 1, 0, 0xCC);
	compare_load ("quad_hunk_fail", "models/test/quad.md3", quad_buf, (int)quad_size, 1, 1, 1, 0x00);
	compare_load ("size_negative", "models/test/quad.md3", quad_buf, -1, 1, 1, 0, 0x00);
	compare_load ("size_zero", "models/test/quad.md3", quad_buf, 0, 1, 1, 0, 0x00);
	compare_load ("size_107", "models/test/quad.md3", quad_buf, 107, 1, 1, 0, 0x00);
	compare_load ("size_108", "models/test/quad.md3", quad_buf, 108, 1, 1, 0, 0x00);
	compare_load ("size_half", "models/test/quad.md3", quad_buf, (int)quad_size / 2, 1, 1, 0, 0x00);
	compare_load ("size_minus1", "models/test/quad.md3", quad_buf, (int)quad_size - 1, 1, 1, 0, 0x00);

	/* 4. Targeted malformed / overflow mutations of quad.md3. */
	mut = (byte *)malloc ((size_t)quad_size);
	if (!mut) { perror ("malloc"); return 2; }

#define MUTATE_AND_COMPARE(lbl, offset, val) do { \
	memcpy (mut, quad_buf, (size_t)quad_size); \
	write_i32 (mut, (size_t)(offset), (val)); \
	compare_load ((lbl), "models/bad.md3", mut, (int)quad_size, 1, 1, 0, 0x77); \
} while (0)

	MUTATE_AND_COMPARE ("bad_ident", 0, 0x33444D4D);
	MUTATE_AND_COMPARE ("bad_version_14", 4, 14);
	MUTATE_AND_COMPARE ("bad_version_16", 4, 16);
	MUTATE_AND_COMPARE ("frames_0", 76, 0);
	MUTATE_AND_COMPARE ("frames_over", 76, MD3_MAX_FRAMES + 1);
	MUTATE_AND_COMPARE ("surfs_0", 84, 0);
	MUTATE_AND_COMPARE ("surfs_over", 84, MD3_MAX_SURFACES + 1);
	MUTATE_AND_COMPARE ("ofs_frames_neg", 92, -4);
	MUTATE_AND_COMPARE ("ofs_frames_past", 92, (int)quad_size);
	MUTATE_AND_COMPARE ("ofs_frames_overflow", 92, INT_MAX - 8);
	MUTATE_AND_COMPARE ("ofs_surfs_neg", 100, -1);
	MUTATE_AND_COMPARE ("ofs_surfs_end", 100, (int)quad_size);
	MUTATE_AND_COMPARE ("surf0_past_end", 100, (int)quad_size - 16);
	MUTATE_AND_COMPARE ("surf0_bad_ident", ofs_s0 + 0, 0x01020304);
	MUTATE_AND_COMPARE ("surf0_frame_mismatch", ofs_s0 + 72, 1);
	MUTATE_AND_COMPARE ("surf0_verts_0", ofs_s0 + 80, 0);
	MUTATE_AND_COMPARE ("surf0_verts_over", ofs_s0 + 80, MD3_MAX_VERTS + 1);
	MUTATE_AND_COMPARE ("surf0_tris_0", ofs_s0 + 84, 0);
	MUTATE_AND_COMPARE ("surf0_tris_over", ofs_s0 + 84, MD3_MAX_TRIANGLES + 1);
	MUTATE_AND_COMPARE ("surf0_snext_small", ofs_s0 + 104, (int)sizeof(md3Surface_t) - 1);
	MUTATE_AND_COMPARE ("surf0_snext_past", ofs_s0 + 104, (int)quad_size);
	MUTATE_AND_COMPARE ("surf0_snext_overflow", ofs_s0 + 104, INT_MAX - 4);
	MUTATE_AND_COMPARE ("surf0_tris_neg", ofs_s0 + 88, -4);
	MUTATE_AND_COMPARE ("surf0_tris_overflow", ofs_s0 + 88, INT_MAX - 4);
	MUTATE_AND_COMPARE ("surf0_st_neg", ofs_s0 + 96, -4);
	MUTATE_AND_COMPARE ("surf0_st_overflow", ofs_s0 + 96, INT_MAX - 4);
	MUTATE_AND_COMPARE ("surf0_verts_neg", ofs_s0 + 100, -4);
	MUTATE_AND_COMPARE ("surf0_verts_overflow", ofs_s0 + 100, INT_MAX - 4);
	MUTATE_AND_COMPARE ("surf0_shader_oob", ofs_s0 + 92, (int)quad_size);
	MUTATE_AND_COMPARE ("surf0_shader_neg", ofs_s0 + 92, -4);

#undef MUTATE_AND_COMPARE

	/* 5. Triangle & posevert ceiling boundary cases. */
	{
		int sz = 0;
		byte *b;

		b = build_compact_many_tris (5, 7000, &sz);
		compare_load ("too_many_tris", "models/huge.md3", b, sz, 1, 1, 0, 0x11);
		free (b);

		b = build_compact_many_tris (3, 7282, &sz);
		compare_load ("too_many_poseverts", "models/dense.md3", b, sz, 1, 1, 0, 0x22);
		free (b);

		b = build_compact_many_tris (5, 4369, &sz); /* exact 21845 tris = 65535 poseverts */
		compare_load ("exact_65535_poseverts", "models/max.md3", b, sz, 1, 1, 0, 0x33);
		free (b);
	}

	/* 6. Randomized valid multi-surface/multi-frame models with edge cases. */
	for (trial = 0; trial < 24; trial++)
	{
		int nframes = 1 + (int)(next_u32 () % 5);
		int nsurfaces = 1 + (int)(next_u32 () % 4);
		int sz = 0;
		char label[64];
		byte *b = build_random_md3 (nframes, nsurfaces, &sz);
		snprintf (label, sizeof(label), "random_%d_f%d_s%d", trial, nframes, nsurfaces);
		compare_load (label, "models/rand.md3", b, sz, 1, 1, 0, (byte)(0x40 + trial));
		free (b);
	}

	free (mut);
	free (quad_buf);

	printf ("PASS: md3mesh C vs Rust differential oracle (65536 normal pairs + %d load scenarios)\n",
		cases_checked);
	return 0;
}
