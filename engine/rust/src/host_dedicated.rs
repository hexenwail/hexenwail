// SPDX-License-Identifier: GPL-2.0-or-later
// Copyright (C) 1996-1997  Id Software, Inc.
// Copyright (C) 1997-1998  Raven Software Corp.
// Copyright (C) 2001 contributors of the Anvil of Thyrion project
// Copyright (C) 2005-2012  O.Sezer <sezero@users.sourceforge.net>
// Copyright (C) 2026 Hexenwail contributors.

use crate::server_client_h2::PRINT_DEVEL;
use core::ffi::c_char;

const TERMINAL: u32 = 1;
const LOG: u32 = 2;

// Decide before traversing the C varargs: developer diagnostics can be hot.
#[no_mangle]
pub unsafe extern "C" fn Host_PrintTargets(flags: u32) -> u32 {
    use crate::debuglog::{con_debuglog, LOG_DEVEL};
    if flags & PRINT_DEVEL != 0 && crate::host_rules::developer.integer == 0 {
        return if con_debuglog & LOG_DEVEL != 0 { LOG } else { 0 };
    }
    TERMINAL | if con_debuglog != 0 { LOG } else { 0 }
}

#[no_mangle]
pub unsafe extern "C" fn Host_PrintText(targets: u32, text: *const c_char) {
    extern "C" {
        fn Sys_PrintTerm(text: *const c_char);
    }
    if targets & TERMINAL != 0 {
        Sys_PrintTerm(text);
    }
    if targets & LOG != 0 {
        crate::debuglog::LOG_Print(text);
    }
}
