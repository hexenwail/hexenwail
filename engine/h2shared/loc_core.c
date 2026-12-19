/* loc_core.c -- the 2021 Quake rerelease's localised text (#1291).
 *
 * Copyright (C) 1996-2001 Id Software, Inc.
 * Copyright (C) 2002-2009 John Fitzgibbons and others
 * Copyright (C) 2010-2014 QuakeSpasm developers
 *
 * This program is free software; you can redistribute it and/or modify it
 * under the terms of the GNU General Public License as published by the Free
 * Software Foundation; either version 2 of the License, or (at your option)
 * any later version.
 *
 * Ported from Ironwail d5979e28, Quake/common.c: LOC_LoadFile's parser and
 * hash, LOC_GetRawString, LOC_GetString, LOC_ParseArg, LOC_HasPlaceholders,
 * LOC_Format, UTF8_ReadCodePoint and UTF8_ToQuake, with qchar_to_unicode and
 * unicode_translit.h.  Where it differs, and why:
 *  - The file is found and read by localization.c; here is only the parse,
 *    so a test can run it on a synthetic loc_english.txt.
 *  - The zip is read over a FILE the caller opened (Sys_fopen, for UTF-8
 *    paths on Windows), not SDL_RWops; miniz here is built with
 *    MINIZ_NO_STDIO, so the read callback is ours, as in quakefs.rs.
 *  - No "developer 2" list of unprintable entries: it needs the engine's
 *    developer cvar, and changes nothing the player sees.
 *  - A failed hash insert cannot happen at a 50% load factor; Ironwail's
 *    Sys_Error there is an empty table here.
 *  - Values are transliterated after the whole file is split into lines.
 *    Ironwail transliterates each one before its line is terminated, so an
 *    unquoted value runs on into the lines after it (strlen past the '\n'),
 *    and an unquoted value an escape shortened keeps a stale tail.  The
 *    rerelease's own files quote every value, where the two agree.
 *  - Trailing blanks of an unquoted value are cut before the pointer moves.
 *    Ironwail writes the NUL first, onto the line's '\n', which ends the
 *    whole parse there and keeps one blank of the value.
 */

#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <ctype.h>
#include <limits.h>

#include "miniz.h"
#include "loc_core.h"

#define LOC_COUNTOF(a)	(sizeof(a) / sizeof((a)[0]))
#define UNICODE_UNKNOWN	0xFFFD
#define UNICODE_MAX	0x10FFFF
#define QCHAR_BOX	11

void (*loc_print) (const char *fmt, ...) = NULL;
#define LOC_PRINT(...)	do { if (loc_print) loc_print (__VA_ARGS__); } while (0)

typedef struct
{
	const char	*key;
	const char	*value;
} locentry_t;

static struct
{
	char		*text;
	locentry_t	*entries;
	int		numentries;
	int		maxnumentries;
	unsigned	*indices;
	unsigned	numindices;
} localization;

/* FNV-1a, Ironwail's COM_HashString */
static unsigned LOC_HashString (const char *str)
{
	unsigned hash = 0x811c9dc5u;
	while (*str)
	{
		hash ^= (unsigned char) *str++;
		hash *= 0x01000193u;
	}
	return hash;
}

static void LOC_Clear (void)
{
	free (localization.text);
	localization.text = NULL;
	localization.numentries = 0;
	localization.numindices = 0;
}

