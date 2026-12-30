// SPDX-License-Identifier: GPL-2.0-or-later
// Rust replacement for engine/hexen2/net_udp.c and shared net_wins.c paths.
// Copyright (C) 1996-1997  Id Software, Inc.
// Copyright (C) 2026 Hexenwail contributors.
//
// Both H2 drivers share socket state, address conversion and packet handling.
// net_win_h2 owns Winsock startup, blocking hostname lookup and MSG_PEEK.
// The platform-specific C ABI names also appear in diagnostics.

#![deny(unsafe_op_in_unsafe_fn)]

use core::ffi::{c_char, c_int, c_void, CStr};
#[cfg(not(feature = "net_win_h2"))]
use core::ffi::c_ulong;
use core::ptr;
use crate::net_loop_h2::{QSockAddr, QSOCKADDR_SIZE};
use crate::net_udp_socket::{self as sys, inet_addr, inet_ntoa, HostEnt, Socket, SockLen, INVALID_SOCKET};
#[cfg(not(feature = "net_win_h2"))]
use crate::net_udp_socket::ioctl;
#[cfg(feature = "net_win_h2")]
use crate::net_win_h2 as wins;

macro_rules! driver_fn {
    ($name:literal) => {{
        if cfg!(feature = "net_win_h2") {
            concat!("WINS_", $name, "\0").as_ptr().cast::<c_char>()
        } else {
            concat!("UDP_", $name, "\0").as_ptr().cast::<c_char>()
        }
    }};
}

use crate::net_loop_h2::QuakeParmsC;

/* H2-only platform facts. */
extern "C" {
    fn H2UDP_SOL_SOCKET() -> c_int;
    fn H2UDP_SO_BROADCAST() -> c_int;
}

#[cfg(not(feature = "net_win_h2"))]
extern "C" {
    fn H2UDP_FIONREAD() -> c_ulong;
    fn H2UDP_host_error_string() -> *const c_char;
    fn H2UDP_has_ifscan() -> c_int;
    fn H2UDP_SIOCGIFCONF() -> c_ulong;
    fn H2UDP_SIOCGIFADDR() -> c_ulong;
    fn H2UDP_ifreq_sizeof() -> c_int;
    fn H2UDP_ifreq_name_offset() -> c_int;
    fn H2UDP_ifreq_addr_offset() -> c_int;
}

extern "C" {
    fn COM_CheckParm(s: *const c_char) -> c_int;
    static host_parms: *mut QuakeParmsC;
    #[cfg(not(feature = "h2ded_target"))]
    static isDedicated: c_int;
    static net_hostport: c_int;
    static mut tcpipAvailable: c_int;
    static mut my_tcpip_address: [c_char; 64];
    fn CON_Printf(flags: u32, fmt: *const c_char, ...);
    fn Sys_Error(fmt: *const c_char, ...) -> !;
}

extern "system" {
    fn setsockopt(fd: Socket, level: c_int, name: c_int, value: *const c_void, len: SockLen) -> c_int;
    fn gethostbyaddr(addr: *const u8, len: SockLen, kind: c_int) -> *mut HostEnt;
}

extern "C" {
    fn strcpy(dst: *mut c_char, src: *const c_char) -> *mut c_char;
    fn strncpy(dst: *mut c_char, src: *const c_char, n: usize) -> *mut c_char;
    fn strrchr(s: *const c_char, c: c_int) -> *mut c_char;
    fn atoi(s: *const c_char) -> c_int;
    fn sscanf(s: *const c_char, fmt: *const c_char, ...) -> c_int;
}

static mut ACCEPT_SOCKET: Socket = INVALID_SOCKET;
static mut CONTROL_SOCKET: Socket = 0;
static mut BROADCAST_SOCKET: Socket = 0;
static mut BROADCAST_ADDR: QSockAddr = QSockAddr::zeroed();
static mut MY_ADDR: u32 = 0;
static mut LOCAL_ADDR: u32 = !0;
static mut BIND_ADDR: u32 = !0;

// The C shim checks the fixed offsets and supplies the variable family
// layout. A qsockaddr need not have the alignment of a sockaddr_in.
const PORT_OFFSET: usize = core::mem::offset_of!(sys::SockAddrIn, sin_port);
const IP_OFFSET: usize = core::mem::offset_of!(sys::SockAddrIn, sin_addr);
const _: () = assert!(core::mem::size_of::<sys::SockAddrIn>() == QSOCKADDR_SIZE);

/// # Safety
/// `addr` has an initialized network-order port.
#[inline]
unsafe fn port(addr: *const QSockAddr) -> u16 {
    let field = addr.cast::<u8>().wrapping_add(PORT_OFFSET);
    // SAFETY: the shim checks the offset, not the alignment of this storage.
    unsafe { field.cast::<u16>().read_unaligned() }
}
/// # Safety
/// The port field of `addr` is writable.
#[inline]
unsafe fn set_port(addr: *mut QSockAddr, value: u16) {
    let field = addr.cast::<u8>().wrapping_add(PORT_OFFSET);
    // SAFETY: only the two port bytes change, even on a byte-aligned caller.
    unsafe { field.cast::<u16>().write_unaligned(value) };
}
/// # Safety
/// The IP field of `addr` is writable.
#[inline]
unsafe fn set_ip(addr: *mut QSockAddr, value: u32) {
    let field = addr.cast::<u8>().wrapping_add(IP_OFFSET);
    // SAFETY: write only the shim-checked IP bytes, with no alignment assumption.
    unsafe { field.cast::<u32>().write_unaligned(value) };
}

