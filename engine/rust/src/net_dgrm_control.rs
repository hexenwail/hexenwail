// SPDX-License-Identifier: GPL-2.0-or-later
// Hexen II datagram control from engine/hexen2/net_dgrm.c.
// Copyright (C) 1996-1997 Id Software, Inc.
// Copyright (C) 1997-1998 Raven Software Corp.
// Copyright (C) 2005-2012 O.Sezer <sezero@users.sourceforge.net>
// Copyright (C) 2026 Hexenwail contributors.
//
// net_main owns the socket lists, message, clock and poll queue. Use the
// driver's actual index rather than a shared cursor: callbacks can reenter.

use super::{h2_dgram, net_message, net_time, CON_Printf, SZ_Clear, CTL, LENGTH_MASK};
use crate::cvar::CvarC;
use crate::net_bsd_h2::NetLandriver;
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
#[cfg(all(any(feature = "net_bsd_h2", feature = "net_win_h2"), not(target_family = "wasm")))]
use crate::net_bsd_h2::{net_landrivers, net_numlandrivers};
#[cfg(not(all(any(feature = "net_bsd_h2", feature = "net_win_h2"), not(target_family = "wasm"))))]
extern "C" {
    static mut net_landrivers: NetLandriver;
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
    fn H2Dgram_ParseIP(text: *const c_char) -> u32;
    fn H2Dgram_FormatIP(ip: u32) -> *const c_char;
    fn H2Dgram_IPv4(addr: *const QSockAddr, ip: *mut u32) -> c_int;
    fn H2Dgram_ServerActive() -> c_int;
    fn H2Dgram_Deathmatch() -> c_int;
    fn H2Dgram_Map() -> *const c_char;
    fn H2Dgram_MaxClients() -> c_int;
    fn H2Dgram_ClientActive(index: c_int) -> c_int;
    fn H2Dgram_Player(index: c_int, colors: *mut c_int, frags: *mut c_int,
                      connection: *mut *mut QSocket) -> *const c_char;
}

// Land drivers may cast qsockaddr to sockaddr_in.
type Addr = super::ReadAddr;
impl Addr {
    fn new() -> Self { Self(QSockAddr::zeroed()) }
}

#[inline]
unsafe fn driver(index: c_int) -> *mut NetLandriver {
    (&raw mut net_landrivers).cast::<NetLandriver>().add(index as usize)
}

unsafe fn eq(a: *const c_char, b: *const c_char) -> bool {
    q_strcasecmp(a, b) == 0
}

// The engine's MSG_ReadString buffer can be longer than the legacy fields.
unsafe fn copy<const N: usize>(dest: *mut [c_char; N], src: *const c_char) {
    let out = dest.cast::<c_char>();
    for i in 0..N - 1 {
        let ch = *src.add(i);
        *out.add(i) = ch;
        if ch == 0 { return; }
    }
    *out.add(N - 1) = 0;
}

fn msg() -> *mut SizeBufC { &raw mut net_message }

unsafe fn begin(command: c_int) {
    SZ_Clear(msg());
    MSG_WriteLong(msg(), 0);
    MSG_WriteByte(msg(), command);
}

unsafe fn finish() {
    let header = CTL | (net_message.cursize as u32 & LENGTH_MASK);
    net_message.data.cast::<u32>().write_unaligned(header.to_be());
}

unsafe fn send(index: c_int, socket: Socket, to: *mut QSockAddr) {
    finish();
    (*driver(index)).write.unwrap()(socket, net_message.data, net_message.cursize, to);
    SZ_Clear(msg());
}

unsafe fn read(index: c_int, socket: Socket, from: *mut QSockAddr) -> c_int {
    (*driver(index)).read.unwrap()(socket, net_message.data, net_message.maxsize, from)
}

// Only the header is big-endian. Advance the normal MSG cursor past it.
unsafe fn valid(len: c_int) -> bool {
    net_message.cursize = len;
    MSG_BeginReading();
    let header = u32::from_be(net_message.data.cast::<u32>().read_unaligned());
    MSG_ReadLong();
    header & !LENGTH_MASK == CTL && header & LENGTH_MASK == len as u32
}

unsafe fn print_stats(s: *const QSocket) {
    CON_Printf(0, c"canSend = %4u   \n".as_ptr(), (*s).can_send as u32);
    CON_Printf(0, c"sendSeq = %4u   ".as_ptr(), (*s).send_sequence);
    CON_Printf(0, c"recvSeq = %4u   \n".as_ptr(), (*s).receive_sequence);
    CON_Printf(0, c"\n".as_ptr());
}

unsafe extern "C" fn net_stats() {
    if Cmd_Argc() == 1 {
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
        return;
    }
    let address = Cmd_Argv(1);
    let all = strcmp(address, c"*".as_ptr()) == 0;
    for mut s in [net_activeSockets, net_freeSockets] {
        while !s.is_null() {
            if all || eq(address, (*s).address.as_ptr()) {
                print_stats(s);
                if !all { return; }
            }
            s = (*s).next;
        }
    }
}

