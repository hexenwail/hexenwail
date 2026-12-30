// SPDX-License-Identifier: GPL-2.0-or-later
//
// Rust replacement for engine/hexenworld/shared/net_udp.c.
//
// Copyright (C) 1996-1997  Id Software, Inc.
// Copyright (C) 1997-1998  Raven Software Corp.
// Copyright (C) 2005-2012  O.Sezer <sezero@users.sourceforge.net>
// Copyright (C) 2026 Hexenwail contributors.
//
// HexenWorld's transport: the NET_* address and packet API, the single UDP
// socket, and the receive path that decodes through the Huffman codec.  Three
// properties of the C original shape this port.
//
// 1. **It is renamed in the client.**  hexenworld/shared/net.h renames every
//    symbol here when H2W_INTEGRATED is defined -- `net_message` becomes
//    `hw_net_message`, `NET_Init` becomes `HWNET_Init` -- so that the
//    HexenWorld transport can live in one executable beside Hexen II's own
//    qsocket layer.  That is how the two `net_message` definitions in this
//    tree avoid colliding, and it makes the symbol names per target.
//
//    Both archives export HWNET_* functions. Only the integrated client
//    prefixes the globals, so it can also link Hexen II's net_message.
//
// 2. **Transport and channel share the same packet.** C still addresses
//    the storage by its exported names; Rust uses it directly.
//
// 3. **The browser build does not contain this transport.**  net_udp.c is
//    compiled into hexenwail and hwsv only -- never h2ded, never Emscripten --
//    so on wasm32 this module compiles to nothing and nothing references it.
//    The `imp` module below is gated accordingly rather than shipping stubs
//    that would pretend to send.
//
// Socket primitives and the target ABI live in net_udp_socket. The HW shim
// supplies the native fd_set/timeval operation and Winsock startup storage.

#![deny(unsafe_op_in_unsafe_fn)]

#[cfg(any(unix, windows))]
mod imp {
    use core::ffi::{c_char, c_int, c_long, c_uint, c_void, CStr};

    use crate::net_udp_socket as sys;
    use crate::sizebuf::SizeBufC;

    /// `quakeparms_t` from engine/hexen2/host.h, only as far as `argc` and
    /// `argv`: `com_argc`/`com_argv` are macros over `host_parms->argc/argv`
    /// (common.h:92-93), so `-ip`/`-bindip` are read through this.  The zone
    /// port has the same struct for `-zone`; the fields are asserted here so
    /// a copy cannot drift silently, which is the same trade the other ports
    /// make when sharing the type would drag a whole module into a harness.
    #[repr(C)]
    pub struct QuakeParmsC {
        pub basedir: *mut c_char,
        pub userdir: *mut c_char,
        pub argc: c_int,
        pub argv: *mut *mut c_char,
    }

    const _: () = {
        assert!(core::mem::offset_of!(QuakeParmsC, basedir) == 0);
        assert!(core::mem::offset_of!(QuakeParmsC, argc) == 2 * core::mem::size_of::<*mut c_char>());
        assert!(
            core::mem::offset_of!(QuakeParmsC, argv)
                == 2 * core::mem::size_of::<*mut c_char>() + 4
                    + (core::mem::align_of::<*mut c_char>()
                        - (2 * core::mem::size_of::<*mut c_char>() + 4)
                            % core::mem::align_of::<*mut c_char>())
                        % core::mem::align_of::<*mut c_char>()
        );
    };

    //========================================================================
    // the C ABI this module speaks
    //========================================================================

    /// `_PRINT_NORMAL` and `_PRINT_SAFE` from engine/h2shared/printsys.h: what
    /// the C's `Con_Printf` and `Con_SafePrintf` macros pass to `CON_Printf`.
    const PRINT_NORMAL: c_uint = 0;
    const PRINT_SAFE: c_uint = 4;

    /// `HWNET_MAX_MSGLEN` from hexenworld/shared/net.h.
    const HWNET_MAX_MSGLEN: usize = 7500;

    /// `MAX_UDP_PACKET` -- one more than the message plus the header, and the
    /// size of both receive buffers.
    const MAX_UDP_PACKET: usize = HWNET_MAX_MSGLEN + 9;

    /// `PORT_ANY`
    const PORT_ANY: c_int = -1;

