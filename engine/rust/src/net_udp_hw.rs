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
//    One Rust module cannot export both name sets conditionally, so the split
//    is: **this module exports the `HWNET_*` names, which are unambiguous
//    everywhere** (nothing else in the tree defines them), and the per-target
//    shim engine/rust/net_udp_hw_target.c owns the C-visible storage under the
//    name each target's C expects and, in hwsv, the plain `NET_*` wrappers that
//    forward here.  The module reaches the storage through the shim's
//    accessors rather than naming it, so each global has exactly one
//    definition per target.
//
// 2. **The exported globals are storage, not logic.**  `net_message`,
//    `net_from`, `net_local_adr` and `net_loopback_adr` are read directly by C
//    (`net_chan.c`, `sv_send.c`, `sv_ccmds.c`, the message reader), so the shim
//    owns them.  `net_socket`, `huffbuff` and `net_message_buffer` are `static`
//    in the C and stay private here.
//
// 3. **The browser build does not contain this transport.**  net_udp.c is
//    compiled into hexenwail and hwsv only -- never h2ded, never Emscripten --
//    so on wasm32 this module compiles to nothing and nothing references it.
//    The `imp` module below is gated accordingly rather than shipping stubs
//    that would pretend to send.
//
// Socket primitives and the target ABI live in net_udp_socket. The HW shim
// supplies the native fd_set/timeval operation and Winsock startup storage.

#[cfg(any(unix, windows))]
mod imp {
    use core::ffi::{c_char, c_int, c_long, c_uint, c_void};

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

