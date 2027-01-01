// SPDX-License-Identifier: GPL-2.0-or-later
// Rust replacement for engine/hexen2/net_loop.c.
// Copyright (C) 1996-1997  Id Software, Inc.
// Copyright (C) 2026 Hexenwail contributors.

#![deny(unsafe_op_in_unsafe_fn)]

/// `struct qsockaddr` from engine/hexen2/net_defs.h, and the `sockaddr_in`
/// every land driver casts it to.
///
/// Its shape is not fixed.  Under `HAVE_SA_LEN` -- the BSDs, macOS, OS/2,
/// Hurd, Haiku -- the first two members are `unsigned char qsa_len` and
/// `unsigned char qsa_family`; everywhere else `qsa_family` is a short at
/// offset 0.  The same split applies to `sockaddr_in` (sa_len, then
/// sa_family, then port and address), which is why net_udp.c can cast one to
/// the other and read both through struct member accesses.
///
/// Both are 16 bytes and the port and address bytes land in the same place
/// either way, so only the family moves -- two bytes at offset 0, or one byte
/// at offset 1.  Storage is therefore a fixed 16 bytes and the family's
/// offset and width come from the C headers through net_udp_socket_target.c.
/// Keeping that out of here is the point: a `#[cfg(target_os = ...)]` list
/// would have to name every BSD to stay right, and the one that got left off
/// would silently read the wrong byte.
pub const QSOCKADDR_SIZE: usize = 16;

#[repr(C)]
#[derive(Clone, Copy)]
pub struct QSockAddr { pub storage: [u8; QSOCKADDR_SIZE] }

impl QSockAddr {
    pub const fn zeroed() -> Self { QSockAddr { storage: [0; QSOCKADDR_SIZE] } }
}
#[no_mangle]
pub extern "C" fn H2QSockAddr_sizeof() -> usize { core::mem::size_of::<QSockAddr>() }
#[no_mangle]
pub extern "C" fn H2QSocket_sizeof() -> usize { core::mem::size_of::<QSocket>() }
#[no_mangle]
pub extern "C" fn H2QSocket_receiveMessage_offset() -> usize {
    core::mem::offset_of!(QSocket, receive_message)
}
#[no_mangle]
pub extern "C" fn H2QSocket_driverdata_offset() -> usize {
    core::mem::offset_of!(QSocket, driverdata)
}

use core::ffi::{c_char, c_int};

// The caller owns each node, including across callbacks that reschedule it.
#[repr(C)]
pub struct PollProcedure {
    pub next: *mut PollProcedure,
    pub next_time: f64,
    pub procedure: unsafe extern "C" fn(*mut core::ffi::c_void),
    pub arg: *mut core::ffi::c_void,
}

#[no_mangle]
pub extern "C" fn H2PollProcedure_sizeof() -> usize {
    core::mem::size_of::<PollProcedure>()
}

#[no_mangle]
pub extern "C" fn H2PollProcedure_procedure_offset() -> usize {
    core::mem::offset_of!(PollProcedure, procedure)
}

pub(crate) use crate::shared_consts::NET_MAXMESSAGE;
pub(crate) const MAX_DATAGRAM: usize = 4096;
pub(crate) const MAX_DATAGRAM_OLD: usize = 1024;
pub(crate) const NET_NAMELEN: usize = 64;
#[cfg(any(windows, feature = "net_win_h2"))]
pub(crate) type Socket = usize;
#[cfg(not(any(windows, feature = "net_win_h2")))]
pub(crate) type Socket = c_int;
#[repr(C)]
pub struct QSocket {
    pub next: *mut QSocket,
    pub connecttime: f64,
    pub last_message_time: f64,
    pub last_send_time: f64,
    pub disconnected: c_int,
    pub can_send: c_int,
    pub send_next: c_int,
    pub driver: c_int,
    pub landriver: c_int,
    pub socket: Socket,
    pub driverdata: *mut QSocket,
    pub ack_sequence: u32,
    pub send_sequence: u32,
    pub unreliable_send_sequence: u32,
    pub send_message_length: c_int,
    pub send_message: [u8; NET_MAXMESSAGE],
    pub receive_sequence: u32,
    pub unreliable_receive_sequence: u32,
    pub receive_message_length: c_int,
    pub receive_message: [u8; NET_MAXMESSAGE],
    pub addr: QSockAddr,
    pub address: [c_char; NET_NAMELEN],
}