    /// `MAXHOSTNAMELEN` as the C gets it from the platform's netdb.h; 256 is
    /// what every target this builds for uses.
    const MAXHOSTNAMELEN: usize = 256;

    #[cfg(feature = "huffman")]
    use crate::huffman::{HuffDecode, HuffEncode};
    #[cfg(not(feature = "huffman"))]
    extern "C" {
        fn HuffDecode(
            in_: *const u8,
            out: *mut u8,
            inlen: c_int,
            outlen: *mut c_int,
            maxlen: c_int,
        );
        fn HuffEncode(in_: *const u8, out: *mut u8, inlen: c_int, outlen: *mut c_int);
    }
    #[cfg(feature = "sizebuf")]
    use crate::sizebuf::SZ_Init;
    #[cfg(not(feature = "sizebuf"))]
    extern "C" {
        fn SZ_Init(buf: *mut SizeBufC, data: *mut u8, length: c_int);
    }

    extern "C" {
        fn NetUDP_WaitReadable(fd: sys::Socket, sec: c_long, usec: c_long) -> c_int;
        #[cfg(windows)]
        fn NetUDP_Startup() -> c_int;

        /// `Con_Printf`/`Con_SafePrintf` as their macros expand, and the
        /// non-returning fatal path.
        fn CON_Printf(flags: c_uint, fmt: *const c_char, ...);
        fn Sys_Error(fmt: *const c_char, ...) -> !;

        /// engine/h2shared/common.c, for `-ip`/`-bindip`.
        fn COM_CheckParm(parm: *const c_char) -> c_int;

        /// libc helpers the C calls directly.
        fn strncpy(dst: *mut c_char, src: *const c_char, n: usize) -> *mut c_char;
        fn atoi(s: *const c_char) -> c_int;
        fn sprintf(buf: *mut c_char, fmt: *const c_char, ...) -> c_int;

        /// `com_argc`/`com_argv` are macros over `host_parms`
        /// (common.h:92-93), not symbols.  The struct comes from the zone
        /// port, which already asserts its layout.
        static host_parms: *mut QuakeParmsC;
    }

    /// `netadr_t` from hexenworld/shared/net.h.
    #[repr(C)]
    #[derive(Clone, Copy, PartialEq, Eq, Debug)]
    pub struct NetAdrC {
        pub ip: [u8; 4],
        /// Network byte order, as the C stores it.
        pub port: u16,
        pub pad: u16,
    }

    const _: () = {
        assert!(core::mem::offset_of!(NetAdrC, ip) == 0);
        assert!(core::mem::offset_of!(NetAdrC, port) == 4);
        assert!(core::mem::offset_of!(NetAdrC, pad) == 6);
        assert!(core::mem::size_of::<NetAdrC>() == 8);
    };
    const EMPTY: NetAdrC = NetAdrC { ip: [0; 4], port: 0, pad: 0 };
    #[cfg_attr(any(feature = "hwsv_target", feature = "sys_unix_hw"), export_name = "net_from")]
    #[cfg_attr(not(any(feature = "hwsv_target", feature = "sys_unix_hw")), export_name = "hw_net_from")]
    pub(crate) static mut FROM: NetAdrC = EMPTY;
    #[cfg_attr(any(feature = "hwsv_target", feature = "sys_unix_hw"), export_name = "net_local_adr")]
    #[cfg_attr(not(any(feature = "hwsv_target", feature = "sys_unix_hw")), export_name = "hw_net_local_adr")]
    pub(crate) static mut LOCAL: NetAdrC = EMPTY;
    #[cfg_attr(any(feature = "hwsv_target", feature = "sys_unix_hw"), export_name = "net_loopback_adr")]
    #[cfg_attr(not(any(feature = "hwsv_target", feature = "sys_unix_hw")), export_name = "hw_net_loopback_adr")]
    pub(crate) static mut LOOPBACK: NetAdrC = EMPTY;
    #[cfg_attr(any(feature = "hwsv_target", feature = "sys_unix_hw"), export_name = "net_message")]
    #[cfg_attr(not(any(feature = "hwsv_target", feature = "sys_unix_hw")), export_name = "hw_net_message")]
    pub(crate) static mut MESSAGE: SizeBufC = SizeBufC {
        allowoverflow: 0, overflowed: 0, data: core::ptr::null_mut(),
        maxsize: 0, cursize: 0, name: core::ptr::null(),
    };


