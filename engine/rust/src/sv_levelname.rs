// SPDX-License-Identifier: GPL-2.0-or-later
//
// World titles from Hexen II's sv_main.c and HexenWorld's sv_init.c.
// Copyright (C) 1996-1997  Id Software, Inc.
// Copyright (C) 1997-1998  Raven Software Corp.
// Copyright (C) 2026 Hexenwail contributors.

use core::ffi::{c_char, c_int};

use super::{Host_GetString, PR_GetString};
use crate::c_cast::cvt_c;

// A valid message is one-based in strings.txt. Otherwise use the map's netname.
pub(super) unsafe fn resolve(
    message: f32,
    count: impl FnOnce() -> c_int,
    netname: impl FnOnce() -> c_int,
) -> *const c_char {
    let idx = cvt_c(message);
    if idx > 0 && idx <= count() {
        return Host_GetString(idx - 1);
    }
    PR_GetString(netname())
}
