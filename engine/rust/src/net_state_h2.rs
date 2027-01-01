// SPDX-License-Identifier: GPL-2.0-or-later
// Hexen II network storage (net_main.c).
// Copyright (C) 1996-1997 Id Software, Inc.
// Copyright (C) 1997-1998 Raven Software Corp.
// Copyright (C) 2005-2012 O.Sezer <sezero@users.sourceforge.net>
// Copyright (C) 2026 Hexenwail contributors.

#![deny(unsafe_op_in_unsafe_fn)]

use crate::{
    cvar::CvarC,
    net_loop_h2::{QSocket, NET_NAMELEN},
    sizebuf::SizeBufC,
};
use core::{ffi::c_char, ptr};

mod initial {
    #![forbid(unsafe_code)]

    use super::{ptr, SizeBufC};
    #[cfg(not(feature = "h2ded_target"))]
    use crate::net_loop_h2::{HostCache, QSockAddr};

    pub(super) const MESSAGE: SizeBufC = SizeBufC {
        allowoverflow: 0, overflowed: 0, data: ptr::null_mut(), maxsize: 0,
        cursize: 0, name: ptr::null(),
    };

    #[cfg(not(feature = "h2ded_target"))]
    pub(super) const HOST: HostCache = HostCache {
        name: [0; 16], map: [0; 16], cname: [0; 32], users: 0,
        maxusers: 0, driver: 0, ldriver: 0, addr: QSockAddr::zeroed(),
    };
}

// The driver tables and C callers share this storage with both Rust targets.
macro_rules! globals {
    ($($name:ident: $ty:ty = $value:expr;)*) => {$(
        #[no_mangle]
        pub static mut $name: $ty = $value;
    )*};
}
globals! {
    net_activeSockets: *mut QSocket = ptr::null_mut();
    net_freeSockets: *mut QSocket = ptr::null_mut();
    net_numsockets: i32 = 0;
    tcpipAvailable: i32 = 0;
    net_hostport: i32 = 0;
    DEFAULTnet_hostport: i32 = 26900;
    my_tcpip_address: [c_char; NET_NAMELEN] = [0; NET_NAMELEN];
    net_message: SizeBufC = initial::MESSAGE;
    net_activeconnections: i32 = 0;
    messagesSent: i32 = 0;
    messagesReceived: i32 = 0;
    unreliableMessagesSent: i32 = 0;
    unreliableMessagesReceived: i32 = 0;
    net_messagetimeout: CvarC = CvarC::new(c"net_messagetimeout", c"300", 0);
    hostname: CvarC = CvarC::new(c"hostname", c"UNNAMED", 0);
    net_allowmultiple: CvarC = CvarC::new(c"net_allowmultiple", c"0", 1);
    net_driverlevel: i32 = 0;
    net_time: f64 = 0.0;
}
#[cfg(not(feature = "h2ded_target"))]
use crate::net_loop_h2::{HostCache, HOST_CACHE_SIZE};
#[cfg(not(feature = "h2ded_target"))]
globals! {
    net_listening: i32 = 0;
    slistInProgress: i32 = 0;
    slistSilent: i32 = 0;
    slistLocal: i32 = 1;
    hostCacheCount: i32 = 0;
    hostcache: [HostCache; HOST_CACHE_SIZE] = [initial::HOST; HOST_CACHE_SIZE];
    net_connect_no_response: i32 = 0;
}

use crate::server_client_h2::{host_client, svs};

// Drivers can observe and change host_client. Reset it for each sweep and
// advance the live pointer, leaving it one past the final slot on return.
/// # Safety
/// The engine thread must own the live server state and client cursor.
/// `svs.clients` must cover `svs.maxclients` slots for this sweep.
pub unsafe fn begin_clients() -> usize {
    // SAFETY: these globals are accessed together without any intervening
    // callback. Only copy the base pointer, never borrow the client array.
    let (clients, count) = unsafe { (svs.clients, svs.maxclients) };
    // SAFETY: the engine thread owns the cursor.
    unsafe { host_client = clients };
    count as usize
}