/// # Safety
/// `addr` supplies writable sockaddr storage. Leave sin_len and padding alone.
unsafe fn store_endpoint(addr: *mut QSockAddr, ip: u32, port: u16) {
    // SAFETY: the three fields are disjoint and fit even in unaligned storage.
    unsafe { sys::set_family(addr.cast()) };
    // SAFETY: write only the network-order IP and port from the caller.
    unsafe {
        set_ip(addr, ip);
        set_port(addr, port);
    }
}

#[forbid(unsafe_code)]
mod address {
    use super::c_int;

    pub(super) const LOOPBACK: u32 = 0x7f00_0001u32.to_be();

    pub(super) fn advertised(bound: u32, local: u32, detected: u32) -> Option<u32> {
        if local != u32::MAX {
            Some(local)
        } else if bound == 0 || bound == LOOPBACK {
            Some(detected)
        } else {
            None
        }
    }

    // sscanf leaves missing fields at zero. Preserve the C shifts rather
    // than truncating each out-of-range component to an octet.
    pub(super) fn dotted(a: c_int, b: c_int, c: c_int, d: c_int) -> u32 {
        (((a as u32) << 24) | ((b as u32) << 16) | ((c as u32) << 8) | d as u32).to_be()
    }

    // A partial address replaces the low octets of the local address.
    // Return the offset of the port text for the platform's atoi.
    pub(super) fn partial(input: &[u8], base: u32) -> Option<(u32, Option<usize>)> {
        let mut pos = usize::from(input.first() == Some(&b'.'));
        let mut entry_ip = 0u32;
        let mut mask = !0u32;
        loop {
            let start = pos;
            let mut num = 0u32;
            while pos < input.len() && input[pos].is_ascii_digit() {
                if pos - start == 3 { return None; }
                num = num * 10 + u32::from(input[pos] - b'0');
                pos += 1;
            }
            if num > 255 { return None; }
            mask <<= 8;
            entry_ip = (entry_ip << 8) | num;
            match input.get(pos) {
                None | Some(b':') => break,
                // Empty octets, including a trailing dot, contribute zero.
                Some(b'.') => pos += 1,
                _ => return None,
            }
        }
        let ip = (base & mask.to_be()) | entry_ip.to_be();
        Some((ip, (pos < input.len()).then_some(pos + 1)))
    }

    // macOS skips Bonjour only if strstr's *first* .local ends the name.
    #[cfg(all(target_os = "macos", not(feature = "net_win_h2")))]
    pub(super) fn hostname_is_local(name: &[u8]) -> bool {
        name.windows(6).position(|s| s == b".local").is_some_and(|i| i + 6 == name.len())
    }
}

use address::LOOPBACK;

#[inline]
fn error_string() -> *const c_char {
    // SAFETY: snapshot this thread's socket error before calling any reporter.
    let err = unsafe { sys::last_error() };
    // SAFETY: the platform maps its own error codes to C strings.
    unsafe { sys::error_string(err) }
}

/// # Safety
/// The engine's command-line prefix and argc entries remain live for startup.
#[inline]
unsafe fn parm_value(i: c_int) -> *const c_char {
    // SAFETY: host_parms is null or points to the initialized startup prefix.
    let parms = unsafe { host_parms };
    if i <= 0 || parms.is_null() || i >= unsafe { (*parms).argc } - 1 {
        ptr::null()
    } else {
        // SAFETY: i + 1 is in the live argv array.
        unsafe { *(*parms).argv.add((i + 1) as usize) }
    }
}

/// # Safety
/// `arg` is null or a stable argv string. `slot` is an engine-thread address
/// setting; publish it before reporting, without borrowing it across callbacks.
/// `fmt` must expect exactly one C string argument.
unsafe fn configure_ip(arg: *const c_char, slot: *mut u32, flags: u32, fmt: &'static CStr) {
    if arg.is_null() {
        // SAFETY: slot is the driver's writable setting.
        unsafe { slot.write(u32::MAX) };
        return;
    }
    // SAFETY: argv supplies a terminated address for inet_addr.
    let ip = unsafe { inet_addr(arg) };
    // SAFETY: publish even the invalid value before the fatal path.
    unsafe { slot.write(ip) };
    if ip == u32::MAX {
        // SAFETY: both diagnostic arguments are live C strings.
        unsafe { Sys_Error(c"%s: %s is not a valid IP address".as_ptr(), driver_fn!("Init"), arg) };
    }
    // SAFETY: both callers supply a single %s format and a stable argv string.
    unsafe { CON_Printf(flags, fmt.as_ptr(), arg) };
}

