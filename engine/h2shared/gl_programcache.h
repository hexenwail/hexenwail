/* gl_programcache.h -- desktop GL program binaries, private to gl_shader.c
 *
 * Copyright (C) 2026  Contributors of the uHexen2 project
 *
 * This program is free software; you can redistribute it and/or modify
 * it under the terms of the GNU General Public License as published by
 * the Free Software Foundation; either version 2 of the License, or (at
 * your option) any later version.
 */

#ifndef USE_GLES

/* The desktop context is GL 4.3, but the Windows headers stop at 1.1. */
#ifndef GL_PROGRAM_BINARY_RETRIEVABLE_HINT
#define GL_PROGRAM_BINARY_RETRIEVABLE_HINT	0x8257
#define GL_PROGRAM_BINARY_LENGTH		0x8741
#define GL_NUM_PROGRAM_BINARY_FORMATS		0x87FE
#define GL_PROGRAM_BINARY_FORMATS		0x87FF
#endif
#ifndef GL_CONTEXT_FLAGS
#define GL_CONTEXT_FLAGS			0x821E
#endif
#ifndef GL_CONTEXT_PROFILE_MASK
#define GL_CONTEXT_PROFILE_MASK			0x9126
#endif

typedef void (APIENTRY *rp_binary_fn)(GLuint, GLenum, const void *, GLsizei);
typedef void (APIENTRY *rp_get_binary_fn)(GLuint, GLsizei, GLsizei *, GLenum *, void *);
typedef void (APIENTRY *rp_parameter_fn)(GLuint, GLenum, GLint);

static struct {
	qboolean		enabled;
	rp_binary_fn		binary;
	rp_get_binary_fn	get_binary;
	rp_parameter_fn		parameter;
	GLint			formats[64], num_formats;
	uint64_t		driver;
	char			dir[MAX_OSPATH];
	unsigned int		hits, misses, rejected, stores, write_failures;
} rp_cache;

/* One replaceable slot per program, not an ever-growing file per revision.
 * Native endian by design: like the payload, this header is machine-local. */
#define RP_CACHE_MAGIC		0x48574731u	/* HWG1 */
#define RP_CACHE_MAX_BYTES	(16 * 1024 * 1024)

typedef struct {
	uint64_t	key;
	uint32_t	magic, format, length, checksum;
} rp_cache_header_t;

/* FNV-1a over the link inputs. Include string terminators so a change to
 * a chunk boundary cannot leave the key unchanged. */
static uint64_t RP_CacheHash (uint64_t hash, const void *bytes, size_t length)
{
	const unsigned char *p = (const unsigned char *) bytes;
	while (length--)
		hash = (hash ^ *p++) * UINT64_C(1099511628211);
	return hash;
}

static uint64_t RP_CacheString (uint64_t hash, const char *str)
{
	return RP_CacheHash (hash, str, strlen (str) + 1);
}

static uint64_t RP_CacheKey (const rprog_def_t *def)
{
	uint64_t key = RP_CacheString (rp_cache.driver, def->name);
	int i, n = RP_NumStages (def);

	key = RP_CacheHash (key, &def->link, sizeof(def->link));
	/* RP_Submit binds these before linking. Explicit GLSL locations and
	 * every variant define are already part of the two stage chunks. */
	if (def->link == RPROG_LINK_ATTRIBS)
		key = RP_CacheString (key, "a_position=" GLSL_STR(ATTR_POSITION)
					  ",a_lmcoord=" GLSL_STR(ATTR_LMCOORD)
					  ",a_color=" GLSL_STR(ATTR_COLOR));
	if (def->link == RPROG_LINK_ATTRIBS || def->link == RPROG_LINK_TEXCOORD)
		key = RP_CacheString (key, "a_texcoord=" GLSL_STR(ATTR_TEXCOORD));
	for (i = 0; i < n; i++)
	{
		key = RP_CacheString (key, def->stage[i].header);
		key = RP_CacheString (key, def->stage[i].body);
	}
	return key;
}

static void RP_CacheInit (void)
{
	static const GLenum identity[] = { GL_VENDOR, GL_RENDERER, GL_VERSION, GL_SHADING_LANGUAGE_VERSION };
	GLint context[] = { sizeof(void *), 0, 0 };
	int err = 0;
	size_t i;

	memset (&rp_cache, 0, sizeof(rp_cache));
	rp_cache.binary = (rp_binary_fn) SDL_GL_GetProcAddress ("glProgramBinary");
	rp_cache.get_binary = (rp_get_binary_fn) SDL_GL_GetProcAddress ("glGetProgramBinary");
	rp_cache.parameter = (rp_parameter_fn) SDL_GL_GetProcAddress ("glProgramParameteri");
	glGetIntegerv_fp (GL_NUM_PROGRAM_BINARY_FORMATS, &rp_cache.num_formats);
	if (!rp_cache.binary || !rp_cache.get_binary || !rp_cache.parameter ||
	    rp_cache.num_formats <= 0 || rp_cache.num_formats > (int)SDL_arraysize (rp_cache.formats))
	{
		Con_Diagf (SHADER, "Shader cache: driver does not support program binaries\n");
		return;
	}
	glGetIntegerv_fp (GL_PROGRAM_BINARY_FORMATS, rp_cache.formats);
	glGetIntegerv_fp (GL_CONTEXT_PROFILE_MASK, &context[1]);
	glGetIntegerv_fp (GL_CONTEXT_FLAGS, &context[2]);
	rp_cache.driver = RP_CacheString (UINT64_C(14695981039346656037), PLATFORM_STRING);
	rp_cache.driver = RP_CacheHash (rp_cache.driver, context, sizeof(context));
	for (i = 0; i < SDL_arraysize (identity); i++)
	{
		const char *s = (const char *) glGetString_fp (identity[i]);
		if (!s || !*s)
			return;
		rp_cache.driver = RP_CacheString (rp_cache.driver, s);
	}

	/* Do not search game data or packs for driver executables. */
	FS_MakePath_BUF (FS_USERBASE, &err, rp_cache.dir, sizeof(rp_cache.dir), "shadercache");
	if (err || Sys_mkdir (rp_cache.dir, false) != 0)
	{
		Con_Infof (SHADER, "WARNING: Shader cache directory unavailable.\n  %s\n", rp_cache.dir);
		return;
	}
	rp_cache.enabled = true;
}

