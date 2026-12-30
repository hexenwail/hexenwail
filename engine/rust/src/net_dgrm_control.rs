// SPDX-License-Identifier: GPL-2.0-or-later
// Hexen II datagram control from engine/hexen2/net_dgrm.c.
// Copyright (C) 1996-1997 Id Software, Inc.
// Copyright (C) 1997-1998 Raven Software Corp.
// Copyright (C) 2005-2012 O.Sezer <sezero@users.sourceforge.net>
// Copyright (C) 2026 Hexenwail contributors.
//
// net_main owns the socket lists, message, clock and poll queue. Use the
// driver's actual index rather than a shared cursor: callbacks can reenter.

#![deny(unsafe_op_in_unsafe_fn)]

use super::{h2_dgram, net_message, net_time, CON_Printf, SZ_Clear, CTL, LENGTH_MASK};
use crate::server_client_h2::{sv, sv_globals, svs};
use crate::net_udp_socket::{self as sys, inet_addr, inet_ntoa};
use crate::cvar::CvarC;
use super::driver;
use crate::net_loop_h2::{QSockAddr, QSocket, Socket};
use crate::sizebuf::SizeBufC;
use core::ffi::{c_char, c_int};
use core::ptr;

#[cfg(not(feature = "h2ded_target"))]
#[path = "net_dgrm_control/client.rs"]
pub(crate) mod client;

const INVALID: Socket = !0;
const NAME: *const c_char = c"HEXENII".as_ptr();
const VERSION: c_int = 5;
const REQ_CONNECT: c_int = 1;
const REQ_SERVER_INFO: c_int = 2;
const REQ_PLAYER_INFO: c_int = 3;
const REQ_RULE_INFO: c_int = 4;
const REP_ACCEPT: c_int = 0x81;
const REP_REJECT: c_int = 0x82;
const REP_SERVER_INFO: c_int = 0x83;
const REP_PLAYER_INFO: c_int = 0x84;
const REP_RULE_INFO: c_int = 0x85;
const CVAR_SERVERINFO: u32 = 4;

mod protocol {
    #![forbid(unsafe_code)]

    use super::{c_int, CTL, LENGTH_MASK, VERSION};
    use core::ffi::CStr;

    pub(super) fn header(len: c_int) -> [u8; 4] {
        (CTL | (len as u32 & LENGTH_MASK)).to_be_bytes()
    }

    pub(super) fn valid(bytes: [u8; 4], len: c_int) -> bool {
        let word = u32::from_be_bytes(bytes);
        word & !LENGTH_MASK == CTL && word & LENGTH_MASK == len as u32
    }

    // The request numbers active players, not slots in the client array.
    pub(super) fn player_slot(number: c_int, count: c_int, is_active: impl Fn(c_int) -> bool) -> Option<c_int> {
        let mut active = 0;
        for i in 0..count {
            if !is_active(i) { continue; }
            if active == number { return Some(i); }
            active += 1;
        }
        None
    }

    pub(super) fn rejection(
        version: c_int, ipv4: impl FnOnce() -> Option<(u32, u32, u32)>,
    ) -> Option<&'static CStr> {
        if version != VERSION { return Some(c"Incompatible version.\n"); }
        if let Some((ip, mask, banned)) = ipv4() {
            if ip & mask == banned { return Some(c"You have been banned.\n"); }
        }
        None
    }

    pub(super) enum Previous { Other, RepeatAccept, Retire }

    pub(super) fn previous(cmp: c_int, now: f64, connecttime: f64) -> Previous {
        if cmp < 0 {
            Previous::Other
        } else if cmp == 0 && now - connecttime < 2.0 {
            Previous::RepeatAccept
        } else {
            Previous::Retire
        }
    }
}

