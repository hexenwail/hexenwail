// SPDX-License-Identifier: GPL-2.0-or-later
// Copyright (C) 1996-1997  Id Software, Inc.
// Copyright (C) 1997-1998  Raven Software Corp.
// Copyright (C) 2001 contributors of the Anvil of Thyrion project
// Copyright (C) 2005-2012  O.Sezer <sezero@users.sourceforge.net>
// Copyright (C) 2026 Hexenwail contributors.

#![deny(unsafe_op_in_unsafe_fn)]

use core::ffi::c_char;

mod routing {
    #![forbid(unsafe_code)]
    use crate::debuglog::LOG_DEVEL;
    use crate::server_client_h2::PRINT_DEVEL;

    pub(super) const TERMINAL: u32 = 1;
    pub(super) const LOG: u32 = 2;

    pub(super) fn targets(flags: u32, developer: i32, log: u32) -> u32 {
        if flags & PRINT_DEVEL != 0 && developer == 0 {
            return if log & LOG_DEVEL != 0 { LOG } else { 0 };
        }
        TERMINAL | if log != 0 { LOG } else { 0 }
    }
}

/// Decide before traversing the C varargs: developer diagnostics can be hot.
///
/// # Safety
/// Run on the dedicated host thread, serialized with cvar and log updates.
#[no_mangle]
pub unsafe extern "C" fn Host_PrintTargets(flags: u32) -> u32 {
    // SAFETY: copy both settings before the caller starts formatting.
    let (developer, log) = unsafe { (crate::host_rules::developer.integer, crate::debuglog::con_debuglog) };
    routing::targets(flags, developer, log)
}

/// # Safety
/// On the host thread, keep `text` readable and NUL-terminated through both
/// synchronous outputs, including any nested printing.
#[no_mangle]
pub unsafe extern "C" fn Host_PrintText(targets: u32, text: *const c_char) {
    extern "C" {
        fn Sys_PrintTerm(text: *const c_char);
    }
    if targets & routing::TERMINAL != 0 {
        // SAFETY: the terminal consumes the caller's string synchronously.
        unsafe { Sys_PrintTerm(text) };
    }
    if targets & routing::LOG != 0 {
        // SAFETY: the same string is still live and log access is serialized.
        unsafe { crate::debuglog::LOG_Print(text) };
    }
}
