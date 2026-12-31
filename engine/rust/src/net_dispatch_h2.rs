// SPDX-License-Identifier: GPL-2.0-or-later
// Hexen II connection and message dispatch from engine/hexen2/net_main.c.
// Copyright (C) 1996-1997 Id Software, Inc.
// Copyright (C) 1997-1998 Raven Software Corp.
// Copyright (C) 2005-2012 O.Sezer <sezero@users.sourceforge.net>
// Copyright (C) 2026 Hexenwail contributors.
//
// The driver and client cursors are observable by callbacks. Access the
// engine's live globals and never borrow a socket across a driver call.

#![deny(unsafe_op_in_unsafe_fn)]

use crate::net_state_h2::*;
use crate::server_client_h2::host_client;
use crate::net_bsd_h2::NetDriver;
use crate::net_loop_h2::{QSocket, MAX_DATAGRAM, NET_MAXMESSAGE};
use crate::net_main_h2::{NET_FreeQSocket, SetNetTime};
use crate::sizebuf::SizeBufC;
use core::ffi::{c_char, c_int};
use core::ptr;

#[cfg(any(feature = "net_bsd_h2", feature = "net_win_h2"))]
use crate::net_bsd_h2::net_drivers;
#[cfg(not(any(feature = "net_bsd_h2", feature = "net_win_h2")))]
extern "C" {
    static mut net_drivers: NetDriver;
}
#[cfg(any(feature = "net_bsd_h2", feature = "net_win_h2"))]
pub(crate) use crate::net_bsd_h2::net_numdrivers;
#[cfg(not(any(feature = "net_bsd_h2", feature = "net_win_h2")))]
extern "C" {
    pub(crate) static net_numdrivers: c_int;
}

extern "C" {
    fn CON_Printf(flags: u32, fmt: *const c_char, ...);
    fn Sys_DoubleTime() -> f64;
}

#[forbid(unsafe_code)]
pub(crate) fn is_loop(index: c_int) -> bool {
    // The dedicated table starts with Datagram, not Loopback.
    !cfg!(feature = "h2ded_target") && index == 0
}

/// # Safety
/// `index` must be in the linked engine's live driver table. Use the returned
/// pointer only on the engine thread and do not borrow it across callbacks.
pub(crate) unsafe fn driver(index: c_int) -> *mut NetDriver {
    let base = (&raw mut net_drivers).cast::<NetDriver>();
    // SAFETY: the C declaration names the first element of the same array
    // that Rust-owned tables expose directly; index is in bounds by contract.
    unsafe { base.add(index as usize) }
}

/// # Safety
/// The engine thread must own the table and cursor. Visitors may redirect
/// the cursor but must leave it valid for the next increment and lookup.
pub(crate) unsafe fn visit_drivers<T>(
    mut visit: impl FnMut(c_int, *mut NetDriver) -> Option<T>,
) -> Option<T> {
    // SAFETY: only the engine thread advances the global driver cursor.
    unsafe { net_driverlevel = 0 };
    loop {
        // SAFETY: sample the live table bounds and cursor together.
        let (index, count) = unsafe { (net_driverlevel, net_numdrivers) };
        if index >= count {
            return None;
        }
        // SAFETY: index is nonnegative by contract and below the linked count.
        let entry = unsafe { driver(index) };
        if let Some(result) = visit(index, entry) {
            return Some(result);
        }
        // SAFETY: re-read the cursor the visitor left, not the old index.
        unsafe { net_driverlevel += 1 };
    }
}

/// # Safety
/// As for visit_drivers. `try_driver` may use the initialized driver only
/// during its visit and must return null or a live connection.
unsafe fn first_connection(
    try_driver: impl Fn(c_int, *mut NetDriver) -> *mut QSocket,
) -> *mut QSocket {
    let visit = |index, d: *mut NetDriver| {
        // SAFETY: visit_drivers supplies an in-bounds table entry.
        if unsafe { (*d).initialized != 0 } {
            let sock = try_driver(index, d);
            if !sock.is_null() {
                return Some(sock);
            }
        }
        None
    };
    // SAFETY: the caller supplies a valid visitor on the engine thread.
    unsafe { visit_drivers(visit) }.unwrap_or(ptr::null_mut())
}

