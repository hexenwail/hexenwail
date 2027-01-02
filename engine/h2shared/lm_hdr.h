/* SPDX-License-Identifier: GPL-2.0-or-later
 * lm_hdr.h -- HDR lightmap format selection, RGB9_E5 and RGBA16F packing (#1304 L5)
 *
 * Copyright (C) 2026  Contributors of the uHexen2 project
 *
 * Header-only and dependency-free, like lm_ceiling.h and bspx_lightgrid.h, so
 * engine/tests/hdr_lightmap_test.c and tools/test_hdr_lightmaps.py can test
 * the exact math, format selection and bounds checks under ASan/UBSan without
 * linking the client.
 *
 * BSPX LIGHTING_E5BGR9 (FTEQW specs/bspx.txt) stores one packed little-endian
 * 32-bit GL_RGB9_E5 / GL_UNSIGNED_INT_5_9_9_9_REV word per luxel:
 *   bits  0.. 8: 9-bit R mantissa
 *   bits  9..17: 9-bit G mantissa
 *   bits 18..26: 9-bit B mantissa
 *   bits 27..31: 5-bit shared exponent e (bias 15), value = m * 2^(e - 24)
 *
 * A logical value of 1.0 corresponds to identity lighting (byte 128 in 8-bit
 * lightmaps).  Values above 2.0 preserve full HDR headroom without clamping or
 * hue shifts, and values near 0 preserve full floating-point precision in dark
 * areas.
 */
#ifndef LM_HDR_H
#define LM_HDR_H

#include <limits.h>
#include <math.h>
#include <stddef.h>
#include <stdint.h>
#include <string.h>

#ifndef GL_RGB9_E5
#define GL_RGB9_E5			0x8C3D
#endif
#ifndef GL_UNSIGNED_INT_5_9_9_9_REV
#define GL_UNSIGNED_INT_5_9_9_9_REV	0x8C3E
#endif
#ifndef GL_RGBA16F
#define GL_RGBA16F			0x881A
#endif
#ifndef GL_HALF_FLOAT
#define GL_HALF_FLOAT			0x140B
#endif
#ifndef GL_RGBA8
#define GL_RGBA8			0x8058
#endif

#define LM_HDR_E5BGR9_MAX		65408.0f	/* 511 * 2^7 */
#define LM_HDR_HALF_MAX			65504.0f	/* max finite binary16 */

typedef enum
{
	LM_HDR_FMT_AUTO = 0,		/* "" or "auto": RGBA8 for LDR maps, RGB9_E5 / RGBA16F for HDR */
	LM_HDR_FMT_RGBA8 = 1,		/* GL_RGBA8, 4 Bpp, classic 8-bit LDR */
	LM_HDR_FMT_RGB9_E5 = 2,		/* GL_RGB9_E5, 4 Bpp, shared-exponent HDR (GL 4.3 / GLES3 / WebGL2) */
	LM_HDR_FMT_RGBA16F = 3		/* GL_RGBA16F, 8 Bpp, half-float HDR (GL 4.3 / GLES3 / SDL_GPU) */
} lm_hdr_fmt_t;

/* Exact IEEE 754 powers of two 2^(e - 24) for e = 0..31. */
static const float lm_hdr_exp_tab[32] = {
	1.0f / 16777216.0f, 1.0f / 8388608.0f, 1.0f / 4194304.0f, 1.0f / 2097152.0f,
	1.0f / 1048576.0f,  1.0f / 524288.0f,  1.0f / 262144.0f,  1.0f / 131072.0f,
	1.0f / 65536.0f,    1.0f / 32768.0f,   1.0f / 16384.0f,   1.0f / 8192.0f,
	1.0f / 4096.0f,     1.0f / 2048.0f,    1.0f / 1024.0f,    1.0f / 512.0f,
	1.0f / 256.0f,      1.0f / 128.0f,     1.0f / 64.0f,      1.0f / 32.0f,
	1.0f / 16.0f,       1.0f / 8.0f,       1.0f / 4.0f,       1.0f / 2.0f,
	1.0f,               2.0f,              4.0f,              8.0f,
	16.0f,              32.0f,             64.0f,             128.0f
};

static inline int lm_hdr_ascii_ieq (const char *a, const char *b)
{
	while (*a && *b)
	{
		unsigned char ca = (unsigned char)*a++;
		unsigned char cb = (unsigned char)*b++;
		if (ca >= 'A' && ca <= 'Z')
			ca = (unsigned char)(ca - 'A' + 'a');
		if (cb >= 'A' && cb <= 'Z')
			cb = (unsigned char)(cb - 'A' + 'a');
		if (ca != cb)
			return 0;
	}
	return *a == '\0' && *b == '\0';
}