#[cfg(feature = "cmd")]
use crate::cmd::{Cmd_AddCommand, Cmd_Argc, Cmd_Argv, cmd_source};
#[cfg(not(feature = "cmd"))]
extern "C" {
    fn Cmd_AddCommand(name: *const c_char, func: Option<unsafe extern "C" fn()>);
    fn Cmd_Argc() -> c_int;
    fn Cmd_Argv(index: c_int) -> *const c_char;
    static cmd_source: c_int;
}
#[cfg(feature = "cvar")]
use crate::cvar::Cvar_FindVarAfter;
#[cfg(not(feature = "cvar"))]
extern "C" {
    fn Cvar_FindVarAfter(name: *const c_char, flags: u32) -> *mut CvarC;
}
#[cfg(feature = "msg_io")]
use crate::msg_io::{
    MSG_BeginReading, MSG_ReadByte, MSG_ReadLong, MSG_ReadString, MSG_WriteByte, MSG_WriteLong,
    MSG_WriteString,
};
#[cfg(not(feature = "msg_io"))]
extern "C" {
    fn MSG_BeginReading();
    fn MSG_ReadByte() -> c_int;
    fn MSG_ReadLong() -> c_int;
    fn MSG_ReadString() -> *const c_char;
    fn MSG_WriteByte(buf: *mut SizeBufC, value: c_int);
    fn MSG_WriteLong(buf: *mut SizeBufC, value: c_int);
    fn MSG_WriteString(buf: *mut SizeBufC, value: *const c_char);
}
#[cfg(any(feature = "net_bsd_h2", feature = "net_win_h2"))]
use crate::net_bsd_h2::net_numlandrivers;
#[cfg(not(any(feature = "net_bsd_h2", feature = "net_win_h2")))]
extern "C" {
    static net_numlandrivers: c_int;
}
#[cfg(feature = "net_dispatch_h2")]
use crate::net_dispatch_h2::NET_Close;
#[cfg(not(feature = "net_dispatch_h2"))]
extern "C" {
    fn NET_Close(sock: *mut QSocket);
}
#[cfg(feature = "net_main_h2")]
use crate::net_main_h2::{NET_FreeQSocket, NET_NewQSocket};
#[cfg(not(feature = "net_main_h2"))]
extern "C" {
    fn NET_FreeQSocket(sock: *mut QSocket);
    fn NET_NewQSocket() -> *mut QSocket;
}

extern "C" {
    static net_driverlevel: c_int;
    static net_activeconnections: c_int;
    static mut net_activeSockets: *mut QSocket;
    static mut net_freeSockets: *mut QSocket;
    static messagesSent: c_int;
    static messagesReceived: c_int;
    static unreliableMessagesSent: c_int;
    static unreliableMessagesReceived: c_int;
    static safemode: c_int;
    static hostname: CvarC;
    fn COM_CheckParm(name: *const c_char) -> c_int;
    fn SV_ClientPrintf(flags: u32, fmt: *const c_char, ...);
    fn strcmp(a: *const c_char, b: *const c_char) -> c_int;
    fn q_strcasecmp(a: *const c_char, b: *const c_char) -> c_int;
}

// Land drivers may cast qsockaddr to sockaddr_in.
type Addr = super::ReadAddr;
impl Addr {
    fn new() -> Self { Self(QSockAddr::zeroed()) }
}

/// # Safety
/// The engine's LAN table must contain the advertised number of entries.
unsafe fn drivers() -> core::ops::Range<c_int> {
    #[cfg(any(feature = "net_bsd_h2", feature = "net_win_h2"))]
    let count = net_numlandrivers;
    #[cfg(not(any(feature = "net_bsd_h2", feature = "net_win_h2")))]
    // SAFETY: the C host supplies the immutable table length alongside the table.
    let count = unsafe { net_numlandrivers };
    0..count
}

// The engine's MSG_ReadString buffer can be longer than the legacy fields.
/// # Safety
/// `dest` is a writable nonempty field and `src` is readable until the
/// first NUL or N-1 bytes. Neither is invalidated during the copy.
unsafe fn copy<const N: usize>(dest: *mut [c_char; N], src: *const c_char) {
    let out = dest.cast::<c_char>();
    for i in 0..N - 1 {
        // SAFETY: stop at the first terminator and leave the last slot free.
        let ch = unsafe { *src.add(i) };
        unsafe { *out.add(i) = ch; }
        if ch == 0 { return; }
    }
    // SAFETY: N is nonzero and the destination has N slots.
    unsafe { *out.add(N - 1) = 0; }
}

fn msg() -> *mut SizeBufC { &raw mut net_message }

/// # Safety
/// The engine thread owns a live net_message with space for a control header.
unsafe fn begin(command: c_int) {
    // SAFETY: reset the engine buffer before reserving the four header bytes.
    unsafe { SZ_Clear(msg()); }
    unsafe {
        MSG_WriteLong(msg(), 0);
        MSG_WriteByte(msg(), command);
    }
}

