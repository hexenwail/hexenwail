// SPDX-License-Identifier: GPL-2.0-or-later
// Socket primitives from engine/hexen2/net_udp.c and engine/hexenworld/shared/net_udp.c.
// Copyright (C) 1996-1997  Id Software, Inc.
// Copyright (C) 1997-1998  Raven Software Corp.
// Copyright (C) 2005-2012  O.Sezer <sezero@users.sourceforge.net>
// Copyright (C) 2026 Hexenwail contributors.

//! The drivers own their sockets, diagnostics and failure policies. Here the
//! same operations use libc or Winsock, with constants from net_sys.h via
//! net_udp_socket_target.c. Windows Hexen II uses net_wins.c, not this module.

use core::ffi::{c_char, c_int, c_ulong};
use core::mem::size_of;

#[cfg(not(windows))]
mod abi {
    use super::*;
    pub type Socket = c_int;
    pub type SockLen = u32;
    pub type BufferLen = usize;
    pub type IoResult = isize;
    pub type HostField = c_int;
    pub const INVALID_SOCKET: Socket = -1;
}

#[cfg(windows)]
mod abi {
    use super::*;
    pub type Socket = usize; // SOCKET is UINT_PTR
    pub type SockLen = c_int;
    pub type BufferLen = c_int;
    pub type IoResult = c_int;
    pub type HostField = i16;
    pub const INVALID_SOCKET: Socket = !0;
}

use abi::{BufferLen, HostField, IoResult, SockLen};
pub use abi::{Socket, INVALID_SOCKET};
pub const SOCKET_ERROR: c_int = -1;

// The C shim checks the offsets and size. The first two bytes are either
// sin_family, or sin_len followed by a one-byte sin_family. H2 also passes
// byte-aligned qsockaddr storage; never form a SockAddrIn reference to it.
#[repr(C)]
pub struct SockAddrIn {
    prefix: [u8; 2],
    pub sin_port: u16,
    pub sin_addr: u32,
    sin_zero: [u8; 8],
}

const ADDR_LEN: SockLen = size_of::<SockAddrIn>() as SockLen;

#[repr(C)]
pub struct HostEnt {
    pub name: *mut c_char,
    aliases: *mut *mut c_char,
    pub addr_type: HostField,
    length: HostField,
    pub addresses: *mut *mut u8,
}

extern "C" {
    static NetUDP_PF_INET: c_int;
    pub static NetUDP_AF_INET: c_int;
    static NetUDP_SOCK_DGRAM: c_int;
    static NetUDP_IPPROTO_UDP: c_int;
    static NetUDP_FIONBIO: c_ulong;
    pub static NetUDP_FamilyOffset: c_int;
    #[link_name = "NetUDP_EWOULDBLOCK"]
    pub static EWOULDBLOCK_ERR: c_int;
    #[link_name = "NetUDP_ECONNREFUSED"]
    pub static ECONNREFUSED_ERR: c_int;
    #[cfg(windows)]
    #[link_name = "NetUDP_EMSGSIZE"]
    pub static EMSGSIZE_ERR: c_int;
    #[cfg(windows)]
    #[link_name = "NetUDP_ECONNRESET"]
    pub static ECONNRESET_ERR: c_int;
    #[link_name = "NetUDP_LastError"]
    pub fn last_error() -> c_int;
    #[link_name = "NetUDP_ErrorString"]
    pub fn error_string(err: c_int) -> *const c_char;

    // Variadic even on arm64 macOS: the third argument goes on the stack.
    #[cfg(not(windows))]
    pub fn ioctl(fd: Socket, req: c_ulong, ...) -> c_int;
}

// "system" is C on Unix and the Winsock calling convention on Windows.
extern "system" {
    fn socket(domain: c_int, ty: c_int, protocol: c_int) -> Socket;
    #[cfg(windows)]
    fn ioctlsocket(fd: Socket, cmd: c_int, arg: *mut c_ulong) -> c_int;
    fn bind(fd: Socket, addr: *const SockAddrIn, len: SockLen) -> c_int;
    fn recvfrom(fd: Socket, buf: *mut u8, len: BufferLen, flags: c_int,
                from: *mut SockAddrIn, addrlen: *mut SockLen) -> IoResult;
    fn sendto(fd: Socket, buf: *const u8, len: BufferLen, flags: c_int,
              to: *const SockAddrIn, addrlen: SockLen) -> IoResult;
    fn getsockname(fd: Socket, out: *mut SockAddrIn, len: *mut SockLen) -> c_int;
    #[cfg_attr(windows, link_name = "closesocket")]
    #[cfg_attr(not(windows), link_name = "close")]
    pub fn close_socket(fd: Socket) -> c_int;
    fn gethostname(name: *mut c_char, len: BufferLen) -> c_int;
    pub fn gethostbyname(name: *const c_char) -> *mut HostEnt;
    pub fn inet_addr(name: *const c_char) -> u32;
    pub fn inet_ntoa(addr: u32) -> *const c_char;
}

// H2 writes only the family, leaving sin_len zero on a fresh address and
// preserving it when filling caller-owned storage.
pub unsafe fn set_family(prefix: *mut u8) {
    if NetUDP_FamilyOffset == 1 {
        *prefix.add(1) = NetUDP_AF_INET as u8;
    } else {
        prefix.cast::<u16>().write_unaligned(NetUDP_AF_INET as u16);
    }
}

#[cfg(feature = "net_udp_hw")]
pub unsafe fn set_inet_family(addr: &mut SockAddrIn) {
    if NetUDP_FamilyOffset == 1 {
        addr.prefix[0] = ADDR_LEN as u8;
    }
    set_family(addr.prefix.as_mut_ptr());
}

pub unsafe fn open_socket() -> Socket {
    socket(NetUDP_PF_INET, NetUDP_SOCK_DGRAM, NetUDP_IPPROTO_UDP)
}

pub unsafe fn set_nonblocking(fd: Socket) -> bool {
    #[cfg(windows)]
    let result = ioctlsocket(fd, NetUDP_FIONBIO as c_int, &mut 1);
    #[cfg(not(windows))]
    let result = ioctl(fd, NetUDP_FIONBIO, &mut 1i32);
    result != SOCKET_ERROR
}

pub unsafe fn bind_socket(fd: Socket, addr: *const SockAddrIn) -> bool {
    bind(fd, addr, ADDR_LEN) == 0
}

pub unsafe fn recv_from(fd: Socket, buf: *mut u8, len: c_int, from: *mut SockAddrIn) -> c_int {
    let mut fromlen = ADDR_LEN;
    recvfrom(fd, buf, len as BufferLen, 0, from, &mut fromlen) as c_int
}

pub unsafe fn send_to(fd: Socket, buf: *const u8, len: c_int, to: *const SockAddrIn) -> c_int {
    sendto(fd, buf, len as BufferLen, 0, to, ADDR_LEN) as c_int
}

pub unsafe fn get_sock_name(fd: Socket, out: *mut SockAddrIn) -> bool {
    let mut len = ADDR_LEN;
    getsockname(fd, out, &mut len) == 0
}

pub unsafe fn host_name(buf: &mut [c_char]) -> bool {
    gethostname(buf.as_mut_ptr(), buf.len() as BufferLen) == 0
}
