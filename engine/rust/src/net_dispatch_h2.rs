// SPDX-License-Identifier: GPL-2.0-or-later
// Hexen II connection and message dispatch from engine/hexen2/net_main.c.
// Copyright (C) 1996-1997 Id Software, Inc.
// Copyright (C) 1997-1998 Raven Software Corp.
// Copyright (C) 2005-2012 O.Sezer <sezero@users.sourceforge.net>
// Copyright (C) 2026 Hexenwail contributors.
//
// The driver and client cursors are observable by callbacks. Access the
// engine's live globals and never borrow a socket across a driver call.

use crate::cvar::CvarC;
use crate::net_bsd_h2::NetDriver;
use crate::net_dgrm_h2::{MAX_DATAGRAM, MAX_MESSAGE};
use crate::net_loop_h2::QSocket;
use crate::net_main_h2::{NET_FreeQSocket, SetNetTime};
use crate::sizebuf::SizeBufC;
use core::ffi::{c_char, c_int};
use core::ptr;

#[cfg(all(any(feature = "net_bsd_h2", feature = "net_win_h2"), not(target_family = "wasm")))]
use crate::net_bsd_h2::net_drivers;
#[cfg(not(all(any(feature = "net_bsd_h2", feature = "net_win_h2"), not(target_family = "wasm"))))]
extern "C" {
    static mut net_drivers: NetDriver;
}
#[cfg(all(any(feature = "net_bsd_h2", feature = "net_win_h2"), not(target_family = "wasm")))]
pub(crate) use crate::net_bsd_h2::net_numdrivers;
#[cfg(not(all(any(feature = "net_bsd_h2", feature = "net_win_h2"), not(target_family = "wasm"))))]
extern "C" {
    pub(crate) static net_numdrivers: c_int;
}

extern "C" {
    pub(crate) static mut net_driverlevel: c_int;
    static mut net_time: f64;
    static mut messagesSent: c_int;
    static mut messagesReceived: c_int;
    static mut unreliableMessagesSent: c_int;
    static mut unreliableMessagesReceived: c_int;
    fn CON_Printf(flags: u32, fmt: *const c_char, ...);
    fn Sys_DoubleTime() -> f64;
    pub(crate) static mut net_messagetimeout: CvarC;
    fn H2Net_BeginClients() -> c_int;
    fn H2Net_NextClient();
    fn H2Net_HostConnection() -> *mut QSocket;
    fn H2Dgram_ClientActive(index: c_int) -> c_int;
    #[cfg(not(feature = "h2ded_target"))]
    pub(crate) static mut net_listening: c_int;
}

pub(crate) fn is_loop(index: c_int) -> bool {
    // The dedicated table starts with Datagram, not Loopback.
    !cfg!(feature = "h2ded_target") && index == 0
}

pub(crate) unsafe fn driver(index: c_int) -> *mut NetDriver {
    (&raw mut net_drivers).cast::<NetDriver>().add(index as usize)
}

unsafe fn first_connection(try_driver: impl Fn(*mut NetDriver) -> *mut QSocket) -> *mut QSocket {
    net_driverlevel = 0;
    while net_driverlevel < net_numdrivers {
        let d = driver(net_driverlevel);
        if (*d).initialized != 0 {
            let sock = try_driver(d);
            if !sock.is_null() {
                return sock;
            }
        }
        net_driverlevel += 1;
    }
    ptr::null_mut()
}

#[cfg(not(feature = "h2ded_target"))]
mod client {
    use super::*;
    use crate::net_loop_h2::HostCache;
    use crate::net_main_h2::NET_Poll;

    #[cfg(feature = "net_lifecycle_h2")]
    use crate::net_lifecycle_h2::client::{H2Net_PrintSlist, NET_Slist_f};
    #[cfg(not(feature = "net_lifecycle_h2"))]
    extern "C" {
        fn H2Net_PrintSlist();
        fn NET_Slist_f();
    }

    extern "C" {
        static mut hostcache: [HostCache; 8];
        static mut hostCacheCount: c_int;
        static mut net_connect_no_response: c_int;
        static mut slistSilent: c_int;
        static mut slistInProgress: c_int;
        fn q_strcasecmp(a: *const c_char, b: *const c_char) -> c_int;
    }

    unsafe fn cached(host: *const c_char) -> Option<*const c_char> {
        for i in 0..hostCacheCount {
            let entry = &raw const hostcache[i as usize];
            if q_strcasecmp(host, (*entry).name.as_ptr()) == 0 {
                return Some((*entry).cname.as_ptr());
            }
        }
        None
    }

    unsafe fn resolve(mut host: *const c_char) -> Option<*const c_char> {
        let named = !host.is_null() && *host != 0;
        if named {
            if let Some(address) = cached(host) {
                return Some(address);
            }
        }

        slistSilent = named as c_int;
        NET_Slist_f();
        while slistInProgress != 0 {
            NET_Poll();
        }
        if !named {
            if hostCacheCount != 1 {
                return None;
            }
            let entry = &raw const hostcache[0];
            host = (*entry).cname.as_ptr();
            CON_Printf(0, c"Connecting to...\n%s @ %s\n\n".as_ptr(), (*entry).name.as_ptr(), host);
        }
        Some(cached(host).unwrap_or(host))
    }

