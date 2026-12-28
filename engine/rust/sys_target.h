/* SPDX-License-Identifier: GPL-2.0-or-later
 * Build facts and variadic error entry for sys_start.rs.
 * Copyright (C) 1996-1997  Id Software, Inc.
 * Copyright (C) 2001 contributors of the Anvil of Thyrion project
 * Copyright (C) 2004-2005  Steven Atkinson <stevenaaus@yahoo.com>
 * Copyright (C) 2005-2012  O.Sezer <sezero@users.sourceforge.net>
 * Copyright (C) 2026 Hexenwail contributors.
 */
/* Build-time facts that cannot be inferred from the Rust target. */
const char *const HW_SysPlatform = PLATFORM_STRING;
const double HW_SysEngine = ENGINE_VERSION;
#ifdef H2W
const char *const HW_SysVersion = HOT_VERSION_STR;
const char *const HW_SysRelease = HOT_VERSION_REL_DATE;
#else
const char *const HW_SysVersion = HW_VERSION;
const int HW_SysOptions = 0
#ifndef DEMOBUILD
#ifdef H2MP
	| 1
#else
	| 2
#endif
#endif
#if !defined(SERVERONLY) && !defined(_WIN32)
#ifdef GLQUAKE
	| 4
#endif
#ifndef _NO_SOUND
#if SOUND_NUMDRIVERS
	| 8
#endif
#if HAVE_SDL_SOUND
	| 16
#endif
#endif
#endif
	;
#endif

FUNC_NORETURN void HW_SysFatal (const char *text);
void Sys_Error (const char *error, ...)
{
	va_list ap;
	char text[MAX_PRINTMSG];
	va_start(ap, error);
	q_vsnprintf(text, sizeof(text), error, ap);
	va_end(ap);
	HW_SysFatal(text);
}