static qboolean RP_CachePath (const rprog_def_t *def, char *path)
{
	int n = q_snprintf (path, MAX_OSPATH, "%s/%s.bin", rp_cache.dir, def->name);
	return n >= 0 && n < MAX_OSPATH;
}

static qboolean RP_CacheFormat (GLenum format)
{
	int i;
	for (i = 0; i < rp_cache.num_formats; i++)
		if ((GLenum) rp_cache.formats[i] == format)
			return true;
	return false;
}

static GLuint RP_CacheLoad (const rprog_def_t *def)
{
	char path[MAX_OSPATH];
	rp_cache_header_t h;
	FILE *f;
	void *data = NULL;
	GLuint prog = 0;
	GLint linked = GL_FALSE;

	if (!rp_cache.enabled)
		return 0;
	if (!RP_CachePath (def, path) || !(f = Sys_fopen (path, "rb")))
	{
		rp_cache.misses++;
		return 0;
	}
	/* Never hand malformed data to the driver. Check the advertised format,
	 * exact file extent and a checksum seeded with the binary format. */
	if (fread (&h, sizeof(h), 1, f) == 1 && h.magic == RP_CACHE_MAGIC &&
	    h.length > 0 && h.length <= RP_CACHE_MAX_BYTES && RP_CacheFormat (h.format) &&
	    h.key == RP_CacheKey (def) && (data = malloc (h.length)) != NULL &&
	    fread (data, 1, h.length, f) == h.length && fgetc (f) == EOF && !ferror (f) &&
	    h.checksum == SDL_murmur3_32 (data, h.length, h.format))
	{
		prog = glCreateProgram_fp ();
		if (prog)
		{
			rp_cache.binary (prog, h.format, data, h.length);
			glGetProgramiv_fp (prog, GL_LINK_STATUS, &linked);
			if (!linked)
			{
				glDeleteProgram_fp (prog);
				prog = 0;
			}
		}
	}
	fclose (f);
	free (data);
	if (prog)
		rp_cache.hits++;
	else
	{
		rp_cache.misses++;
		rp_cache.rejected++;
	}
	return prog;
}

static void RP_CachePrepare (GLuint prog)
{
	if (rp_cache.enabled)
		rp_cache.parameter (prog, GL_PROGRAM_BINARY_RETRIEVABLE_HINT, GL_TRUE);
}

static qboolean RP_CacheWrite (const char *path, const rp_cache_header_t *h, const void *data)
{
	char tmp[MAX_OSPATH];
	FILE *f;
	qboolean ok;
	int n;

	/* Competing game instances must never share an open temporary file. */
	n = q_snprintf (tmp, sizeof(tmp), "%s.%08x.tmp", path, (unsigned int)SDL_GetPerformanceCounter ());
	if (n < 0 || n >= (int)sizeof(tmp) || !(f = Sys_fopen (tmp, "wbx")))
		return false;
	ok = fwrite (h, sizeof(*h), 1, f) == 1 && fwrite (data, 1, h->length, f) == h->length;
	if (fclose (f) != 0 || !ok || Sys_rename (tmp, path) != 0)
	{
		Sys_unlink (tmp);
		return false;
	}
	return true;
}

static void RP_CacheStore (const rprog_def_t *def, GLuint prog)
{
	char path[MAX_OSPATH];
	rp_cache_header_t h;
	GLint capacity = 0;
	GLsizei length = 0;
	GLenum format = 0;
	void *data;

	if (!rp_cache.enabled)
		return;
	glGetProgramiv_fp (prog, GL_PROGRAM_BINARY_LENGTH, &capacity);
	if (capacity <= 0 || capacity > RP_CACHE_MAX_BYTES || !RP_CachePath (def, path) ||
	    !(data = malloc (capacity)))
	{
		rp_cache.write_failures++;
		return;
	}
	rp_cache.get_binary (prog, capacity, &length, &format, data);
	if (length > 0 && length <= capacity && RP_CacheFormat (format))
	{
		h.key = RP_CacheKey (def);
		h.magic = RP_CACHE_MAGIC;
		h.format = format;
		h.length = length;
		h.checksum = SDL_murmur3_32 (data, h.length, h.format);
		if (RP_CacheWrite (path, &h, data))
			rp_cache.stores++;
		else
			rp_cache.write_failures++;
	}
	else
		rp_cache.write_failures++;
	free (data);
}

#endif /* !USE_GLES */