#[repr(C)]
pub struct HostCache {
    pub name: [c_char; 16],
    pub map: [c_char; 16],
    pub cname: [c_char; 32],
    pub users: c_int,
    pub maxusers: c_int,
    pub driver: c_int,
    pub ldriver: c_int,
    pub addr: QSockAddr,
}
#[no_mangle]
pub extern "C" fn H2HostCache_sizeof() -> usize { core::mem::size_of::<HostCache>() }
#[no_mangle]
pub extern "C" fn H2HostCache_addr_offset() -> usize { core::mem::offset_of!(HostCache, addr) }

// Drivers acquire pool nodes here. Free rolls back an incomplete connection;
// close also runs the driver hook. Isolated replays supply missing owners.
#[cfg(all(feature = "net_main_h2", any(feature = "net_loop_h2", feature = "net_dgrm_control")))]
pub(crate) use crate::net_main_h2::NET_NewQSocket;
#[cfg(all(feature = "net_main_h2", feature = "net_dgrm_control"))]
pub(crate) use crate::net_main_h2::NET_FreeQSocket;
#[cfg(not(feature = "net_main_h2"))]
extern "C" {
    #[cfg(any(feature = "net_loop_h2", feature = "net_dgrm_control"))]
    pub(crate) fn NET_NewQSocket() -> *mut QSocket;
    #[cfg(feature = "net_dgrm_control")]
    pub(crate) fn NET_FreeQSocket(sock: *mut QSocket);
}
#[cfg(feature = "net_dispatch_h2")]
pub(crate) use crate::net_dispatch_h2::NET_Close;
#[cfg(feature = "net_dispatch_h2")]
#[cfg(any(feature = "sv_main_connect", all(feature = "sv_main_init", any(feature = "net_loop_h2", feature = "h2ded_target"))))]
pub(crate) use crate::net_dispatch_h2::NET_SendToAll;
#[cfg(not(feature = "net_dispatch_h2"))]
extern "C" {
    #[cfg(any(feature = "net_dgrm_control", all(feature = "sv_main_init", not(feature = "sv_main_hw"))))]
    pub(crate) fn NET_Close(sock: *mut QSocket);
    #[cfg(any(feature = "sv_main_connect", all(feature = "sv_main_init", any(feature = "net_loop_h2", feature = "h2ded_target"))))]
    pub(crate) fn NET_SendToAll(data: *mut crate::sizebuf::SizeBufC, blocktime: f64) -> c_int;
}

// net_state_h2 or the replay host owns these lists and discovery records.
#[cfg(feature = "net_dispatch_h2")]
pub(crate) use crate::net_state_h2::{net_activeSockets, net_freeSockets};
#[cfg(not(feature = "net_dispatch_h2"))]
#[cfg(any(feature = "net_main_h2", feature = "net_dgrm_control"))]
extern "C" {
    pub(crate) static mut net_activeSockets: *mut QSocket;
    pub(crate) static mut net_freeSockets: *mut QSocket;
}

#[cfg(any(feature = "net_loop_h2", all(feature = "net_dgrm_control", not(feature = "h2ded_target"))))]
pub(crate) const HOST_CACHE_SIZE: usize = 8;
#[cfg(all(feature = "net_dispatch_h2", not(feature = "h2ded_target")))]
pub(crate) use crate::net_state_h2::{hostCacheCount, hostcache};
#[cfg(not(feature = "net_dispatch_h2"))]
#[cfg(any(feature = "net_loop_h2", all(feature = "net_dgrm_control", not(feature = "h2ded_target"))))]
extern "C" {
    pub(crate) static mut hostCacheCount: c_int;
    pub(crate) static mut hostcache: [HostCache; HOST_CACHE_SIZE];
}

