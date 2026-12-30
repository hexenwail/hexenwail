// SPDX-License-Identifier: GPL-2.0-or-later
// Copyright (C) 1996-1997  Id Software, Inc.
// Copyright (C) 1997-1998  Raven Software Corp.
// Copyright (C) 2026 Hexenwail contributors.
// Hexen II connection selection and provisional signon from hexen2/cl_main.c.
#![deny(unsafe_op_in_unsafe_fn)]

use super::*;
use core::ffi::c_void;

extern "C" {
    fn Host_TryNetConnect(name: *const c_char, socket: *mut *mut c_void) -> i32;
}

#[cfg(feature = "cl_hw_serverdata")]
extern "C" {
    static mut m_return_onerror: i32;
    static mut net_connect_no_response: i32;
    static mut realtime: f64;
    fn Host_TryHWConnect(name: *const c_char, connected: *mut i32) -> i32;
}

#[cfg(feature = "cl_hw_serverdata")]
#[no_mangle]
pub static mut cl_auto_h2_pending: i32 = 0;
#[cfg(feature = "cl_hw_serverdata")]
static mut STARTED: f64 = 0.0;
#[cfg(feature = "cl_hw_serverdata")]
static mut HOST: [c_char; MAX_QPATH] = [0; MAX_QPATH];

#[cfg(feature = "cl_hw_serverdata")]
mod protocol {
    #![forbid(unsafe_code)]

    pub(super) enum Route { World, Hexen, Probe, Local }

    pub(super) fn select(name: &[u8]) -> Route {
        match name.get(..5) {
            Some(prefix) if prefix.eq_ignore_ascii_case(b"hw://") => Route::World,
            Some(prefix) if prefix.eq_ignore_ascii_case(b"h2://") => Route::Hexen,
            _ if name.is_empty() || name.eq_ignore_ascii_case(b"local") => Route::Local,
            _ => Route::Probe,
        }
    }

    pub(super) fn fallback(pending: i32, force: bool, elapsed: f64) -> bool {
        pending != 0 && (force || !(elapsed < 5.0))
    }
}

/// # Safety
/// Run on the client thread. Both C strings must survive the checked
/// connection callback, with no outstanding borrows of engine state.
#[cfg(feature = "cl_hw_serverdata")]
unsafe fn world(name: *const c_char, error: *const c_char) -> VmResult<()> {
    let mut connected = 0;
    // SAFETY: the host consumes the stable address and fills our local result.
    status(unsafe { Host_TryHWConnect(name, &mut connected) })?;
    if connected == 0 {
        // SAFETY: the caller supplies a terminated diagnostic.
        return unsafe { crate::vm_callback::host_error(error) };
    }
    Ok(())
}

/// # Safety
/// The client thread owns the probe and connection. Disconnect and connect
/// may reenter the client; hold no borrows of its mutable state.
#[cfg(feature = "cl_hw_serverdata")]
pub(super) unsafe fn fallback(force: bool) -> VmResult<bool> {
    // SAFETY: the probe and host clock are serialized on this thread.
    let (pending, elapsed) = unsafe { (cl_auto_h2_pending, realtime - STARTED) };
    if !protocol::fallback(pending, force, elapsed) { return Ok(false); }
    // Disconnect may reenter the connection machinery. Consume the probe
    // first and preserve the address across that callback.
    // SAFETY: HOST was terminated on acceptance and is copied by value.
    let name = unsafe { HOST };
    // SAFETY: no probe or client references survive these checked calls.
    unsafe {
        cl_auto_h2_pending = 0;
        CON_Printf(PRINT_NORMAL, c"Hexen II accepted but sent no signon data; trying HexenWorld...\n".as_ptr());
        disconnect()?;
        world(name.as_ptr(), c"Invalid multiplayer server address".as_ptr())?;
    }
    Ok(true)
}

/// # Safety
/// Run on the client thread with initialized networking and message storage.
/// `host` must be a stable C string independent of the client and command
/// state that disconnect, connect and loading callbacks may replace.
pub(super) unsafe fn establish(host: *const c_char) -> VmResult<()> {
    // SAFETY: client state is serialized; no borrow survives disconnect.
    if unsafe { dedicated() || cls.demoplayback != 0 } { return Ok(()); }
    // SAFETY: the address is independent of the departing client.
    unsafe { disconnect()? };
    #[cfg(feature = "cl_hw_serverdata")]
    let (host, auto, previous) = {
        use protocol::Route;
        // SAFETY: the caller supplies a stable, terminated address.
        let route = protocol::select(unsafe { core::ffi::CStr::from_ptr(host) }.to_bytes());
        let (host, auto) = match route {
            Route::World => {
                // SAFETY: the matched five-byte prefix precedes the NUL.
                return unsafe { world(host.add(5), c"Invalid HexenWorld server address".as_ptr()) };
            }
            Route::Hexen => (host.wrapping_add(5), false),
            Route::Probe => (host, true),
            Route::Local => (host, false),
        };
        // SAFETY: the menu error flag belongs to this client thread.
        let previous = unsafe { m_return_onerror };
        if auto {
            // SAFETY: suppress menu recovery only during automatic probing.
            unsafe { m_return_onerror = 0 };
        }
        (host, auto, previous)
    };
    // SAFETY: the stable address and raw output slot survive callbacks;
    // check cancellation before inspecting the published socket.
    status(unsafe { Host_TryNetConnect(host, &raw mut cls.netcon) })?;
    // SAFETY: the checked call completed on this thread.
    if unsafe { cls.netcon.is_null() } {
        #[cfg(feature = "cl_hw_serverdata")]
        {
            // A rejection is authoritative. Only silence permits probing HW.
            // SAFETY: this is the network thread's result from the above call.
            if auto && unsafe { net_connect_no_response != 0 } {
                // SAFETY: no live client references; host remains terminated.
                unsafe { CON_Printf(PRINT_NORMAL, c"No Hexen II response; trying HexenWorld...\n".as_ptr()) };
                return unsafe { world(host, c"Invalid multiplayer server address".as_ptr()) };
            }
            // SAFETY: restore this thread's menu flag on authoritative failure.
            unsafe { m_return_onerror = previous };
        }
        // SAFETY: static terminated diagnostic, consumed on the host thread.
        return unsafe { crate::vm_callback::host_error(c"CL_EstablishConnection: connect failed".as_ptr()) };
    }
    // SAFETY: host still names a valid C string for the single %s.
    unsafe { CON_Printf(PRINT_DEVEL, c"CL_EstablishConnection: connected to %s\n".as_ptr(), host) };
    #[cfg(feature = "cl_hw_serverdata")]
    if auto {
        // SAFETY: HOST has MAX_QPATH bytes disjoint from the caller's name.
        unsafe {
            q_strlcpy((&raw mut HOST).cast(), host, MAX_QPATH);
            STARTED = realtime;
            cl_auto_h2_pending = 1;
        }
    }
    // SAFETY: successful connection installed a live socket in this client.
    let socket = unsafe {
        cls.demonum = -1;
        cls.state = 2;
        cls.signon = 0;
        cls.netcon
    };
    // SAFETY: query the just-installed socket before calling the UI.
    if unsafe { crate::net_dispatch_h2::NET_IsLocalConnection(socket.cast()) } == 0 {
        // SAFETY: literal format with no substitutions.
        unsafe { SCR_SetLoadingStatus(c"Waiting for server info".as_ptr()) };
    }
    // SAFETY: the initialized outgoing message belongs to this client.
    unsafe { crate::msg_io::MSG_WriteByte(&raw mut cls.message, 1) }; // clc_nop
    Ok(())
}