    /// `static` in the C, so private here.
    static mut NET_SOCKET: sys::Socket = sys::INVALID_SOCKET;
    static mut NET_MESSAGE_BUFFER: [u8; MAX_UDP_PACKET] = [0; MAX_UDP_PACKET];
    static mut HUFFBUFF: [u8; 65536] = [0; 65536];

    /// `int LastCompMessageSize` -- not `static` in the C, but nothing outside
    /// net_udp.c reads it.
    static mut LAST_COMP_MESSAGE_SIZE: c_int = 0;

    #[cfg(windows)]
    extern "system" {
        fn WSACleanup() -> c_int;
    }

    //========================================================================
    // address conversion
    //========================================================================

    #[forbid(unsafe_code)]
    mod policy {
        use super::{c_char, c_int, MAX_UDP_PACKET, PORT_ANY};

        // The host ends at the first colon, but the port follows the last.
        // Walk the original bytes even after inserting the first NUL.
        pub(super) fn split_port(copy: &mut [c_char]) -> Option<usize> {
            let mut port = None;
            for (i, byte) in copy.iter_mut().enumerate() {
                if *byte == 0 { break; }
                if *byte == b':' as c_char {
                    *byte = 0;
                    port = Some(i + 1);
                }
            }
            port
        }

        pub(super) fn bind_port(port: c_int) -> u16 {
            if port == PORT_ANY { 0 } else { (port as u16).to_be() }
        }

        // A full receive buffer signals possible truncation. A full decoded
        // message, in contrast, fits exactly. Neither rejection moves cursize.
        pub(super) fn truncated(ret: c_int) -> bool {
            ret as usize == MAX_UDP_PACKET
        }

        pub(super) fn oversized(outlen: c_int) -> bool {
            outlen as usize > MAX_UDP_PACKET
        }
    }

    /// # Safety
    /// `a` has a readable IP and port. Its padding need not be initialized.
    unsafe fn endpoint(a: *const NetAdrC) -> crate::net_ipv4::Endpoint {
        // SAFETY: load only the two initialized fields, never the whole struct.
        let (ip, port) = unsafe { ((*a).ip, (*a).port) };
        crate::net_ipv4::Endpoint { ip, port }
    }

    /// # Safety
    /// `a` supplies writable netadr_t fields; the caller retains its pad.
    unsafe fn store_address(a: *mut NetAdrC, ip: u32, port: u16) {
        let octets = ip.to_ne_bytes();
        // SAFETY: update only the IP and port, leaving the two pad bytes intact.
        unsafe {
            (*a).ip = octets;
            (*a).port = port;
        }
    }

    /// `NET_CompareBaseAdr` -- the four address bytes, no port.
    ///
    /// # Safety
    /// Both arguments have a readable four-byte IP field.
    #[no_mangle]
    pub unsafe extern "C" fn HWNET_CompareBaseAdr(a: *const NetAdrC, b: *const NetAdrC) -> c_int {
        // SAFETY: neither the port nor pad is needed for base identity.
        let (left, right) = unsafe { ((*a).ip, (*b).ip) };
        (left == right) as c_int
    }

    /// `NET_CompareAdr` -- address and port.
    ///
    /// # Safety
    /// Both arguments have readable IP and port fields.
    #[no_mangle]
    pub unsafe extern "C" fn HWNET_CompareAdr(a: *const NetAdrC, b: *const NetAdrC) -> c_int {
        // SAFETY: copy only the address fields, disregarding caller padding.
        let (left, right) = unsafe { (endpoint(a), endpoint(b)) };
        (left.compare(&right) == 0) as c_int
    }

    /// `NET_AdrToString` -- into a `static char[64]`, as the C does, because
    /// callers print the returned pointer later.
    static mut ADR_STRING: [c_char; 64] = [0; 64];
    static mut BASE_STRING: [c_char; 64] = [0; 64];

    /// # Safety
    /// `a` has a readable IP and port. Serialize access to the static result,
    /// which is overwritten by the next full-address conversion.
    #[no_mangle]
    pub unsafe extern "C" fn HWNET_AdrToString(a: *const NetAdrC) -> *const c_char {
        // SAFETY: snapshot the input before touching the static output.
        let value = unsafe { endpoint(a) };
        // SAFETY: the driver owns this 64-byte buffer exclusively for the call.
        unsafe { value.format(&raw mut ADR_STRING) }
    }

