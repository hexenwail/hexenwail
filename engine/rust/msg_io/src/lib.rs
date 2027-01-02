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

// All buffers use caller storage. Only the rollover tests permit overflow.
// Only the fixed prefix of the engine's variadic callbacks is needed.
#[no_mangle]
pub extern "C" fn Sys_Error(_: *const c_char) -> ! {
    std::process::abort()
}

#[cfg(test)]
thread_local! {
    static POSITION: std::cell::Cell<[f32; 3]> = const { std::cell::Cell::new([1., 2., 3.]) };
    static COMMAND: std::cell::Cell<msg_io::UsercmdC> = const { std::cell::Cell::new(msg_io::UsercmdC {
        angles: [0.; 3], forwardmove: -1, sidemove: 8, upmove: 0,
        buttons: 1, impulse: 0, msec: 5, light_level: 10,
    }) };
}

#[no_mangle]
pub extern "C" fn CON_Printf(_: c_uint, _: *const c_char) {
    #[cfg(test)]
    {
        POSITION.set([4., 5., 6.]);
        COMMAND.set(msg_io::UsercmdC {
            angles: [90.; 3], forwardmove: 8, sidemove: -12, upmove: 4,
            buttons: 2, impulse: 3, msec: 7, light_level: 20,
        });
    }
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

#[test]
fn floats_across_overflow() {
    let mut data = [0; 8];
    let mut msg = sizebuf::SizeBufC {
        allowoverflow: 1,
        overflowed: 0,
        data: data.as_mut_ptr(),
        maxsize: 8,
        cursize: 4,
        name: std::ptr::null(),
    };
    // Y triggers the reset after its load. Only Z sees the new position.
    POSITION.with(|v| {
        v.set([1., 2., 3.]);
        unsafe { msg_io::write_floats::<3>(&mut msg, v.as_ptr().cast()) };
    });
    assert_eq!((msg.overflowed, msg.cursize), (1, 8));
    assert_eq!(data[..4], 2f32.to_le_bytes());
    assert_eq!(data[4..], 6f32.to_le_bytes());
}

#[test]
fn angle_width_at_overflow() {
    let mut data = [0xa5; 5];
    let mut msg = sizebuf::SizeBufC {
        allowoverflow: 1,
        overflowed: 0,
        data: data.as_mut_ptr(),
        maxsize: 5,
        cursize: 1,
        name: std::ptr::null(),
    };
    // A byte fits. The following float must restart as one field and
    // preserve its payload bits rather than quantizing the angle.
    unsafe { msg_io::write_angle(&mut msg, -90., false) };
    assert_eq!((msg.overflowed, msg.cursize, data[1]), (0, 2, 192));
    let bits = 0xffc0_1234u32;
    unsafe { msg_io::write_angle(&mut msg, f32::from_bits(bits), true) };
    assert_eq!((msg.overflowed, msg.cursize), (1, 4));
    assert_eq!(data[..4], bits.to_le_bytes());
    assert_eq!(data[4], 0xa5);
}

#[test]
fn command_across_overflow() {
    let mut data = [0; 8];
    let mut msg = sizebuf::SizeBufC {
        allowoverflow: 1,
        overflowed: 0,
        data: data.as_mut_ptr(),
        maxsize: 8,
        cursize: 8,
        name: std::ptr::null(),
    };
    // The mask triggers overflow. Keep the original forward (-1), side,
    // buttons and msec bits, but fetch even light and yaw after the callback.
    COMMAND.with(|cmd| unsafe { msg_io::MSG_WriteUsercmd(&mut msg, cmd.as_ptr(), 1) });
    assert_eq!((msg.overflowed, msg.cursize), (1, 8));
    assert_eq!(data, [0xac, 20, 0, 0x40, 2, 253, 2, 7]);
}

#[test]
fn text_after_opcode_overflow() {
    use std::cell::Cell;

    let mut old = [0; 4];
    let mut first = sizebuf::SizeBufC {
        allowoverflow: 1,
        overflowed: 0,
        data: old.as_mut_ptr(),
        maxsize: 4,
        cursize: 4,
        name: std::ptr::null(),
    };
    let mut new = [0; 4];
    let mut second = sizebuf::SizeBufC { data: new.as_mut_ptr(), cursize: 0, ..first };
    let initial = &raw mut first;
    let channel = Cell::new(initial);
    // Like HW's va(), formatting runs after the first reservation and can
    // change the active client before the string's destination is selected.
    unsafe {
        msg_io::write_text(|| channel.get(), msg_io::TextOpcode::Byte(9), || {
            channel.set(&raw mut second);
            if (*initial).overflowed != 0 { c"new" } else { c"old" }.as_ptr()
        });
    }
    assert_eq!((first.cursize, old[0]), (1, 9));
    assert_eq!((second.cursize, new), (4, *b"new\0"));

    // A fixed destination with room for just the char opcode must restart
    // at the text, not reserve the complete record in one piece.
    first.cursize = 3;
    first.overflowed = 0;
    unsafe {
        msg_io::write_text(|| initial, msg_io::TextOpcode::Char(9), || c"go".as_ptr());
    }
    assert_eq!((first.overflowed, first.cursize), (1, 3));
    assert_eq!(old, [b'g', b'o', 0, 9]);
}
