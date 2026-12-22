// SPDX-License-Identifier: GPL-2.0-or-later
//
// World titles from Hexen II's sv_main.c and HexenWorld's sv_init.c.
// Copyright (C) 1996-1997  Id Software, Inc.
// Copyright (C) 1997-1998  Raven Software Corp.
// Copyright (C) 2026 Hexenwail contributors.

use core::ffi::{c_char, c_int};

use super::{facts, Host_GetString, PR_GetString};
use crate::c_cast::cvt_c;

// H2 passes entvars, HW the edict; each host's offsets use that base.
// A valid message is one-based in strings.txt. Otherwise use the map's netname.
pub(super) unsafe fn resolve(v: *const u8, count: impl FnOnce() -> c_int) -> *const c_char {
    let f = facts();
    let idx = cvt_c(*v.add(f.v_message).cast::<f32>());
    if idx > 0 && idx <= count() {
        return Host_GetString(idx - 1);
    }
    PR_GetString(*v.add(f.v_netname).cast::<c_int>())
}
