/* loc_core.h -- the 2021 Quake rerelease's localised text (#1291).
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
 * Ironwail d5979e28 (Quake/common.c and Quake/unicode_translit.h).
 * The parser, formatter and mount lifecycle live in rust/src/localization.rs.
 */

#ifndef LOC_CORE_H
#define LOC_CORE_H

#include <stddef.h>
#include <stdio.h>

/* Optional parser diagnostic sink. The engine uses developer output by default. */
extern void (*loc_print) (const char *fmt, ...);

/* Replace the table with the loc_*.txt in `text', which must be a malloc'd,
 * NUL-terminated buffer: the table takes it over and edits it in place.
 * NULL clears the table.  Returns how many strings it now holds; 0 leaves
 * it empty (and frees `text'), as Ironwail's "No localized strings". */
int LOC_ParseText (char *text);

/* `name' from the zip archive open as `f' (QuakeEX.kpf), malloc'd and
 * NUL-terminated, or NULL.  The caller opens and closes `f'. */
char *LOC_ReadZipEntry (FILE *f, const char *name);

/* `key' is "$name": its localised value, or NULL when the table lacks it,
 * is empty, or the key does not start with '$'. */
const char *LOC_LookupRaw (const char *key);
/* The same, falling back to `key' itself. */
const char *LOC_Lookup (const char *key);

/* Does `str' hold a {} or {N} placeholder?  Always false with no table
 * loaded, as Ironwail's: an original Quake string is never reformatted. */
int LOC_HasPlaceholdersIn (const char *str);

/* Replace each {} / {N} in `format' with getarg(N), into `out' (always
 * NUL-terminated when len > 0).  Returns the characters written. */
size_t LOC_FormatWith (const char *format,
		       const char *(*getarg) (int idx, void *userdata),
		       void *userdata, char *out, size_t len);

/* Transliterate UTF-8 to the Quake character set, in place or into `dst';
 * never longer than the input.  Returns the bytes written with the NUL. */
size_t UTF8_ToQuake (char *dst, size_t maxbytes, const char *src);

#endif /* LOC_CORE_H */
