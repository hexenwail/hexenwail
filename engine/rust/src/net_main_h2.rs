// SPDX-License-Identifier: GPL-2.0-or-later
// Hexen II socket pool, clock and polls from engine/hexen2/net_main.c.
// Copyright (C) 1996-1997 Id Software, Inc.
// Copyright (C) 1997-1998 Raven Software Corp.
// Copyright (C) 2005-2012 O.Sezer <sezero@users.sourceforge.net>
// Copyright (C) 2026 Hexenwail contributors.
//
// All calls are on the engine thread. The driver pool shares net_state_h2
// storage. Never borrow a list across a poll or hunk callback.

#![deny(unsafe_op_in_unsafe_fn)]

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
    fn Sys_DoubleTime() -> f64;
    fn Sys_Error(fmt: *const c_char, ...) -> !;
}

mod pool {
    #![forbid(unsafe_code)]

    use super::{c_char, c_int, ptr, QSocket};

    pub(super) fn capacity(limit: c_int, local: c_int) -> c_int {
        // A listen server needs both ends of its local connection.
        limit + (local != 0) as c_int
    }

    pub(super) fn release(sock: &mut QSocket, free: *mut QSocket) {
        sock.next = free;
        sock.disconnected = 1;
    }

    pub(super) fn activate(sock: &mut QSocket, active: *mut QSocket, now: f64, level: c_int) {
        // Reset lengths, not the 64 KiB of buffers. Drivers fill in the LAN
        // address, landriver and send time when they become meaningful.
        sock.next = active;
        sock.disconnected = 0;
        sock.connecttime = now;
        sock.last_message_time = now;
        for (dst, &byte) in sock.address.iter_mut().zip(b"UNSET ADDRESS\0") {
            *dst = byte as c_char;
        }
        sock.driver = level;
        sock.socket = 0;
        sock.driverdata = ptr::null_mut();
        sock.can_send = 1;
        sock.send_next = 0;
        sock.ack_sequence = 0;
        sock.send_sequence = 0;
        sock.unreliable_send_sequence = 0;
        sock.send_message_length = 0;
        sock.receive_sequence = 0;
        sock.unreliable_receive_sequence = 0;
        sock.receive_message_length = 0;
    }
}

/// # Safety
/// Call on the engine thread with the system clock initialized.
#[no_mangle]
pub unsafe extern "C" fn SetNetTime() -> f64 {
    // SAFETY: the clock is live; publish its sample only after it returns.
    let now = unsafe { Sys_DoubleTime() };
    // SAFETY: the engine thread owns the network clock.
    unsafe { net_time = now };
    now
}

/// # Safety
/// `sock` must be an initialized, detached pool node exclusively owned by
/// this engine thread. The free list must be live.
unsafe fn recycle(sock: *mut QSocket) {
    // SAFETY: no list aliases the detached node; no callback during relinking.
    pool::release(unsafe { &mut *sock }, unsafe { net_freeSockets });
    // SAFETY: the node is fully linked before publishing the new head.
    unsafe { net_freeSockets = sock };
}

/// # Safety
/// Run on the engine thread with a valid client limit, clock, lists and
/// initialized hunk. Allocations must stay live for the lifetime of the pool.
#[no_mangle]
pub unsafe extern "C" fn NET_InitSocketPool(limit: c_int, local: c_int) {
    // SAFETY: the engine owns the capacity and the system clock is ready.
    unsafe {
        net_numsockets = pool::capacity(limit, local);
        SetNetTime();
    }
    // SAFETY: read the live count after sampling, before any allocation.
    let count = unsafe { net_numsockets };
    for _ in 0..count {
        // SAFETY: the hunk returns a fresh aligned, zero-filled node or fails
        // without returning. All QSocket fields admit a zero representation.
        let sock = unsafe { Hunk_AllocName(size_of::<QSocket>() as c_int, c"qsocket".as_ptr()) };
        // SAFETY: the new node belongs to neither list yet.
        unsafe { recycle(sock.cast()) };
    }
}

/// # Safety
/// Run on the engine thread with initialized, disjoint pool lists and live
/// server limits. Free nodes must not be borrowed by other code.
#[no_mangle]
pub unsafe extern "C" fn NET_NewQSocket() -> *mut QSocket {
    // SAFETY: the engine owns both the pool and the current server limits.
    let sock = unsafe { net_freeSockets };
    if sock.is_null() || unsafe { net_activeconnections >= crate::server_client_h2::svs.maxclients } {
        return ptr::null_mut();
    }
    // SAFETY: unlink the non-null head before borrowing it. Pool nodes are
    // initialized hunk storage; no callback can observe an intermediate list.
    unsafe { net_freeSockets = (*sock).next };
    // SAFETY: only this thread can access the detached node and shared state.
    unsafe {
        pool::activate(&mut *sock, net_activeSockets, net_time, net_driverlevel);
        net_activeSockets = sock;
    }
    sock
}