#[cfg(not(feature = "h2ded_target"))]
mod client {
    use super::*;
    use crate::net_main_h2::NET_Poll;

    #[cfg(feature = "net_lifecycle_h2")]
    use crate::net_lifecycle_h2::client::{H2Net_PrintSlist, NET_Slist_f};
    #[cfg(not(feature = "net_lifecycle_h2"))]
    extern "C" {
        fn H2Net_PrintSlist();
        fn NET_Slist_f();
    }

    extern "C" {
        fn q_strcasecmp(a: *const c_char, b: *const c_char) -> c_int;
    }

    /// # Safety
    /// `host` must be a readable C string. The engine thread must own the
    /// bounded cache with terminated names and addresses.
    unsafe fn cached(host: *const c_char) -> Option<*const c_char> {
        // SAFETY: the live count covers initialized cache entries only.
        for i in 0..unsafe { hostCacheCount } {
            // SAFETY: both fields are inline in this occupied slot. Raw
            // pointers preserve the original address alias across dispatch.
            let entry = unsafe { &raw const hostcache[i as usize] };
            // SAFETY: q_strcasecmp reads the two terminated strings.
            if unsafe { q_strcasecmp(host, (&raw const (*entry).name).cast()) } == 0 {
                // SAFETY: comparison does not invalidate the cache entry.
                return Some(unsafe { (&raw const (*entry).cname).cast() });
            }
        }
        None
    }

    /// # Safety
    /// Run with a live discovery queue and cache. A non-null `host` must
    /// remain a readable C string across polling and console callbacks.
    unsafe fn resolve(mut host: *const c_char) -> Option<*const c_char> {
        // SAFETY: a non-null host points at least to its terminator.
        let named = !host.is_null() && unsafe { *host != 0 };
        if named {
            // SAFETY: named implies a non-null terminated string.
            if let Some(address) = unsafe { cached(host) } {
                return Some(address);
            }
        }

        // SAFETY: the engine thread owns the search state and poll queue.
        unsafe {
            slistSilent = named as c_int;
            NET_Slist_f();
        }
        // SAFETY: discovery callbacks update the live flag; never retain a
        // reference to it or the cache while running them.
        while unsafe { slistInProgress != 0 } {
            // SAFETY: run the initialized queue on the same engine thread.
            unsafe { NET_Poll() };
        }
        if !named {
            // SAFETY: discovery has completed on this thread.
            if unsafe { hostCacheCount != 1 } {
                return None;
            }
            // SAFETY: the sole entry has two inline C strings matching %s.
            unsafe {
                let entry = &raw const hostcache[0];
                host = (&raw const (*entry).cname).cast();
                let name = (&raw const (*entry).name).cast::<c_char>();
                CON_Printf(0, c"Connecting to...\n%s @ %s\n\n".as_ptr(), name, host);
            }
        }
        // SAFETY: host now names the caller's string or a live cache field.
        Some(unsafe { cached(host) }.unwrap_or(host))
    }

    /// # Safety
    /// Use the initialized engine thread. `host` must be null or a C string
    /// valid throughout discovery and all connection attempts. Drivers must
    /// preserve the cursor contract and return null or a live socket.
    #[no_mangle]
    pub unsafe extern "C" fn NET_Connect(host: *const c_char) -> *mut QSocket {
        // SAFETY: only the engine thread samples the clock and resets fallback.
        unsafe {
            SetNetTime();
            net_connect_no_response = 0;
        }
        // SAFETY: the host and discovery state meet resolve's requirements.
        let Some(host) = (unsafe { resolve(host) }) else { return ptr::null_mut() };
        let connect = |_, d: *mut NetDriver| {
            // SAFETY: first_connection visits initialized drivers only and
            // host stays valid until all attempts return.
            unsafe { (*d).connect.unwrap()(host) }
        };
        // SAFETY: the engine owns the driver table through the walk.
        let sock = unsafe { first_connection(connect) };
        if sock.is_null() {
            // SAFETY: the console and cache are live; the format is literal.
            unsafe {
                CON_Printf(0, c"\n".as_ptr());
                H2Net_PrintSlist();
            }
        }
        sock
    }
}