/// # Safety
/// `begin` reserved the prefix in the current engine message.
unsafe fn finish() {
    // SAFETY: the engine thread owns the in-progress message.
    let header = protocol::header(unsafe { net_message.cursize });
    // SAFETY: the reserved prefix spans four bytes; byte arrays have alignment one.
    unsafe { net_message.data.cast::<[u8; 4]>().write(header); }
}

/// # Safety
/// `index` owns `socket`, `to` is a live aligned address, and the engine
/// thread has a pending control message with its header reserved.
unsafe fn send(index: c_int, socket: Socket, to: *mut QSockAddr) {
    // SAFETY: finalize before passing the current bytes to the selected driver.
    unsafe { finish(); }
    unsafe { (*driver(index)).write.unwrap()(socket, net_message.data, net_message.cursize, to); }
    // SAFETY: re-fetch the shared buffer after the callback.
    unsafe { SZ_Clear(msg()); }
}

/// # Safety
/// `index` owns `socket`; `from` is aligned and writable. The engine thread
/// supplies net_message storage for maxsize bytes and the driver respects it.
unsafe fn read(index: c_int, socket: Socket, from: *mut QSockAddr) -> c_int {
    // SAFETY: the selected driver is live; pass storage and capacity together.
    let receive = unsafe { (*driver(index)).read.unwrap() };
    unsafe { receive(socket, net_message.data, net_message.maxsize, from) }
}

// Only the header is big-endian. Advance the normal MSG cursor past it.
/// # Safety
/// The engine thread has just received `len` bytes into net_message.
unsafe fn valid(len: c_int) -> bool {
    if len < 4 { return false; }
    // SAFETY: the length check covers the byte-aligned prefix. Advance MSG
    // even when the flags or declared length will fail validation.
    let bytes = unsafe {
        net_message.cursize = len;
        MSG_BeginReading();
        let bytes = net_message.data.cast::<[u8; 4]>().read();
        MSG_ReadLong();
        bytes
    };
    protocol::valid(bytes, len)
}

/// # Safety
/// `s` is a live pool node on the engine thread throughout console output.
unsafe fn print_stats(s: *const QSocket) {
    // SAFETY: read each scalar at its point of use; %u takes unsigned int.
    unsafe { CON_Printf(0, c"canSend = %4u   \n".as_ptr(), (*s).can_send as u32); }
    unsafe { CON_Printf(0, c"sendSeq = %4u   ".as_ptr(), (*s).send_sequence); }
    unsafe { CON_Printf(0, c"recvSeq = %4u   \n".as_ptr(), (*s).receive_sequence); }
    unsafe { CON_Printf(0, c"\n".as_ptr()); }
}

/// # Safety
/// Called by the engine command dispatcher with live argv, counters and
/// socket pool lists. Socket addresses and arguments are terminated strings.
unsafe extern "C" fn net_stats() {
    // SAFETY: the command dispatcher has installed this command's arguments.
    if unsafe { Cmd_Argc() } == 1 {
        // SAFETY: console arguments are engine-thread counters passed as int.
        unsafe {
            CON_Printf(0, c"unreliable messages sent   = %i\n".as_ptr(), unreliableMessagesSent);
            CON_Printf(0, c"unreliable messages recv   = %i\n".as_ptr(), unreliableMessagesReceived);
            CON_Printf(0, c"reliable messages sent     = %i\n".as_ptr(), messagesSent);
            CON_Printf(0, c"reliable messages received = %i\n".as_ptr(), messagesReceived);
            CON_Printf(0, c"packetsSent                = %i\n".as_ptr(), h2_dgram.packets_sent as c_int);
            CON_Printf(0, c"packetsReSent              = %i\n".as_ptr(), h2_dgram.packets_resent as c_int);
            CON_Printf(0, c"packetsReceived            = %i\n".as_ptr(), h2_dgram.packets_received as c_int);
            CON_Printf(0, c"receivedDuplicateCount     = %i\n".as_ptr(), h2_dgram.duplicates as c_int);
            CON_Printf(0, c"shortPacketCount           = %i\n".as_ptr(), h2_dgram.short_packets as c_int);
            CON_Printf(0, c"droppedDatagrams           = %i\n".as_ptr(), h2_dgram.dropped as c_int);
        }
        return;
    }
    // SAFETY: argv[1] and both list heads belong to the active command context.
    let address = unsafe { Cmd_Argv(1) };
    let all = unsafe { strcmp(address, c"*".as_ptr()) } == 0;
    for mut s in unsafe { [net_activeSockets, net_freeSockets] } {
        while !s.is_null() {
            // SAFETY: non-null links point to pool nodes with terminated addresses.
            if all || unsafe { q_strcasecmp(address, (&raw const (*s).address).cast()) } == 0 {
                unsafe { print_stats(s); }
                if !all { return; }
            }
            // SAFETY: pool storage outlives printing; reload next after the callback.
            s = unsafe { (*s).next };
        }
    }
}

