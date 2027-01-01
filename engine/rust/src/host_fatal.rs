// SPDX-License-Identifier: GPL-2.0-or-later
// Copyright (C) 1996-1997  Id Software, Inc.
// Copyright (C) 1997-1998  Raven Software Corp.
// Copyright (C) 2001 contributors of the Anvil of Thyrion project
// Copyright (C) 2005-2012  O.Sezer <sezero@users.sourceforge.net>
// Copyright (C) 2026 Hexenwail contributors.

#![deny(unsafe_op_in_unsafe_fn)]

use core::ffi::c_char;

// This file is also compiled standalone by the VM disposition harness.
mod fatal {
    #![forbid(unsafe_code)]
    use core::sync::atomic::{AtomicBool, Ordering};

    pub(super) fn enter() -> bool {
        static IN_ERROR: AtomicBool = AtomicBool::new(false);
        // No state is published. Only the first entry may call back into QC.
        !IN_ERROR.swap(true, Ordering::Relaxed)
    }
}

/// Unlike the graphical host, h2ded exits rather than unwinding a frame.
///
/// # Safety
/// Call on the dedicated host thread with a NUL-terminated message that
/// survives shutdown. The platform error handler must never return.
#[no_mangle]
pub unsafe extern "C" fn Host_DedicatedError(message: *const c_char) -> ! {
    #[cfg(feature = "engine_storage")]
    use crate::libc_ffi::{CON_Printf, Host_ShutdownServer, Sys_Error};
    #[cfg(not(feature = "engine_storage"))]
    extern "C" {
        fn CON_Printf(flags: u32, fmt: *const c_char, ...);
        fn Host_ShutdownServer(crash: i32);
        fn Sys_Error(fmt: *const c_char, ...) -> !;
    }
    if !fatal::enter() {
        // SAFETY: a literal with no arguments; bypass recursive teardown.
        unsafe { Sys_Error(c"Host_Error: recursive error!".as_ptr()) };
    }
    // SAFETY: Host_Error owns the message buffer on its enclosing C frame.
    unsafe { CON_Printf(0, c"Host_Error: %s\n".as_ptr(), message) };
    // SAFETY: first entry on the host thread; no VM borrows span disconnect.
    unsafe { Host_ShutdownServer(0) };
    // SAFETY: the caller's message is still live for the final diagnostic.
    unsafe { Sys_Error(c"Host_Error: %s".as_ptr(), message) }
}
