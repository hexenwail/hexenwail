// SPDX-License-Identifier: GPL-2.0-or-later
// Socket primitives from engine/hexen2/net_udp.c and engine/hexenworld/shared/net_udp.c.
// Copyright (C) 1996-1997  Id Software, Inc.
// Copyright (C) 1997-1998  Raven Software Corp.
// Copyright (C) 2005-2012  O.Sezer <sezero@users.sourceforge.net>
// Copyright (C) 2026 Hexenwail contributors.

//! The drivers own their sockets, diagnostics and failure policies. Here the
//! same operations use libc or Winsock, with constants from net_sys.h via
//! net_udp_socket_target.c. The Windows differential fixture selects the
//! Winsock ABI on its host via the same net_win_h2 feature as the engine.

#![deny(unsafe_op_in_unsafe_fn)]

use core::ffi::{c_char, c_int, c_ulong};
use core::mem::size_of;

#[cfg(any(feature = "net_win_h2", feature = "net_udp_h2", feature = "net_udp_hw"))]
pub(crate) mod options {
    use super::{c_char, c_int};
    use crate::libc_ffi::{host_parms, COM_CheckParm};

    /// # Safety
    /// The host keeps its startup arguments live until the driver consumes them.
    pub(crate) unsafe fn value(i: c_int) -> *const c_char {
        // SAFETY: the host publishes a null or initialized startup prefix.
        let parms = unsafe { host_parms };
        if i <= 0 || parms.is_null() || i >= unsafe { (*parms).argc } - 1 {
            return core::ptr::null();
        }
        // SAFETY: the option has a following entry inside argc.
        unsafe { *(*parms).argv.add((i + 1) as usize) }
    }

    /// # Safety
    /// Call during network startup with stable host arguments.
    pub(crate) unsafe fn bind_ip() -> *const c_char {
        // SAFETY: both switches are terminated. Even a trailing -ip takes
        // precedence over -bindip, so select the switch before its value.
        unsafe {
            let i = COM_CheckParm(c"-ip".as_ptr());
            value(if i == 0 { COM_CheckParm(c"-bindip".as_ptr()) } else { i })
        }
    }
}

#[cfg(not(any(windows, feature = "net_win_h2")))]
#[forbid(unsafe_code)]
mod abi {
    use super::*;
    pub type Socket = c_int;
    pub type SockLen = u32;
    pub type BufferLen = usize;
    pub type IoResult = isize;
    pub type HostField = c_int;
    pub const INVALID_SOCKET: Socket = -1;
}

#[cfg(any(windows, feature = "net_win_h2"))]
#[forbid(unsafe_code)]
mod abi {
    use super::*;
    pub type Socket = usize; // SOCKET is UINT_PTR
    pub type SockLen = c_int;
    pub type BufferLen = c_int;
    pub type IoResult = c_int;
    pub type HostField = i16;
    pub const INVALID_SOCKET: Socket = !0;
}

use abi::{BufferLen, HostField, IoResult};
pub use abi::{Socket, SockLen, INVALID_SOCKET};
pub const SOCKET_ERROR: c_int = -1;

// The C shim checks the offsets and size. The first two bytes are either
// sin_family, or sin_len followed by a one-byte sin_family. H2 also passes
// byte-aligned qsockaddr storage; never form a SockAddrIn reference to it.
#[repr(C)]
#[derive(Default)]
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
    static EWOULDBLOCK_ERR: c_int;
    #[link_name = "NetUDP_ECONNREFUSED"]
    static ECONNREFUSED_ERR: c_int;
    #[cfg(windows)]
    #[link_name = "NetUDP_EMSGSIZE"]
    pub static EMSGSIZE_ERR: c_int;
    #[cfg(windows)]
    #[link_name = "NetUDP_ECONNRESET"]
    pub static ECONNRESET_ERR: c_int;
    #[cfg(any(windows, feature = "net_win_h2"))]
    #[link_name = "NetUDP_Startup"]
    pub fn winsock_startup() -> c_int;
    #[link_name = "NetUDP_LastError"]
    pub fn last_error() -> c_int;
    #[link_name = "NetUDP_ErrorString"]
    pub fn error_string(err: c_int) -> *const c_char;

    // Variadic even on arm64 macOS: the third argument goes on the stack.
    #[cfg(not(any(windows, feature = "net_win_h2")))]
    pub fn ioctl(fd: Socket, req: c_ulong, ...) -> c_int;
    // std also imports close on Unix. Match its literal ABI, not just the
    // calling convention that "system" resolves to on this platform.
    #[cfg(not(any(windows, feature = "net_win_h2")))]
    #[link_name = "close"]
    pub fn close_socket(fd: Socket) -> c_int;
}