    /// `NET_BaseAdrToString`
    ///
    /// # Safety
    /// `a` has a readable IP. Serialize use of the separate base-address
    /// result, which is overwritten on the next base conversion.
    #[no_mangle]
    pub unsafe extern "C" fn HWNET_BaseAdrToString(a: *const NetAdrC) -> *const c_char {
        let s = (&raw mut BASE_STRING).cast::<c_char>();
        // SAFETY: read only the four initialized octets.
        let [a, b, c, d] = unsafe { (*a).ip }.map(c_int::from);
        // SAFETY: four promoted unsigned octets need at most 16 bytes
        // including NUL; BASE_STRING provides 64.
        unsafe { sprintf(s, c"%i.%i.%i.%i".as_ptr(), a, b, c, d) };
        s
    }

    /// `NET_StringToAdr` -- "host", "host:port", "1.2.3.4" or "1.2.3.4:port".
    ///
    /// # Safety
    /// `s` is a C string and `a` supplies writable netadr_t storage.
    /// Serialize resolver use on the network thread.
    #[no_mangle]
    pub unsafe extern "C" fn HWNET_StringToAdr(s: *const c_char, a: *mut NetAdrC) -> c_int {
        // Keep the C's bounded copy, including its 127-byte truncation.
        let mut copy = [0 as c_char; 128];
        // SAFETY: the stack copy holds 127 bytes plus its existing NUL.
        unsafe { strncpy(copy.as_mut_ptr(), s, 127) };
        let port = match policy::split_port(&mut copy) {
            // SAFETY: the suffix always ends at or before the spare NUL.
            Some(i) => (unsafe { atoi(copy.as_ptr().add(i)) } as u16).to_be(),
            None => 0,
        };
        let ip = if (copy[0] as u8).is_ascii_digit() {
            // SAFETY: the host portion is NUL-terminated in stack storage.
            unsafe { sys::inet_addr(copy.as_ptr()) }
        } else {
            // SAFETY: copy stays live throughout the resolver call.
            let h = unsafe { sys::gethostbyname(copy.as_ptr()) };
            // SAFETY: short-circuit before dereferencing each nullable list level.
            if h.is_null() || unsafe { (*h).addresses.is_null() || (*(*h).addresses).is_null() } {
                return 0;
            }
            // SAFETY: copy the first IPv4 address before another lookup;
            // hostent does not require u32 alignment for its address bytes.
            unsafe { (*(*h).addresses).cast::<u32>().read_unaligned() }
        };
        // SAFETY: commit only a successful lookup, preserving the caller's pad.
        unsafe { store_address(a, ip, port) };
        1
    }

    //========================================================================
    // the transport
    //========================================================================

    /// # Safety
    /// `fmt` expects one %s. The network thread owns FROM and ADR_STRING.
    unsafe fn report_sender(fmt: &'static CStr) {
        // SAFETY: FROM is initialized even when a failed receive left it unchanged.
        let sender = unsafe { HWNET_AdrToString(&raw const FROM) };
        // SAFETY: the reporter consumes the static C string synchronously.
        unsafe { CON_Printf(PRINT_NORMAL, fmt.as_ptr(), sender) };
    }