// BAN_TEST is unconditionally enabled in the original. Both fields are
// network-order IPv4 words; the mask also applies to incoming addresses.
static mut BAN_ADDR: u32 = 0;
static mut BAN_MASK: u32 = u32::MAX;

/// # Safety
/// The engine dispatcher supplies live arguments, server state and, for
/// remote commands, a current client and initialized game globals.
unsafe extern "C" fn ban() {
    // SAFETY: command source and server state belong to this dispatch.
    let print: unsafe extern "C" fn(u32, *const c_char, ...) = if unsafe { cmd_source } == 1 {
        if unsafe { sv.active } == 0 {
            // SAFETY: only a local command can be forwarded or logged here.
            #[cfg(not(feature = "h2ded_target"))]
            unsafe { forward_to_server(); }
            #[cfg(feature = "h2ded_target")]
            unsafe { CON_Printf(0, c"Server not active\n".as_ptr()); }
            return;
        }
        CON_Printf
    } else {
        // SAFETY: the active game exports the deathmatch field to the server.
        if unsafe { *sv_globals.deathmatch } != 0.0 { return; }
        SV_ClientPrintf
    };
    // SAFETY: argv and ban state are serialized on the command thread. Both
    // print callbacks accept C format strings and terminated %s arguments.
    match unsafe { Cmd_Argc() } {
        1 if unsafe { BAN_ADDR } == 0 => unsafe { print(0, c"Banning not active\n".as_ptr()) },
        1 => {
            // inet_ntoa returns the same buffer on the next call.
            let mut text = [0; 32];
            // SAFETY: preserve the first terminated IPv4 string before formatting the mask.
            unsafe { copy(&raw mut text, inet_ntoa(BAN_ADDR)); }
            unsafe { print(0, c"Banning %s [%s]\n".as_ptr(), text.as_ptr(), inet_ntoa(BAN_MASK)); }
        }
        2 => {
            // SAFETY: argv[1] is a live C string; the engine thread owns both fields.
            let ip = unsafe { Cmd_Argv(1) };
            let off = unsafe { q_strcasecmp(ip, c"off".as_ptr()) } == 0;
            unsafe {
                BAN_ADDR = if off { 0 } else { inet_addr(ip) };
                BAN_MASK = u32::MAX;
            }
        }
        // SAFETY: argc covers both strings and the engine thread owns the ban state.
        3 => unsafe {
            BAN_ADDR = inet_addr(Cmd_Argv(1));
            BAN_MASK = inet_addr(Cmd_Argv(2));
        }
        _ => unsafe { print(0, c"BAN ip_address [mask]\n".as_ptr()) },
    }
}

#[cfg(not(feature = "h2ded_target"))]
use crate::net_loop_h2::HostCache;
#[cfg(not(feature = "h2ded_target"))]
use core::ffi::c_void;
#[cfg(all(not(feature = "h2ded_target"), feature = "engine_storage", feature = "sv_main_init"))]
use crate::host_client_commands::forward_to_server;
#[cfg(all(not(feature = "h2ded_target"), not(all(feature = "engine_storage", feature = "sv_main_init"))))]
extern "C" {
    #[link_name = "Cmd_ForwardToServer"]
    fn forward_to_server();
}