#[cfg(feature = "net_loop_h2")]
pub use imp::*;
#[cfg(feature = "net_loop_h2")]
mod imp {
use crate::server_client_h2::{sv, svs};
use super::{hostCacheCount, hostcache, QSocket, NET_MAXMESSAGE, NET_NewQSocket};
use core::ffi::{c_char, c_int, CStr};
use core::ptr;
use crate::sizebuf::{SizeBufC, SZ_Clear, SZ_Write};

use crate::cvar::host::hostname;
use crate::libc_ffi::{net_activeconnections, net_driverlevel, net_message, CON_Printf, Sys_Error};
use crate::print_flags::PRINT_NORMAL;
static mut LOCAL_CONNECT_PENDING: bool = false;
static mut LOOP_CLIENT: *mut QSocket = ptr::null_mut();
static mut LOOP_SERVER: *mut QSocket = ptr::null_mut();

#[forbid(unsafe_code)]
mod fifo {
    use super::*;

    const HEADER: usize = 4; // kind, little-endian length, skipped alignment byte

    pub(super) fn name(dst: &mut [c_char], src: &CStr) {
        let bytes = src.to_bytes();
        let n = bytes.len().min(dst.len() - 1);
        for (out, &byte) in dst[..n].iter_mut().zip(bytes) {
            *out = byte as c_char;
        }
        dst[n] = 0;
    }

    pub(super) fn reset(sock: &mut QSocket) {
        sock.receive_message_length = 0;
        sock.send_message_length = 0;
        sock.can_send = 1;
    }

    fn int_align(value: usize) -> usize { (value + 3) & !3 }

    pub(super) fn end(used: c_int, len: c_int) -> Option<usize> {
        // The C unreliable check counted only three header bytes, but both
        // kinds skip a fourth byte before copying and round the cursor up.
        let start = usize::try_from(used).ok()? + HEADER;
        let len = usize::try_from(len).ok()?;
        if len > NET_MAXMESSAGE.checked_sub(start)? { return None; }
        let end = int_align(start + len);
        (end <= NET_MAXMESSAGE).then_some(end)
    }

    pub(super) fn enqueue(peer: &mut QSocket, bytes: &[u8], reliable: bool, end: usize) {
        let start = peer.receive_message_length as usize;
        let frame = &mut peer.receive_message[start..end];
        frame[0] = if reliable { 1 } else { 2 };
        frame[1..3].copy_from_slice(&(bytes.len() as u16).to_le_bytes());
        frame[HEADER..HEADER + bytes.len()].copy_from_slice(bytes);
        peer.receive_message_length = end as c_int;
    }

    pub(super) fn front(sock: &QSocket) -> Option<(c_int, *const u8, usize)> {
        let queue = sock.receive_message.get(..sock.receive_message_length as usize)?;
        let &[kind, lo, hi, _] = queue.first_chunk::<HEADER>()?;
        let len = u16::from_le_bytes([lo, hi]) as usize;
        let bytes = queue.get(HEADER..HEADER + len)?;
        Some((kind as c_int, bytes.as_ptr(), len))
    }