    #[no_mangle]
    pub unsafe extern "C" fn NET_Connect(host: *const c_char) -> *mut QSocket {
        SetNetTime();
        net_connect_no_response = 0;
        let Some(host) = resolve(host) else { return ptr::null_mut() };
        let sock = first_connection(|d| (*d).connect.unwrap()(host));
        if sock.is_null() {
            CON_Printf(0, c"\n".as_ptr());
            H2Net_PrintSlist();
        }
        sock
    }
}

#[no_mangle]
pub unsafe extern "C" fn NET_CheckNewConnections() -> *mut QSocket {
    SetNetTime();
    first_connection(|d| {
        #[cfg(not(feature = "h2ded_target"))]
        if !is_loop(net_driverlevel) && net_listening == 0 {
            return ptr::null_mut();
        }
        (*d).check_new_connections.unwrap()()
    })
}

#[no_mangle]
pub unsafe extern "C" fn NET_Close(sock: *mut QSocket) {
    if !sock.is_null() && (*sock).disconnected == 0 {
        SetNetTime();
        (*driver((*sock).driver)).close.unwrap()(sock);
        NET_FreeQSocket(sock);
    }
}

unsafe fn begin_message(sock: *mut QSocket, name: *const c_char) -> bool {
    if sock.is_null() {
        return false;
    }
    if (*sock).disconnected != 0 {
        CON_Printf(0, c"%s: disconnected socket\n".as_ptr(), name);
        return false;
    }
    SetNetTime();
    true
}

#[no_mangle]
pub unsafe extern "C" fn NET_GetMessage(sock: *mut QSocket) -> c_int {
    if !begin_message(sock, c"NET_GetMessage".as_ptr()) {
        return -1;
    }
    let result = (*driver((*sock).driver)).get_message.unwrap()(sock);
    if !is_loop((*sock).driver) {
        if result == 0 && net_time - (*sock).last_message_time > net_messagetimeout.value as f64 {
            NET_Close(sock);
            return -1;
        }
        if result > 0 {
            (*sock).last_message_time = net_time;
            match result {
                1 => messagesReceived += 1,
                2 => unreliableMessagesReceived += 1,
                _ => (),
            }
        }
    }
    result
}

unsafe fn send(sock: *mut QSocket, data: *mut SizeBufC, reliable: bool) -> c_int {
    let name = if reliable { c"NET_SendMessage" } else { c"NET_SendUnreliableMessage" };
    if !begin_message(sock, name.as_ptr()) {
        return -1;
    }
    let d = driver((*sock).driver);
    let callback = if reliable { (*d).send_message } else { (*d).send_unreliable_message };
    let result = callback.unwrap()(sock, data);
    if result == 1 && !is_loop((*sock).driver) {
        if reliable {
            messagesSent += 1;
        } else {
            unreliableMessagesSent += 1;
        }
    }
    result
}

#[no_mangle]
pub unsafe extern "C" fn NET_SendMessage(sock: *mut QSocket, data: *mut SizeBufC) -> c_int {
    send(sock, data, true)
}

#[no_mangle]
pub unsafe extern "C" fn NET_SendUnreliableMessage(sock: *mut QSocket, data: *mut SizeBufC) -> c_int {
    send(sock, data, false)
}

#[no_mangle]
pub unsafe extern "C" fn NET_IsLocalConnection(sock: *mut QSocket) -> c_int {
    (!sock.is_null() && is_loop((*sock).driver)) as c_int
}

#[no_mangle]
pub unsafe extern "C" fn NET_MaxUnreliableMessage(sock: *mut QSocket) -> c_int {
    if NET_IsLocalConnection(sock) != 0 { MAX_MESSAGE as c_int } else { MAX_DATAGRAM as c_int }
}

#[no_mangle]
pub unsafe extern "C" fn NET_CanSendMessage(sock: *mut QSocket) -> c_int {
    if sock.is_null() || (*sock).disconnected != 0 {
        return 0;
    }
    SetNetTime();
    (*driver((*sock).driver)).can_send_message.unwrap()(sock)
}

#[derive(Clone, Copy)]
enum Stage {
    ReadyToSend,
    AwaitingAck,
    Done,
}

#[no_mangle]
pub unsafe extern "C" fn NET_SendToAll(data: *mut SizeBufC, blocktime: f64) -> c_int {
    const MAX_CLIENTS: usize = 16;
    let mut stages = [Stage::Done; MAX_CLIENTS];
    let mut count = 0;
    for (i, stage) in stages[..H2Net_BeginClients() as usize].iter_mut().enumerate() {
        let sock = H2Net_HostConnection();
        if !sock.is_null() && H2Dgram_ClientActive(i as c_int) != 0 {
            if is_loop((*sock).driver) {
                NET_SendMessage(sock, data);
            } else {
                *stage = Stage::ReadyToSend;
                count += 1;
            }
        }
        H2Net_NextClient();
    }

    let start = Sys_DoubleTime();
    while count != 0 {
        count = 0;
        for stage in &mut stages[..H2Net_BeginClients() as usize] {
            // Count clients pending on entry, even if this pass gets the ACK.
            // The next sweep observes completion unless the deadline wins.
            if !matches!(stage, Stage::Done) {
                count += 1;
                if NET_CanSendMessage(H2Net_HostConnection()) == 0 {
                    NET_GetMessage(H2Net_HostConnection());
                } else if matches!(stage, Stage::ReadyToSend) {
                    *stage = Stage::AwaitingAck;
                    NET_SendMessage(H2Net_HostConnection(), data);
                } else {
                    *stage = Stage::Done;
                }
            }
            H2Net_NextClient();
        }
        if Sys_DoubleTime() - start > blocktime {
            break;
        }
    }
    count
}