/// # Safety
/// Run on the engine thread during network initialization with the command
/// registry, arguments and LAN driver table installed.
#[no_mangle]
pub unsafe extern "C" fn Datagram_Init() -> c_int {
    // SAFETY: no concurrent commands run during network initialization.
    unsafe {
        BAN_ADDR = 0;
        BAN_MASK = u32::MAX;
    }
    #[cfg(not(feature = "h2ded_target"))]
    unsafe { client::init(); }
    // SAFETY: the registry retains static names and engine command callbacks.
    unsafe { Cmd_AddCommand(c"net_stats".as_ptr(), Some(net_stats)); }
    if unsafe { safemode != 0 || COM_CheckParm(c"-nolan".as_ptr()) != 0 } { return -1; }
    let mut initialized = false;
    // SAFETY: each table entry has an init callback; the table stays allocated
    // through reentry. Do not borrow a driver across its callback.
    for i in unsafe { drivers() } {
        let d = unsafe { driver(i) };
        let socket = unsafe { (*d).init.unwrap()() };
        if socket != INVALID {
            // SAFETY: publish the control socket only for a successful init.
            unsafe {
                (*d).initialized = 1;
                (*d).control_sock = socket;
            }
            initialized = true;
        }
    }
    if !initialized { return -1; }
    // SAFETY: the registry is live and these callback names are static.
    unsafe { Cmd_AddCommand(c"ban".as_ptr(), Some(ban)); }
    #[cfg(not(feature = "h2ded_target"))]
    unsafe { client::register_commands(); }
    0
}

/// # Safety
/// Run on the engine thread with the LAN table still installed.
#[no_mangle]
pub unsafe extern "C" fn Datagram_Shutdown() {
    // SAFETY: initialized entries own a shutdown callback; the table survives it.
    for i in unsafe { drivers() } {
        let d = unsafe { driver(i) };
        if unsafe { (*d).initialized } != 0 {
            unsafe { (*d).shutdown.unwrap()(); }
            unsafe { (*d).initialized = 0; }
        }
    }
}

/// # Safety
/// `sock` is a live engine-thread datagram socket owned by its recorded LAN driver.
#[no_mangle]
pub unsafe extern "C" fn Datagram_Close(sock: *mut QSocket) {
    // SAFETY: copy out the owner and handle before the callback can reenter.
    let (index, socket) = unsafe { ((*sock).landriver, (*sock).socket) };
    unsafe { (*driver(index)).close_socket.unwrap()(socket); }
}

/// # Safety
/// Run on the engine thread with the LAN table and network state installed.
#[no_mangle]
pub unsafe extern "C" fn Datagram_Listen(state: c_int) {
    // SAFETY: the range covers table entries; only initialized drivers listen.
    for i in unsafe { drivers() } {
        let d = unsafe { driver(i) };
        if unsafe { (*d).initialized } != 0 { unsafe { (*d).listen.unwrap()(state); } }
    }
}

// A request may produce a reply without allocating a connection. In that
// case CheckNewConnections continues to the next initialized LAN driver.
struct Request {
    index: c_int,
    socket: Socket,
    from: Addr,
}

impl Request {
    /// # Safety
    /// This request's LAN endpoint is live and net_message holds its pending reply.
    unsafe fn reply(&mut self) {
        let to = &raw mut self.from.0;
        // SAFETY: the aligned address belongs to this request until send returns.
        unsafe { send(self.index, self.socket, to); }
    }

    /// # Safety
    /// The request owns the engine message and a live LAN endpoint; `reason` is terminated.
    unsafe fn reject(&mut self, reason: *const c_char) {
        // SAFETY: write the supplied C string between header reservation and send.
        unsafe { begin(REP_REJECT); }
        unsafe { MSG_WriteString(msg(), reason); }
        unsafe { self.reply(); }
    }

    /// # Safety
    /// The request owns the engine message and its live endpoint; `socket`
    /// is an open game socket on this LAN driver.
    unsafe fn accept(&mut self, socket: Socket) {
        // SAFETY: the request was created from this live table entry.
        let d = unsafe { driver(self.index) };
        let mut local = Addr::new();
        // SAFETY: the driver fills the aligned local address before reading its port.
        unsafe { begin(REP_ACCEPT); }
        unsafe { (*d).get_socket_addr.unwrap()(socket, &raw mut local.0); }
        let port = unsafe { (*d).get_socket_port.unwrap()(&raw mut local.0) };
        // SAFETY: the engine thread owns the pending reply.
        unsafe { MSG_WriteLong(msg(), port); }
        unsafe { self.reply(); }
    }

