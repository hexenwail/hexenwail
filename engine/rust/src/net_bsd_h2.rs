// SPDX-License-Identifier: GPL-2.0-or-later
// Rust replacement for engine/hexen2/net_bsd.c and engine/hexen2/net_win.c.
// Copyright (C) 1996-1997  Id Software, Inc.
// Copyright (C) 2026 Hexenwail contributors.
// The order and function-pointer fields are the network driver's C ABI.

#![deny(unsafe_op_in_unsafe_fn)]

use core::ffi::{c_char, c_int};
use crate::sizebuf::SizeBufC;
use crate::net_loop_h2::{QSockAddr, QSocket};

use crate::net_loop_h2::Socket;
#[repr(C)]
pub struct NetDriver {
    pub name: *const c_char,
    pub initialized: c_int,
    pub init: Option<unsafe extern "C" fn() -> c_int>,
    pub listen: Option<unsafe extern "C" fn(c_int)>,
    #[cfg(not(feature = "h2ded_target"))]
    pub search_for_hosts: Option<unsafe extern "C" fn(c_int)>,
    #[cfg(not(feature = "h2ded_target"))]
    pub connect: Option<unsafe extern "C" fn(*const c_char) -> *mut QSocket>,
    pub check_new_connections: Option<unsafe extern "C" fn() -> *mut QSocket>,
    pub get_message: Option<unsafe extern "C" fn(*mut QSocket) -> c_int>,
    pub send_message: Option<unsafe extern "C" fn(*mut QSocket, *mut SizeBufC) -> c_int>,
    pub send_unreliable_message: Option<unsafe extern "C" fn(*mut QSocket, *mut SizeBufC) -> c_int>,
    pub can_send_message: Option<unsafe extern "C" fn(*mut QSocket) -> c_int>,
    pub can_send_unreliable_message: Option<unsafe extern "C" fn(*mut QSocket) -> c_int>,
    pub close: Option<unsafe extern "C" fn(*mut QSocket)>,
    pub shutdown: Option<unsafe extern "C" fn()>,
}
#[repr(C)]
pub struct NetLandriver {
    pub name: *const c_char,
    pub initialized: c_int,
    pub control_sock: Socket,
    pub init: Option<unsafe extern "C" fn() -> Socket>,
    pub shutdown: Option<unsafe extern "C" fn()>,
    pub listen: Option<unsafe extern "C" fn(c_int)>,
    pub open_socket: Option<unsafe extern "C" fn(c_int) -> Socket>,
    pub close_socket: Option<unsafe extern "C" fn(Socket) -> c_int>,
    pub connect: Option<unsafe extern "C" fn(Socket, *mut QSockAddr) -> c_int>,
    pub check_new_connections: Option<unsafe extern "C" fn() -> Socket>,
    pub read: Option<unsafe extern "C" fn(Socket, *mut u8, c_int, *mut QSockAddr) -> c_int>,
    pub write: Option<unsafe extern "C" fn(Socket, *mut u8, c_int, *mut QSockAddr) -> c_int>,
    pub broadcast: Option<unsafe extern "C" fn(Socket, *mut u8, c_int) -> c_int>,
    pub addr_to_string: Option<unsafe extern "C" fn(*mut QSockAddr) -> *const c_char>,
    pub string_to_addr: Option<unsafe extern "C" fn(*const c_char, *mut QSockAddr) -> c_int>,
    pub get_socket_addr: Option<unsafe extern "C" fn(Socket, *mut QSockAddr) -> c_int>,
    pub get_name_from_addr: Option<unsafe extern "C" fn(*mut QSockAddr, *mut c_char) -> c_int>,
    pub get_addr_from_name: Option<unsafe extern "C" fn(*const c_char, *mut QSockAddr) -> c_int>,
    pub addr_compare: Option<unsafe extern "C" fn(*mut QSockAddr, *mut QSockAddr) -> c_int>,
    pub get_socket_port: Option<unsafe extern "C" fn(*mut QSockAddr) -> c_int>,
    pub set_socket_port: Option<unsafe extern "C" fn(*mut QSockAddr, c_int) -> c_int>,
}
#[no_mangle]
pub extern "C" fn H2NetDriver_sizeof() -> usize { core::mem::size_of::<NetDriver>() }
#[no_mangle]
pub extern "C" fn H2NetDriver_init_offset() -> usize { core::mem::offset_of!(NetDriver, init) }
#[no_mangle]
pub extern "C" fn H2NetDriver_shutdown_offset() -> usize { core::mem::offset_of!(NetDriver, shutdown) }
#[no_mangle]
pub extern "C" fn H2NetLandriver_sizeof() -> usize { core::mem::size_of::<NetLandriver>() }
#[no_mangle]
pub extern "C" fn H2NetLandriver_read_offset() -> usize { core::mem::offset_of!(NetLandriver, read) }