// "system" is C on Unix and the Winsock calling convention on Windows.
extern "system" {
    #[cfg(any(windows, feature = "net_win_h2"))]
    #[link_name = "WSACleanup"]
    pub fn winsock_cleanup() -> c_int;
    fn socket(domain: c_int, ty: c_int, protocol: c_int) -> Socket;
    #[cfg(any(windows, feature = "net_win_h2"))]
    fn ioctlsocket(fd: Socket, cmd: c_int, arg: *mut u32) -> c_int;
    fn bind(fd: Socket, addr: *const SockAddrIn, len: SockLen) -> c_int;
    fn recvfrom(fd: Socket, buf: *mut u8, len: BufferLen, flags: c_int,
                from: *mut SockAddrIn, addrlen: *mut SockLen) -> IoResult;
    fn sendto(fd: Socket, buf: *const u8, len: BufferLen, flags: c_int,
              to: *const SockAddrIn, addrlen: SockLen) -> IoResult;
    fn getsockname(fd: Socket, out: *mut SockAddrIn, len: *mut SockLen) -> c_int;
    #[cfg(any(windows, feature = "net_win_h2"))]
    #[link_name = "closesocket"]
    pub fn close_socket(fd: Socket) -> c_int;
    fn gethostname(name: *mut c_char, len: BufferLen) -> c_int;
    pub fn gethostbyname(name: *const c_char) -> *mut HostEnt;
    pub fn inet_addr(name: *const c_char) -> u32;
    pub fn inet_ntoa(addr: u32) -> *const c_char;
}

pub struct PacketError {
    pub code: c_int,
}

/// Call immediately after recvfrom or sendto. Successful calls (including
/// empty datagrams) leave the thread's previous socket error irrelevant.
pub fn packet_error(result: c_int) -> Option<PacketError> {
    if result != SOCKET_ERROR {
        return None;
    }
    // SAFETY: snapshot this thread's socket error once, before any reporting.
    Some(PacketError { code: unsafe { last_error() } })
}

impl PacketError {
    pub fn would_block(&self) -> bool {
        // SAFETY: the native shim provides the immutable target error code.
        self.code == unsafe { EWOULDBLOCK_ERR }
    }

    pub fn refused(&self) -> bool {
        // SAFETY: the native shim provides the immutable target error code.
        self.code == unsafe { ECONNREFUSED_ERR }
    }
}

// qsockaddr storage may be byte-aligned even on a strict-alignment host.
/// # Safety
/// `p` must point to a live sockaddr prefix with its family initialized.
pub unsafe fn address_family(p: *const u8) -> i16 {
    // SAFETY: the shim checks both the offset and the family width.
    if unsafe { NetUDP_FamilyOffset } == 1 {
        // SAFETY: the one-byte family follows sin_len.
        unsafe { *p.add(1) as i16 }
    } else {
        // SAFETY: both bytes are the family; no alignment is required.
        unsafe { p.cast::<i16>().read_unaligned() }
    }
}

/// # Safety
/// `p` must point to IPv4 sockaddr storage with four initialized IP bytes.
pub unsafe fn address_ip(p: *const u8) -> u32 {
    let ip = p.wrapping_add(core::mem::offset_of!(SockAddrIn, sin_addr));
    // SAFETY: the shim checks the offset; qsockaddr need not be aligned.
    unsafe { ip.cast::<u32>().read_unaligned() }
}

// H2 writes only the family, leaving sin_len zero on a fresh address and
// preserving it when filling caller-owned storage.
/// # Safety
/// `prefix` must point to two writable bytes of sockaddr storage.
pub unsafe fn set_family(prefix: *mut u8) {
    // SAFETY: the native shim provides immutable family layout constants.
    let (offset, family) = unsafe { (NetUDP_FamilyOffset, NetUDP_AF_INET) };
    if offset == 1 {
        // SAFETY: write byte one only, preserving the caller's sin_len.
        unsafe { *prefix.add(1) = family as u8 };
    } else {
        // SAFETY: the two-byte family fills the prefix at any alignment.
        unsafe { prefix.cast::<u16>().write_unaligned(family as u16) };
    }
}

