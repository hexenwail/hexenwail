// SPDX-License-Identifier: GPL-2.0-or-later
// Copyright (C) 1996-1997  Id Software, Inc.
// Copyright (C) 1997-1998  Raven Software Corp.
// Copyright (C) 2001 contributors of the Anvil of Thyrion project
// Copyright (C) 2005-2012  O.Sezer <sezero@users.sourceforge.net>
// Copyright (C) 2026 Hexenwail contributors.

use core::ffi::{c_char, c_int};

// Unlike the graphical host, h2ded exits rather than unwinding a frame.
// The independent VM disposition harness links this same terminal path.
#[no_mangle]
pub unsafe extern "C" fn Host_DedicatedError(message: *const c_char) -> ! {
    extern "C" {
        fn CON_Printf(flags: u32, fmt: *const c_char, ...);
        fn Host_ShutdownServer(crash: c_int);
        fn Sys_Error(fmt: *const c_char, ...) -> !;
    }
    static mut IN_ERROR: bool = false;
    if IN_ERROR {
        Sys_Error(c"Host_Error: recursive error!".as_ptr());
    }
    IN_ERROR = true;
    CON_Printf(0, c"Host_Error: %s\n".as_ptr(), message);
    Host_ShutdownServer(0);
    Sys_Error(c"Host_Error: %s".as_ptr(), message);
}