    /// # Safety
    /// The engine thread is reading this live request with server and cvar
    /// strings installed and terminated.
    unsafe fn server_info(&mut self) {
        // SAFETY: MSG returns terminated scratch text; compare before the next read.
        if unsafe { strcmp(MSG_ReadString(), NAME) } != 0 { return; }
        let d = unsafe { driver(self.index) };
        let mut local = Addr::new();
        // SAFETY: the request's live driver fills aligned local storage.
        unsafe { begin(REP_SERVER_INFO); }
        unsafe { (*d).get_socket_addr.unwrap()(self.socket, &raw mut local.0); }
        // SAFETY: consume each terminated string immediately. The engine
        // thread owns the output message and server fields.
        unsafe {
            MSG_WriteString(msg(), (*d).addr_to_string.unwrap()(&raw mut local.0));
            MSG_WriteString(msg(), hostname.string);
            MSG_WriteString(msg(), (&raw const sv.name).cast());
            MSG_WriteByte(msg(), net_activeconnections);
            MSG_WriteByte(msg(), svs.maxclients);
            MSG_WriteByte(msg(), VERSION);
        }
        unsafe { self.reply(); }
    }

    /// # Safety
    /// This live request owns the MSG cursor. The server client array covers
    /// maxclients; active entries have a live edict, connection and C strings.
    unsafe fn player_info(&mut self) {
        // SAFETY: snapshot the array bounds for a scan with no engine callbacks.
        let number = unsafe { MSG_ReadByte() };
        let (clients, count) = unsafe { (svs.clients, svs.maxclients) };
        let Some(slot) = protocol::player_slot(number, count, |i| {
            // SAFETY: player_slot visits only indices in 0..count.
            unsafe { (*clients.add(i as usize)).active != 0 }
        }) else { return };
        // SAFETY: only an in-bounds active player can be selected.
        let player = unsafe { clients.add(slot as usize) };
        let (connection, colors, frags) = unsafe {
            ((*player).netconnection, (*player).colors, (*(*player).edict).v.frags as c_int)
        };
        // SAFETY: encode from live player fields without borrowing engine storage.
        unsafe { begin(REP_PLAYER_INFO); }
        unsafe {
            MSG_WriteByte(msg(), number);
            MSG_WriteString(msg(), (&raw const (*player).name).cast());
            MSG_WriteLong(msg(), colors);
            MSG_WriteLong(msg(), frags);
            MSG_WriteLong(msg(), (net_time - (*connection).connecttime) as c_int);
            MSG_WriteString(msg(), (&raw const (*connection).address).cast());
        }
        unsafe { self.reply(); }
    }

    /// # Safety
    /// The request owns the MSG cursor and the engine's cvar list is live.
    unsafe fn rule_info(&mut self) {
        // SAFETY: consume the MSG string immediately in the cvar lookup.
        let var = unsafe { Cvar_FindVarAfter(MSG_ReadString(), CVAR_SERVERINFO) };
        unsafe { begin(REP_RULE_INFO); }
        if !var.is_null() {
            // SAFETY: non-null cvar entries own both strings during serialization.
            unsafe {
                MSG_WriteString(msg(), (*var).name);
                MSG_WriteString(msg(), (*var).string);
            }
        }
        unsafe { self.reply(); }
    }