// udp_scan_iface: the C's first non-loopback interface selection, guarded by
// SIOCGIFCONF && SIOCGIFADDR in the original.  struct ifreq and the two
// request numbers differ between Linux and BSD; the shim reads both from the
// headers. The browser has no such ioctls; Windows never scans interfaces.
/// # Safety
/// Called during serialized startup with a live UDP control socket.
#[cfg(not(feature = "net_win_h2"))]
unsafe fn scan_interface(fd: c_int, ifname: &mut [c_char; 16]) -> c_int {
    // SAFETY: the target shim reports whether both requests exist.
    if unsafe { H2UDP_has_ifscan() } == 0 { return -1; }
    // SAFETY: startup argv is live and the option is NUL-terminated.
    if unsafe { COM_CheckParm(c"-noifscan".as_ptr()) } != 0 { return -1; }
    // SAFETY: all three facts come from the same native ifreq definition.
    let (ifreq_size, name_offset, addr_offset) = unsafe {
        (H2UDP_ifreq_sizeof() as usize, H2UDP_ifreq_name_offset() as usize,
            H2UDP_ifreq_addr_offset() as usize)
    };
    // ifr_addr is a sockaddr; sin_addr sits at the same offset inside it as it
    // does inside sockaddr_in, and is read no further apart than that on the
    // platforms the engine builds for.
    let addr_offset = addr_offset + IP_OFFSET;
    #[repr(C)]
    struct IfConf { len: c_int, buf: *mut u8 }
    let mut buf = [0u8; 8192];
    let mut conf = IfConf { len: buf.len() as c_int, buf: buf.as_mut_ptr() };
    // SAFETY: conf points at the full live stack buffer and records its size.
    if unsafe { ioctl(fd, H2UDP_SIOCGIFCONF(), &raw mut conf) } == -1 {
        // SAFETY: both strings survive until the synchronous diagnostic.
        unsafe { CON_Printf(4, c"%s: SIOCGIFCONF failed (%s)\n".as_ptr(),
            c"udp_scan_iface".as_ptr(), error_string()) };
        return -1;
    }
    for entry in buf[..conf.len as usize].chunks_exact_mut(ifreq_size) {
        // SAFETY: this complete ifreq is writable for the native ioctl.
        if unsafe { ioctl(fd, H2UDP_SIOCGIFADDR(), entry.as_mut_ptr()) } == -1 { continue; }
        let entry_ip = u32::from_ne_bytes(entry[addr_offset..addr_offset + 4].try_into().unwrap());
        let name = &entry[name_offset..];
        // SAFETY: SIOCGIFCONF supplies a terminated interface name in the
        // stack entry. The platform's dotted string is consumed immediately.
        unsafe { CON_Printf(6, c"%s: %s\n".as_ptr(), name.as_ptr().cast::<c_char>(), inet_ntoa(entry_ip)) };
        if entry_ip != LOOPBACK {
            // SAFETY: only the initializing network thread publishes MY_ADDR.
            unsafe { MY_ADDR = entry_ip };
            for (dst, &src) in ifname[..15].iter_mut().zip(name) {
                *dst = src as c_char;
                if src == 0 { break; }
            }
            ifname[15] = 0;
            return 0;
        }
    }
    -1
}