/* Parse r_lightmap_format string.  Returns lm_hdr_fmt_t, or -1 if unknown. */
static inline int LM_HDR_ParseFormat (const char *str)
{
	if (!str || !*str || lm_hdr_ascii_ieq (str, "auto"))
		return LM_HDR_FMT_AUTO;
	if (lm_hdr_ascii_ieq (str, "rgb9e5") || lm_hdr_ascii_ieq (str, "e5bgr9") ||
	    lm_hdr_ascii_ieq (str, "rgb9_e5") || lm_hdr_ascii_ieq (str, "gl_rgb9_e5"))
		return LM_HDR_FMT_RGB9_E5;
	if (lm_hdr_ascii_ieq (str, "rgba16f") || lm_hdr_ascii_ieq (str, "gl_rgba16f") ||
	    lm_hdr_ascii_ieq (str, "fp16"))
		return LM_HDR_FMT_RGBA16F;
	if (lm_hdr_ascii_ieq (str, "rgba8") || lm_hdr_ascii_ieq (str, "rgba") ||
	    lm_hdr_ascii_ieq (str, "gl_rgba") || lm_hdr_ascii_ieq (str, "gl_rgba8") ||
	    lm_hdr_ascii_ieq (str, "ldr"))
		return LM_HDR_FMT_RGBA8;
	return -1;
}

/* Resolve the concrete GPU upload format.
 * SDL_GPU has native zero-copy RGBA16F (R16G16B16A16_FLOAT) and no E5B9G9R9
 * upload path, so RGB9_E5 upgrades cleanly to RGBA16F under -gpu.
 * Maps without LIGHTING_E5BGR9 stay RGBA8 under AUTO so they are byte-for-byte
 * unchanged. */
static inline int LM_HDR_ResolveFormat (int parsed, int has_hdr_data, int is_sdlgpu)
{
	if (parsed == LM_HDR_FMT_RGBA8)
		return LM_HDR_FMT_RGBA8;
	if (parsed == LM_HDR_FMT_RGBA16F)
		return LM_HDR_FMT_RGBA16F;
	if (parsed == LM_HDR_FMT_RGB9_E5)
		return is_sdlgpu ? LM_HDR_FMT_RGBA16F : LM_HDR_FMT_RGB9_E5;
	/* LM_HDR_FMT_AUTO or unknown fallback */
	if (!has_hdr_data)
		return LM_HDR_FMT_RGBA8;
	return is_sdlgpu ? LM_HDR_FMT_RGBA16F : LM_HDR_FMT_RGB9_E5;
}

static inline const char *LM_HDR_FormatName (int fmt)
{
	switch (fmt)
	{
	case LM_HDR_FMT_RGB9_E5:	return "RGB9_E5";
	case LM_HDR_FMT_RGBA16F:	return "RGBA16F";
	default:			return "RGBA8";
	}
}

static inline int LM_HDR_FormatBytes (int fmt)
{
	return (fmt == LM_HDR_FMT_RGBA16F) ? 8 : 4;
}

/* True if count 4-byte E5BGR9 samples fit safely in a Hunk_AllocName(int) block. */
static inline int LM_HDR_SamplesFit (long samples)
{
	return samples > 0 && samples <= (long)((INT_MAX - 64) / 4);
}

/* Unaligned little-endian copy of `count` packed E5BGR9 words. */
static inline void LM_HDR_CopyWordsLE (const unsigned char *packed, unsigned int *out, long count)
{
	long i;

	for (i = 0; i < count; i++)
	{
		const unsigned char *p = packed + (size_t)i * 4;
		out[i] = (unsigned int)p[0] |
			 ((unsigned int)p[1] << 8) |
			 ((unsigned int)p[2] << 16) |
			 ((unsigned int)p[3] << 24);
	}
}

/* Decode one packed E5BGR9 word to linear RGB float (1.0 == identity light). */
static inline void LM_HDR_UnpackE5BGR9 (uint32_t word, float out[3])
{
	const float scale = lm_hdr_exp_tab[(word >> 27) & 0x1Fu];

	out[0] = (float)(word & 0x1FFu) * scale;
	out[1] = (float)((word >> 9) & 0x1FFu) * scale;
	out[2] = (float)((word >> 18) & 0x1FFu) * scale;
}

/* Encode non-negative linear RGB float to GL_RGB9_E5 / GL_UNSIGNED_INT_5_9_9_9_REV.
 * NaN and negative inputs clamp to 0; values above 65408 and +Inf clamp to 65408. */
