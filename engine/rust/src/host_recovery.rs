// SPDX-License-Identifier: GPL-2.0-or-later
// Copyright (C) 1996-1997  Id Software, Inc.
// Copyright (C) 1997-1998  Raven Software Corp.
// Copyright (C) 2001 contributors of the Anvil of Thyrion project
// Copyright (C) 2005-2012  O.Sezer <sezero@users.sourceforge.net>
// Copyright (C) 2026 Hexenwail contributors.

use core::ffi::c_char;

extern "C" {
    fn CL_AbortCSProgs();
    fn SCR_EndLoadingPlaque();
    fn FS_LookupBatchReset();
    #[cfg(not(feature = "engine_storage"))]
    fn CL_Disconnect();
    fn CON_Printf(flags: u32, fmt: *const c_char, ...);
    fn Sys_Error(fmt: *const c_char, ...) -> !;
}

#[cfg(feature = "engine_storage")]
use crate::vm_callback::invoke;
#[cfg(feature = "engine_storage")]
use crate::host_client_commands::disconnect;
#[cfg(not(feature = "engine_storage"))]
unsafe fn disconnect() -> Result<(), core::convert::Infallible> { invoke(CL_Disconnect) }

// The terminal disposition recorder links this file on its own. Its services
// observe shutdown and VM state but do not unwind through the caller.
#[cfg(not(feature = "engine_storage"))]
unsafe fn invoke(f: unsafe extern "C" fn()) -> Result<(), core::convert::Infallible> {
    f();
    Ok(())
}

#[no_mangle]
pub unsafe extern "C" fn Host_RecoverError(
    message: *const c_char,
    active: *const i32,
    state: *const i32,
    demonum: *mut i32,
) -> i32 {
    // Restore the server VM before ClientDisconnect can reenter QC. The
    // upcoming non-local exit skips the normal end of every lookup batch.
    if invoke(CL_AbortCSProgs).is_err() || invoke(SCR_EndLoadingPlaque).is_err() {
        return 1;
    }
    FS_LookupBatchReset();
    CON_Printf(0, c"Host_Error: %s\n".as_ptr(), message);
    if *active != 0 {
        #[cfg(feature = "engine_storage")]
        if crate::host_shutdown::shutdown_server(0).is_err() {
            return 1;
        }
        #[cfg(not(feature = "engine_storage"))]
        {
            extern "C" {
                fn Host_ShutdownServer(crash: i32);
            }
            Host_ShutdownServer(0);
        }
    }
    if *state == 0 {
        Sys_Error(c"Host_Error: %s".as_ptr(), message);
    }
    if disconnect().is_err() {
        return 1;
    }
    *demonum = -1;
    0
}

#[cfg(feature = "engine_storage")]
#[no_mangle]
pub unsafe extern "C" fn Host_RecoverEndGame(message: *const c_char) -> i32 {
    use crate::client_static::{cls, dedicated};
    CON_Printf(
        crate::server_client_h2::PRINT_DEVEL,
        c"Host_EndGame: %s\n".as_ptr(),
        message,
    );
    if crate::host_shutdown::shutdown_server(0).is_err() {
        return 1;
    }
    if dedicated() {
        Sys_Error(c"Host_EndGame: %s".as_ptr(), message);
    }
    let result = if cls.demonum != -1 && cls.timedemo == 0 {
        crate::host_client_commands::next_demo()
    } else {
        disconnect()
    };
    if result.is_err() {
        return 1;
    }
    FS_LookupBatchReset();
    0
}
