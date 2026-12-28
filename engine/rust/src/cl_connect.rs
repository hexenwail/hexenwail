// SPDX-License-Identifier: GPL-2.0-or-later
// Copyright (C) 1996-1997  Id Software, Inc.
// Copyright (C) 1997-1998  Raven Software Corp.
// Copyright (C) 2026 Hexenwail contributors.
// Hexen II connection selection and provisional signon from hexen2/cl_main.c.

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
unsafe fn world(name: *const c_char, error: *const c_char) -> VmResult<()> {
    let mut connected = 0;
    status(Host_TryHWConnect(name, &mut connected))?;
    if connected == 0 { return crate::vm_callback::host_error(error); }
    Ok(())
}

#[cfg(feature = "cl_hw_serverdata")]
#[no_mangle]
pub unsafe extern "C" fn CL_TryFallback(force: i32) -> i32 {
    if cl_auto_h2_pending == 0 || (force == 0 && realtime - STARTED < 5.0) { return 0; }
    // Disconnect may reenter the connection machinery. Consume the probe
    // first and preserve the address across that callback.
    let name = HOST;
    cl_auto_h2_pending = 0;
    CON_Printf(PRINT_NORMAL, c"Hexen II accepted but sent no signon data; trying HexenWorld...\n".as_ptr());
    if invoke(CL_Disconnect).is_err()
        || world(name.as_ptr(), c"Invalid multiplayer server address".as_ptr()).is_err()
    { return -1; }
    1
}

pub(super) unsafe fn establish(host: *const c_char) -> VmResult<()> {
    if dedicated() || cls.demoplayback != 0 { return Ok(()); }
    invoke(CL_Disconnect)?;
    #[cfg(feature = "cl_hw_serverdata")]
    let (host, auto, previous) = {
        if q_strncasecmp(host, c"hw://".as_ptr(), 5) == 0 {
            return world(host.add(5), c"Invalid HexenWorld server address".as_ptr());
        }
        let explicit = q_strncasecmp(host, c"h2://".as_ptr(), 5) == 0;
        let host = if explicit { host.add(5) } else { host };
        let auto = !explicit && *host != 0 && q_strcasecmp(host, c"local".as_ptr()) != 0;
        let previous = m_return_onerror;
        if auto { m_return_onerror = 0; }
        (host, auto, previous)
    };
    status(Host_TryNetConnect(host, &raw mut cls.netcon))?;
    if cls.netcon.is_null() {
        #[cfg(feature = "cl_hw_serverdata")]
        {
            // A rejection is authoritative. Only silence permits probing HW.
            if auto && net_connect_no_response != 0 {
                CON_Printf(PRINT_NORMAL, c"No Hexen II response; trying HexenWorld...\n".as_ptr());
                return world(host, c"Invalid multiplayer server address".as_ptr());
            }
            m_return_onerror = previous;
        }
        return crate::vm_callback::host_error(c"CL_EstablishConnection: connect failed".as_ptr());
    }
    CON_Printf(PRINT_DEVEL, c"CL_EstablishConnection: connected to %s\n".as_ptr(), host);
    #[cfg(feature = "cl_hw_serverdata")]
    if auto {
        q_strlcpy((&raw mut HOST).cast(), host, MAX_QPATH);
        STARTED = realtime;
        cl_auto_h2_pending = 1;
    }
    cls.demonum = -1;
    cls.state = 2;
    cls.signon = 0;
    if crate::net_dispatch_h2::NET_IsLocalConnection(cls.netcon.cast()) == 0 {
        SCR_SetLoadingStatus(c"Waiting for server info".as_ptr());
    }
    crate::msg_io::MSG_WriteByte(&raw mut cls.message, 1); // clc_nop
    Ok(())
}