/// # Safety
/// Run on the engine thread with live host parameters, console and network
/// globals. Lookup may pump messages; no driver state may be borrowed across it.
#[cfg_attr(feature = "net_win_h2", export_name = "WINS_Init")]
#[cfg_attr(not(feature = "net_win_h2"), export_name = "UDP_Init")]
pub unsafe extern "C" fn init() -> Socket {
    // SAFETY: startup argv is live and the option is NUL-terminated.
    if unsafe { COM_CheckParm(c"-noudp".as_ptr()) } != 0 { return INVALID_SOCKET; }
    #[cfg(feature = "net_win_h2")]
    // SAFETY: the engine thread owns this driver's Winsock reference.
    if !unsafe { wins::startup() } { return INVALID_SOCKET; }
    // NET_Addressf: safe for the server, developer-only SYS report for the client.
    #[cfg(not(feature = "h2ded_target"))]
    // SAFETY: host startup initialized the dedicated flag.
    let address_flags = if unsafe { isDedicated } != 0 { 4 } else { 4 | 8 | 2 | (1 << 8) };
    #[cfg(feature = "h2ded_target")]
    let address_flags = 4;
    // SAFETY: publish the fallback before any resolution callback.
    unsafe { MY_ADDR = LOOPBACK };
    let mut hostname = [0 as c_char; 256];
    // SAFETY: socket startup succeeded and 256 fits either native buffer length.
    if !unsafe { sys::host_name(&mut hostname) } {
        // SAFETY: the two strings are valid until this diagnostic consumes them.
        unsafe { CON_Printf(4, c"%s: WARNING: gethostname failed (%s)\n".as_ptr(),
            driver_fn!("Init"), error_string()) };
    } else {
        hostname[255] = 0;
        #[cfg(all(target_os = "macos", not(feature = "net_win_h2")))]
        // SAFETY: the final byte above terminates the stack buffer.
        let skip_lookup = address::hostname_is_local(unsafe { CStr::from_ptr(hostname.as_ptr()) }.to_bytes());
        #[cfg(any(not(target_os = "macos"), feature = "net_win_h2"))]
        let skip_lookup = false;
        if skip_lookup {
            // SAFETY: hostname is now terminated.
            unsafe { CON_Printf(address_flags, c"UDP: skipping hostname lookup for %s\n".as_ptr(), hostname.as_ptr()) };
        } else {
            #[cfg(feature = "net_win_h2")]
            // SAFETY: the terminated stack buffer outlives blocking dispatch.
            let (local, err) = unsafe { wins::resolve_local(hostname.as_ptr()) };
            #[cfg(not(feature = "net_win_h2"))]
            // SAFETY: the terminated hostname remains live for lookup.
            let local = unsafe { sys::gethostbyname(hostname.as_ptr()) };
            if local.is_null() {
                #[cfg(feature = "net_win_h2")]
                // SAFETY: use the saved lookup error, not the unhook error.
                let reason = unsafe { sys::error_string(err) };
                #[cfg(not(feature = "net_win_h2"))]
                // SAFETY: read the resolver's error before the next host call.
                let reason = unsafe { H2UDP_host_error_string() };
                // SAFETY: both arguments are C strings consumed synchronously.
                unsafe { CON_Printf(4, c"%s: WARNING: gethostbyname failed (%s)\n".as_ptr(),
                    driver_fn!("Init"), reason) };
            // SAFETY: non-null resolver result is live until the next lookup.
            } else if unsafe { (*local).addr_type as c_int != sys::NetUDP_AF_INET } {
                // SAFETY: the single argument is the static driver name.
                unsafe { CON_Printf(4, c"%s: address from gethostbyname not IPv4\n".as_ptr(),
                    driver_fn!("Init")) };
            } else {
                // SAFETY: a successful IPv4 lookup has four bytes in its first
                // address. Copy them before any other call can replace the list.
                unsafe { MY_ADDR = ptr::read_unaligned(*(*local).addresses as *const u32) };
            }
        }
    }
    #[cfg(feature = "net_win_h2")]
    // SAFETY: the engine owns MY_ADDR; use the temporary string immediately.
    unsafe { CON_Printf(address_flags, c"UDP local address: %s\n".as_ptr(), inet_ntoa(MY_ADDR)) };

    // SAFETY: all option names are terminated and startup argv is stable.
    let mut i = unsafe { COM_CheckParm(c"-ip".as_ptr()) };
    if i == 0 {
        // SAFETY: look up the fallback only when -ip is absent.
        i = unsafe { COM_CheckParm(c"-bindip".as_ptr()) };
    }
    // SAFETY: both settings are private to this driver and use one %s each.
    unsafe { configure_ip(parm_value(i), &raw mut BIND_ADDR, address_flags, c"UDP bind address: %s\n") };
    // SAFETY: consult argv again after the bind-address diagnostic.
    let localip = unsafe { parm_value(COM_CheckParm(c"-localip".as_ptr())) };
    // SAFETY: the advertised setting is writable and localip stays live.
    unsafe { configure_ip(localip, &raw mut LOCAL_ADDR, address_flags, c"UDP advertised address: %s\n") };
    // SAFETY: socket startup and bind configuration are complete.
    let control = unsafe { open_socket(0) };
    // SAFETY: publish the result before logging or cleaning up.
    unsafe { CONTROL_SOCKET = control };
    if control == INVALID_SOCKET {
        // SAFETY: static driver name matches the single %s.
        unsafe { CON_Printf(4, c"%s: Unable to open control socket, UDP disabled\n".as_ptr(),
            driver_fn!("Init")) };
        #[cfg(feature = "net_win_h2")]
        // SAFETY: balance this failed driver's successful startup.
        unsafe { wins::cleanup() };
        return INVALID_SOCKET;
    }
    #[cfg(not(feature = "net_win_h2"))]
    {
        let mut ifname = [0 as c_char; 16];
        // SAFETY: only this thread scans the newly opened control socket.
        if unsafe { MY_ADDR } == LOOPBACK && unsafe { scan_interface(control, &mut ifname) } == 0 {
            // SAFETY: both names are terminated and consumed before the next lookup.
            unsafe { CON_Printf(address_flags, c"UDP local address: %s (%s)\n".as_ptr(), inet_ntoa(MY_ADDR), ifname.as_ptr()) };
        }
        if ifname[0] == 0 {
            // SAFETY: read the latest driver address and print it immediately.
            unsafe { CON_Printf(address_flags, c"UDP local address: %s\n".as_ptr(), inet_ntoa(MY_ADDR)) };
        }
    }
    // SAFETY: the driver owns broadcast storage; use the current host port.
    unsafe { store_endpoint(&raw mut BROADCAST_ADDR, u32::MAX, (net_hostport as u16).to_be()) };
    let mut addr = QSockAddr::zeroed();
    // SAFETY: addr provides the full output and the control socket is live.
    unsafe { get_socket_addr(CONTROL_SOCKET, &mut addr) };
    let text = (&raw mut my_tcpip_address).cast::<c_char>();
    // SAFETY: at most 22 bytes including NUL fit the 64-byte host buffer.
    unsafe { strcpy(text, addr_to_string(&mut addr)) };
    // SAFETY: text now holds a terminated endpoint.
    let colon = unsafe { strrchr(text, ':' as c_int) };
    if !colon.is_null() {
        // SAFETY: strrchr found a byte within the writable host buffer.
        unsafe { *colon = 0 };
    }
    // SAFETY: publish success on the engine thread after the address is ready.
    unsafe { tcpipAvailable = 1 };
    // SAFETY: return the current driver-owned control handle.
    unsafe { CONTROL_SOCKET }
}