    pub(super) fn dequeue(sock: &mut QSocket, len: usize) {
        let consumed = int_align(HEADER + len);
        let used = sock.receive_message_length as usize;
        sock.receive_message.copy_within(consumed..used, 0);
        sock.receive_message_length = (used - consumed) as c_int;
    }
}

/// # Safety
/// Read the initialized client state on the engine thread.
#[no_mangle]
pub unsafe extern "C" fn Loop_Init() -> c_int {
    // SAFETY: the caller owns the live client globals.
    if unsafe { crate::client_static::dedicated() } { -1 } else { 0 }
}

/// # Safety
/// No extra requirements; retained as an unsafe driver callback.
#[no_mangle]
pub unsafe extern "C" fn Loop_Shutdown() {}

/// # Safety
/// No extra requirements; retained as an unsafe driver callback.
#[no_mangle]
pub unsafe extern "C" fn Loop_Listen(_state: c_int) {}

/// # Safety
/// The engine thread owns the host cache and server globals. An active
/// server must provide live, terminated hostname and map strings.
#[no_mangle]
pub unsafe extern "C" fn Loop_SearchForHosts(_xmit: c_int) {
    // SAFETY: inspect the server before reading its active-only fields.
    if unsafe { sv.active } == 0 { return; }
    // SAFETY: live server strings and counts are independent of the host cache.
    let (host, map, users, maxusers, driver) = unsafe {
        (CStr::from_ptr(hostname.string), CStr::from_ptr((&raw const sv.name).cast()),
         net_activeconnections, svs.maxclients, net_driverlevel)
    };
    // SAFETY: the active server publishes exactly the first entry; no callback.
    let cache = unsafe {
        hostCacheCount = 1;
        &mut *(&raw mut hostcache[0])
    };
    fifo::name(&mut cache.name, if host == c"UNNAMED" { c"local" } else { host });
    fifo::name(&mut cache.map, map);
    cache.users = users;
    cache.maxusers = maxusers;
    cache.driver = driver;
    fifo::name(&mut cache.cname, c"local");
}

/// # Safety
/// `slot` is an engine-owned loopback slot, null or pointing to an
/// initialized, exclusive pool socket. The socket pool must be available.
unsafe fn endpoint(slot: *mut *mut QSocket, name: &CStr) -> *mut QSocket {
    // SAFETY: read the slot without borrowing it across allocation.
    let mut sock = unsafe { *slot };
    if sock.is_null() {
        // SAFETY: the engine thread owns the pool and current driver level.
        sock = unsafe { NET_NewQSocket() };
        // SAFETY: publish the result in the persistent slot before diagnostics.
        unsafe { *slot = sock };
        if sock.is_null() {
            // SAFETY: the single string argument is static and terminated.
            unsafe { CON_Printf(PRINT_NORMAL, c"%s: no qsocket available\n".as_ptr(), c"Loop_Connect".as_ptr()) };
            return sock;
        }
        // SAFETY: this socket has just been obtained from the pool.
        fifo::name(unsafe { &mut (*sock).address }, name);
    }
    // SAFETY: new or retained, the socket is live and exclusive here.
    fifo::reset(unsafe { &mut *sock });
    sock
}

/// # Safety
/// `host` must be a C string. Call on the engine thread with exclusive
/// access to the socket pool and both loopback endpoints.
#[no_mangle]
pub unsafe extern "C" fn Loop_Connect(host: *const c_char) -> *mut QSocket {
    // SAFETY: host is readable through the terminating NUL.
    if unsafe { CStr::from_ptr(host) } != c"local" { return ptr::null_mut(); }
    // SAFETY: only this thread schedules and accepts local connections.
    unsafe { LOCAL_CONNECT_PENDING = true };
    // SAFETY: these are distinct persistent slots in the engine's socket pool.
    let client = unsafe { endpoint(&raw mut LOOP_CLIENT, c"localhost") };
    if client.is_null() { return ptr::null_mut(); }
    // SAFETY: the client is reserved before acquiring the server end.
    let server = unsafe { endpoint(&raw mut LOOP_SERVER, c"LOCAL") };
    if server.is_null() { return ptr::null_mut(); }
    // SAFETY: both endpoints are now reserved until Loop_Close.
    unsafe {
        (*client).driverdata = server;
        (*server).driverdata = client;
    }
    client
}

/// # Safety
/// Call on the engine thread while all reserved loop sockets are live.
#[no_mangle]
pub unsafe extern "C" fn Loop_CheckNewConnections() -> *mut QSocket {
    // SAFETY: the engine owns both endpoint slots and the pending flag.
    if !unsafe { LOCAL_CONNECT_PENDING } { return ptr::null_mut(); }
    // SAFETY: take the pending request before resetting either end.
    let (server, client) = unsafe {
        LOCAL_CONNECT_PENDING = false;
        (LOOP_SERVER, LOOP_CLIENT)
    };
    // Pool exhaustion can leave a pending request with only one endpoint.
    if server.is_null() || client.is_null() { return ptr::null_mut(); }
    // SAFETY: the two reserved, initialized sockets are distinct.
    fifo::reset(unsafe { &mut *server });
    fifo::reset(unsafe { &mut *client });
    server
}

/// # Safety
/// `sock` owns a queue made by the loop driver; any connected peer is
/// live and writable. The engine thread owns a separate NET_MAXMESSAGE
/// sizebuf and the queue stays stable during delivery.
#[no_mangle]
pub unsafe extern "C" fn Loop_GetMessage(sock: *mut QSocket) -> c_int {
    // SAFETY: inspect only the initialized queue; no reference escapes.
    let Some((ret, bytes, len)) = fifo::front(unsafe { &*sock }) else { return 0; };
    // SAFETY: the checked frame remains live and disjoint from net_message.
    unsafe {
        SZ_Clear(&raw mut net_message);
        SZ_Write(&raw mut net_message, bytes.cast(), len as c_int);
    }
    // SAFETY: sizebuf delivery has finished, so the queue can move now.
    fifo::dequeue(unsafe { &mut *sock }, len);
    // SAFETY: a connected socket's driverdata points at the other live endpoint.
    let peer = unsafe { (*sock).driverdata };
    if !peer.is_null() && ret == 1 {
        // SAFETY: only the engine thread updates the sender's reliable gate.
        unsafe { (*peer).can_send = 1 };
    }
    ret
}

/// # Safety
/// Same endpoint and input requirements as `Loop_SendMessage`.
unsafe fn send_message(sock: *mut QSocket, data: *mut SizeBufC, reliable: bool) -> c_int {
    // SAFETY: a live endpoint may have lost its peer to Loop_Close.
    let peer = unsafe { (*sock).driverdata };
    if peer.is_null() { return -1; }
    // SAFETY: the connected peer and sizebuf descriptor are both live.
    let (used, len) = unsafe { ((*peer).receive_message_length, (*data).cursize) };
    let Some(end) = fifo::end(used, len) else {
        if reliable {
            // SAFETY: report overflow before modifying any queue state.
            unsafe { Sys_Error(c"%s: overflow".as_ptr(), c"Loop_SendMessage".as_ptr()) };
        }
        return 0;
    };
    let bytes = if len == 0 { &[][..] } else {
        // SAFETY: the nonempty source covers the checked length and is disjoint from peer.
        unsafe { core::slice::from_raw_parts((*data).data, len as usize) }
    };
    // SAFETY: exclusive connected endpoint; its cursor hasn't changed since the fit check.
    fifo::enqueue(unsafe { &mut *peer }, bytes, reliable, end);
    if reliable {
        // SAFETY: block only this sender until its peer consumes the frame.
        unsafe { (*sock).can_send = 0 };
    }
    1
}

/// # Safety
/// Call on the engine thread with an exclusive initialized socket and
/// a live, distinct connected peer if non-null. `data` must describe
/// `cursize` readable bytes disjoint from the peer.
#[no_mangle]
pub unsafe extern "C" fn Loop_SendMessage(sock: *mut QSocket, data: *mut SizeBufC) -> c_int {
    // SAFETY: caller supplies both live endpoints and the input extent.
    unsafe { send_message(sock, data, true) }
}

/// # Safety
/// Same endpoint and input requirements as `Loop_SendMessage`.
#[no_mangle]
pub unsafe extern "C" fn Loop_SendUnreliableMessage(sock: *mut QSocket, data: *mut SizeBufC) -> c_int {
    // SAFETY: caller supplies both live endpoints and the input extent.
    unsafe { send_message(sock, data, false) }
}

/// # Safety
/// `sock` must be a readable, stable loopback endpoint.
#[no_mangle]
pub unsafe extern "C" fn Loop_CanSendMessage(sock: *mut QSocket) -> c_int {
    // SAFETY: no callback while inspecting this initialized socket.
    let sock = unsafe { &*sock };
    if sock.driverdata.is_null() { 0 } else { sock.can_send }
}

/// # Safety
/// No extra requirements; retained as an unsafe driver callback.
#[no_mangle]
pub unsafe extern "C" fn Loop_CanSendUnreliableMessage(_sock: *mut QSocket) -> c_int { 1 }

/// # Safety
/// The engine thread owns the live endpoint, its non-null peer if any,
/// and the loop driver slots. Close before returning `sock` to the pool.
#[no_mangle]
pub unsafe extern "C" fn Loop_Close(sock: *mut QSocket) {
    // SAFETY: peer is null or points at the other live endpoint.
    let peer = unsafe { (*sock).driverdata };
    if !peer.is_null() {
        // SAFETY: detach the other endpoint while both sockets are live.
        unsafe { (*peer).driverdata = ptr::null_mut() };
    }
    // SAFETY: only the closing endpoint's queue is reset.
    fifo::reset(unsafe { &mut *sock });
    // SAFETY: the engine owns both slots until pool recycling.
    unsafe {
        if sock == LOOP_CLIENT { LOOP_CLIENT = ptr::null_mut(); } else { LOOP_SERVER = ptr::null_mut(); }
    }
}
} // client-only implementation