int LOC_ParseText (char *text)
{
	char	*cursor;
	int	i, lineno;

	LOC_Clear ();
	if (!text)
		return 0;
	localization.text = text;
	cursor = text;

	/* skip BOM */
	if ((unsigned char)cursor[0] == 0xEF && (unsigned char)cursor[1] == 0xBB &&
	    (unsigned char)cursor[2] == 0xBF)
		cursor += 3;

	lineno = 0;
	while (*cursor)
	{
		char *line, *equals;

		lineno++;

		/* skip leading whitespace */
		while (*cursor == ' ' || *cursor == '\t')
			++cursor;

		line = cursor;
		equals = NULL;
		/* find line end and first equals sign, if any */
		while (*cursor && *cursor != '\n')
		{
			if (*cursor == '=' && !equals)
				equals = cursor;
			cursor++;
		}

		if (line[0] == '/')
		{
			if (line[1] != '/')
				LOC_PRINT ("LOC_LoadFile: malformed comment on line %d\n", lineno);
		}
		else if (equals)
		{
			char	*key_end = equals;
			int	leading_quote, trailing_quote;
			locentry_t *entry;
			char	*value_src, *value_dst, *value;

			/* trim whitespace before equals sign */
			while (key_end != line && isspace ((unsigned char)key_end[-1]))
				key_end--;
			*key_end = 0;

			value = equals + 1;
			/* skip whitespace after equals sign */
			while (value != cursor && isspace ((unsigned char)*value))
				value++;

			leading_quote = (*value == '\"');
			trailing_quote = 0;
			value += leading_quote;

			/* transform escape sequences in-place */
			value_src = value;
			value_dst = value;
			while (value_src != cursor)
			{
				if (*value_src == '\\' && value_src + 1 != cursor)
				{
					char c = value_src[1];
					value_src += 2;
					switch (c)
					{
					case 'n': *value_dst++ = '\n'; break;
					case 't': *value_dst++ = '\t'; break;
					case 'v': *value_dst++ = '\v'; break;
					case 'b': *value_dst++ = '\b'; break;
					case 'f': *value_dst++ = '\f'; break;
					case '"':
					case '\'':
						*value_dst++ = c;
						break;
					default:
						LOC_PRINT ("LOC_LoadFile: unrecognized escape sequence \\%c on line %d\n", c, lineno);
						*value_dst++ = c;
						break;
					}
					continue;
				}

				if (*value_src == '\"')
				{
					trailing_quote = 1;
					*value_dst = 0;
					break;
				}

				*value_dst++ = *value_src++;
			}

			/* if not a quoted string, trim trailing whitespace */
			if (!trailing_quote)
			{
				while (value_dst != value && (value_dst[-1] == ' ' || value_dst[-1] == '\t'))
					*--value_dst = 0;
			}

			if (localization.numentries == localization.maxnumentries)
			{
				locentry_t *grown;
				int n = localization.maxnumentries + (localization.maxnumentries >> 1);

				/* grow by 50% */
				if (n < 32)
					n = 32;
				grown = (locentry_t *) realloc (localization.entries, sizeof(*grown) * n);
				if (!grown)
				{
					LOC_Clear ();
					return 0;
				}
				localization.entries = grown;
				localization.maxnumentries = n;
			}

			/* an unquoted value an escape shortened ends at value_dst */
			if (!trailing_quote && value_dst != cursor)
				*value_dst = 0;

			entry = &localization.entries[localization.numentries++];
			entry->key = line;
			entry->value = value;
		}

		if (*cursor)
			*cursor++ = 0;	/* terminate line and advance to next */
	}

	/* transliterated once every line is terminated */
	for (i = 0; i < localization.numentries; i++)
	{
		char *value = (char *) localization.entries[i].value;
		UTF8_ToQuake (value, strlen (value) + 1, value);
	}

	/* hash all entries */
	localization.numindices = localization.numentries * 2;	/* 50% load factor */
	if (localization.numindices == 0)
	{
		LOC_Clear ();
		return 0;
	}

	{
		unsigned *idx = (unsigned *) realloc (localization.indices,
						      localization.numindices * sizeof(*idx));
		if (!idx)
		{
			LOC_Clear ();
			return 0;
		}
		localization.indices = idx;
	}
	memset (localization.indices, 0, localization.numindices * sizeof(*localization.indices));

	for (i = 0; i < localization.numentries; i++)
	{
		locentry_t *entry = &localization.entries[i];
		unsigned pos = LOC_HashString (entry->key) % localization.numindices;

		while (localization.indices[pos])
		{
			++pos;
			if (pos == localization.numindices)
				pos = 0;
		}
		localization.indices[pos] = i + 1;
	}

	return localization.numentries;
}

const char *LOC_LookupRaw (const char *key)
{
	unsigned pos, end;

	if (!localization.numindices || !key || !*key || *key != '$')
		return NULL;
	key++;

	pos = LOC_HashString (key) % localization.numindices;
	end = pos;

	do
	{
		unsigned idx = localization.indices[pos];
		locentry_t *entry;
		if (!idx)
			return NULL;

		entry = &localization.entries[idx - 1];
		if (!strcmp (entry->key, key))
			return entry->value;

		++pos;
		if (pos == localization.numindices)
			pos = 0;
	} while (pos != end);

	return NULL;
}

const char *LOC_Lookup (const char *key)
{
	const char *value = LOC_LookupRaw (key);
	return value ? value : key;
}

/* Returns argument index (>= 0) and advances the string if it starts with a
 * placeholder ({} or {N}), otherwise returns a negative value and leaves the
 * pointer unchanged */
static int LOC_ParseArg (const char **pstr)
{
	int arg;
	const char *str = *pstr;

	if (*str != '{')
		return -1;
	++str;

	/* optional index, defaulting to 0 */
	arg = 0;
	while (*str >= '0' && *str <= '9')
		arg = arg * 10 + *str++ - '0';

	if (*str != '}')
		return -1;
	*pstr = ++str;

	return arg;
}