/// # Safety
/// Shut down a successfully initialized driver on its owning thread.
#[cfg_attr(feature = "net_win_h2", export_name = "WINS_Shutdown")]
#[cfg_attr(not(feature = "net_win_h2"), export_name = "UDP_Shutdown")]
pub unsafe extern "C" fn shutdown() {
    // SAFETY: release the listener before closing the control handle.
    unsafe { listen(0) };
    // SAFETY: this initialization still owns its control socket.
    unsafe { close_socket(CONTROL_SOCKET) };
    #[cfg(feature = "net_win_h2")]
    // SAFETY: balance the startup reference after closing both sockets.
    unsafe { wins::cleanup() };
}

/// # Safety
/// The network thread owns the initialized driver and its accept socket.
#[cfg_attr(feature = "net_win_h2", export_name = "WINS_Listen")]
#[cfg_attr(not(feature = "net_win_h2"), export_name = "UDP_Listen")]
pub unsafe extern "C" fn listen(state: c_int) {
    // SAFETY: snapshot the handle without borrowing the driver across socket calls.
    let current = unsafe { ACCEPT_SOCKET };
    if state != 0 {
        if current != INVALID_SOCKET { return; }
        // SAFETY: startup has established the host port and bind settings.
        let accept = unsafe { open_socket(net_hostport) };
        // SAFETY: publish the handle before possible fatal error dispatch.
        unsafe { ACCEPT_SOCKET = accept };
        if accept == INVALID_SOCKET {
            // SAFETY: the diagnostic's argument is the static driver name.
            unsafe { Sys_Error(c"%s: Unable to open accept socket".as_ptr(), driver_fn!("Listen")) };
        }
    } else if current != INVALID_SOCKET {
        // SAFETY: only the listening driver owns this handle.
        unsafe { close_socket(current) };
        // SAFETY: record that the handle was released.
        unsafe { ACCEPT_SOCKET = INVALID_SOCKET };
    }
}

/// # Safety
/// The engine thread has started sockets and established the bind settings.
#[cfg_attr(feature = "net_win_h2", export_name = "WINS_OpenSocket")]
#[cfg_attr(not(feature = "net_win_h2"), export_name = "UDP_OpenSocket")]
pub unsafe extern "C" fn open_socket(port: c_int) -> Socket {
    // SAFETY: platform socket startup precedes this call.
    let fd = unsafe { sys::open_socket() };
    if fd == INVALID_SOCKET {
        // SAFETY: capture the socket error immediately; both strings are live.
        unsafe { CON_Printf(4, c"%s: %s\n".as_ptr(), driver_fn!("OpenSocket"), error_string()) };
        return INVALID_SOCKET;
    }
    // SAFETY: fd is the fresh socket owned by this call.
    if unsafe { sys::set_nonblocking(fd) } {
        let mut addr = QSockAddr::zeroed();
        // SAFETY: the engine thread owns the configured bind address.
        let bind = unsafe { BIND_ADDR };
        let ip = if bind != u32::MAX { bind } else { 0 };
        // SAFETY: initialize only this stack address, keeping sin_len zero.
        unsafe { store_endpoint(&raw mut addr, ip, (port as u16).to_be()) };
        // SAFETY: the entire shim-sized address is initialized and live.
        if unsafe { sys::bind_socket(fd, (&raw const addr).cast()) } { return fd; }
        #[cfg(feature = "net_win_h2")]
        // SAFETY: the engine publishes availability after the initial bind.
        if unsafe { tcpipAvailable } != 0 {
            // SAFETY: preserve the socket error before formatting the address.
            let err = unsafe { sys::last_error() };
            // SAFETY: both C strings are consumed by the fatal diagnostic.
            unsafe { Sys_Error(c"Unable to bind to %s (%s)".as_ptr(), addr_to_string(&mut addr), sys::error_string(err)) };
        }
    }
    // SAFETY: capture the failure before closing the socket.
    unsafe { CON_Printf(4, c"%s: %s\n".as_ptr(), driver_fn!("OpenSocket"), error_string()) };
    #[cfg(feature = "net_win_h2")]
    // SAFETY: the new socket was never handed off.
    unsafe { sys::close_socket(fd) };
    #[cfg(not(feature = "net_win_h2"))]
    // SAFETY: Unix also clears any matching broadcast handle.
    unsafe { close_socket(fd) };
    INVALID_SOCKET
}

