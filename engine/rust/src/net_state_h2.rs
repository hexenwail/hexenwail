// SPDX-License-Identifier: GPL-2.0-or-later
// Hexen II network storage (net_main.c).
// Copyright (C) 1996-1997 Id Software, Inc.
// Copyright (C) 1997-1998 Raven Software Corp.
// Copyright (C) 2005-2012 O.Sezer <sezero@users.sourceforge.net>
// Copyright (C) 2026 Hexenwail contributors.

use crate::{
    cvar::CvarC,
    net_loop_h2::{QSocket, NET_NAMELEN},
    sizebuf::SizeBufC,
};
use core::{ffi::c_char, ptr};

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
    net_message: SizeBufC = unsafe { core::mem::zeroed() };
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
globals! {
    net_listening: i32 = 0;
    slistInProgress: i32 = 0;
    slistSilent: i32 = 0;
    slistLocal: i32 = 1;
    hostCacheCount: i32 = 0;
    hostcache: [crate::net_loop_h2::HostCache; 8] = unsafe { core::mem::zeroed() };
    net_connect_no_response: i32 = 0;
}

use crate::server_client_h2::{host_client, svs};

// Drivers can observe and change host_client. Reset it for each sweep and
// advance the live pointer, leaving it one past the final slot on return.
pub unsafe fn begin_clients() -> usize {
    host_client = svs.clients;
    svs.maxclients as usize
}