    /// `NET_GetPacket`
    ///
    /// # Safety
    /// The network thread owns the initialized transport and codec. Do not
    /// retain borrows of FROM, MESSAGE or packet storage over this call.
    #[no_mangle]
    pub unsafe extern "C" fn HWNET_GetPacket() -> c_int {
        let mut from = sys::SockAddrIn::default();

        // SAFETY: the scratch array exceeds MAX_UDP_PACKET and the separate
        // source address is writable. recvfrom retains neither pointer.
        let ret = unsafe {
            sys::recv_from(NET_SOCKET, (&raw mut HUFFBUFF).cast(), MAX_UDP_PACKET as c_int, &mut from)
        };

        if ret == sys::SOCKET_ERROR {
            // SAFETY: snapshot this thread's socket error before diagnostics.
            let (err, blocked, refused) = unsafe {
                (sys::last_error(), sys::EWOULDBLOCK_ERR, sys::ECONNREFUSED_ERR)
            };
            if err == blocked {
                return 0;
            }
            if err == refused {
                // SAFETY: one static name for the single %s.
                unsafe { CON_Printf(PRINT_NORMAL, c"%s: Connection refused\n".as_ptr(), c"NET_GetPacket".as_ptr()) };
                return 0;
            }
            #[cfg(windows)]
            {
                // SAFETY: immutable Winsock codes from the native shim.
                let (too_big, reset) = unsafe { (sys::EMSGSIZE_ERR, sys::ECONNRESET_ERR) };
                if err == too_big {
                    // SAFETY: on failed receives, report the previous sender.
                    unsafe { report_sender(c"Oversize packet from %s\n") };
                    return 0;
                }
                if err == reset {
                    // SAFETY: the single %s uses the previous sender.
                    unsafe { report_sender(c"Connection reset by peer %s\n") };
                    return 0;
                }
            }
            // SAFETY: both the operation name and error are live C strings.
            unsafe { Sys_Error(c"%s: %s".as_ptr(), c"NET_GetPacket".as_ptr(), sys::error_string(err)) };
        }

        // SAFETY: publish the new sender before either size check, just as
        // the C transport does, without borrowing it across diagnostics.
        unsafe { store_address(&raw mut FROM, from.sin_addr, from.sin_port) };

        if policy::truncated(ret) {
            // SAFETY: the single %s uses the newly published sender.
            unsafe { report_sender(c"Oversize packet from %s\n") };
            return 0;
        }

        // SAFETY: the network thread owns this cumulative compressed byte count.
        unsafe { LAST_COMP_MESSAGE_SIZE = LAST_COMP_MESSAGE_SIZE.wrapping_add(ret) };

        let mut outlen = ret;
        // SAFETY: recvfrom initialized ret bytes, the destination has the
        // advertised capacity, and the two static arrays do not overlap.
        unsafe {
            HuffDecode(
                (&raw const HUFFBUFF).cast(),
                (&raw mut NET_MESSAGE_BUFFER).cast(),
                ret,
                &mut outlen,
                MAX_UDP_PACKET as c_int,
            )
        };
        if policy::oversized(outlen) {
            // SAFETY: use the current sender without publishing a bad cursize.
            unsafe { report_sender(c"Oversize compressed data from %s\n") };
            return 0;
        }

        // SAFETY: only a fitting decoded packet advances the shared sizebuf.
        unsafe { MESSAGE.cursize = outlen };
        outlen
    }

    /// `NET_SendPacket`
    ///
    /// # Safety
    /// The network thread owns the initialized socket and codec. `to` has
    /// readable IP and port fields. `data` supplies `length` nonnegative
    /// bytes of a protocol packet (at most MAX_UDP_PACKET), outside HUFFBUFF.
    #[no_mangle]
    pub unsafe extern "C" fn HWNET_SendPacket(length: c_int, data: *mut c_void, to: *const NetAdrC) {
        // SAFETY: snapshot the destination before invoking the encoder.
        let dest = unsafe { endpoint(to) };
        let mut addr = sys::SockAddrIn::default();
        // SAFETY: this stack address uses the shim's native sockaddr layout.
        unsafe { sys::set_inet_family(&mut addr) };
        addr.sin_addr = u32::from_ne_bytes(dest.ip);
        addr.sin_port = dest.port;
        let mut outlen: c_int = 0;

        // SAFETY: the 64 KiB scratch array covers even four encoded bytes
        // per input byte plus the header and does not overlap the input.
        unsafe { HuffEncode(data.cast(), (&raw mut HUFFBUFF).cast(), length, &mut outlen) };

        // SAFETY: the codec initialized outlen bytes and addr lives through sendto.
        let ret = unsafe {
            sys::send_to(NET_SOCKET, (&raw const HUFFBUFF).cast(), outlen, &addr)
        };
        if ret == sys::SOCKET_ERROR {
            // SAFETY: read the thread's socket error before any reporting.
            let (err, blocked, refused) = unsafe {
                (sys::last_error(), sys::EWOULDBLOCK_ERR, sys::ECONNREFUSED_ERR)
            };
            if err == blocked {
                return;
            }
            if err == refused {
                // SAFETY: one static name for the single %s.
                unsafe { CON_Printf(PRINT_NORMAL, c"%s: Connection refused\n".as_ptr(), c"NET_SendPacket".as_ptr()) };
                return;
            }
            // SAFETY: the operation name and socket error match the two %s fields.
            unsafe { CON_Printf(PRINT_NORMAL, c"%s ERROR: %s\n".as_ptr(),
                c"NET_SendPacket".as_ptr(), sys::error_string(err)) };
        }
    }