/// # Safety
/// Run on the initialized engine thread. Drivers must preserve the cursor
/// contract and return null or a live connection.
#[no_mangle]
pub unsafe extern "C" fn NET_CheckNewConnections() -> *mut QSocket {
    // SAFETY: the engine clock is initialized.
    unsafe { SetNetTime() };
    let accept = |_index, d: *mut NetDriver| {
        #[cfg(not(feature = "h2ded_target"))]
        // SAFETY: the engine thread owns the live listen flag.
        if !is_loop(_index) && unsafe { net_listening == 0 } {
            return ptr::null_mut();
        }
        // SAFETY: first_connection dispatches only initialized drivers.
        unsafe { (*d).check_new_connections.unwrap()() }
    };
    // SAFETY: accept uses only the current entry and returns the driver result.
    unsafe { first_connection(accept) }
}

/// # Safety
/// On the engine thread, pass null or a live pool node. Connected nodes must
/// be active, with a valid driver whose close hook leaves unlinking to us.
#[no_mangle]
pub unsafe extern "C" fn NET_Close(sock: *mut QSocket) {
    // SAFETY: non-null pool nodes have a readable disconnected flag.
    if !sock.is_null() && unsafe { (*sock).disconnected == 0 } {
        // SAFETY: sample before selecting the active socket's current driver.
        let close = unsafe {
            SetNetTime();
            (*driver((*sock).driver)).close.unwrap()
        };
        // SAFETY: the driver's close hook releases transport resources only;
        // the node remains active until NET_FreeQSocket unlinks it.
        unsafe {
            close(sock);
            NET_FreeQSocket(sock);
        }
    }
}

/// # Safety
/// Run on the engine thread. `sock` must be null or a live pool node.
unsafe fn begin_message(sock: *mut QSocket, name: &core::ffi::CStr) -> bool {
    if sock.is_null() {
        return false;
    }
    // SAFETY: non-null socket storage is readable on this thread.
    if unsafe { (*sock).disconnected != 0 } {
        // SAFETY: the format expects the supplied terminated function name.
        unsafe { CON_Printf(0, c"%s: disconnected socket\n".as_ptr(), name.as_ptr()) };
        return false;
    }
    // SAFETY: the initialized engine owns the clock.
    unsafe { SetNetTime() };
    true
}

mod protocol {
    #![forbid(unsafe_code)]

    use super::{c_int, is_loop, MAX_DATAGRAM, NET_MAXMESSAGE};

    pub(super) enum Receive {
        Ignore,
        Timeout,
        Delivered,
    }

    pub(super) fn receive(
        index: c_int, result: c_int, timed_out: impl FnOnce() -> bool,
    ) -> Receive {
        if is_loop(index) {
            Receive::Ignore
        } else if result == 0 {
            if timed_out() { Receive::Timeout } else { Receive::Ignore }
        } else if result > 0 {
            Receive::Delivered
        } else {
            Receive::Ignore
        }
    }

    pub(super) fn payload_limit(local: bool) -> c_int {
        if local { NET_MAXMESSAGE as c_int } else { MAX_DATAGRAM as c_int }
    }

    #[derive(Clone, Copy)]
    pub(super) enum Stage {
        ReadyToSend,
        AwaitingAck,
        Done,
    }

    pub(super) enum Action {
        Pump,
        Send,
        Complete,
    }

    // The driver reports send readiness both before sending and after ACK.
    // Pumping an incoming message never advances the stage in the same pass.
    pub(super) fn advance(stage: &mut Stage, ready: bool) -> Action {
        if !ready {
            Action::Pump
        } else if matches!(stage, Stage::ReadyToSend) {
            *stage = Stage::AwaitingAck;
            Action::Send
        } else {
            *stage = Stage::Done;
            Action::Complete
        }
    }
}

use protocol::{Action, Receive, Stage};

/// H2 sockets use net_time; the integrated HW client uses realtime.
/// Compare elapsed times in the caller's clock domain, including at long uptimes.
///
/// # Safety
/// Read the registered timeout on the engine thread, outside cvar mutation.
unsafe fn message_timed_out(now: f64, last_message_time: f64) -> bool {
    // SAFETY: registration and cvar changes refresh the cached numeric value.
    let timeout = unsafe { net_messagetimeout.value as f64 };
    now - last_message_time > timeout
}