/// # Safety
/// The network thread owns `fd` and may release it.
#[cfg_attr(feature = "net_win_h2", export_name = "WINS_CloseSocket")]
#[cfg_attr(not(feature = "net_win_h2"), export_name = "UDP_CloseSocket")]
pub unsafe extern "C" fn close_socket(fd: Socket) -> c_int {
    // SAFETY: the network thread serializes the broadcast handle.
    if fd == unsafe { BROADCAST_SOCKET } {
        // SAFETY: detach the handle before the OS can recycle it.
        unsafe { BROADCAST_SOCKET = 0 };
    }
    // SAFETY: ownership of fd was transferred to this call.
    unsafe { sys::close_socket(fd) }
}

/// # Safety
/// None beyond the driver ABI: UDP does not inspect the handle or address.
#[cfg_attr(feature = "net_win_h2", export_name = "WINS_Connect")]
#[cfg_attr(not(feature = "net_win_h2"), export_name = "UDP_Connect")]
pub unsafe extern "C" fn connect(_fd: Socket, _addr: *mut QSockAddr) -> c_int { 0 }

/// # Safety
/// Poll only on the driver thread while Winsock is active.
#[cfg(feature = "net_win_h2")]
#[export_name = "WINS_CheckNewConnections"]
pub unsafe extern "C" fn check_new_connections() -> Socket {
    // SAFETY: the driver's slot holds a live listener or INVALID_SOCKET.
    let fd = unsafe { ACCEPT_SOCKET };
    // SAFETY: the driver owns fd throughout this non-consuming peek.
    unsafe { wins::check_new_connections(fd) }
}

/// # Safety
/// Poll only on the driver thread with exclusive use of its listener.
#[cfg(not(feature = "net_win_h2"))]
#[export_name = "UDP_CheckNewConnections"]
pub unsafe extern "C" fn check_new_connections() -> Socket {
    // SAFETY: the network thread owns the listener slot.
    let fd = unsafe { ACCEPT_SOCKET };
    if fd == INVALID_SOCKET { return INVALID_SOCKET; }
    let mut available: c_int = 0;
    // SAFETY: the native FIONREAD writes one int into the live local.
    if unsafe { ioctl(fd, H2UDP_FIONREAD(), &mut available) } == -1 {
        // SAFETY: report the error before a subsequent socket call.
        unsafe { Sys_Error(c"UDP: ioctlsocket (FIONREAD) failed (%s)".as_ptr(), error_string()) };
    }
    if available != 0 { return fd; }
    let mut from = QSockAddr::zeroed();
    // SAFETY: the stack address has a writable two-byte prefix.
    unsafe { sys::set_family(from.storage.as_mut_ptr()) };
    let mut buf = [0u8; 1];
    // SAFETY: drain a zero-byte datagram into disjoint stack storage.
    unsafe { sys::recv_from(fd, buf.as_mut_ptr(), 0, (&raw mut from).cast()) };
    INVALID_SOCKET
}

/// # Safety
/// The caller owns `fd`, `len` nonnegative writable bytes at `buf`, and
/// disjoint writable sockaddr storage at `addr`.
#[cfg_attr(feature = "net_win_h2", export_name = "WINS_Read")]
#[cfg_attr(not(feature = "net_win_h2"), export_name = "UDP_Read")]
pub unsafe extern "C" fn read(fd: Socket, buf: *mut u8, len: c_int, addr: *mut QSockAddr) -> c_int {
    // SAFETY: the caller's receive regions match the shim's lengths.
    let ret = unsafe { sys::recv_from(fd, buf, len, addr.cast()) };
    if ret == sys::SOCKET_ERROR {
        // SAFETY: read the thread-local error and immutable target codes.
        let (err, blocked, refused) = unsafe {
            (sys::last_error(), sys::EWOULDBLOCK_ERR, sys::ECONNREFUSED_ERR)
        };
        if err == blocked || err == refused { return 0; }
        // SAFETY: driver name and socket reason match the two %s arguments.
        unsafe { CON_Printf(6, c"%s, recvfrom: %s\n".as_ptr(), driver_fn!("Read"), sys::error_string(err)) };
    }
    ret
}

/// # Safety
/// `fd` belongs to the caller. `buf` supplies `len` nonnegative readable
/// bytes and `addr` is a readable destination for the duration of the send.
#[cfg_attr(feature = "net_win_h2", export_name = "WINS_Write")]
#[cfg_attr(not(feature = "net_win_h2"), export_name = "UDP_Write")]
pub unsafe extern "C" fn write(fd: Socket, buf: *mut u8, len: c_int, addr: *mut QSockAddr) -> c_int {
    // SAFETY: sendto only reads the supplied datagram and destination.
    let ret = unsafe { sys::send_to(fd, buf, len, addr.cast()) };
    if ret == sys::SOCKET_ERROR {
        // SAFETY: snapshot the send error before any diagnostic.
        let (err, blocked) = unsafe { (sys::last_error(), sys::EWOULDBLOCK_ERR) };
        if err == blocked { return 0; }
        // SAFETY: driver name and socket reason match the two %s arguments.
        unsafe { CON_Printf(6, c"%s, sendto: %s\n".as_ptr(), driver_fn!("Write"), sys::error_string(err)) };
    }
    ret
}

