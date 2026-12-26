// SPDX-License-Identifier: GPL-2.0-or-later
// Hexen II socket pool, clock and polls from engine/hexen2/net_main.c.
// Copyright (C) 1996-1997 Id Software, Inc.
// Copyright (C) 1997-1998 Raven Software Corp.
// Copyright (C) 2005-2012 O.Sezer <sezero@users.sourceforge.net>
// Copyright (C) 2026 Hexenwail contributors.
//
// All calls are on the engine thread. net_main.c still owns the globals
// shared with drivers. Never borrow a list across a poll or hunk callback.

use crate::net_loop_h2::{PollProcedure, QSocket};
use core::ffi::{c_char, c_int};
use core::mem::size_of;
use core::ptr;

#[cfg(any(feature = "zone", feature = "cmd", feature = "quakefs"))]
use crate::zone::Hunk_AllocName;
#[cfg(not(any(feature = "zone", feature = "cmd", feature = "quakefs")))]
extern "C" {
    fn Hunk_AllocName(size: c_int, name: *const c_char) -> *mut core::ffi::c_void;
}

extern "C" {
    static mut net_time: f64;
    static mut net_activeSockets: *mut QSocket;
    static mut net_freeSockets: *mut QSocket;
    static mut net_numsockets: c_int;
    static mut net_activeconnections: c_int;
    static mut net_driverlevel: c_int;
    fn H2Dgram_MaxClients() -> c_int;
    fn Sys_DoubleTime() -> f64;
    fn Sys_Error(fmt: *const c_char, ...) -> !;
}

#[no_mangle]
pub unsafe extern "C" fn SetNetTime() -> f64 {
    net_time = Sys_DoubleTime();
    net_time
}

unsafe fn recycle(sock: *mut QSocket) {
    (*sock).next = net_freeSockets;
    net_freeSockets = sock;
    (*sock).disconnected = 1;
}

#[no_mangle]
pub unsafe extern "C" fn NET_InitSocketPool(limit: c_int, local: c_int) {
    // A listen server needs both ends of the local connection. Keep the
    // original per-socket hunk allocation order and individual names.
    net_numsockets = limit + (local != 0) as c_int;
    SetNetTime();
    for _ in 0..net_numsockets {
        let sock = Hunk_AllocName(size_of::<QSocket>() as c_int, c"qsocket".as_ptr());
        recycle(sock.cast());
    }
}

#[no_mangle]
pub unsafe extern "C" fn NET_NewQSocket() -> *mut QSocket {
    let sock = net_freeSockets;
    if sock.is_null() || net_activeconnections >= H2Dgram_MaxClients() {
        return ptr::null_mut();
    }
    net_freeSockets = (*sock).next;
    (*sock).next = net_activeSockets;
    net_activeSockets = sock;

    // Reset lengths, not the 64 KiB of buffers. The driver fills in the
    // LAN address, landriver and send time when they become meaningful.
    (*sock).disconnected = 0;
    (*sock).connecttime = net_time;
    (*sock).last_message_time = net_time;
    const UNSET: &[u8] = b"UNSET ADDRESS\0";
    ptr::copy_nonoverlapping(UNSET.as_ptr(), (&raw mut (*sock).address).cast(), UNSET.len());
    (*sock).driver = net_driverlevel;
    (*sock).socket = 0;
    (*sock).driverdata = ptr::null_mut();
    (*sock).can_send = 1;
    (*sock).send_next = 0;
    (*sock).ack_sequence = 0;
    (*sock).send_sequence = 0;
    (*sock).unreliable_send_sequence = 0;
    (*sock).send_message_length = 0;
    (*sock).receive_sequence = 0;
    (*sock).unreliable_receive_sequence = 0;
    (*sock).receive_message_length = 0;
    sock
}

#[no_mangle]
pub unsafe extern "C" fn NET_FreeQSocket(sock: *mut QSocket) {
    let mut link = &raw mut net_activeSockets;
    while *link != sock {
        if (*link).is_null() {
            Sys_Error(c"%s: not active".as_ptr(), c"NET_FreeQSocket".as_ptr());
        }
        link = &raw mut (**link).next;
    }
    *link = (*sock).next;
    recycle(sock);
}

#[no_mangle]
pub unsafe extern "C" fn NET_QSocketGetTime(sock: *const QSocket) -> f64 {
    (*sock).connecttime
}

#[no_mangle]
pub unsafe extern "C" fn NET_QSocketGetAddressString(sock: *const QSocket) -> *const c_char {
    (&raw const (*sock).address).cast()
}

static mut POLLS: *mut PollProcedure = ptr::null_mut();

#[no_mangle]
pub unsafe extern "C" fn SchedulePollProcedure(proc: *mut PollProcedure, offset: f64) {
    // Scheduling samples the wall clock without advancing net_time. Insert
    // before equal deadlines (most recently scheduled first).
    let deadline = Sys_DoubleTime() + offset;
    (*proc).next_time = deadline;
    let mut link = &raw mut POLLS;
    while !(*link).is_null() {
        if (**link).next_time >= deadline {
            break;
        }
        link = &raw mut (**link).next;
    }
    (*proc).next = *link;
    *link = proc;
}

#[no_mangle]
pub unsafe extern "C" fn NET_Poll() {
    SetNetTime();
    let mut node = POLLS;
    while !node.is_null() {
        if (*node).next_time > net_time {
            break;
        }
        POLLS = (*node).next;
        ((*node).procedure)((*node).arg);
        // Follow the node's post-callback link, not a saved successor or
        // the queue head. A self-reschedule can defer other work one poll.
        node = (*node).next;
    }
}
