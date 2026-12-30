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
mod probe {
    #![forbid(unsafe_code)]

    use core::ffi::CStr;

    pub(super) enum Target<'a> {
        World(&'a CStr),
        Hexen(&'a CStr, bool),
    }

    pub(super) fn target(host: &CStr) -> Target<'_> {
        let name = host.to_bytes();
        if let Some(prefix) = name.get(..5) {
            if prefix.eq_ignore_ascii_case(b"hw://") {
                return Target::World(&host[5..]);
            }
            if prefix.eq_ignore_ascii_case(b"h2://") {
                return Target::Hexen(&host[5..], false);
            }
        }
        Target::Hexen(host, !name.is_empty() && !name.eq_ignore_ascii_case(b"local"))
    }

    pub(super) fn waiting(force: bool, now: f64, started: f64) -> bool {
        !force && now - started < 5.0
    }
}

#[cfg(feature = "cl_hw_serverdata")]
/// # Safety
/// The client thread must supply terminated strings stable across the
/// connection callback and any error recovery.
unsafe fn world(name: *const c_char, error: *const c_char) -> VmResult<()> {
    let mut connected = 0;
    // SAFETY: the checked bridge writes its result into the local slot.
    status(unsafe { Host_TryHWConnect(name, &mut connected) })?;
    if connected == 0 {
        // SAFETY: the caller supplied a persistent error string.
        return unsafe { crate::vm_callback::host_error(error) };
    }
    Ok(())
}

#[cfg(feature = "cl_hw_serverdata")]
/// # Safety
/// Run on the client thread with the connection probe, clock and recovery
/// target installed and no client borrows crossing disconnect.
pub(super) unsafe fn fallback(force: bool) -> VmResult<bool> {
    // SAFETY: the client thread owns probe state and the frame clock.
    if unsafe { cl_auto_h2_pending == 0 } || probe::waiting(force, unsafe { realtime }, unsafe { STARTED }) {
        return Ok(false);
    }
    // Disconnect may reenter the connection machinery. Consume the probe
    // first and preserve the address across that callback.
    // SAFETY: a pending probe has a terminated HOST. Copy it before
    // exposing the cleared flag to console and disconnect callbacks.
    let name = unsafe {
        let name = HOST;
        cl_auto_h2_pending = 0;
        CON_Printf(PRINT_NORMAL, c"Hexen II accepted but sent no signon data; trying HexenWorld...\n".as_ptr());
        name
    };
    // SAFETY: only the independent local name survives either callback.
    unsafe { disconnect() }?;
    unsafe { world(name.as_ptr(), c"Invalid multiplayer server address".as_ptr()) }?;
    Ok(true)
}

/// # Safety
/// Call on the client thread with initialized network and recovery state.
/// `host` must be terminated and remain valid through teardown and both
/// possible connection attempts, independent of current client storage.
pub(super) unsafe fn establish(host: *const c_char) -> VmResult<()> {
    // SAFETY: inspect client state before disconnecting, without retaining
    // a borrow of the connection being torn down.
    if unsafe { dedicated() || cls.demoplayback != 0 } { return Ok(()); }
    // SAFETY: the caller keeps the address independent of the departing client.
    unsafe { disconnect() }?;
    #[cfg(feature = "cl_hw_serverdata")]
    let (host, auto, previous) = {
        // SAFETY: the caller owns the stable host string. Turn the selected
        // suffix back into a pointer before entering either network callback.
        let target = probe::target(unsafe { core::ffi::CStr::from_ptr(host) });
        let (name, auto) = match target {
            probe::Target::World(name) => {
                // SAFETY: a matched scheme leaves a terminated suffix.
                return unsafe { world(name.as_ptr(), c"Invalid HexenWorld server address".as_ptr()) };
            }
            probe::Target::Hexen(name, auto) => (name.as_ptr(), auto),
        };
        // SAFETY: the client owns the menu's return-on-error flag.
        let previous = unsafe { m_return_onerror };
        if auto {
            // SAFETY: suppress menu recovery only during automatic probing.
            unsafe { m_return_onerror = 0 };
        }
        (name, auto, previous)
    };
    // SAFETY: host survives re-entry, and the bridge writes the persistent
    // socket slot through a raw pointer without borrowing cls.
    status(unsafe { Host_TryNetConnect(host, &raw mut cls.netcon) })?;
    // SAFETY: the checked attempt completed and published its socket.
    if unsafe { cls.netcon.is_null() } {
        #[cfg(feature = "cl_hw_serverdata")]
        {
            // A rejection is authoritative. Only silence permits probing HW.
            // SAFETY: the completed attempt published its failure reason.
            if auto && unsafe { net_connect_no_response != 0 } {
                // SAFETY: both strings survive the second attempt.
                unsafe { CON_Printf(PRINT_NORMAL, c"No Hexen II response; trying HexenWorld...\n".as_ptr()) };
                return unsafe { world(host, c"Invalid multiplayer server address".as_ptr()) };
            }
            // SAFETY: restore the flag saved for this client attempt.
            unsafe { m_return_onerror = previous };
        }
        // SAFETY: the error bridge receives a static diagnostic.
        return unsafe { crate::vm_callback::host_error(c"CL_EstablishConnection: connect failed".as_ptr()) };
    }
    // SAFETY: host remains terminated for the synchronous print.
    unsafe { CON_Printf(PRINT_DEVEL, c"CL_EstablishConnection: connected to %s\n".as_ptr(), host) };
    #[cfg(feature = "cl_hw_serverdata")]
    if auto {
        // SAFETY: HOST is a separate MAX_QPATH buffer. Publish the pending
        // probe only after the address and start time have been stored.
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