#[cfg(feature = "net_udp_hw")]
/// # Safety
/// The linked target shim must describe the socket ABI used for `addr`.
pub unsafe fn set_inet_family(addr: &mut SockAddrIn) {
    // SAFETY: the shim checks whether the first byte holds sin_len.
    if unsafe { NetUDP_FamilyOffset } == 1 {
        addr.prefix[0] = ADDR_LEN as u8;
    }
    // SAFETY: prefix is exactly two exclusively borrowed bytes.
    unsafe { set_family(addr.prefix.as_mut_ptr()) };
}

/// # Safety
/// The host must have started its socket subsystem and own the returned socket.
pub unsafe fn open_socket() -> Socket {
    // SAFETY: the target headers supply a matching IPv4 datagram tuple.
    let (domain, ty, protocol) = unsafe { (NetUDP_PF_INET, NetUDP_SOCK_DGRAM, NetUDP_IPPROTO_UDP) };
    // SAFETY: the initialized platform accepts these scalar arguments.
    unsafe { socket(domain, ty, protocol) }
}

/// # Safety
/// The caller controls `fd` and may change its blocking mode.
pub unsafe fn set_nonblocking(fd: Socket) -> bool {
    #[cfg(any(windows, feature = "net_win_h2"))]
    // SAFETY: Winsock FIONBIO reads a live u_long (32 bits).
    let result = unsafe { ioctlsocket(fd, NetUDP_FIONBIO as c_int, &mut 1) };
    #[cfg(not(any(windows, feature = "net_win_h2")))]
    // SAFETY: the target's variadic FIONBIO expects a pointer to an int.
    let result = unsafe { ioctl(fd, NetUDP_FIONBIO, &mut 1i32) };
    result != SOCKET_ERROR
}

/// # Safety
/// The caller controls `fd`; `addr` supplies ADDR_LEN readable IPv4 bytes.
pub unsafe fn bind_socket(fd: Socket, addr: *const SockAddrIn) -> bool {
    // SAFETY: bind copies the address synchronously at the shim-checked size.
    let result = unsafe { bind(fd, addr, ADDR_LEN) };
    result == 0
}

/// # Safety
/// `fd` is the caller's socket. `buf` and `from` are disjoint writable
/// regions of `len` (nonnegative) and ADDR_LEN bytes respectively.
pub unsafe fn recv_from(fd: Socket, buf: *mut u8, len: c_int, from: *mut SockAddrIn) -> c_int {
    let mut fromlen = ADDR_LEN;
    // SAFETY: fromlen bounds the address write; recvfrom retains no buffers.
    unsafe { recvfrom(fd, buf, len as BufferLen, 0, from, &mut fromlen) as c_int }
}

#[cfg(feature = "net_win_h2")]
/// # Safety
/// `fd` is the caller's socket and `buf` provides `len` writable bytes.
pub unsafe fn peek(fd: Socket, buf: *mut u8, len: c_int, flags: c_int) -> c_int {
    let no_source = core::ptr::null_mut();
    // SAFETY: Winsock accepts a null source/length pair; output is bounded by len.
    unsafe { recvfrom(fd, buf, len, flags, no_source, core::ptr::null_mut()) }
}

/// # Safety
/// `fd` is the caller's socket. `buf` supplies `len` (nonnegative) readable
/// bytes and `to` supplies ADDR_LEN readable IPv4 address bytes.
pub unsafe fn send_to(fd: Socket, buf: *const u8, len: c_int, to: *const SockAddrIn) -> c_int {
    // SAFETY: sendto borrows both caller buffers only for this call.
    let result = unsafe { sendto(fd, buf, len as BufferLen, 0, to, ADDR_LEN) };
    result as c_int
}

/// # Safety
/// `fd` is the caller's socket and `out` supplies ADDR_LEN writable bytes.
pub unsafe fn get_sock_name(fd: Socket, out: *mut SockAddrIn) -> bool {
    let mut len = ADDR_LEN;
    // SAFETY: the in/out length limits getsockname to the caller's storage.
    unsafe { getsockname(fd, out, &mut len) == 0 }
}

/// # Safety
/// Socket startup must be complete; `buf.len()` must fit the native length.
/// Success does not guarantee a trailing NUL on every platform.
pub unsafe fn host_name(buf: &mut [c_char]) -> bool {
    let len = buf.len() as BufferLen;
    // SAFETY: the entire writable slice is live until gethostname returns.
    unsafe { gethostname(buf.as_mut_ptr(), len) == 0 }
}
