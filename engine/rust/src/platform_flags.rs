// SPDX-License-Identifier: GPL-2.0-or-later
// Copyright (C) 2027 Hexenwail contributors.

use crate::libc_ffi::{safemode, COM_CheckParm};
use core::ffi::CStr;

/// Check aliases in preference order, not argv order. COM_CheckParm selects
/// the first occurrence of each spelling and returns zero for no match.
///
/// # Safety
/// Run on the engine thread with the command line initialized.
pub(crate) unsafe fn first(names: &[&CStr]) -> i32 {
    for name in names {
        // SAFETY: The query reads the live argv and borrows the name only until return.
        let index = unsafe { COM_CheckParm(name.as_ptr()) };
        if index != 0 { return index; }
    }
    0
}

/// # Safety
/// Run on the engine thread after argument and safe-mode setup.
#[allow(dead_code)] // Window policy queries aliases without the device safe-mode override.
pub(super) unsafe fn disabled(names: &[&CStr]) -> bool {
    // SAFETY: Startup state is stable on this thread throughout the lookup.
    unsafe { safemode != 0 || first(names) != 0 }
}
