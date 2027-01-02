/*
 * gl_postprocshader.h -- r_postprocshader preset lookup & .pp parser (#1304 P3).
 *
 * Pure C99 metadata for configurable post-process shaders running inside
 * spp_frag.glsl across Desktop GL 4.3, OpenGL ES 3.0 / WebGL2, and SDL_GPU
 * (Vulkan SPIR-V) with zero extra FBOs, zero extra samplers, and unchanged
 * 80-byte PpParams layout (pp_i0.z = mode, pp_i0.w = strength * 1000).
 *
 * Users can select any built-in shader by name or index via r_postprocshader
 * (e.g. "sepia", "crt", "grayscale", "sharpen", "chromatic", "edge",
 * "nightvision") or reference a custom shaders/postproc/<name>.pp preset file.
 *
 * Copyright (C) 2026  Hexenwail contributors
 *
 * This program is free software; you can redistribute it and/or modify
 * it under the terms of the GNU General Public License as published by
 * the Free Software Foundation; either version 2 of the License, or
 * (at your option) any later version.
 */

#ifndef GL_POSTPROCSHADER_H
#define GL_POSTPROCSHADER_H

#include <stddef.h>
#include <stdlib.h>
#include <string.h>

typedef enum
{
	PP_SHADER_NONE = 0,
	PP_SHADER_GRAYSCALE = 1,
	PP_SHADER_SEPIA = 2,
	PP_SHADER_INVERT = 3,
	PP_SHADER_CRT = 4,
	PP_SHADER_VIGNETTE = 5,
	PP_SHADER_SHARPEN = 6,
	PP_SHADER_POSTERIZE = 7,
	PP_SHADER_CHROMATIC = 8,
	PP_SHADER_EDGE = 9,
	PP_SHADER_NIGHTVISION = 10,
	PP_SHADER_COUNT = 11
} pp_shader_id_t;

typedef struct
{
	pp_shader_id_t	mode;
	float		strength;
	int		has_strength;
} pp_shader_preset_t;

static inline char PP_ShaderLower (char c)
{
	return (c >= 'A' && c <= 'Z') ? (char)(c + ('a' - 'A')) : c;
}

static inline int PP_ShaderEqI (const char *a, size_t alen, const char *b)
{
	size_t i;

	for (i = 0; i < alen; i++)
	{
		if (b[i] == '\0' || PP_ShaderLower (a[i]) != PP_ShaderLower (b[i]))
			return 0;
	}
	return b[alen] == '\0';
}

static inline void PP_ShaderTrim (const char *s, const char **out_start, size_t *out_len)
{
	const char *p = s;
	size_t n;

	if (!p)
	{
		*out_start = "";
		*out_len = 0;
		return;
	}
	while (*p == ' ' || *p == '\t' || *p == '\r' || *p == '\n')
		p++;
	n = strlen (p);
	while (n > 0 && (p[n - 1] == ' ' || p[n - 1] == '\t' || p[n - 1] == '\r' || p[n - 1] == '\n'))
		n--;
	if (n >= 2 && p[0] == '"' && p[n - 1] == '"')
	{
		p++;
		n -= 2;
	}
	*out_start = p;
	*out_len = n;
}

static inline int PP_ShaderIsExplicitOff (const char *name)
{
	const char *p;
	size_t n;

	PP_ShaderTrim (name, &p, &n);
	return n == 0 ||
	       PP_ShaderEqI (p, n, "0") ||
	       PP_ShaderEqI (p, n, "none") ||
	       PP_ShaderEqI (p, n, "off");
}

static inline pp_shader_id_t PP_ShaderLookup (const char *name)
{
	const char *p;
	size_t n;

	PP_ShaderTrim (name, &p, &n);
	if (n == 0 || PP_ShaderEqI (p, n, "0") || PP_ShaderEqI (p, n, "none") || PP_ShaderEqI (p, n, "off"))
		return PP_SHADER_NONE;
	if (PP_ShaderEqI (p, n, "grayscale") || PP_ShaderEqI (p, n, "greyscale") ||
	    PP_ShaderEqI (p, n, "mono") || PP_ShaderEqI (p, n, "1"))
		return PP_SHADER_GRAYSCALE;
	if (PP_ShaderEqI (p, n, "sepia") || PP_ShaderEqI (p, n, "2"))
		return PP_SHADER_SEPIA;
	if (PP_ShaderEqI (p, n, "invert") || PP_ShaderEqI (p, n, "negative") || PP_ShaderEqI (p, n, "3"))
		return PP_SHADER_INVERT;
	if (PP_ShaderEqI (p, n, "crt") || PP_ShaderEqI (p, n, "scanlines") || PP_ShaderEqI (p, n, "4"))
		return PP_SHADER_CRT;
	if (PP_ShaderEqI (p, n, "vignette") || PP_ShaderEqI (p, n, "5"))
		return PP_SHADER_VIGNETTE;
	if (PP_ShaderEqI (p, n, "sharpen") || PP_ShaderEqI (p, n, "unsharp") || PP_ShaderEqI (p, n, "6"))
		return PP_SHADER_SHARPEN;
	if (PP_ShaderEqI (p, n, "posterize") || PP_ShaderEqI (p, n, "7"))
		return PP_SHADER_POSTERIZE;
	if (PP_ShaderEqI (p, n, "chromatic") || PP_ShaderEqI (p, n, "ca") || PP_ShaderEqI (p, n, "8"))
		return PP_SHADER_CHROMATIC;
	if (PP_ShaderEqI (p, n, "edge") || PP_ShaderEqI (p, n, "sobel") ||
	    PP_ShaderEqI (p, n, "outline") || PP_ShaderEqI (p, n, "9"))
		return PP_SHADER_EDGE;
	if (PP_ShaderEqI (p, n, "nightvision") || PP_ShaderEqI (p, n, "nvg") || PP_ShaderEqI (p, n, "10"))
		return PP_SHADER_NIGHTVISION;

	return PP_SHADER_NONE;
}

