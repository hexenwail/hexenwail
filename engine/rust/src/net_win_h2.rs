// SPDX-License-Identifier: GPL-2.0-or-later
// Windows-specific paths from engine/hexen2/net_wins.c.
// Copyright (C) 1996-1997  Id Software, Inc.
// Copyright (C) 2026 Hexenwail contributors.

#![deny(unsafe_op_in_unsafe_fn)]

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

#[forbid(unsafe_code)]
fn lookup_expired(now: f64, start: f64) -> bool {
    now - start > 2.0
}

/// # Safety
/// Acquire and release Winsock references only on the engine thread.
pub(crate) unsafe fn startup() -> bool {
    // SAFETY: engine-thread ownership serializes the reference count.
    let refs = unsafe { winsock_initialized };
    if refs == -1 { return false; }
    if refs == 0 {
        // SAFETY: this is the first reference; the shim owns WSADATA.
        let err = unsafe { H2UDP_Startup() };
        if err != 0 {
            // SAFETY: publish sticky failure before calling the console.
            unsafe { winsock_initialized = -1 };
            // SAFETY: the shim's message is a C string consumed immediately.
            unsafe { CON_Printf(4, c"Winsock initialization failed (%s)\n".as_ptr(), sys::error_string(err)) };
            return false;
        }
    }
    // SAFETY: startup succeeded or another engine reference is live.
    unsafe { winsock_initialized += 1 };
    true
}

/// # Safety
/// Release a successful startup on the owning engine thread.
pub(crate) unsafe fn cleanup() {
    // SAFETY: the caller owns a live reference and serializes the count.
    let remaining = unsafe {
        winsock_initialized -= 1;
        winsock_initialized
    };
    if remaining == 0 {
        // SAFETY: pair the first startup with the last release.
        unsafe { WSACleanup() };
    }
}

/// FARPROC returns INT_PTR, not BOOL.
///
/// # Safety
/// Called on the resolving thread only while the legacy hook is installed.
#[no_mangle]
pub unsafe extern "system" fn H2UDP_BlockingHook() -> isize {
    // SAFETY: installation guarantees a live immutable legacy hook table
    // and a start time on this thread. Pumping may dispatch engine code.
    let (now, start, hooks) = unsafe { (Sys_DoubleTime(), BLOCK_TIME, H2UDP_Hooks) };
    if lookup_expired(now, start) {
        // SAFETY: Winsock is in the blocking operation that called us.
        unsafe { ((*hooks).cancel)() };
        return 0;
    }
    // SAFETY: dispatch through the installed table without borrowing engine state.
    unsafe { ((*hooks).pump)() as isize }
}

/// # Safety
/// Winsock is active on the engine thread. `name` stays NUL-terminated
/// through message dispatch. Consume the result before another host lookup.
pub(crate) unsafe fn resolve_local(name: *const c_char) -> (*mut HostEnt, c_int) {
    // SAFETY: the shim supplies a process-lifetime table or null (Winsock 2).
    let hooks = unsafe { H2UDP_Hooks };
    if !hooks.is_null() {
        // SAFETY: record the start before installing the thread's blocking hook.
        unsafe { BLOCK_TIME = Sys_DoubleTime() };
        // SAFETY: the legacy table is non-null; do not borrow it across dispatch.
        unsafe { ((*hooks).install)() };
    }
    // SAFETY: name is stable even when the hook pumps messages.
    let host = unsafe { sys::gethostbyname(name) };
    // SAFETY: capture this thread's lookup error before unhooking can change it.
    let err = unsafe { sys::last_error() };
    if !hooks.is_null() {
        // SAFETY: balance the installation on the same thread.
        unsafe { ((*hooks).remove)() };
    }
    (host, err)
}

/// # Safety
/// `fd` is INVALID_SOCKET or the engine's live nonblocking accept socket.
pub(crate) unsafe fn check_new_connections(fd: Socket) -> Socket {
    if fd == INVALID_SOCKET { return INVALID_SOCKET; }
    // A zero-byte datagram still counts. Don't consume it or clear a 4 KiB
    // scratch buffer every time the server polls.
    let mut buf = MaybeUninit::<[u8; 4096]>::uninit();
    // SAFETY: the stack allocation covers the full peek; no byte is read here.
    let result = unsafe { sys::peek(fd, buf.as_mut_ptr().cast(), 4096, H2UDP_MSG_PEEK) };
    if result == SOCKET_ERROR {
        INVALID_SOCKET
    } else {
        fd
    }
}