/// # Safety
/// Poll a connected HW channel on the host thread before draining packets.
/// Use realtime for both samples and propagate failure before resuming play.
#[cfg(not(feature = "h2ded_target"))]
#[no_mangle]
pub unsafe extern "C" fn HWCL_TryCheckTimeout(now: f64, last_received: f64) -> c_int {
    use crate::packet_error::{Disposition, Host_PacketError};
    // SAFETY: the host owns the registered timeout and copies static text.
    unsafe {
        if message_timed_out(now, last_received) {
            return Host_PacketError(Disposition::Drop, c"HexenWorld server connection timed out".as_ptr());
        }
    }
    0
}

/// # Safety
/// Run on the initialized engine thread. `sock` must be null or a live pool
/// node with a valid driver while connected. Its storage must outlive the
/// driver call, even if the driver closes it. No receive buffer may be borrowed.
#[no_mangle]
pub unsafe extern "C" fn NET_GetMessage(sock: *mut QSocket) -> c_int {
    // SAFETY: the caller provides a nullable live node.
    if !unsafe { begin_message(sock, c"NET_GetMessage") } {
        return -1;
    }
    // SAFETY: the connected node identifies its receive driver. No socket
    // or network-buffer reference survives dispatch.
    let result = unsafe { (*driver((*sock).driver)).get_message.unwrap()(sock) };
    // SAFETY: pool storage survives dispatch. Re-read the driver afterwards.
    let index = unsafe { (*sock).driver };
    let action = protocol::receive(index, result, || {
        // SAFETY: consult the live clock, socket and timeout only on a
        // remote driver's zero result, never on error or after a close.
        unsafe { message_timed_out(net_time, (*sock).last_message_time) }
    });
    match action {
        Receive::Ignore => (),
        Receive::Timeout => {
            // SAFETY: the socket remains a live pool node on this thread.
            unsafe { NET_Close(sock) };
            return -1;
        }
        Receive::Delivered => {
            // SAFETY: only the engine thread updates the socket and counters.
            unsafe {
                (*sock).last_message_time = net_time;
                match result {
                    1 => messagesReceived += 1,
                    2 => unreliableMessagesReceived += 1,
                    _ => (),
                }
            }
        }
    }
    result
}

/// # Safety
/// The socket is connected and its selected driver may read `data`. Both
/// allocations must remain live across dispatch on the engine thread.
unsafe fn send(sock: *mut QSocket, data: *mut SizeBufC, reliable: bool) -> c_int {
    // SAFETY: select a callback from the connected socket's live driver
    // without carrying a table reference into that callback.
    let callback = unsafe {
        let d = driver((*sock).driver);
        if reliable { (*d).send_message } else { (*d).send_unreliable_message }
    };
    // SAFETY: the caller supplies the driver-compatible socket and buffer.
    let result = unsafe { callback.unwrap()(sock, data) };
    // SAFETY: the node remains allocated even if the driver changed its state.
    if result == 1 && !is_loop(unsafe { (*sock).driver }) {
        // SAFETY: only the engine thread updates these counters.
        unsafe {
            if reliable {
                messagesSent += 1;
            } else {
                unreliableMessagesSent += 1;
            }
        }
    }
    result
}

/// # Safety
/// On the engine thread supply null or a live pool node. While connected,
/// its driver and `data` (including payload) must stay valid across dispatch.
#[no_mangle]
pub unsafe extern "C" fn NET_SendMessage(sock: *mut QSocket, data: *mut SizeBufC) -> c_int {
    // SAFETY: first check the nullable socket before dispatching to its driver.
    if !unsafe { begin_message(sock, c"NET_SendMessage") } {
        return -1;
    }
    // SAFETY: connected socket and readable data as required above.
    unsafe { send(sock, data, true) }
}

/// # Safety
/// As for NET_SendMessage, with a payload suitable for the unreliable driver.
#[no_mangle]
pub unsafe extern "C" fn NET_SendUnreliableMessage(sock: *mut QSocket, data: *mut SizeBufC) -> c_int {
    // SAFETY: check the nullable socket before unreliable dispatch.
    if !unsafe { begin_message(sock, c"NET_SendUnreliableMessage") } {
        return -1;
    }
    // SAFETY: connected socket and readable data as required above.
    unsafe { send(sock, data, false) }
}

