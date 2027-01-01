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

// All buffers use caller storage. Only the rollover test permits overflow.
// Only the fixed prefix of the engine's variadic callbacks is needed.
#[no_mangle]
pub extern "C" fn Sys_Error(_: *const c_char) -> ! {
    std::process::abort()
}

#[cfg(test)]
thread_local! {
    static POSITION: std::cell::Cell<[f32; 3]> = const { std::cell::Cell::new([1., 2., 3.]) };
}

#[no_mangle]
pub extern "C" fn CON_Printf(_: c_uint, _: *const c_char) {
    #[cfg(test)]
    POSITION.set([4., 5., 6.]);
    #[cfg(not(test))]
    std::process::abort()
}

#[no_mangle]
pub extern "C" fn Hunk_AllocName(_: c_int, _: *const c_char) -> *mut c_void {
    std::process::abort()
}

#[test]
fn coords_across_overflow() {
    let mut data = [0; 4];
    let mut msg = sizebuf::SizeBufC {
        allowoverflow: 1,
        overflowed: 0,
        data: data.as_mut_ptr(),
        maxsize: 4,
        cursize: 2,
        name: std::ptr::null(),
    };
    // X fills the buffer. Y is fetched before its reservation triggers
    // CON_Printf, Z after it. Only Y and Z survive the reset.
    POSITION.with(|v| unsafe { msg_io::write_coords(&mut msg, v.as_ptr().cast()) });
    assert_eq!((msg.overflowed, msg.cursize), (1, 4));
    assert_eq!(data, [16, 0, 48, 0]);
}