    /// `NET_CheckReadTimeout`
    ///
    /// # Safety
    /// Serialize polling with transport startup, I/O and shutdown.
    #[no_mangle]
    pub unsafe extern "C" fn HWNET_CheckReadTimeout(sec: c_long, usec: c_long) -> c_int {
        // SAFETY: snapshot the network thread's socket without borrowing it.
        let fd = unsafe { NET_SOCKET };
        // SAFETY: the shim owns the fd_set and validates the socket index.
        unsafe { NetUDP_WaitReadable(fd, sec, usec) }
    }

    /// # Safety
    /// Called immediately after a socket failure on the host thread; `fmt`
    /// expects two %s arguments: the operation and the platform error.
    unsafe fn socket_failure(fmt: &'static CStr, operation: &'static CStr) -> ! {
        // SAFETY: obtain this thread's socket error before dispatching Sys_Error.
        let reason = unsafe { sys::error_string(sys::last_error()) };
        // SAFETY: both strings are live through the fatal diagnostic.
        unsafe { Sys_Error(fmt.as_ptr(), operation.as_ptr(), reason) }
    }

    /// `UDP_OpenSocket`
    ///
    /// # Safety
    /// The host thread has initialized sockets, console and startup argv.
    unsafe fn udp_open_socket(port: c_int) -> sys::Socket {
        // SAFETY: the host has started the platform socket subsystem.
        let newsocket = unsafe { sys::open_socket() };
        if newsocket == sys::INVALID_SOCKET {
            // SAFETY: socket just failed; the format takes two C strings.
            unsafe { socket_failure(c"%s: socket: %s", c"UDP_OpenSocket") };
        }

        // SAFETY: the new socket is still exclusively owned here.
        if !unsafe { sys::set_nonblocking(newsocket) } {
            // SAFETY: preserve the ioctl error in the two-string diagnostic.
            unsafe { socket_failure(c"%s: ioctl FIONBIO: %s", c"UDP_OpenSocket") };
        }

        let mut address = sys::SockAddrIn::default();
        // SAFETY: the native shim describes this stack address's layout.
        unsafe { sys::set_inet_family(&mut address) };

        // `-ip` / `-bindip`, through the same COM_CheckParm the C uses.
        // SAFETY: host argv is live; the option is NUL-terminated.
        let mut i = unsafe { COM_CheckParm(c"-ip".as_ptr()) };
        if i == 0 {
            // SAFETY: query the fallback option against the same live argv.
            i = unsafe { COM_CheckParm(c"-bindip".as_ptr()) };
        }
        // SAFETY: the host publishes the layout-checked startup prefix.
        let (argc, argv) = unsafe { ((*host_parms).argc, (*host_parms).argv) };
        if i != 0 && i < argc - 1 {
            // SAFETY: a found option is positive and has a following argv entry.
            let arg = unsafe { *argv.add((i + 1) as usize) };
            // SAFETY: the argument is a stable, terminated startup string.
            address.sin_addr = unsafe { sys::inet_addr(arg) };
            if address.sin_addr == 0xffff_ffff {
                // SAFETY: arg remains valid for the fatal diagnostic.
                unsafe { Sys_Error(c"%s is not a valid IP address".as_ptr(), arg) };
            }
            // SAFETY: consume inet_ntoa's string before another conversion.
            unsafe { CON_Printf(PRINT_NORMAL, c"Binding to IP Interface Address of %s\n".as_ptr(),
                sys::inet_ntoa(address.sin_addr)) };
        }

        address.sin_port = policy::bind_port(port);

        // SAFETY: the complete address is initialized and the socket is ours.
        if !unsafe { sys::bind_socket(newsocket, &address) } {
            // SAFETY: bind just failed; the format takes two strings.
            unsafe { socket_failure(c"%s: bind: %s", c"UDP_OpenSocket") };
        }

        newsocket
    }