/// # Safety
/// `sock` must be null or a live socket with a readable driver field.
#[no_mangle]
pub unsafe extern "C" fn NET_IsLocalConnection(sock: *mut QSocket) -> c_int {
    // SAFETY: short-circuit the null case before reading the driver.
    (!sock.is_null() && is_loop(unsafe { (*sock).driver })) as c_int
}

/// # Safety
/// `sock` must meet NET_IsLocalConnection's requirements.
#[no_mangle]
pub unsafe extern "C" fn NET_MaxUnreliableMessage(sock: *mut QSocket) -> c_int {
    // SAFETY: the caller supplies a nullable, readable socket.
    protocol::payload_limit(unsafe { NET_IsLocalConnection(sock) } != 0)
}

/// # Safety
/// Run on the engine thread with null or a live socket and, while connected,
/// a valid driver. The driver may mutate the socket while checking readiness.
#[no_mangle]
pub unsafe extern "C" fn NET_CanSendMessage(sock: *mut QSocket) -> c_int {
    // SAFETY: non-null socket storage remains live.
    if sock.is_null() || unsafe { (*sock).disconnected != 0 } {
        return 0;
    }
    // SAFETY: the clock is initialized and may update live state.
    unsafe { SetNetTime() };
    // SAFETY: the connected socket selects its current readiness callback.
    unsafe { (*driver((*sock).driver)).can_send_message.unwrap()(sock) }
}

/// # Safety
/// On the engine thread `svs.clients` must cover up to 16 configured slots.
/// Callbacks must leave `host_client` valid for the remaining reads and
/// increments of each sweep. Client sockets, message storage and `data` must
/// satisfy the individual send, readiness and receive contracts throughout.
#[no_mangle]
pub unsafe extern "C" fn NET_SendToAll(data: *mut SizeBufC, blocktime: f64) -> c_int {
    const MAX_CLIENTS: usize = 16;
    let mut stages = [Stage::Done; MAX_CLIENTS];
    let mut count = 0;
    // SAFETY: begin_clients resets the cursor and returns the live slot count.
    for stage in &mut stages[..unsafe { begin_clients() }] {
        // SAFETY: this iteration has a live client slot, and a non-null socket
        // is readable. No reference to either escapes the reads.
        let sock = unsafe { (*host_client).netconnection };
        if !sock.is_null() && unsafe { (*host_client).active != 0 } {
            // SAFETY: inspect the active client's live socket.
            if is_loop(unsafe { (*sock).driver }) {
                // SAFETY: loopback uses the caller's buffer synchronously.
                unsafe { NET_SendMessage(sock, data) };
            } else {
                *stage = Stage::ReadyToSend;
                count += 1;
            }
        }
        // SAFETY: advance the live cursor, possibly to one past the last slot.
        unsafe { host_client = host_client.add(1) };
    }

    // SAFETY: the system clock is initialized on this thread.
    let start = unsafe { Sys_DoubleTime() };
    while count != 0 {
        count = 0;
        // SAFETY: reset from the live server count and client base each sweep.
        for stage in &mut stages[..unsafe { begin_clients() }] {
            // Count clients pending on entry, even if this pass gets the ACK.
            // The next sweep observes completion unless the deadline wins.
            if !matches!(stage, Stage::Done) {
                count += 1;
                // SAFETY: read the current connection again after every driver
                // call. The callback may change either the client or its socket.
                let ready = unsafe { NET_CanSendMessage((*host_client).netconnection) } != 0;
                match protocol::advance(stage, ready) {
                    Action::Pump => {
                        // SAFETY: the live client satisfies the receive contract.
                        unsafe { NET_GetMessage((*host_client).netconnection) };
                    }
                    Action::Send => {
                        // SAFETY: the caller's data stays live for every send.
                        unsafe { NET_SendMessage((*host_client).netconnection, data) };
                    }
                    Action::Complete => (),
                }
            }
            // SAFETY: the cursor remains valid for this increment after dispatch.
            unsafe { host_client = host_client.add(1) };
        }
        // SAFETY: sample the clock after the entire sweep, including ACKs.
        if unsafe { Sys_DoubleTime() } - start > blocktime {
            break;
        }
    }
    count
}