// Without a native transport the C host supplies the tables. Declare only
// their first entries: isolated hosts use different extents, and data-only
// hosts need not provide a count for indexed LAN access.
#[cfg(not(any(feature = "net_bsd_h2", feature = "net_win_h2")))]
extern "C" {
    #[cfg(feature = "net_dispatch_h2")]
    static mut net_drivers: NetDriver;
    #[cfg(feature = "net_dispatch_h2")]
    pub(crate) static net_numdrivers: c_int;
    static mut net_landrivers: NetLandriver;
    #[cfg(feature = "net_dgrm_control")]
    static net_numlandrivers: c_int;
}

// Form addresses without borrowing the table. Only dereference live indices
// on the engine thread; callbacks can change the selected driver.
#[cfg(feature = "net_dispatch_h2")]
pub(crate) fn driver(index: c_int) -> *mut NetDriver {
    (&raw mut net_drivers).cast::<NetDriver>().wrapping_add(index as usize)
}

#[cfg(feature = "net_dgrm_h2")]
pub(crate) fn lan_driver(index: c_int) -> *mut NetLandriver {
    (&raw mut net_landrivers).cast::<NetLandriver>().wrapping_add(index as usize)
}

#[cfg(feature = "net_dgrm_control")]
pub(crate) fn lan_drivers() -> impl Iterator<Item = (c_int, *mut NetLandriver)> {
    #[cfg(any(feature = "net_bsd_h2", feature = "net_win_h2"))]
    let count = net_numlandrivers;
    #[cfg(not(any(feature = "net_bsd_h2", feature = "net_win_h2")))]
    // SAFETY: the C host supplies an immutable count alongside its LAN table.
    let count = unsafe { net_numlandrivers };
    (0..count).map(|index| (index, lan_driver(index)))
}