static inline const char *PP_ShaderCanonicalName (pp_shader_id_t id)
{
	switch (id)
	{
	case PP_SHADER_NONE:		return "none";
	case PP_SHADER_GRAYSCALE:	return "grayscale";
	case PP_SHADER_SEPIA:		return "sepia";
	case PP_SHADER_INVERT:		return "invert";
	case PP_SHADER_CRT:		return "crt";
	case PP_SHADER_VIGNETTE:	return "vignette";
	case PP_SHADER_SHARPEN:		return "sharpen";
	case PP_SHADER_POSTERIZE:	return "posterize";
	case PP_SHADER_CHROMATIC:	return "chromatic";
	case PP_SHADER_EDGE:		return "edge";
	case PP_SHADER_NIGHTVISION:	return "nightvision";
	default:			return "none";
	}
}

/*
 * Validate a relative preset filename stem for shaders/postproc/<name>.pp:
 * allow ASCII alphanumerics, '_', '-', '.' (no leading '.', no "..", no path
 * separators, max 63 chars).
 */
static inline int PP_ShaderValidRelName (const char *name)
{
	const char *p;
	size_t n, i;

	PP_ShaderTrim (name, &p, &n);
	if (n == 0 || n > 63 || p[0] == '.')
		return 0;
	for (i = 0; i < n; i++)
	{
		char c = p[i];
		int ok = (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') ||
			 (c >= '0' && c <= '9') || c == '_' || c == '-' || c == '.';
		if (!ok)
			return 0;
		if (c == '.' && i + 1 < n && p[i + 1] == '.')
			return 0;
	}
	return 1;
}

static inline float PP_ShaderClampStrength (float v)
{
	if (!(v > 0.0f))	/* catches <= 0 and NaN */
		return 0.0f;
	if (v > 2.0f)
		return 2.0f;
	return v;
}

static inline int PP_ShaderPackStrength (float strength)
{
	float clamped = PP_ShaderClampStrength (strength);
	return (int)(clamped * 1000.0f + 0.5f);
}

/*
 * Parse a simple key/value .pp preset file:
 *   shader <builtin_name>
 *   strength <0.0..2.0>
 * Blank lines and # / // comments are ignored.  Returns 1 if a valid non-none
 * shader mode was parsed, 0 otherwise.
 */
static inline int PP_ShaderParsePreset (const char *text, pp_shader_preset_t *out)
{
	const char *p = text;

	if (!out)
		return 0;
	out->mode = PP_SHADER_NONE;
	out->strength = 1.0f;
	out->has_strength = 0;
	if (!p)
		return 0;

	while (*p)
	{
		const char *line = p;
		size_t len = 0;
		const char *k, *v;
		size_t klen, vlen;

		while (p[len] && p[len] != '\n' && p[len] != '\r')
			len++;
		p += len;
		while (*p == '\n' || *p == '\r')
			p++;

		while (len > 0 && (*line == ' ' || *line == '\t'))
		{
			line++;
			len--;
		}
		if (len == 0 || line[0] == '#' || (len >= 2 && line[0] == '/' && line[1] == '/'))
			continue;

		k = line;
		klen = 0;
		while (klen < len && k[klen] != ' ' && k[klen] != '\t' && k[klen] != '=')
			klen++;
		v = k + klen;
		vlen = len - klen;
		while (vlen > 0 && (*v == ' ' || *v == '\t' || *v == '='))
		{
			v++;
			vlen--;
		}
		while (vlen > 0 && (v[vlen - 1] == ' ' || v[vlen - 1] == '\t'))
			vlen--;

		if (PP_ShaderEqI (k, klen, "shader") || PP_ShaderEqI (k, klen, "base"))
		{
			char buf[64];
			size_t copy = vlen < sizeof(buf) - 1 ? vlen : sizeof(buf) - 1;
			memcpy (buf, v, copy);
			buf[copy] = '\0';
			out->mode = PP_ShaderLookup (buf);
		}
		else if (PP_ShaderEqI (k, klen, "strength"))
		{
			char buf[64];
			size_t copy = vlen < sizeof(buf) - 1 ? vlen : sizeof(buf) - 1;
			char *end = NULL;
			float val;

			memcpy (buf, v, copy);
			buf[copy] = '\0';
			val = (float)strtod (buf, &end);
			if (end != buf)
			{
				out->strength = PP_ShaderClampStrength (val);
				out->has_strength = 1;
			}
		}
	}

	return out->mode != PP_SHADER_NONE;
}

#endif /* GL_POSTPROCSHADER_H */