/// # Safety
/// The driver thread controls `fd` and its socket options; `buf` supplies
/// `len` nonnegative readable bytes until the send completes.
#[cfg_attr(feature = "net_win_h2", export_name = "WINS_Broadcast")]
#[cfg_attr(not(feature = "net_win_h2"), export_name = "UDP_Broadcast")]
pub unsafe extern "C" fn broadcast(fd: Socket, buf: *mut u8, len: c_int) -> c_int {
    // SAFETY: the driver thread serializes broadcast ownership.
    let current = unsafe { BROADCAST_SOCKET };
    if fd != current {
        if current != 0 {
            // SAFETY: fixed fatal diagnostic, no variadic arguments.
            unsafe { Sys_Error(c"Attempted to use multiple broadcasts sockets".as_ptr()) };
        }
        let yes: c_int = 1;
        // SAFETY: the shim supplies native options; yes is a live four-byte int.
        let result = unsafe { setsockopt(fd, H2UDP_SOL_SOCKET(), H2UDP_SO_BROADCAST(),
                (&yes as *const c_int).cast(), 4) };
        if result == -1 {
            // SAFETY: print the socket error before any other console call.
            unsafe { CON_Printf(4, c"%s, setsockopt: %s\n".as_ptr(),
                driver_fn!("MakeSocketBroadcastCapable"), error_string()) };
            // SAFETY: fixed diagnostic, no variadic arguments.
            unsafe { CON_Printf(0, c"Unable to make socket broadcast capable\n".as_ptr()) };
            return -1;
        }
        // SAFETY: record ownership only after the option succeeds.
        unsafe { BROADCAST_SOCKET = fd };
    }
    // SAFETY: initialization supplied the destination; the caller supplies data.
    unsafe { write(fd, buf, len, &raw mut BROADCAST_ADDR) }
}

// A network-order integer already has the address octets in memory order.
/// # Safety
/// The IP and port of `addr` are initialized, but not necessarily aligned.
unsafe fn endpoint(addr: *const QSockAddr) -> crate::net_ipv4::Endpoint {
    // SAFETY: both field readers operate on the caller's initialized bytes.
    let (ip, port) = unsafe { (sys::address_ip(addr.cast()), port(addr)) };
    crate::net_ipv4::Endpoint { ip: ip.to_ne_bytes(), port }
}

static mut ADDR_STRING: [c_char; 22] = [0; 22];

/// # Safety
/// `addr` has a readable IP and port. Serialize use of the returned static
/// string; the next call overwrites it.
#[cfg_attr(feature = "net_win_h2", export_name = "WINS_AddrToString")]
#[cfg_attr(not(feature = "net_win_h2"), export_name = "UDP_AddrToString")]
pub unsafe extern "C" fn addr_to_string(addr: *mut QSockAddr) -> *const c_char {
    // SAFETY: copy the readable fields before writing the result.
    let value = unsafe { endpoint(addr) };
    // SAFETY: the driver owns this dedicated 22-byte result buffer.
    unsafe { value.format(&raw mut ADDR_STRING) }
}

/// # Safety
/// `string` is NUL-terminated; `addr` provides writable sockaddr storage.
#[cfg_attr(feature = "net_win_h2", export_name = "WINS_StringToAddr")]
#[cfg_attr(not(feature = "net_win_h2"), export_name = "UDP_StringToAddr")]
pub unsafe extern "C" fn string_to_addr(string: *const c_char, addr: *mut QSockAddr) -> c_int {
    let (mut a, mut b, mut c, mut d, mut p) = (0i32, 0i32, 0i32, 0i32, 0i32);
    // SAFETY: five %d conversions each receive a separate writable C int.
    unsafe { sscanf(string, c"%d.%d.%d.%d:%d".as_ptr(), &mut a, &mut b, &mut c, &mut d, &mut p) };
    let ip = address::dotted(a, b, c, d);
    // SAFETY: parsing has finished; only the caller's endpoint fields change.
    unsafe { store_endpoint(addr, ip, (p as u16).to_be()) };
    0
}

/// # Safety
/// The network thread owns `fd` and `addr` provides writable sockaddr storage.
#[cfg_attr(feature = "net_win_h2", export_name = "WINS_GetSocketAddr")]
#[cfg_attr(not(feature = "net_win_h2"), export_name = "UDP_GetSocketAddr")]
pub unsafe extern "C" fn get_socket_addr(fd: Socket, addr: *mut QSockAddr) -> c_int {
    // SAFETY: initialize all 16 bytes, including on getsockname failure.
    unsafe { addr.write(QSockAddr::zeroed()) };
    // SAFETY: the full shim-checked output is writable.
    unsafe { sys::get_sock_name(fd, addr.cast()) };
    // SAFETY: read initialized bytes and the engine thread's address settings.
    let (bound, local, detected) = unsafe { (sys::address_ip(addr.cast()), LOCAL_ADDR, MY_ADDR) };
    if let Some(ip) = address::advertised(bound, local, detected) {
        // SAFETY: replace only the IP of this writable address.
        unsafe { set_ip(addr, ip) };
    }
    0
}

