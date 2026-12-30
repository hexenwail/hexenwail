// SPDX-License-Identifier: GPL-2.0-or-later
// Copyright (C) 1996-1997  Id Software, Inc.
// Copyright (C) 1997-1998  Raven Software Corp.
// Copyright (C) 2001 contributors of the Anvil of Thyrion project
// Copyright (C) 2005-2012  O.Sezer <sezero@users.sourceforge.net>
// Copyright (C) 2026 Hexenwail contributors.

#![deny(unsafe_op_in_unsafe_fn)]

use crate::host_reentry::{load_level, reenter};
use crate::server_client_h2::{sv, PRINT_NORMAL};
use crate::vm_callback::{host_error, VmResult};
use core::ffi::c_char;

#[cfg(feature = "cmd")]
use crate::cmd::{cmd_source, Cmd_Argc, Cmd_Argv};
#[cfg(not(feature = "cmd"))]
extern "C" {
    static cmd_source: i32;
    fn Cmd_Argc() -> i32;
    fn Cmd_Argv(index: i32) -> *const c_char;
}
extern "C" {
    fn q_strcasecmp(left: *const c_char, right: *const c_char) -> i32;
    fn CON_Printf(flags: u32, format: *const c_char, ...);
    fn va(format: *const c_char, ...) -> *mut c_char;
    #[cfg(not(feature = "engine_storage"))]
    static host_listen: i32;
    #[cfg(not(feature = "engine_storage"))]
    fn SV_TrySpawnServer(name: *const c_char, spot: *const c_char) -> i32;
}

// The fallback when restart restore finds no saved level uses the same
// previous-map time as changelevel2, not the zero delta of a loaded restart.
pub(crate) static mut old_svtime: f64 = 0.0;

#[forbid(unsafe_code)]
mod policy {
    pub(super) enum Restart {
        Ignore,
        Inactive,
        Run,
    }

    pub(super) fn restart(source: i32, active: i32, listen: i32) -> Restart {
        if source != 1 {
            Restart::Ignore
        } else if active != 0 {
            Restart::Run
        } else if listen == 0 {
            Restart::Inactive
        } else {
            Restart::Ignore
        }
    }
}

/// # Safety
/// Run an active server's restart command on the host thread with terminated
/// map and startspot names. Loading and spawning may replace the entire VM.
unsafe fn restart(listen: i32) -> VmResult<()> {
    #[cfg(all(feature = "engine_storage", not(feature = "h2ded_target")))]
    // SAFETY: only a live listen server can prompt for an autoload. Neither
    // command strings nor client data are borrowed across that prompt.
    if unsafe { crate::client_static::cls.demoplayback != 0 || crate::host_map::autoload()? } {
        return Ok(());
    }
    // SAFETY: take owned copies before a load or spawn clears sv. The command
    // token is used only by the immediate string comparison.
    let (name, spot) = unsafe { (sv.name, sv.map.startspot) };
    let restore = unsafe { Cmd_Argc() == 2 && q_strcasecmp(Cmd_Argv(1), c"restore".as_ptr()) == 0 };
    // SAFETY: both local arrays outlive loading; cancellation stops the fallback.
    if restore && unsafe { load_level(name.as_ptr(), spot.as_ptr(), 3)? } {
        return Ok(());
    }
    // SAFETY: spawn consumes the local strings synchronously. Both the live
    // server and the isolated recorder report cancellation before returning.
    #[cfg(feature = "engine_storage")]
    unsafe { crate::sv_main_spawn::spawn_server(name.as_ptr(), spot.as_ptr())? };
    #[cfg(not(feature = "engine_storage"))]
    crate::vm_callback::status(unsafe { SV_TrySpawnServer(name.as_ptr(), spot.as_ptr()) })?;
    // A failed settling frame can leave sv.active set. Check cancellation first.
    // SAFETY: read the new server, not the one we restarted.
    if unsafe { sv.active == 0 } {
        // SAFETY: va formats the terminated local name and host_error consumes
        // the scratch message before another formatting call can overwrite it.
        let message = unsafe { va(c"Host_Restart_f: cannot restart map %s".as_ptr(), name.as_ptr()) };
        return unsafe { host_error(message) };
    }
    if restore {
        // SAFETY: the new server is active; reentry uses its VM and clients.
        unsafe { reenter(0, old_svtime, listen)? };
    }
    Ok(())
}

/// # Safety
/// Invoke through the host command dispatcher on its thread, with no borrows
/// of client, map or VM state. The caller handles pending cancellation on return.
#[no_mangle]
pub unsafe extern "C" fn Host_Restart_f() {
    use policy::Restart;
    #[cfg(feature = "engine_storage")]
    let listen = i32::from(!cfg!(feature = "h2ded_target"));
    #[cfg(not(feature = "engine_storage"))]
    // SAFETY: isolated hosts publish their variant with the command state.
    let listen = unsafe { host_listen };
    // SAFETY: sample host-thread state before invoking any command callbacks.
    let (source, active) = unsafe { (cmd_source, sv.active) };
    match policy::restart(source, active, listen) {
        Restart::Ignore => return,
        Restart::Inactive => {
            // SAFETY: fixed diagnostic with no variadic arguments.
            unsafe { CON_Printf(PRINT_NORMAL, c"Server not active\n".as_ptr()) };
            return;
        }
        Restart::Run => {}
    }
    // SAFETY: the command is local and active. The dispatcher owns recovery.
    let _ = unsafe { restart(listen) };
}
