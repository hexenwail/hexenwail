/* SPDX-License-Identifier: GPL-2.0-or-later
 * Copyright (C) 1996-1997  Id Software, Inc.
 * Copyright (C) 1997-1998  Raven Software Corp.
 * Copyright (C) 2005-2026  O.Sezer <sezero@users.sourceforge.net>
 *
 * Common entry points precede any HexenWorld-only callbacks.
 * Included once per globalvars layout, intentionally unguarded.
 */
	func_t	main;
	func_t	StartFrame;
	func_t	PlayerPreThink;
	func_t	PlayerPostThink;
	func_t	ClientKill;
	func_t	ClientConnect;
	func_t	PutClientInServer;
	func_t	ClientReEnter;
	func_t	ClientDisconnect;
	func_t	ClassChangeWeapon;