    /// # Safety
    /// The engine thread owns the request, MSG cursor, active socket pool
    /// and driver table. Pool nodes and LAN entries survive driver callbacks.
    unsafe fn connect(&mut self) -> *mut QSocket {
        let none = ptr::null_mut();
        // SAFETY: consume the terminated MSG string before reading the version.
        if unsafe { strcmp(MSG_ReadString(), NAME) } != 0 { return none; }
        let version = unsafe { MSG_ReadByte() };
        if let Some(reason) = protocol::rejection(version, || {
            let addr = self.from.0.storage.as_ptr();
            // SAFETY: storage is a complete native qsockaddr. Only interpret
            // the IPv4 field for AF_INET, in the ban table's network order.
            if unsafe { sys::address_family(addr) as c_int != sys::NetUDP_AF_INET } {
                return None;
            }
            Some(unsafe { (sys::address_ip(addr), BAN_MASK, BAN_ADDR) })
        }) {
            // SAFETY: rejection text is static and the request is live.
            unsafe { self.reject(reason.as_ptr()); }
            return none;
        }
        // SAFETY: the request's driver and the engine's active list are installed.
        let d = unsafe { driver(self.index) };
        let mut s = unsafe { net_activeSockets };
        while !s.is_null() {
            // SAFETY: non-null links are live pool nodes. Pass only raw
            // addresses to the comparator; reload the clock after it returns.
            if unsafe { (*s).driver == net_driverlevel } {
                let cmp = unsafe { (*d).addr_compare.unwrap()(&raw mut self.from.0, &raw mut (*s).addr) };
                let (now, connected) = unsafe { (net_time, (*s).connecttime) };
                match protocol::previous(cmp, now, connected) {
                    protocol::Previous::Other => (),
                    protocol::Previous::RepeatAccept => {
                        // SAFETY: a lost ACCEPT gets the existing game port.
                        unsafe { self.accept((*s).socket); }
                        return none;
                    }
                    protocol::Previous::Retire => {
                        // SAFETY: retire the active node and never follow it after close.
                        unsafe { NET_Close(s); }
                        return none;
                    }
                }
            }
            // SAFETY: only non-retired pool nodes reach this point.
            s = unsafe { (*s).next };
        }
        // SAFETY: net_main owns the engine-thread socket pool.
        let sock = unsafe { NET_NewQSocket() };
        if sock.is_null() {
            unsafe { self.reject(c"Server is full.\n".as_ptr()); }
            return none;
        }
        // SAFETY: this request owns an initialized driver and now a pool node.
        let socket = unsafe { (*d).open_socket.unwrap()(0) };
        if socket == INVALID {
            unsafe { NET_FreeQSocket(sock); }
            return none;
        }
        // SAFETY: connect the newly opened endpoint to the request's aligned address.
        if unsafe { (*d).connect.unwrap()(socket, &raw mut self.from.0) } == -1 {
            // SAFETY: release both resources exactly once on failure.
            unsafe { (*d).close_socket.unwrap()(socket); }
            unsafe { NET_FreeQSocket(sock); }
            return none;
        }
        // SAFETY: initialize the new node before calling back into the driver.
        unsafe {
            (*sock).socket = socket;
            (*sock).landriver = self.index;
            (*sock).addr = self.from.0;
        }
        // SAFETY: consume the driver's terminated scratch string before replying.
        let address = unsafe { (*d).addr_to_string.unwrap()(&raw mut self.from.0) };
        unsafe { copy(&raw mut (*sock).address, address); }
        unsafe { self.accept(socket); }
        sock
    }

    /// # Safety
    /// Called on the engine thread for a live listening endpoint with the
    /// message, server, cvars and socket pools installed.
    unsafe fn handle(&mut self) -> *mut QSocket {
        // SAFETY: the engine buffer is writable and from is an aligned local.
        unsafe { SZ_Clear(msg()); }
        let len = unsafe { read(self.index, self.socket, &raw mut self.from.0) };
        // SAFETY: dispatch only after consuming this packet's control header.
        if unsafe { valid(len) } {
            match unsafe { MSG_ReadByte() } {
                REQ_SERVER_INFO => unsafe { self.server_info() },
                REQ_PLAYER_INFO => unsafe { self.player_info() },
                REQ_RULE_INFO => unsafe { self.rule_info() },
                REQ_CONNECT => return unsafe { self.connect() },
                _ => (),
            }
        }
        ptr::null_mut()
    }
}

/// # Safety
/// Poll on the engine thread with live LAN drivers, message storage, server
/// state, cvar list and socket pools. Active clients must have live game fields.
#[no_mangle]
pub unsafe extern "C" fn Datagram_CheckNewConnections() -> *mut QSocket {
    // SAFETY: the table range bounds each lookup and initialized drivers can poll.
    for index in unsafe { drivers() } {
        let d = unsafe { driver(index) };
        if unsafe { (*d).initialized } == 0 { continue; }
        let socket = unsafe { (*d).check_new_connections.unwrap()() };
        if socket == INVALID { continue; }
        let mut request = Request { index, socket, from: Addr::new() };
        // SAFETY: the driver returned a live listening socket.
        let sock = unsafe { request.handle() };
        if !sock.is_null() { return sock; }
    }
    ptr::null_mut()
}
