// SPDX-License-Identifier: GPL-2.0-or-later
// Windows-specific paths from engine/hexen2/net_wins.c.
// Copyright (C) 1996-1997  Id Software, Inc.
// Copyright (C) 2026 Hexenwail contributors.

use crate::net_udp_socket::{self as sys, HostEnt, Socket, INVALID_SOCKET, SOCKET_ERROR};
use core::ffi::{c_char, c_int};
use core::mem::MaybeUninit;

// Only the legacy Winsock headers expose the blocking-hook API. The target
// supplies a null table with Winsock 2, where lookup needs no message pump.
#[repr(C)]
struct BlockingHooks {
    install: unsafe extern "C" fn(),
    remove: unsafe extern "C" fn(),
    cancel: unsafe extern "C" fn(),
    pump: unsafe extern "C" fn() -> c_int,
}

extern "C" {
    fn H2UDP_Startup() -> c_int;
    static H2UDP_Hooks: *const BlockingHooks;
    static H2UDP_MSG_PEEK: c_int;
    fn Sys_DoubleTime() -> f64;
    fn CON_Printf(flags: u32, fmt: *const c_char, ...);
}

extern "system" {
    fn WSACleanup() -> c_int;
}

#[no_mangle]
pub static mut winsock_initialized: c_int = 0;
static mut BLOCK_TIME: f64 = 0.0;

pub(crate) unsafe fn startup() -> bool {
    if winsock_initialized == -1 { return false; }
    if winsock_initialized == 0 {
        let err = H2UDP_Startup();
        if err != 0 {
            winsock_initialized = -1;
            CON_Printf(4, c"Winsock initialization failed (%s)\n".as_ptr(), sys::error_string(err));
            return false;
        }
    }
    winsock_initialized += 1;
    true
}

pub(crate) unsafe fn cleanup() {
    winsock_initialized -= 1;
    if winsock_initialized == 0 { WSACleanup(); }
}

// FARPROC returns INT_PTR, not BOOL. Only invoked while the hook is installed.
#[no_mangle]
pub unsafe extern "system" fn H2UDP_BlockingHook() -> isize {
    if Sys_DoubleTime() - BLOCK_TIME > 2.0 {
        ((*H2UDP_Hooks).cancel)();
        return 0;
    }
    ((*H2UDP_Hooks).pump)() as isize
}

pub(crate) unsafe fn resolve_local(name: *const c_char) -> (*mut HostEnt, c_int) {
    let hooks = H2UDP_Hooks.as_ref();
    if let Some(api) = hooks {
        BLOCK_TIME = Sys_DoubleTime();
        (api.install)();
    }
    let host = sys::gethostbyname(name);
    // Unhooking may overwrite the lookup's Winsock error.
    let err = sys::last_error();
    if let Some(api) = hooks { (api.remove)(); }
    (host, err)
}

pub(crate) unsafe fn check_new_connections(fd: Socket) -> Socket {
    if fd == INVALID_SOCKET { return INVALID_SOCKET; }
    // A zero-byte datagram still counts. Don't consume it or clear a 4 KiB
    // scratch buffer every time the server polls.
    let mut buf = MaybeUninit::<[u8; 4096]>::uninit();
    if sys::peek(fd, buf.as_mut_ptr().cast(), 4096, H2UDP_MSG_PEEK) == SOCKET_ERROR {
        INVALID_SOCKET
    } else {
        fd
    }
}
