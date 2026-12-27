// SPDX-License-Identifier: GPL-2.0-or-later
//
// Model lookup from Hexen II's sv_main.c and HexenWorld's sv_init.c.
// Copyright (C) 1996-1997  Id Software, Inc.
// Copyright (C) 1997-1998  Raven Software Corp.
// Copyright (C) 2026 Hexenwail contributors.

use core::ffi::{c_char, c_int};

use super::strcmp;

// Null and empty names are valid requests for slot zero. Only an absent
// nonempty name goes through the host's warning or fatal error path.
pub(super) unsafe fn lookup(name: *const c_char, precache: *const *const c_char, max_models: c_int) -> Option<c_int> {
    if name.is_null() || *name == 0 {
        return Some(0);
    }
    for i in 0..max_models {
        let entry = *precache.add(i as usize);
        if entry.is_null() {
            break;
        }
        if strcmp(entry, name) == 0 {
            return Some(i);
        }
    }
    None
}
