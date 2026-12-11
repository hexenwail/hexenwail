/*
 * info_str.c -- Hexen2World info strings handling
 * Copyright (C) 1996-1997  Id Software, Inc.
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
#include "q_ctype.h"

/*
===============
Info_ValueForKey

Searches the string for the given
key and returns the associated value, or an empty string.
===============
*/
const char *Info_ValueForKey (const char *s, const char *key)
{
	char	pkey[512];
	static	char value[4][512];	// use two buffers so compares
						// work without stomping on each other
	static	int	valueindex;
	char	*o;

	valueindex = (valueindex + 1) % 4;
	if (*s == '\\')
		s++;
	while (1)
	{
		o = pkey;
		while (*s != '\\')
		{
			if (!*s)
				return "";
			*o++ = *s++;
		}
		*o = 0;
		s++;

		o = value[valueindex];

		while (*s != '\\' && *s)
		{
			if (!*s)
				return "";
			*o++ = *s++;
		}
		*o = 0;

		if (!strcmp (key, pkey) )
			return value[valueindex];

		if (!*s)
			return "";
		s++;
	}
}

void Info_RemoveKey (char *s, const char *key)
{
	char	*start;
	char	pkey[512];
	char	value[512];
	char	*o;

	if (strstr (key, "\\"))
	{
		Con_Printf ("Can't use a key with a \\\n");
		return;
	}

	while (1)
	{
		start = s;
		if (*s == '\\')
			s++;
		o = pkey;
		while (*s != '\\')
		{
			if (!*s)
				return;
			*o++ = *s++;
		}
		*o = 0;
		s++;

		o = value;
		while (*s != '\\' && *s)
		{
			if (!*s)
				return;
			*o++ = *s++;
		}
		*o = 0;

		if (!strcmp (key, pkey) )
		{
			memmove(start, s, strlen(s) + 1);	// remove this part
			return;
		}

		if (!*s)
			return;
	}

}

void Info_RemovePrefixedKeys (char *start, char prefix)
{
	char	*s;
	char	pkey[512];
	char	value[512];
	char	*o;

	s = start;

	while (1)
	{
		if (*s == '\\')
			s++;
		o = pkey;
		while (*s != '\\')
		{
			if (!*s)
				return;
			*o++ = *s++;
		}
		*o = 0;
		s++;

		o = value;
		while (*s != '\\' && *s)
		{
			if (!*s)
				return;
			*o++ = *s++;
		}
		*o = 0;

		if (pkey[0] == prefix)
		{
			Info_RemoveKey (start, pkey);
			s = start;
		}

		if (!*s)
			return;
	}

}

/*
 * The byte filter of Info_SetValueForStarKey: returns the byte to store for c,
 * or -1 when c is dropped.  The client variant keys the rule on the caller's
 * key, not on the filtered one.
 */
static int Info_FilterChar (const char *key, int c)
{
#ifndef SERVERONLY
	// client only allows highbits on name
	if (q_strcasecmp(key, "name") != 0)
	{
		c &= 127;
		if (c < 32 || c > 127)
			return -1;
		// auto lowercase team
		if (q_strcasecmp(key, "team") == 0)
			c = q_tolower(c);
	}
#else
	(void) key;
	if (!sv_highchars.integer)
	{
		c &= 127;
		if (c < 32 || c > 127)
			return -1;
	}
#endif
	if (c <= 13)
		return -1;
	return c;
}

#define INFO_FOUND_BACKSLASH	1
#define INFO_FOUND_QUOTE	2

/*
 * Filters all of in.  Stores at most outsize - 1 bytes and a NUL in out, ORs
 * INFO_FOUND_* into *found for every filtered byte, and returns the full
 * filtered length, so an overlong or rejected string is still measured and
 * scanned to its end.
 */
static size_t Info_FilterString (const char *key, const char *in,
				 char *out, size_t outsize, int *found)
{
	size_t	len = 0;
	int	c;

	while (*in)
	{
		c = Info_FilterChar (key, (unsigned char)*in++);
		if (c < 0)
			continue;
		if (c == '\\')
			*found |= INFO_FOUND_BACKSLASH;
		else if (c == '"')
			*found |= INFO_FOUND_QUOTE;
		if (len < outsize - 1)
			out[len] = c;
		len++;
	}
	out[len < outsize - 1 ? len : outsize - 1] = 0;
	return len;
}

/*
 * The key and value are filtered first and every check runs on what would be
 * stored (#687).  The old order checked the caller's strings, then filtered
 * while appending: a value made only of dropped bytes passed the empty test
 * and was written as "\key\" with nothing after it, misaligning every later
 * pair, and with sv_highchars 0 the high-bit strip turned 0xa2 and 0xdc into
 * the '"' and '\' the checks had just refused.  A value that filters to ""
 * deletes the key, as "" does.  A key that filters to "" is handled exactly
 * as the key "" is: stored as "\\value", which reads back and removes as the
 * key "".
 */
void Info_SetValueForStarKey (char *s, const char *key, const char *value, size_t maxsize)
{
	char	fkey[64], fvalue[64];
	size_t	keylen, valuelen;
	int	found = 0;

	keylen = Info_FilterString (key, key, fkey, sizeof(fkey), &found);
	valuelen = Info_FilterString (key, value, fvalue, sizeof(fvalue), &found);

	if (found & INFO_FOUND_BACKSLASH)
	{
		Con_Printf ("Can't use keys or values with a \\\n");
		return;
	}

	if (found & INFO_FOUND_QUOTE)
	{
		Con_Printf ("Can't use keys or values with a \"\n");
		return;
	}

	if (keylen > 63 || valuelen > 63)
	{
		Con_Printf ("Keys and values must be < 64 characters.\n");
		return;
	}

	Info_RemoveKey (s, fkey);
	if (!fvalue[0])
		return;

	if (keylen + 1 + valuelen + 1 + strlen(s) >= maxsize)
	{
	// >= maxsize, not > maxsize, for the null termination.
	// +1 for each of key and value for the added \ characters
		Con_Printf ("Info string length exceeded\n");
		return;
	}

	sprintf (s + strlen(s), "\\%s\\%s", fkey, fvalue);
}

void Info_SetValueForKey (char *s, const char *key, const char *value, size_t maxsize)
{
	const char	*k;
	int		c = -1;

	// The '*' test reads the first byte the key will be stored with (#687):
	// now that the filtered key also removes the old pair, a dropped byte in
	// front of the '*' (or 0xaa with sv_highchars 0) would otherwise let a
	// client's setinfo overwrite a server-owned * key.
	for (k = key; *k && c < 0; k++)
		c = Info_FilterChar (key, (unsigned char)*k);
	if (c == '*')
	{
		Con_Printf ("Can't set * keys\n");
		return;
	}

	Info_SetValueForStarKey (s, key, value, maxsize);
}

void Info_Print (const char *s)
{
	char	key[512];
	char	value[512];
	char	*o;
	int		l;

	if (*s == '\\')
		s++;
	while (*s)
	{
		o = key;
		while (*s && *s != '\\')
			*o++ = *s++;

		l = o - key;
		if (l < 20)
		{
			memset (o, ' ', 20-l);
			key[20] = 0;
		}
		else
			*o = 0;
		Con_Printf ("%s", key);

		if (!*s)
		{
			Con_Printf ("MISSING VALUE\n");
			return;
		}

		o = value;
		s++;
		while (*s && *s != '\\')
			*o++ = *s++;
		*o = 0;

		if (*s)
			s++;
		Con_Printf ("%s\n", value);
	}
}