static inline uint32_t LM_HDR_PackE5BGR9 (float r, float g, float b)
{
	float maxc, denom;
	uint32_t bits;
	int exp_f, exp_shared, maxm, rm, gm, bm;

	if (!(r > 0.0f)) r = 0.0f; else if (r > LM_HDR_E5BGR9_MAX) r = LM_HDR_E5BGR9_MAX;
	if (!(g > 0.0f)) g = 0.0f; else if (g > LM_HDR_E5BGR9_MAX) g = LM_HDR_E5BGR9_MAX;
	if (!(b > 0.0f)) b = 0.0f; else if (b > LM_HDR_E5BGR9_MAX) b = LM_HDR_E5BGR9_MAX;

	maxc = r > g ? r : g;
	if (b > maxc)
		maxc = b;
	if (maxc <= 0.0f)
		return 0u;

	memcpy (&bits, &maxc, sizeof(bits));
	exp_f = (int)((bits >> 23) & 0xFFu) - 127;
	exp_shared = exp_f + 16;
	if (exp_shared < 0)
		exp_shared = 0;
	else if (exp_shared > 31)
		exp_shared = 31;

	denom = lm_hdr_exp_tab[exp_shared];
	maxm = (int)floorf (maxc / denom + 0.5f);
	if (maxm >= 512)
	{
		if (exp_shared < 31)
		{
			exp_shared++;
			denom = lm_hdr_exp_tab[exp_shared];
		}
	}

	rm = (int)floorf (r / denom + 0.5f);
	gm = (int)floorf (g / denom + 0.5f);
	bm = (int)floorf (b / denom + 0.5f);
	if (rm < 0) rm = 0; else if (rm > 511) rm = 511;
	if (gm < 0) gm = 0; else if (gm > 511) gm = 511;
	if (bm < 0) bm = 0; else if (bm > 511) bm = 511;

	return ((uint32_t)exp_shared << 27) |
	       ((uint32_t)bm << 18) |
	       ((uint32_t)gm << 9) |
	       (uint32_t)rm;
}

/* Encode non-negative float to IEEE 754 binary16 (round-to-nearest-even).
 * NaN / negative -> 0.0; >= 65504.0 / +Inf -> 0x7BFF (max finite half). */
static inline uint16_t LM_HDR_FloatToHalf (float v)
{
	uint32_t bits, mant;
	int exp;

	if (!(v > 0.0f))
		return 0u;
	if (v >= LM_HDR_HALF_MAX)
		return 0x7BFFu;

	memcpy (&bits, &v, sizeof(bits));
	exp = (int)((bits >> 23) & 0xFFu) - 127;
	mant = bits & 0x7FFFFFu;

	if (exp < -25)
		return 0u;
	if (exp < -14)
	{
		uint32_t full = mant | 0x800000u;
		int shift = -1 - exp;	/* 14..24 */
		uint32_t half_bit = 1u << (shift - 1);
		uint32_t rem = full & ((1u << shift) - 1u);
		uint32_t h = full >> shift;
		if (rem > half_bit || (rem == half_bit && (h & 1u)))
			h++;
		return (uint16_t)h;
	}
	else
	{
		uint32_t exp_h = (uint32_t)(exp + 15);
		uint32_t rem = mant & 0x1FFFu;
		uint32_t m_h = mant >> 13;
		if (rem > 0x1000u || (rem == 0x1000u && (m_h & 1u)))
		{
			m_h++;
			if (m_h >= 0x400u)
			{
				m_h = 0u;
				exp_h++;
			}
		}
		if (exp_h >= 31u)
			return 0x7BFFu;
		return (uint16_t)((exp_h << 10) | m_h);
	}
}

/* Decode non-negative IEEE 754 binary16 to float (for tests and diagnostics). */
static inline float LM_HDR_HalfToFloat (uint16_t h)
{
	uint32_t exp = (h >> 10) & 0x1Fu;
	uint32_t mant = h & 0x3FFu;
	uint32_t bits;
	float out;

	if (exp == 0u)
		return (float)mant * (1.0f / 16777216.0f);	/* mant * 2^-24 */
	if (exp == 31u)
		return LM_HDR_HALF_MAX;
	bits = ((exp + 112u) << 23) | (mant << 13);
	memcpy (&out, &bits, sizeof(out));
	return out;
}

static inline void LM_HDR_PackRGBA16F (uint16_t out[4], float r, float g, float b, float a)
{
	out[0] = LM_HDR_FloatToHalf (r);
	out[1] = LM_HDR_FloatToHalf (g);
	out[2] = LM_HDR_FloatToHalf (b);
	out[3] = LM_HDR_FloatToHalf (a);
}

#endif /* LM_HDR_H */