#[cfg(any(feature = "net_bsd_h2", feature = "net_win_h2"))]
pub use imp::*;
#[cfg(any(feature = "net_bsd_h2", feature = "net_win_h2"))]
mod imp {
use super::*;
use crate::net_udp_h2 as udp;

#[cfg(feature = "net_dgrm_control")]
use crate::net_dgrm_h2::control::{
    Datagram_CheckNewConnections, Datagram_Close, Datagram_Init, Datagram_Listen,
    Datagram_Shutdown,
};
#[cfg(not(feature = "net_dgrm_control"))]
extern "C" {
    fn Datagram_CheckNewConnections() -> *mut QSocket;
    fn Datagram_Close(sock: *mut QSocket);
    fn Datagram_Init() -> c_int;
    fn Datagram_Listen(state: c_int);
    fn Datagram_Shutdown();
}
#[cfg(not(feature = "h2ded_target"))]
#[cfg(feature = "net_dgrm_control")]
use crate::net_dgrm_h2::control::client::{Datagram_Connect, Datagram_SearchForHosts};
#[cfg(not(feature = "h2ded_target"))]
#[cfg(not(feature = "net_dgrm_control"))]
extern "C" {
    fn Datagram_Connect(host: *const c_char) -> *mut QSocket;
    fn Datagram_SearchForHosts(xmit: c_int);
}
#[cfg(feature = "net_dgrm_h2")]
use crate::net_dgrm_h2::{
    Datagram_CanSendMessage, Datagram_CanSendUnreliableMessage, Datagram_GetMessage,
    Datagram_SendMessage, Datagram_SendUnreliableMessage,
};
#[cfg(not(feature = "net_dgrm_h2"))]
extern "C" {
    fn Datagram_CanSendMessage(sock: *mut QSocket) -> c_int;
    fn Datagram_CanSendUnreliableMessage(sock: *mut QSocket) -> c_int;
    fn Datagram_GetMessage(sock: *mut QSocket) -> c_int;
    fn Datagram_SendMessage(sock: *mut QSocket, data: *mut SizeBufC) -> c_int;
    fn Datagram_SendUnreliableMessage(sock: *mut QSocket, data: *mut SizeBufC) -> c_int;
}

macro_rules! driver {
    ($prefix:ident) => { driver!($prefix, $prefix) };
    (Loop, $unused:ident) => { NetDriver {
        name: b"Loopback\0".as_ptr().cast(), initialized: 0,
        init: Some(crate::net_loop_h2::Loop_Init), listen: Some(crate::net_loop_h2::Loop_Listen),
        search_for_hosts: Some(crate::net_loop_h2::Loop_SearchForHosts),
        connect: Some(crate::net_loop_h2::Loop_Connect),
        check_new_connections: Some(crate::net_loop_h2::Loop_CheckNewConnections),
        get_message: Some(crate::net_loop_h2::Loop_GetMessage),
        send_message: Some(crate::net_loop_h2::Loop_SendMessage),
        send_unreliable_message: Some(crate::net_loop_h2::Loop_SendUnreliableMessage),
        can_send_message: Some(crate::net_loop_h2::Loop_CanSendMessage),
        can_send_unreliable_message: Some(crate::net_loop_h2::Loop_CanSendUnreliableMessage),
        close: Some(crate::net_loop_h2::Loop_Close), shutdown: Some(crate::net_loop_h2::Loop_Shutdown),
    }};
    (Datagram, $unused:ident) => { NetDriver {
        name: b"Datagram\0".as_ptr().cast(), initialized: 0,
        init: Some(Datagram_Init), listen: Some(Datagram_Listen),
        #[cfg(not(feature = "h2ded_target"))]
        search_for_hosts: Some(Datagram_SearchForHosts),
        #[cfg(not(feature = "h2ded_target"))]
        connect: Some(Datagram_Connect),
        check_new_connections: Some(Datagram_CheckNewConnections),
        get_message: Some(Datagram_GetMessage), send_message: Some(Datagram_SendMessage),
        send_unreliable_message: Some(Datagram_SendUnreliableMessage),
        can_send_message: Some(Datagram_CanSendMessage),
        can_send_unreliable_message: Some(Datagram_CanSendUnreliableMessage),
        close: Some(Datagram_Close), shutdown: Some(Datagram_Shutdown),
    }};
}

// C owns the initialized/control_sock fields on the network thread. Building
// the tables only takes function addresses; the dispatcher owns call safety.
#[cfg(not(feature = "h2ded_target"))]
#[no_mangle]
pub static mut net_drivers: [NetDriver; 2] = [driver!(Loop), driver!(Datagram)];
#[cfg(feature = "h2ded_target")]
#[no_mangle]
pub static mut net_drivers: [NetDriver; 1] = [driver!(Datagram)];
#[cfg(not(feature = "h2ded_target"))]
#[no_mangle]
pub static net_numdrivers: c_int = 2;
#[cfg(feature = "h2ded_target")]
#[no_mangle]
pub static net_numdrivers: c_int = 1;

#[forbid(unsafe_code)]
const fn landriver() -> NetLandriver { NetLandriver {
    name: if cfg!(feature = "net_win_h2") { c"TCPIP".as_ptr() } else { c"UDP".as_ptr() },
    initialized: 0, control_sock: 0,
    init: Some(udp::init), shutdown: Some(udp::shutdown),
    listen: Some(udp::listen), open_socket: Some(udp::open_socket),
    close_socket: Some(udp::close_socket), connect: Some(udp::connect),
    check_new_connections: Some(udp::check_new_connections),
    read: Some(udp::read), write: Some(udp::write), broadcast: Some(udp::broadcast),
    addr_to_string: Some(udp::addr_to_string), string_to_addr: Some(udp::string_to_addr),
    get_socket_addr: Some(udp::get_socket_addr), get_name_from_addr: Some(udp::get_name_from_addr),
    get_addr_from_name: Some(udp::get_addr_from_name), addr_compare: Some(udp::addr_compare),
    get_socket_port: Some(udp::get_socket_port), set_socket_port: Some(udp::set_socket_port),
} }
#[no_mangle]
pub static mut net_landrivers: [NetLandriver; 1] = [landriver()];
#[no_mangle]
pub static net_numlandrivers: c_int = 1;

}
