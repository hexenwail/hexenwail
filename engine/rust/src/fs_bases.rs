// SPDX-License-Identifier: GPL-2.0-or-later
// Copyright (C) 1996-1997 Id Software, Inc.
// Copyright (C) 2005-2012 O.Sezer <sezero@users.sourceforge.net>
// Copyright (C) 2026 Hexenwail contributors.

#![forbid(unsafe_code)]

// FS_MakePath bases in quakefs.h order, independent of the search path implementation.
use core::ffi::c_int;

pub const MAKEPATH_BASEDIR: c_int = 0;
pub const MAKEPATH_USERBASE: c_int = 1;
pub const MAKEPATH_GAMEDIR: c_int = 2;
pub const MAKEPATH_USERDIR: c_int = 3;
