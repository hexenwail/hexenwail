/*
 * sv_main_hw_h2.c -- the C original of HexenWorld's packet filtering, moved
 * verbatim out of engine/hexenworld/server/sv_main.c: the comment that
 * documents the commands, ipfilter_t, MAX_IPFILTERS, the filter list, the
 * filterban cvar, StringToFilter, the addip, removeip, listip and writeip
 * commands (SV_AddIP_f, SV_RemoveIP_f, SV_ListIP_f, SV_WriteIP_f),
 * SV_SendBan and SV_FilterPacket.  One word of the comment differs: its
 * example network is now 192.0.2, a documentation range, where the original
 * named a real one.  The differential harness beside this file
 * includes it; no engine target compiles it.  The engine's implementation is
 * engine/rust/src/sv_main_hw.rs (#469 slice H2).
 *
 * (from sv_main.c -- hexenworld server main program)
 *
 * Copyright (C) 1996-1997  Id Software, Inc.
 * Copyright (C) 1997-1998  Raven Software Corp.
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

/* sv_main.c's own includes, quakedef.h and huffman.h, come from the harness
 * (huffman.h is not needed here), and so do net_from and the engine
 * functions these call. */

/*
==============================================================================

PACKET FILTERING

You can add or remove addresses from the filter list with:

addip <ip>
removeip <ip>

The ip address is specified in dot format, and any unspecified
digits will match any value, so you can specify an entire class
C network with "addip 192.0.2".

Removeip will only remove an address specified exactly the same
way.  You cannot addip a subnet, then removeip a single host.

listip
Prints the current list of filters.

writeip
Dumps "addip <ip>" commands to listip.cfg so it can be execed at
a later date.  The filter lists are not saved and restored by
default, because I beleive it would cause too much confusion.

filterban <0 or 1>

If 1 (the default), then ip addresses matching the current list will
be prohibited from entering the game.  This is the default setting.

If 0, then only addresses matching the list will be allowed.  This
lets you easily set up a private game, or a game that only allows
players from your local network.

==============================================================================
*/

typedef struct
{
	unsigned int	mask;
	unsigned int	compare;
} ipfilter_t;

#define	MAX_IPFILTERS	1024

static ipfilter_t	ipfilters[MAX_IPFILTERS];
static int		numipfilters;

static	cvar_t	filterban = {"filterban", "1", CVAR_NONE};


/*
=================
StringToFilter
=================
*/
static qboolean StringToFilter (const char *s, ipfilter_t *f)
{
	char	num[128];
	int		i, j;
	byte	b[4];
	byte	m[4];

	for (i = 0; i < 4; i++)
	{
		b[i] = 0;
		m[i] = 0;
	}

	for (i = 0; i < 4; i++)
	{
		if (*s < '0' || *s > '9')
		{
			Con_Printf ("Bad filter address: %s\n", s);
			return false;
		}

		j = 0;
		while (*s >= '0' && *s <= '9')
		{
			num[j++] = *s++;
		}
		num[j] = 0;
		b[i] = atoi(num);
		if (b[i] != 0)
			m[i] = 255;

		if (!*s)
			break;
		s++;
	}

	memcpy (&f->mask, m, 4);
	memcpy (&f->compare, b, 4);

	return true;
}


/*
=================
SV_AddIP_f
=================
*/
static void SV_AddIP_f (void)
{
	int		i;

	for (i = 0; i < numipfilters; i++)
	{
		if (ipfilters[i].compare == 0xffffffff)
			break;	// free spot
	}

	if (i == numipfilters)
	{
		if (numipfilters == MAX_IPFILTERS)
		{
			Con_Printf ("IP filter list is full\n");
			return;
		}
		numipfilters++;
	}

	if (!StringToFilter (Cmd_Argv(1), &ipfilters[i]))
		ipfilters[i].compare = 0xffffffff;
}


/*
=================
SV_RemoveIP_f
=================
*/
static void SV_RemoveIP_f (void)
{
	ipfilter_t	f;
	int		i, j;

	if (!StringToFilter (Cmd_Argv(1), &f))
		return;

	for (i = 0; i < numipfilters; i++)
	{
		if (ipfilters[i].mask == f.mask && ipfilters[i].compare == f.compare)
		{
			for (j = i+1; j < numipfilters; j++)
				ipfilters[j-1] = ipfilters[j];
			numipfilters--;
			Con_Printf ("Removed.\n");
			return;
		}
	}

	Con_Printf ("Didn't find %s.\n", Cmd_Argv(1));
}


/*
=================
SV_ListIP_f
=================
*/
static void SV_ListIP_f (void)
{
	int		i;
	byte	*b;

	Con_Printf ("Filter list:\n");
	for (i = 0; i < numipfilters; i++)
	{
		b = (byte *)&ipfilters[i].compare;
		Con_Printf ("%3i.%3i.%3i.%3i\n", b[0], b[1], b[2], b[3]);
	}
}


/*
=================
SV_WriteIP_f
=================
*/
static void SV_WriteIP_f (void)
{
	FILE	*f;
	const char	*name;
	byte	*b;
	int	i;

	name = FS_MakePath(FS_USERDIR, NULL, "listip.cfg");
	Con_Printf ("Writing %s.\n", name);

	f = Sys_fopen (name, "wb");
	if (!f)
	{
		Con_Printf ("Couldn't open %s\n", name);
		return;
	}

	for (i = 0; i < numipfilters; i++)
	{
		b = (byte *)&ipfilters[i].compare;
		fprintf (f, "addip %i.%i.%i.%i\n", b[0], b[1], b[2], b[3]);
	}

	fclose (f);
}


/*
=================
SV_SendBan
=================
*/
static void SV_SendBan (void)
{
	static byte data[] = { 0xff, 0xff, 0xff, 0xff, A2C_PRINT,
		'\n', 'b', 'a', 'n', 'n', 'e', 'd', '.', '\n', '\0' };

	NET_SendPacket (15, data, &net_from);
}


/*
=================
SV_FilterPacket
=================
*/
static qboolean SV_FilterPacket (void)
{
	int		i;
	unsigned int	in;

	memcpy (&in, net_from.ip, 4);

	for (i = 0; i < numipfilters; i++)
	{
		if ( (in & ipfilters[i].mask) == ipfilters[i].compare)
			return filterban.integer;
	}

	return !filterban.integer;
}