int LOC_HasPlaceholdersIn (const char *str)
{
	if (!localization.numindices)
		return 0;
	while (*str)
	{
		if (LOC_ParseArg (&str) >= 0)
			return 1;
		str++;
	}
	return 0;
}

size_t LOC_FormatWith (const char *format,
		       const char *(*getarg) (int idx, void *userdata),
		       void *userdata, char *out, size_t len)
{
	size_t written = 0;

	if (!len)
		return 0;
	--len;	/* reserve space for the terminator */

	while (*format && written < len)
	{
		const char *insert;
		size_t space_left, insert_len;
		int argindex = LOC_ParseArg (&format);

		if (argindex < 0)
		{
			out[written++] = *format++;
			continue;
		}

		insert = getarg (argindex, userdata);
		space_left = len - written;
		insert_len = strlen (insert);
		if (insert_len > space_left)
			insert_len = space_left;

		memcpy (out + written, insert, insert_len);
		written += insert_len;
	}

	out[written] = 0;
	return written;
}

/*
============================================================================
	UTF-8 to the Quake character set
============================================================================
*/

static const uint32_t utf8_maxcode[4] = {0x7F, 0x7FF, 0xFFFF, 0x10FFFF};

static char unicode_translit[65536][2];
static int unicode_translit_init = 0;

#include "unicode_translit.h"

static const uint32_t qchar_to_unicode[256] =
{
	0x00B7, 0,      0,      0,      0,      0x00B7, 0,      0,      0,      0,      '\n',   0x25A0, ' ',    0x25B6, 0x00B7, 0x00B7,
	0x301A, 0x301B, '0',    '1',    '2',    '3',    '4',    '5',    '6',    '7',    '8',    '9',    0x00B7, '-',    '-',    '-',
	' ',    '!',    '"',    '#',    '$',    '%',    '&',    '\'',   '(',    ')',    '*',    '+',    ',',    '-',    '.',    '/',
	'0',    '1',    '2',    '3',    '4',    '5',    '6',    '7',    '8',    '9',    ':',    ';',    '<',    '=',    '>',    '?',
	'@',    'A',    'B',    'C',    'D',    'E',    'F',    'G',    'H',    'I',    'J',    'K',    'L',    'M',    'N',    'O',
	'P',    'Q',    'R',    'S',    'T',    'U',    'V',    'W',    'X',    'Y',    'Z',    '[',    '\\',   ']',    '^',    '_',
	'`',    'a',    'b',    'c',    'd',    'e',    'f',    'g',    'h',    'i',    'j',    'k',    'l',    'm',    'n',    'o',
	'p',    'q',    'r',    's',    't',    'u',    'v',    'w',    'x',    'y',    'z',    '{',    '|',    '}',    '~',    0x2190,

	'-',    '-',    '-',    '-',    0,      0x2022, 0,      0,      0,      0,      '\n',   0x25A0, ' ',    0x25B6, 0x2022, 0x2022,
	0x301A, 0x301B, '0',    '1',    '2',    '3',    '4',    '5',    '6',    '7',    '8',    '9',    0x2022, '-',    '-',    '-',
	' ',    '!',    '"',    '#',    '$',    '%',    '&',    '\'',   '(',    ')',    '*',    '+',    ',',    '-',    '.',    '/',
	'0',    '1',    '2',    '3',    '4',    '5',    '6',    '7',    '8',    '9',    ':',    ';',    '<',    '=',    '>',    '?',
	'@',    'A',    'B',    'C',    'D',    'E',    'F',    'G',    'H',    'I',    'J',    'K',    'L',    'M',    'N',    'O',
	'P',    'Q',    'R',    'S',    'T',    'U',    'V',    'W',    'X',    'Y',    'Z',    '[',    '\\',   ']',    '^',    '_',
	'`',    'a',    'b',    'c',    'd',    'e',    'f',    'g',    'h',    'i',    'j',    'k',    'l',    'm',    'n',    'o',
	'p',    'q',    'r',    's',    't',    'u',    'v',    'w',    'x',    'y',    'z',    '{',    '|',    '}',    '~',    0x2190,
};

/* Reads at most 6 bytes from *src and advances the pointer.  Returns the
 * code point, or UNICODE_UNKNOWN on error. */