/// # Safety
/// Run on the engine thread with valid disjoint lists. `sock` must be a
/// non-null pool node with no outstanding borrows; inactive nodes are fatal.
#[no_mangle]
pub unsafe extern "C" fn NET_FreeQSocket(sock: *mut QSocket) {
    let mut link = &raw mut net_activeSockets;
    loop {
        // SAFETY: link is the global head or a live active node's next field.
        let current = unsafe { *link };
        if current == sock {
            // SAFETY: the matching non-null node is exclusively owned. Splice
            // it out before its next field is reused for the free list.
            unsafe {
                *link = (*sock).next;
                recycle(sock);
            }
            return;
        }
        if current.is_null() {
            // SAFETY: the error format takes one static C string; never returns.
            unsafe { Sys_Error(c"%s: not active".as_ptr(), c"NET_FreeQSocket".as_ptr()) };
        }
        // SAFETY: current is a non-null node in the active list.
        link = unsafe { &raw mut (*current).next };
    }
}

/// # Safety
/// `sock` must point to a live socket whose connection time can be read.
#[no_mangle]
pub unsafe extern "C" fn NET_QSocketGetTime(sock: *const QSocket) -> f64 {
    // SAFETY: the caller supplies the readable socket.
    let time = unsafe { (*sock).connecttime };
    time
}

/// # Safety
/// `sock` must be live. Consume the returned address before the socket is
/// changed or recycled; the pointer aliases its inline storage.
#[no_mangle]
pub unsafe extern "C" fn NET_QSocketGetAddressString(sock: *const QSocket) -> *const c_char {
    // SAFETY: the address is a field of the caller's live socket.
    let address = unsafe { &raw const (*sock).address };
    address.cast()
}

static mut POLLS: *mut PollProcedure = ptr::null_mut();

/// # Safety
/// On the engine thread, supply an unqueued, writable node with a valid
/// callback and argument. Keep it live through the callback and the poller's
/// subsequent link read, including if it reschedules itself.
#[no_mangle]
pub unsafe extern "C" fn SchedulePollProcedure(proc: *mut PollProcedure, offset: f64) {
    // Scheduling samples the wall clock without advancing net_time. Insert
    // before equal deadlines (most recently scheduled first).
    // SAFETY: the engine clock is live and the caller owns the unqueued node.
    let deadline = unsafe { Sys_DoubleTime() } + offset;
    // SAFETY: the node is exclusively writable and not yet reachable.
    unsafe { (*proc).next_time = deadline };
    let mut link = &raw mut POLLS;
    loop {
        // SAFETY: link is the head or a next field in the live poll queue.
        let current = unsafe { *link };
        // SAFETY: a non-null queued node remains readable until removed.
        if current.is_null() || unsafe { (*current).next_time >= deadline } {
            // SAFETY: no callback intervenes and proc is distinct from the queue.
            unsafe {
                (*proc).next = current;
                *link = proc;
            }
            break;
        }
        // SAFETY: current is a non-null queued node.
        link = unsafe { &raw mut (*current).next };
    }
}

/// # Safety
/// Run on the engine thread with a live clock and queue. Scheduled callbacks
/// must uphold the node and argument lifetime contract of SchedulePollProcedure.
#[no_mangle]
pub unsafe extern "C" fn NET_Poll() {
    // SAFETY: sample before taking the head; the clock may call into the engine.
    unsafe { SetNetTime() };
    // SAFETY: only this thread manipulates the queue.
    let mut node = unsafe { POLLS };
    while !node.is_null() {
        // SAFETY: the live node and clock may both have changed during a callback.
        if unsafe { (*node).next_time > net_time } {
            break;
        }
        // SAFETY: detach before dispatch. Only copy callback values, never
        // borrow the node while its owner can change it.
        let (procedure, arg) = unsafe {
            POLLS = (*node).next;
            ((*node).procedure, (*node).arg)
        };
        // SAFETY: the scheduler supplied this callback/argument pair.
        unsafe { procedure(arg) };
        // Follow the node's post-callback link, not a saved successor or
        // the queue head. A self-reschedule can defer other work one poll.
        // SAFETY: the owner keeps the node alive through this read.
        node = unsafe { (*node).next };
    }
}
