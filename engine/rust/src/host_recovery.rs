// SPDX-License-Identifier: GPL-2.0-or-later
// Copyright (C) 1996-1997  Id Software, Inc.
// Copyright (C) 1997-1998  Raven Software Corp.
// Copyright (C) 2001 contributors of the Anvil of Thyrion project
// Copyright (C) 2005-2012  O.Sezer <sezero@users.sourceforge.net>
// Copyright (C) 2026 Hexenwail contributors.

#![deny(unsafe_op_in_unsafe_fn)]

use core::ffi::c_char;
#[cfg(feature = "engine_storage")]
use crate::libc_ffi::{CON_Printf, SCR_EndLoadingPlaque, Sys_Error};

extern "C" {
    fn CL_AbortCSProgs();
    fn FS_LookupBatchReset();
}

#[cfg(not(feature = "engine_storage"))]
extern "C" {
    fn CL_Disconnect();
    fn CON_Printf(flags: u32, fmt: *const c_char, ...);
    fn Host_ShutdownServer(crash: i32);
    fn SCR_EndLoadingPlaque();
    fn Sys_Error(fmt: *const c_char, ...) -> !;
}
#[cfg(feature = "engine_storage")]
use crate::vm_callback::invoke;
#[cfg(feature = "engine_storage")]
use crate::host_client_commands::disconnect;

#[forbid(unsafe_code)]
mod policy {
    #[derive(PartialEq)]
    pub(super) enum Disposition {
        Fatal,
        Disconnect,
        NextDemo,
    }

    // Errors always stop playback. Only a normal end can advance the demo loop.
    pub(super) fn after_shutdown(dedicated: bool, demo: Option<(i32, i32)>) -> Disposition {
        match demo {
            _ if dedicated => Disposition::Fatal,
            Some((number, 0)) if number != -1 => Disposition::NextDemo,
            _ => Disposition::Disconnect,
        }
    }
}

use policy::Disposition;

// The terminal disposition recorder links this file on its own. Its services
// observe shutdown and VM state but do not unwind through the caller.
/// # Safety
/// Pass an initialized recorder service that cannot jump across this frame.
#[cfg(not(feature = "engine_storage"))]
unsafe fn invoke(f: unsafe extern "C" fn()) -> Result<(), core::convert::Infallible> {
    // SAFETY: the isolated recorder returns normally after observing the event.
    unsafe { f() };
    Ok(())
}

/// # Safety
/// Call on the host thread during error recovery. `message` must remain a
/// terminated string, `active` and `state` readable and `demonum` writable
/// throughout shutdown and disconnect. Release all engine borrows before
/// entry; C may perform the non-local exit only after this function returns.
#[no_mangle]
pub unsafe extern "C" fn Host_RecoverError(
    message: *const c_char,
    active: *const i32,
    state: *const i32,
    demonum: *mut i32,
) -> i32 {
    // Restore the server VM before ClientDisconnect can reenter QC. The
    // upcoming non-local exit skips the normal end of every lookup batch.
    // SAFETY: both services run on the recovering host. Invoke catches nested
    // errors below us; never start another operation after a cancellation.
    if unsafe { invoke(CL_AbortCSProgs) }.is_err()
        || unsafe { invoke(SCR_EndLoadingPlaque) }.is_err()
    {
        return 1;
    }
    // SAFETY: back on the server VM, discard skipped batches. The fixed
    // format consumes one string from the enclosing C recovery frame.
    unsafe {
        FS_LookupBatchReset();
        CON_Printf(0, c"Host_Error: %s\n".as_ptr(), message);
    }
    // SAFETY: re-read the live flag after abort and plaque callbacks.
    if unsafe { *active != 0 } {
        #[cfg(feature = "engine_storage")]
        // SAFETY: the active server is current and no client borrows survive.
        if unsafe { crate::host_shutdown::shutdown_server(0) }.is_err() {
            return 1;
        }
        #[cfg(not(feature = "engine_storage"))]
        {
            // SAFETY: the recorder's shutdown callback returns normally.
            unsafe { Host_ShutdownServer(0) };
        }
    }
    // SAFETY: shutdown can change state; use only its current value.
    if policy::after_shutdown(unsafe { *state == 0 }, None) == Disposition::Fatal {
        // SAFETY: Sys_Error consumes the message and terminates the process.
        unsafe { Sys_Error(c"Host_Error: %s".as_ptr(), message) };
    }
    // SAFETY: disconnect may reenter QC, but sees no borrowed client fields.
    #[cfg(feature = "engine_storage")]
    let result = unsafe { disconnect() };
    #[cfg(not(feature = "engine_storage"))]
    let result = unsafe { invoke(CL_Disconnect) };
    if result.is_err() {
        return 1;
    }
    // SAFETY: the caller keeps the persistent demo slot writable on success.
    unsafe { *demonum = -1 };
    0
}

/// # Safety
/// Run on the recovering host thread with a terminated `message` surviving
/// shutdown. Release client, server and VM borrows; only the C caller may
/// propagate a pending abort after return.
#[cfg(feature = "engine_storage")]
#[no_mangle]
pub unsafe extern "C" fn Host_RecoverEndGame(message: *const c_char) -> i32 {
    use crate::client_static::{cls, dedicated};
    // SAFETY: the caller retains the diagnostic, matching the single %s.
    unsafe {
        CON_Printf(
            crate::server_client_h2::PRINT_DEVEL,
            c"Host_EndGame: %s\n".as_ptr(),
            message,
        );
    }
    // SAFETY: host-owned shutdown may reenter QC and returns cancellation.
    if unsafe { crate::host_shutdown::shutdown_server(0) }.is_err() {
        return 1;
    }
    // SAFETY: inspect persistent client globals only after shutdown, by value.
    let (server_only, demo) = unsafe { (dedicated(), (cls.demonum, cls.timedemo)) };
    let result = match policy::after_shutdown(server_only, Some(demo)) {
        // SAFETY: the diagnostic is still live and the fatal service exits.
        Disposition::Fatal => unsafe { Sys_Error(c"Host_EndGame: %s".as_ptr(), message) },
        // SAFETY: the listen client remains initialized. No borrowed fields
        // survive command dispatch or the disconnect callback.
        Disposition::NextDemo => unsafe { crate::host_client_commands::next_demo() },
        Disposition::Disconnect => unsafe { disconnect() },
    };
    if result.is_err() {
        return 1;
    }
    // SAFETY: the pending jump would otherwise skip the host's batch cleanup.
    unsafe { FS_LookupBatchReset(); }
    0
}