// BAN_TEST is unconditionally enabled in the original. Both fields are
// network-order IPv4 words; the mask also applies to incoming addresses.
static mut BAN_ADDR: u32 = 0;
static mut BAN_MASK: u32 = u32::MAX;

unsafe extern "C" fn ban() {
    let print: unsafe extern "C" fn(u32, *const c_char, ...) = if cmd_source == 1 {
        if H2Dgram_ServerActive() == 0 {
            #[cfg(not(feature = "h2ded_target"))]
            Cmd_ForwardToServer();
            #[cfg(feature = "h2ded_target")]
            CON_Printf(0, c"Server not active\n".as_ptr());
            return;
        }
        CON_Printf
    } else {
        if H2Dgram_Deathmatch() != 0 { return; }
        SV_ClientPrintf
    };
    match Cmd_Argc() {
        1 if BAN_ADDR == 0 => print(0, c"Banning not active\n".as_ptr()),
        1 => {
            // inet_ntoa returns the same buffer on the next call.
            let mut text = [0; 32];
            copy(&raw mut text, H2Dgram_FormatIP(BAN_ADDR));
            print(0, c"Banning %s [%s]\n".as_ptr(), text.as_ptr(), H2Dgram_FormatIP(BAN_MASK));
        }
        2 => {
            let ip = Cmd_Argv(1);
            BAN_ADDR = if eq(ip, c"off".as_ptr()) { 0 } else { H2Dgram_ParseIP(ip) };
            BAN_MASK = u32::MAX;
        }
        3 => {
            BAN_ADDR = H2Dgram_ParseIP(Cmd_Argv(1));
            BAN_MASK = H2Dgram_ParseIP(Cmd_Argv(2));
        }
        _ => print(0, c"BAN ip_address [mask]\n".as_ptr()),
    }
}

#[cfg(not(feature = "h2ded_target"))]
use crate::net_loop_h2::HostCache;
#[cfg(not(feature = "h2ded_target"))]
use core::ffi::c_void;
#[cfg(not(feature = "h2ded_target"))]
extern "C" {
    fn Cmd_ForwardToServer();
    fn H2Dgram_StrAddr(addr: *const QSockAddr) -> *const c_char;
    fn H2Dgram_ReturnMenu();
}

#[no_mangle]
pub unsafe extern "C" fn Datagram_Init() -> c_int {
    BAN_ADDR = 0;
    BAN_MASK = u32::MAX;
    #[cfg(not(feature = "h2ded_target"))]
    client::init();
    Cmd_AddCommand(c"net_stats".as_ptr(), Some(net_stats));
    if safemode != 0 || COM_CheckParm(c"-nolan".as_ptr()) != 0 { return -1; }
    let mut initialized = false;
    for i in 0..net_numlandrivers {
        let d = driver(i);
        let socket = (*d).init.unwrap()();
        if socket != INVALID {
            (*d).initialized = 1;
            (*d).control_sock = socket;
            initialized = true;
        }
    }
    if !initialized { return -1; }
    Cmd_AddCommand(c"ban".as_ptr(), Some(ban));
    #[cfg(not(feature = "h2ded_target"))]
    client::register_commands();
    0
}

#[no_mangle]
pub unsafe extern "C" fn Datagram_Shutdown() {
    for i in 0..net_numlandrivers {
        let d = driver(i);
        if (*d).initialized != 0 {
            (*d).shutdown.unwrap()();
            (*d).initialized = 0;
        }
    }
}

#[no_mangle]
pub unsafe extern "C" fn Datagram_Close(sock: *mut QSocket) {
    (*driver((*sock).landriver)).close_socket.unwrap()((*sock).socket);
}

