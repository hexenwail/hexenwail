// SPDX-License-Identifier: GPL-2.0-or-later
// Hexen II network storage and server cursor (net_main.c and server.h).
// Copyright (C) 1996-1997 Id Software, Inc.
// Copyright (C) 1997-1998 Raven Software Corp.
// Copyright (C) 2005-2012 O.Sezer <sezero@users.sourceforge.net>
// Copyright (C) 2026 Hexenwail contributors.

use crate::{
    cvar::CvarC,
    net_loop_h2::{QSocket, NET_MAXMESSAGE, NET_NAMELEN},
    sizebuf::SizeBufC,
};
use core::{
    ffi::{c_char, c_void},
    ptr,
};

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

// H2's command is not the packed HexenWorld wire command.
#[repr(C)]
pub struct UserCommand {
    pub viewangles: [f32; 3],
    pub forward: f32,
    pub side: f32,
    pub up: f32,
    pub lightlevel: u8,
}

#[repr(C)]
pub struct ServerClient {
    pub active: i32,
    pub spawned: i32,
    pub dropasap: i32,
    pub sendsignon: i32,
    pub printcmds: i32,
    pub signon_buffer: i32,
    pub last_message: f64,
    pub netconnection: *mut QSocket,
    pub cmd: UserCommand,
    pub wishdir: [f32; 3],
    pub message: SizeBufC,
    pub msgbuf: [u8; 32768],
    pub datagram: SizeBufC,
    pub datagram_buf: [u8; NET_MAXMESSAGE],
    pub edict: *mut c_void,
    pub name: [c_char; 32],
    pub colors: i32,
    pub playerclass: f32,
    pub ping_times: [f32; 16],
    pub num_pings: i32,
    pub spawn_parms: [f32; 16],
    pub old_frags: i32,
    pub old_v: [u32; 166], // entvars_t, in VM words
    pub send_all_v: i32,
    pub current_frame: u8,
    pub last_frame: u8,
    pub current_sequence: u8,
    pub last_sequence: u8,
    pub info_mask: u32,
    pub info_mask2: u32,
    pub ex_inventory: *mut c_void,
}
#[repr(C)]
pub struct ServerStatic {
    pub maxclients: i32,
    pub maxclientslimit: i32,
    pub clients: *mut ServerClient,
    pub serverflags: i32,
    pub changelevel_issued: i32,
    pub js_protocol19: i32,
}
extern "C" {
    pub static mut svs: ServerStatic;
    pub static mut host_client: *mut ServerClient;
}

// Drivers can observe and change host_client. Reset it for each sweep and
// advance the live pointer, leaving it one past the final slot on return.
pub unsafe fn begin_clients() -> usize {
    host_client = svs.clients;
    svs.maxclients as usize
}
