/*
 * net_chan_target.c -- the C-visible half of HexenWorld's channel port.
 *
 * Three jobs, all of which have to be compiled per target because they name
 * something that exists in only some of them:
 *
 * 1. **`net_drop` under the name this target's C expects.**  net.h renames it
 *    to `hw_net_drop` under H2W_INTEGRATED, so hwsv's `sv_user.c` reads
 *    `net_drop` while the client's C would read `hw_net_drop`.  One Rust
 *    module cannot export both, so the storage lives here and the module
 *    reaches it through NetChan_TargetDrop().
 *
 * 2. **`NOT_DEMOPLAYBACK`.**  The C's macro is `(!cls.demoplayback)` in the
 *    client and `true` under SERVERONLY, and `net_chan.c:79` uses it in three
 *    places.  `cls` exists in no dedicated binary, so this cannot be a Rust
 *    read: the predicate below is the whole of it.
 *
 * 3. **`Netchan_OutOfBandPrint`, which is C-variadic.**  Stable Rust cannot
 *    define a C-variadic function, so the signature stays here, formats with
 *    q_vsnprintf, and calls the non-variadic HWNetchan_OutOfBand the module
 *    owns. net.h maps the definition to the client's spelling as needed.
 *
 * h2ded links the archive but builds no HexenWorld channel: its arm of the
 * predicates is a constant, and nothing else here is compiled for it.
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 *
 * Copyright (C) 1996-1997  Id Software, Inc.
 * Copyright (C) 1997-1998  Raven Software Corp.
 * Copyright (C) 2026 Hexenwail contributors.
 */

#include "q_stdinc.h"
#include "arch_def.h"

#ifdef H2W_INTEGRATED
#include "../hexen2/quakedef.h"
#else
#include "quakedef.h"
#endif

/* netadr_t and the renaming macros the definitions below depend on.  Included
 * by path because h2ded -- which compiles this file only because the archive
 * is linked everywhere -- has neither on its include path and needs neither. */
#if defined(H2W) || defined(H2W_INTEGRATED)
#include "../hexenworld/shared/net.h"
#endif

#if defined(H2W) || defined(H2W_INTEGRATED)

/* The storage, under this target's spelling: hw_net_drop in the client through
 * net.h's macro, net_drop in hwsv as written. */
int	net_drop;

int *NetChan_TargetDrop (void)
{
	return &net_drop;
}

#else

/* h2ded builds no channel; the accessor still has to exist because the Rust
 * module is in the archive it links. */
static int	unused_net_drop;

int *NetChan_TargetDrop (void)
{
	return &unused_net_drop;
}

#endif	/* H2W || H2W_INTEGRATED */

/* NOT_DEMOPLAYBACK, as the C expands it: net_chan.c:76-81. */
int NetChan_TargetNotDemoPlayback (void)
{
#if defined(SERVERONLY)
	return 1;
#else
	return !cls.demoplayback;
#endif
}

/* The one exported entry point Rust cannot define.  It keeps the variadic
 * signature, formats exactly as the C does into a static 8192-byte buffer, and
 * hands the string to the non-variadic send path in the module. */
#if defined(H2W) || defined(H2W_INTEGRATED)

extern void HWNetchan_OutOfBand (const netadr_t *adr, int length, byte *data);

void Netchan_OutOfBandPrint (const netadr_t *adr, const char *format, ...)
{
	static char	string[8192];
	va_list		argptr;

	va_start (argptr, format);
	q_vsnprintf (string, sizeof (string), format, argptr);
	va_end (argptr);
	HWNetchan_OutOfBand (adr, (int)strlen (string), (byte *)string);
}

#endif	/* H2W || H2W_INTEGRATED */