/// # Safety
/// `addr` has a readable IP and port. `name` supplies a separate writable
/// 64-byte buffer. Serialize resolver and static formatter use.
#[cfg_attr(feature = "net_win_h2", export_name = "WINS_GetNameFromAddr")]
#[cfg_attr(not(feature = "net_win_h2"), export_name = "UDP_GetNameFromAddr")]
pub unsafe extern "C" fn get_name_from_addr(addr: *mut QSockAddr, name: *mut c_char) -> c_int {
    let ip = addr.cast::<u8>().wrapping_add(IP_OFFSET);
    // SAFETY: the shim places four initialized IPv4 bytes at this offset.
    let hostent = unsafe { gethostbyaddr(ip, 4, sys::NetUDP_AF_INET) };
    if !hostent.is_null() {
        // SAFETY: copy before the next lookup, preserving byte 63 as in C.
        unsafe { strncpy(name, (*hostent).name, 63) };
    } else {
        // SAFETY: a formatted endpoint takes at most 22 bytes including NUL.
        unsafe { strcpy(name, addr_to_string(addr)) };
    }
    0
}

/// # Safety
/// `name` is terminated and `addr` supplies writable sockaddr storage.
/// The engine thread owns the resolver result and address settings.
#[cfg_attr(feature = "net_win_h2", export_name = "WINS_GetAddrFromName")]
#[cfg_attr(not(feature = "net_win_h2"), export_name = "UDP_GetAddrFromName")]
pub unsafe extern "C" fn get_addr_from_name(name: *const c_char, addr: *mut QSockAddr) -> c_int {
    // SAFETY: even an empty C string has a readable first byte.
    let first = unsafe { *name as u8 };
    let (ip, port) = if first.is_ascii_digit() {
        // SAFETY: borrow only during parsing, before writing any output.
        let input = unsafe { CStr::from_ptr(name) }.to_bytes();
        // SAFETY: this thread owns the detected address.
        let base = unsafe { MY_ADDR };
        let Some((ip, suffix)) = address::partial(input, base) else { return -1 };
        let port = match suffix {
            // SAFETY: the suffix starts after a colon and includes the original NUL.
            Some(i) => unsafe { atoi(name.add(i)) },
            // SAFETY: host startup published the default port.
            None => unsafe { net_hostport },
        };
        (ip, port)
    } else {
        // SAFETY: name stays terminated for this synchronous resolver call.
        let hostent = unsafe { sys::gethostbyname(name) };
        if hostent.is_null() { return -1; }
        // SAFETY: copy the first IPv4 address before any further lookup.
        let ip = unsafe { ptr::read_unaligned(*(*hostent).addresses as *const u32) };
        // SAFETY: read the current host port after resolver dispatch.
        (ip, unsafe { net_hostport })
    };
    // SAFETY: the output is writable; no input borrow survives.
    unsafe { store_endpoint(addr, ip, (port as u16).to_be()) };
    0
}

/// # Safety
/// Both addresses have readable families and, when equal, IPs and ports.
#[cfg_attr(feature = "net_win_h2", export_name = "WINS_AddrCompare")]
#[cfg_attr(not(feature = "net_win_h2"), export_name = "UDP_AddrCompare")]
pub unsafe extern "C" fn addr_compare(a: *mut QSockAddr, b: *mut QSockAddr) -> c_int {
    // SAFETY: read only the shim-selected family bytes before comparing hosts.
    let (left, right) = unsafe { (sys::address_family(a.cast()), sys::address_family(b.cast())) };
    if left != right { return -1; }
    // SAFETY: matching addresses have initialized endpoint fields.
    let (left, right) = unsafe { (endpoint(a), endpoint(b)) };
    left.compare(&right)
}

/// # Safety
/// `addr` has a readable network-order port.
#[cfg_attr(feature = "net_win_h2", export_name = "WINS_GetSocketPort")]
#[cfg_attr(not(feature = "net_win_h2"), export_name = "UDP_GetSocketPort")]
pub unsafe extern "C" fn get_socket_port(addr: *mut QSockAddr) -> c_int {
    // SAFETY: port reads only the caller's initialized two-byte field.
    u16::from_be(unsafe { port(addr) }) as c_int
}

/// # Safety
/// The port field of `addr` is writable.
#[cfg_attr(feature = "net_win_h2", export_name = "WINS_SetSocketPort")]
#[cfg_attr(not(feature = "net_win_h2"), export_name = "UDP_SetSocketPort")]
pub unsafe extern "C" fn set_socket_port(addr: *mut QSockAddr, port: c_int) -> c_int {
    // SAFETY: write only the network-order port, leaving other bytes alone.
    unsafe { set_port(addr, (port as u16).to_be()) };
    0
}