    extern "C" {
        /// The shim's accessors for the C-visible globals.  Naming them here
        /// would put a second definition in whichever target does not expect
        /// it -- see the module header.
        fn NetUDP_TargetMessageBuf() -> *mut SizeBufC;
        fn NetUDP_TargetFrom() -> *mut NetAdrC;
        fn NetUDP_TargetLocalAdr() -> *mut NetAdrC;
        fn NetUDP_TargetLoopbackAdr() -> *mut NetAdrC;

        fn NetUDP_WaitReadable(fd: sys::Socket, sec: c_long, usec: c_long) -> c_int;
        #[cfg(windows)]
        fn NetUDP_Startup() -> c_int;

        /// The Rust sizebuf port.
        fn SZ_Init(buf: *mut SizeBufC, data: *mut u8, length: c_int);

        /// The Rust Huffman port: every packet is decoded on the way in and
        /// encoded on the way out.
        fn HuffDecode(
            in_: *const u8,
            out: *mut u8,
            inlen: c_int,
            outlen: *mut c_int,
            maxlen: c_int,
        );
        fn HuffEncode(in_: *const u8, out: *mut u8, inlen: c_int, outlen: *mut c_int);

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

    /// `NetadrToSockadr`
    unsafe fn netadr_to_sockadr(a: *const NetAdrC, s: &mut sys::SockAddrIn) {
        *s = core::mem::zeroed();
        sys::set_inet_family(s);
        core::ptr::copy_nonoverlapping(a.cast::<u8>(), &mut s.sin_addr as *mut u32 as *mut u8, 4);
        s.sin_port = (*a).port;
    }

    /// `SockadrToNetadr`
    unsafe fn sockadr_to_netadr(s: &sys::SockAddrIn, a: *mut NetAdrC) {
        core::ptr::copy_nonoverlapping(
            &s.sin_addr as *const u32 as *const u8,
            (*a).ip.as_mut_ptr(),
            4,
        );
        (*a).port = s.sin_port;
    }

    /// `NET_CompareBaseAdr` -- the four address bytes, no port.
    #[no_mangle]
    pub unsafe extern "C" fn HWNET_CompareBaseAdr(a: *const NetAdrC, b: *const NetAdrC) -> c_int {
        ((*a).ip == (*b).ip) as c_int
    }

    /// `NET_CompareAdr` -- address and port.
    #[no_mangle]
    pub unsafe extern "C" fn HWNET_CompareAdr(a: *const NetAdrC, b: *const NetAdrC) -> c_int {
        ((*a).ip == (*b).ip && (*a).port == (*b).port) as c_int
    }

    /// `NET_AdrToString` -- into a `static char[64]`, as the C does, because
    /// callers print the returned pointer later.
    static mut ADR_STRING: [c_char; 64] = [0; 64];
    static mut BASE_STRING: [c_char; 64] = [0; 64];

    #[no_mangle]
    pub unsafe extern "C" fn HWNET_AdrToString(a: *const NetAdrC) -> *const c_char {
        let s = (&raw mut ADR_STRING).cast::<c_char>();
        // Ports are stored in network order, so ntohs is what makes this print
        // as a port number.
        sprintf(
            s,
            c"%i.%i.%i.%i:%i".as_ptr(),
            (*a).ip[0] as c_int,
            (*a).ip[1] as c_int,
            (*a).ip[2] as c_int,
            (*a).ip[3] as c_int,
            u16::from_be((*a).port) as c_int,
        );
        s
    }

    /// `NET_BaseAdrToString`
    #[no_mangle]
    pub unsafe extern "C" fn HWNET_BaseAdrToString(a: *const NetAdrC) -> *const c_char {
        let s = (&raw mut BASE_STRING).cast::<c_char>();
        sprintf(
            s,
            c"%i.%i.%i.%i".as_ptr(),
            (*a).ip[0] as c_int,
            (*a).ip[1] as c_int,
            (*a).ip[2] as c_int,
            (*a).ip[3] as c_int,
        );
        s
    }

    /// `NET_StringToAdr` -- "host", "host:port", "1.2.3.4" or "1.2.3.4:port".
    ///
    /// The C walks the whole copy looking for ':' and takes the last one (the
    /// loop does not break), so "a:b:c" splits on the final colon.  That is
    /// kept.
    #[no_mangle]
    pub unsafe extern "C" fn HWNET_StringToAdr(s: *const c_char, a: *mut NetAdrC) -> c_int {
        let mut sadr: sys::SockAddrIn = core::mem::zeroed();
        let mut copy = [0 as c_char; 128];

        sys::set_inet_family(&mut sadr);
        sadr.sin_port = 0;

        strncpy(copy.as_mut_ptr(), s, 127);
        copy[127] = 0;

        let mut i = 0usize;
        while copy[i] != 0 {
            if copy[i] == b':' as c_char {
                copy[i] = 0;
                sadr.sin_port = (atoi(copy.as_ptr().add(i + 1)) as u16).to_be();
            }
            i += 1;
        }

        if (copy[0] as u8).is_ascii_digit() {
            sadr.sin_addr = sys::inet_addr(copy.as_ptr());
        } else {
            let h = sys::gethostbyname(copy.as_ptr());
            if h.is_null() || (*h).addresses.is_null() || (*(*h).addresses).is_null() {
                return 0;
            }
            sadr.sin_addr = (*(*h).addresses).cast::<u32>().read_unaligned();
        }

        sockadr_to_netadr(&sadr, a);
        1
    }

    //========================================================================
    // the transport
    //========================================================================

    /// `NET_GetPacket`
    #[no_mangle]
    pub unsafe extern "C" fn HWNET_GetPacket() -> c_int {
        let mut from: sys::SockAddrIn = core::mem::zeroed();

        let ret = sys::recv_from(
            NET_SOCKET,
            (&raw mut HUFFBUFF).cast::<u8>(),
            MAX_UDP_PACKET as c_int,
            &mut from,
        );

        if ret == sys::SOCKET_ERROR {
            let err = sys::last_error();
            if err == sys::EWOULDBLOCK_ERR {
                return 0;
            }
            if err == sys::ECONNREFUSED_ERR {
                CON_Printf(
                    PRINT_NORMAL,
                    c"%s: Connection refused\n".as_ptr(),
                    c"NET_GetPacket".as_ptr(),
                );
                return 0;
            }
            #[cfg(windows)]
            {
                if err == sys::EMSGSIZE_ERR {
                    CON_Printf(
                        PRINT_NORMAL,
                        c"Oversize packet from %s\n".as_ptr(),
                        HWNET_AdrToString(NetUDP_TargetFrom()),
                    );
                    return 0;
                }
                if err == sys::ECONNRESET_ERR {
                    CON_Printf(
                        PRINT_NORMAL,
                        c"Connection reset by peer %s\n".as_ptr(),
                        HWNET_AdrToString(NetUDP_TargetFrom()),
                    );
                    return 0;
                }
            }
            Sys_Error(
                c"%s: %s".as_ptr(),
                c"NET_GetPacket".as_ptr(),
                sys::error_string(err),
            );
        }

        sockadr_to_netadr(&from, NetUDP_TargetFrom());

        if ret as usize == MAX_UDP_PACKET {
            CON_Printf(
                PRINT_NORMAL,
                c"Oversize packet from %s\n".as_ptr(),
                HWNET_AdrToString(NetUDP_TargetFrom()),
            );
            return 0;
        }

        LAST_COMP_MESSAGE_SIZE += ret;

        let mut outlen = ret;
        HuffDecode(
            (&raw const HUFFBUFF).cast::<u8>(),
            (&raw mut NET_MESSAGE_BUFFER).cast::<u8>(),
            ret,
            &mut outlen,
            MAX_UDP_PACKET as c_int,
        );
        if outlen as usize > MAX_UDP_PACKET {
            CON_Printf(
                PRINT_NORMAL,
                c"Oversize compressed data from %s\n".as_ptr(),
                HWNET_AdrToString(NetUDP_TargetFrom()),
            );
            return 0;
        }

        (*NetUDP_TargetMessageBuf()).cursize = outlen;
        outlen
    }

    /// `NET_SendPacket`
    #[no_mangle]
    pub unsafe extern "C" fn HWNET_SendPacket(length: c_int, data: *mut c_void, to: *const NetAdrC) {
        let mut addr: sys::SockAddrIn = core::mem::zeroed();
        let mut outlen: c_int = 0;

        netadr_to_sockadr(to, &mut addr);
        HuffEncode(
            data.cast::<u8>(),
            (&raw mut HUFFBUFF).cast::<u8>(),
            length,
            &mut outlen,
        );

        let ret = sys::send_to(
            NET_SOCKET,
            (&raw const HUFFBUFF).cast::<u8>(),
            outlen,
            &addr,
        );
        if ret == sys::SOCKET_ERROR {
            let err = sys::last_error();
            if err == sys::EWOULDBLOCK_ERR {
                return;
            }
            if err == sys::ECONNREFUSED_ERR {
                CON_Printf(
                    PRINT_NORMAL,
                    c"%s: Connection refused\n".as_ptr(),
                    c"NET_SendPacket".as_ptr(),
                );
                return;
            }
            CON_Printf(
                PRINT_NORMAL,
                c"%s ERROR: %s\n".as_ptr(),
                c"NET_SendPacket".as_ptr(),
                sys::error_string(err),
            );
        }
    }

    /// `NET_CheckReadTimeout`
    #[no_mangle]
    pub unsafe extern "C" fn HWNET_CheckReadTimeout(sec: c_long, usec: c_long) -> c_int {
        NetUDP_WaitReadable(NET_SOCKET, sec, usec)
    }

    /// `UDP_OpenSocket`
    unsafe fn udp_open_socket(port: c_int) -> sys::Socket {
        let newsocket = sys::open_socket();
        if newsocket == sys::INVALID_SOCKET {
            let err = sys::last_error();
            Sys_Error(
                c"%s: socket: %s".as_ptr(),
                c"UDP_OpenSocket".as_ptr(),
                sys::error_string(err),
            );
        }

        if !sys::set_nonblocking(newsocket) {
            let err = sys::last_error();
            Sys_Error(
                c"%s: ioctl FIONBIO: %s".as_ptr(),
                c"UDP_OpenSocket".as_ptr(),
                sys::error_string(err),
            );
        }

        let mut address: sys::SockAddrIn = core::mem::zeroed();
        sys::set_inet_family(&mut address);

        // `-ip` / `-bindip`, through the same COM_CheckParm the C uses.
        let mut i = COM_CheckParm(c"-ip".as_ptr());
        if i == 0 {
            i = COM_CheckParm(c"-bindip".as_ptr());
        }
        let argc = (*host_parms).argc;
        let argv = (*host_parms).argv;
        if i != 0 && i < argc - 1 {
            let arg = *argv.add((i + 1) as usize);
            address.sin_addr = sys::inet_addr(arg);
            if address.sin_addr == 0xffff_ffff {
                Sys_Error(c"%s is not a valid IP address".as_ptr(), arg);
            }
            CON_Printf(
                PRINT_NORMAL,
                c"Binding to IP Interface Address of %s\n".as_ptr(),
                sys::inet_ntoa(address.sin_addr),
            );
        } else {
            address.sin_addr = 0; /* INADDR_ANY */
        }

        if port == PORT_ANY {
            address.sin_port = 0;
        } else {
            address.sin_port = (port as u16).to_be();
        }

        if !sys::bind_socket(newsocket, &address) {
            let err = sys::last_error();
            Sys_Error(
                c"%s: bind: %s".as_ptr(),
                c"UDP_OpenSocket".as_ptr(),
                sys::error_string(err),
            );
        }

        newsocket
    }

    /// `NET_GetLocalAddress` -- `static` in the C, so private here.
    unsafe fn net_get_local_address() {
        let mut buff = [0 as c_char; MAXHOSTNAMELEN];
        let mut address: sys::SockAddrIn = core::mem::zeroed();

        if !sys::host_name(&mut buff) {
            let err = sys::last_error();
            Sys_Error(
                c"%s: gethostname: %s".as_ptr(),
                c"NET_GetLocalAddress".as_ptr(),
                sys::error_string(err),
            );
        }
        buff[MAXHOSTNAMELEN - 1] = 0;

        HWNET_StringToAdr(buff.as_ptr(), NetUDP_TargetLocalAdr());

        if !sys::get_sock_name(NET_SOCKET, &mut address) {
            let err = sys::last_error();
            Sys_Error(
                c"%s: getsockname: %s".as_ptr(),
                c"NET_GetLocalAddress".as_ptr(),
                sys::error_string(err),
            );
        }
        (*NetUDP_TargetLocalAdr()).port = address.sin_port;

        CON_Printf(
            PRINT_SAFE,
            c"IP address %s\n".as_ptr(),
            HWNET_AdrToString(NetUDP_TargetLocalAdr()),
        );
    }

    /// `NET_Init`
    #[no_mangle]
    pub unsafe extern "C" fn HWNET_Init(port: c_int) {
        #[cfg(windows)]
        {
            let err = NetUDP_Startup();
            if err != 0 {
                Sys_Error(
                    c"Winsock initialization failed (%s)".as_ptr(),
                    sys::error_string(err),
                );
            }
        }

        // the single socket used for all communication
        NET_SOCKET = udp_open_socket(port);

        // the message buffer, and the sizebuf that reads out of it
        SZ_Init(
            NetUDP_TargetMessageBuf(),
            (&raw mut NET_MESSAGE_BUFFER).cast::<u8>(),
            MAX_UDP_PACKET as c_int,
        );

        net_get_local_address();

        NetUDP_TargetLoopbackAdr().write(NetAdrC { ip: [127, 0, 0, 1], port: 0, pad: 0 });

        CON_Printf(PRINT_SAFE, c"UDP Initialized\n".as_ptr());
    }

    /// `NET_Shutdown`
    #[no_mangle]
    pub unsafe extern "C" fn HWNET_Shutdown() {
        if NET_SOCKET != sys::INVALID_SOCKET {
            sys::close_socket(NET_SOCKET);
            NET_SOCKET = sys::INVALID_SOCKET;
        }
        #[cfg(windows)]
        WSACleanup();
    }
} // mod imp

#[cfg(any(unix, windows))]
pub use imp::*;