    /// `NET_GetLocalAddress` -- `static` in the C, so private here.
    ///
    /// # Safety
    /// The network thread owns the bound socket, LOCAL and result strings.
    unsafe fn net_get_local_address() {
        let mut buff = [0 as c_char; MAXHOSTNAMELEN];
        let mut address = sys::SockAddrIn::default();

        // SAFETY: the stack buffer length fits both platform ABIs.
        if !unsafe { sys::host_name(&mut buff) } {
            // SAFETY: report the just-failed query with the two-string format.
            unsafe { socket_failure(c"%s: gethostname: %s", c"NET_GetLocalAddress") };
        }
        buff[MAXHOSTNAMELEN - 1] = 0;

        // SAFETY: buff is terminated and LOCAL is writable throughout lookup.
        unsafe { HWNET_StringToAdr(buff.as_ptr(), &raw mut LOCAL) };

        // SAFETY: the initialized socket is live; address is a full sockaddr.
        if !unsafe { sys::get_sock_name(NET_SOCKET, &mut address) } {
            // SAFETY: report the just-failed query with the two-string format.
            unsafe { socket_failure(c"%s: getsockname: %s", c"NET_GetLocalAddress") };
        }
        // SAFETY: publish the actual bound port even if lookup failed.
        unsafe { LOCAL.port = address.sin_port };

        // SAFETY: LOCAL is initialized and the driver owns ADR_STRING.
        let text = unsafe { HWNET_AdrToString(&raw const LOCAL) };
        // SAFETY: consume the returned string before the next conversion.
        unsafe { CON_Printf(PRINT_SAFE, c"IP address %s\n".as_ptr(), text) };
    }

    /// `NET_Init`
    ///
    /// # Safety
    /// Run on the host thread with live startup argv and console. The
    /// transport globals and message storage must not be borrowed.
    #[no_mangle]
    pub unsafe extern "C" fn HWNET_Init(port: c_int) {
        #[cfg(windows)]
        {
            // SAFETY: the native shim owns WSADATA and the startup call.
            let err = unsafe { NetUDP_Startup() };
            if err != 0 {
                // SAFETY: use the startup return code, not WSAGetLastError.
                unsafe { Sys_Error(c"Winsock initialization failed (%s)".as_ptr(),
                    sys::error_string(err)) };
            }
        }

        // SAFETY: socket startup succeeded and argv is live.
        let fd = unsafe { udp_open_socket(port) };
        // SAFETY: publish the single transport handle before address queries.
        unsafe { NET_SOCKET = fd };

        // SAFETY: message and backing storage are distinct driver globals;
        // the backing array outlives the sizebuf and has exactly this capacity.
        unsafe {
            SZ_Init(&raw mut MESSAGE, (&raw mut NET_MESSAGE_BUFFER).cast(), MAX_UDP_PACKET as c_int)
        };

        // SAFETY: the bound socket is published and this thread owns LOCAL.
        unsafe { net_get_local_address() };

        // SAFETY: install the loopback value before announcing success.
        unsafe { LOOPBACK = NetAdrC { ip: [127, 0, 0, 1], port: 0, pad: 0 } };

        // SAFETY: the fixed status line has no conversion arguments.
        unsafe { CON_Printf(PRINT_SAFE, c"UDP Initialized\n".as_ptr()) };
    }

    /// `NET_Shutdown`
    ///
    /// # Safety
    /// The host thread is finished using this transport and owns its startup
    /// reference on Winsock.
    #[no_mangle]
    pub unsafe extern "C" fn HWNET_Shutdown() {
        // SAFETY: only the host thread accesses the transport handle.
        let fd = unsafe { NET_SOCKET };
        if fd != sys::INVALID_SOCKET {
            // SAFETY: release only a handle owned by the transport.
            unsafe { sys::close_socket(fd) };
            // SAFETY: disarm the closed slot before platform cleanup.
            unsafe { NET_SOCKET = sys::INVALID_SOCKET };
        }
        #[cfg(windows)]
        // SAFETY: match the transport's own successful Winsock startup.
        unsafe { WSACleanup() };
    }
} // mod imp

#[cfg(any(unix, windows))]
pub use imp::*;