#[no_mangle]
pub unsafe extern "C" fn Datagram_Listen(state: c_int) {
    for i in 0..net_numlandrivers {
        let d = driver(i);
        if (*d).initialized != 0 { (*d).listen.unwrap()(state); }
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
    unsafe fn reply(&mut self) {
        send(self.index, self.socket, &raw mut self.from.0);
    }

    unsafe fn reject(&mut self, reason: *const c_char) {
        begin(REP_REJECT);
        MSG_WriteString(msg(), reason);
        self.reply();
    }

    unsafe fn accept(&mut self, socket: Socket) {
        let d = driver(self.index);
        let mut local = Addr::new();
        begin(REP_ACCEPT);
        (*d).get_socket_addr.unwrap()(socket, &raw mut local.0);
        MSG_WriteLong(msg(), (*d).get_socket_port.unwrap()(&raw mut local.0));
        self.reply();
    }

    unsafe fn server_info(&mut self) {
        if strcmp(MSG_ReadString(), NAME) != 0 { return; }
        let d = driver(self.index);
        let mut local = Addr::new();
        begin(REP_SERVER_INFO);
        (*d).get_socket_addr.unwrap()(self.socket, &raw mut local.0);
        MSG_WriteString(msg(), (*d).addr_to_string.unwrap()(&raw mut local.0));
        MSG_WriteString(msg(), hostname.string);
        MSG_WriteString(msg(), H2Dgram_Map());
        MSG_WriteByte(msg(), net_activeconnections);
        MSG_WriteByte(msg(), H2Dgram_MaxClients());
        MSG_WriteByte(msg(), VERSION);
        self.reply();
    }

    unsafe fn player_info(&mut self) {
        let number = MSG_ReadByte();
        let mut active = 0;
        for i in 0..H2Dgram_MaxClients() {
            if H2Dgram_ClientActive(i) == 0 { continue; }
            if active == number {
                let (mut colors, mut frags, mut connection) = (0, 0, ptr::null_mut());
                let name = H2Dgram_Player(i, &mut colors, &mut frags, &mut connection);
                begin(REP_PLAYER_INFO);
                MSG_WriteByte(msg(), number);
                MSG_WriteString(msg(), name);
                MSG_WriteLong(msg(), colors);
                MSG_WriteLong(msg(), frags);
                MSG_WriteLong(msg(), (net_time - (*connection).connecttime) as c_int);
                MSG_WriteString(msg(), (*connection).address.as_ptr());
                self.reply();
                return;
            }
            active += 1;
        }
    }

    unsafe fn rule_info(&mut self) {
        let var = Cvar_FindVarAfter(MSG_ReadString(), CVAR_SERVERINFO);
        begin(REP_RULE_INFO);
        if !var.is_null() {
            MSG_WriteString(msg(), (*var).name);
            MSG_WriteString(msg(), (*var).string);
        }
        self.reply();
    }

    unsafe fn connect(&mut self) -> *mut QSocket {
        let none = ptr::null_mut();
        if strcmp(MSG_ReadString(), NAME) != 0 { return none; }
        if MSG_ReadByte() != VERSION {
            self.reject(c"Incompatible version.\n".as_ptr());
            return none;
        }
        let mut ip = 0;
        if H2Dgram_IPv4(&self.from.0, &mut ip) != 0 && ip & BAN_MASK == BAN_ADDR {
            self.reject(c"You have been banned.\n".as_ptr());
            return none;
        }
        let d = driver(self.index);
        let mut s = net_activeSockets;
        while !s.is_null() {
            if (*s).driver == net_driverlevel {
                let cmp = (*d).addr_compare.unwrap()(&raw mut self.from.0, &raw mut (*s).addr);
                if cmp >= 0 {
                    // A lost accept gets the same port back. A reconnect
                    // retires the old socket and waits for the next retry.
                    if cmp == 0 && net_time - (*s).connecttime < 2.0 {
                        self.accept((*s).socket);
                    } else {
                        NET_Close(s);
                    }
                    return none;
                }
            }
            s = (*s).next;
        }
        let sock = NET_NewQSocket();
        if sock.is_null() {
            self.reject(c"Server is full.\n".as_ptr());
            return none;
        }
        let socket = (*d).open_socket.unwrap()(0);
        if socket == INVALID {
            NET_FreeQSocket(sock);
            return none;
        }
        if (*d).connect.unwrap()(socket, &raw mut self.from.0) == -1 {
            (*d).close_socket.unwrap()(socket);
            NET_FreeQSocket(sock);
            return none;
        }
        (*sock).socket = socket;
        (*sock).landriver = self.index;
        (*sock).addr = self.from.0;
        copy(&raw mut (*sock).address, (*d).addr_to_string.unwrap()(&raw mut self.from.0));
        self.accept(socket);
        sock
    }

    unsafe fn handle(&mut self) -> *mut QSocket {
        SZ_Clear(msg());
        let len = read(self.index, self.socket, &raw mut self.from.0);
        if len >= 4 && valid(len) {
            match MSG_ReadByte() {
                REQ_SERVER_INFO => self.server_info(),
                REQ_PLAYER_INFO => self.player_info(),
                REQ_RULE_INFO => self.rule_info(),
                REQ_CONNECT => return self.connect(),
                _ => (),
            }
        }
        ptr::null_mut()
    }
}

#[no_mangle]
pub unsafe extern "C" fn Datagram_CheckNewConnections() -> *mut QSocket {
    for index in 0..net_numlandrivers {
        let d = driver(index);
        if (*d).initialized == 0 { continue; }
        let socket = (*d).check_new_connections.unwrap()();
        if socket == INVALID { continue; }
        let mut request = Request { index, socket, from: Addr::new() };
        let sock = request.handle();
        if !sock.is_null() { return sock; }
    }
    ptr::null_mut()
}
