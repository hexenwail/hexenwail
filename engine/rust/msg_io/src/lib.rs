// SPDX-License-Identifier: GPL-2.0-or-later
// Test-only host for the same two modules linked into all three engines.

use std::ffi::{c_char, c_int, c_uint, c_void};

include!(concat!(env!("OUT_DIR"), "/shared_abi.rs"));

#[path = "../../src/msg_io.rs"]
pub mod msg_io;
#[path = "../../src/sizebuf.rs"]
pub mod sizebuf;

#[no_mangle]
pub static mut net_message: sizebuf::SizeBufC = unsafe { std::mem::zeroed() };

// All buffers use caller storage. Overflow or allocation fails the test.
// Only the fixed prefix of the engine's variadic callbacks is needed.
#[no_mangle]
pub extern "C" fn Sys_Error(_: *const c_char) -> ! {
    std::process::abort()
}

#[no_mangle]
pub extern "C" fn CON_Printf(_: c_uint, _: *const c_char) {
    std::process::abort()
}

#[no_mangle]
pub extern "C" fn Hunk_AllocName(_: c_int, _: *const c_char) -> *mut c_void {
    std::process::abort()
}