static uint32_t UTF8_ReadCodePoint (const char **src)
{
	const char	*text = *src;
	uint32_t	code, mask, i;
	uint8_t		first, cont;

	first = text[0];
	if (!first)
		return 0;

	if (first < 128)
	{
		*src = text + 1;
		return first;
	}

	if ((first & 0xC0) != 0xC0)
	{
		*src = text + 1;
		return UNICODE_UNKNOWN;
	}

	mask = first << 1;
	code = 0;
	for (i = 1; i < 6 && (mask & 0x80) != 0; i++, mask <<= 1)
	{
		cont = text[i];
		if (!cont)
		{
			*src = text + i;
			return UNICODE_UNKNOWN;
		}
		if ((cont & 0x80) != 0x80)
		{
			*src = text + i + 1;
			return UNICODE_UNKNOWN;
		}
		code = (code << 6) | (cont & 63);
	}

	mask = ((1 << (7 - i)) - 1);
	code |= (first & mask) << (6 * (i - 1));
	*src = text + i;

	if (code > UNICODE_MAX ||		/* out of range */
	    i > 4 ||				/* out of range/overlong */
	    code > utf8_maxcode[i - 1] ||	/* overlong */
	    code - 0xD800 < 1024)		/* surrogate */
		code = UNICODE_UNKNOWN;

	return code;
}

size_t UTF8_ToQuake (char *dst, size_t maxbytes, const char *src)
{
	size_t i;
	uint32_t cp;

	if (!unicode_translit_init)
	{
		/* precomputed single-character/two-character transliterations */
		for (i = 0; i < LOC_COUNTOF (unicode_translit_src); i++)
		{
			unicode_translit[unicode_translit_src[i].code][0] = unicode_translit_src[i].remap[0];
			unicode_translit[unicode_translit_src[i].code][1] = unicode_translit_src[i].remap[1];
		}

		/* Quake-specific characters, in reverse so a code point used
		 * by both a colored and a plain qchar maps to the plain one;
		 * 0 is not included */
		for (i = LOC_COUNTOF (qchar_to_unicode) - 1; i > 0; i--)
		{
			if (qchar_to_unicode[i] >= 128 && qchar_to_unicode[i] < LOC_COUNTOF (unicode_translit))
			{
				unicode_translit[qchar_to_unicode[i]][0] = (char) i;
				unicode_translit[qchar_to_unicode[i]][1] = '\0';
			}
		}

		/* map ASCII characters to themselves */
		for (i = 0; i < 128; i++)
		{
			unicode_translit[i][0] = (char) i;
			unicode_translit[i][1] = '\0';
		}

		/* everything else is QCHAR_BOX (unknown character) */
		for (i = 0; i < LOC_COUNTOF (unicode_translit); i++)
		{
			if (!unicode_translit[i][0])
			{
				unicode_translit[i][0] = QCHAR_BOX;
				unicode_translit[i][1] = '\0';
			}
		}

		unicode_translit_init = 1;
	}

	if (!maxbytes)
		return 0;

	--maxbytes;

	for (i = 0; i < maxbytes && *src; i++)
	{
		/* ASCII fast path */
		while (*src && i < maxbytes && (unsigned char)*src < 0x80)
			dst[i++] = *src++;

		if (!*src || i >= maxbytes)
			break;

		cp = UTF8_ReadCodePoint (&src);
		if (cp < LOC_COUNTOF (unicode_translit))
		{
			char c0 = unicode_translit[cp][0];
			char c1 = unicode_translit[cp][1];
			dst[i] = c0;
			if (c1 && i + 1 < maxbytes)
				dst[++i] = c1;
		}
		else
			dst[i] = QCHAR_BOX;
	}

	dst[i++] = '\0';

	return i;
}

/*
============================================================================
	QuakeEX.kpf, a zip
============================================================================
*/

static size_t LOC_ZipRead (void *opaque, mz_uint64 ofs, void *buf, size_t n)
{
	FILE *f = (FILE *) opaque;
	if (ofs > (mz_uint64) LONG_MAX || fseek (f, (long) ofs, SEEK_SET) != 0)
		return 0;
	return fread (buf, 1, n, f);
}

char *LOC_ReadZipEntry (FILE *f, const char *name)
{
	mz_zip_archive	archive;
	long		size;
	size_t		len = 0;
	char		*data, *text = NULL;

	if (!f || fseek (f, 0, SEEK_END) != 0 || (size = ftell (f)) <= 0)
		return NULL;

	memset (&archive, 0, sizeof(archive));
	archive.m_pRead = LOC_ZipRead;
	archive.m_pIO_opaque = f;
	if (!mz_zip_reader_init (&archive, (mz_uint64) size, 0))
		return NULL;
	data = (char *) mz_zip_reader_extract_file_to_heap (&archive, name, &len, 0);
	if (data)
	{
		/* miniz's default allocator is malloc (MZ_MALLOC), as Ironwail
		 * relies on when it reallocs the same buffer */
		text = (char *) realloc (data, len + 1);
		if (text)
			text[len] = 0;
		else
			free (data);
	}
	mz_zip_reader_end (&archive);
	return text;
}
