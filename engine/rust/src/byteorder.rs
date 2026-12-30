// SPDX-License-Identifier: GPL-2.0-or-later
//
// Rust replacement for common/q_endian.c.
//
// Copyright (C) 1996-1997  Id Software, Inc.
// Copyright (C) 2007-2016  O.Sezer <sezero@users.sourceforge.net>
// Copyright (C) 2026 Hexenwail contributors.

#![deny(unsafe_op_in_unsafe_fn)]

use core::ffi::{c_float, c_int, c_short};

// common/q_endian.h and the supported targets' system headers.
const LITTLE_ENDIAN: c_int = 1234;
const BIG_ENDIAN: c_int = 4321;
const PDP_ENDIAN: c_int = 3412;

#[no_mangle]
pub static mut host_byteorder: c_int = 0;
#[no_mangle]
pub static mut host_bigendian: c_int = 0;

#[no_mangle]
#[inline(never)]
pub extern "C" fn get_0x12345678() -> u32 {
    0x1234_5678
}

#[no_mangle]
pub extern "C" fn DetectByteorder() -> c_int {
    // COM_ValidateByteorder checks the CPU against the compiler's BYTE_ORDER.
    // Keep the word store and byte load independent of target_endian.
    let mut word = 0u32;
    // SAFETY: the aligned local is initialized by the volatile word store;
    // its first byte is then readable through a byte pointer.
    let first = unsafe {
        (&raw mut word).write_volatile(get_0x12345678());
        (&raw const word).cast::<u8>().read_volatile()
    };
    detect(first)
}

#[forbid(unsafe_code)]
fn detect(first: u8) -> c_int {
    match first {
        0x12 => BIG_ENDIAN,
        0x78 => LITTLE_ENDIAN,
        0x34 => PDP_ENDIAN,
        _ => -1,
    }
}

#[no_mangle]
pub extern "C" fn ShortSwap(value: c_short) -> c_short {
    value.swap_bytes()
}

#[no_mangle]
pub extern "C" fn LongSwap(value: c_int) -> c_int {
    value.swap_bytes()
}

#[no_mangle]
pub extern "C" fn FloatSwap(value: c_float) -> c_float {
    c_float::from_bits(value.to_bits().swap_bytes())
}

// ENDIAN_RUNTIME_DETECT is selected in the C header, not by Cargo. Export
// both the swap functions used by the macros and the runtime dispatch slots.
type Convert<T> = Option<extern "C" fn(T) -> T>;

#[no_mangle]
pub static mut BigShort: Convert<c_short> = None;
#[no_mangle]
pub static mut LittleShort: Convert<c_short> = None;
#[no_mangle]
pub static mut BigLong: Convert<c_int> = None;
#[no_mangle]
pub static mut LittleLong: Convert<c_int> = None;
#[no_mangle]
pub static mut BigFloat: Convert<c_float> = None;
#[no_mangle]
pub static mut LittleFloat: Convert<c_float> = None;

extern "C" fn no_swap<T>(value: T) -> T {
    value
}

#[forbid(unsafe_code)]
fn converters<T>(big: bool, swap: extern "C" fn(T) -> T) -> (Convert<T>, Convert<T>) {
    if big {
        (Some(no_swap), Some(swap))
    } else {
        (Some(swap), Some(no_swap))
    }
}

/// # Safety
/// The caller must have exclusive access to all byte order globals.
unsafe fn init_order(order: c_int) {
    let big = order == BIG_ENDIAN;
    // SAFETY: startup owns both flags even for an unsupported host order.
    unsafe {
        host_byteorder = order;
        host_bigendian = c_int::from(big);
    }
    if matches!(order, BIG_ENDIAN | LITTLE_ENDIAN) {
        let shorts = converters(big, ShortSwap);
        let longs = converters(big, LongSwap);
        let floats = converters(big, FloatSwap);
        // SAFETY: no reads of the dispatch slots can race startup.
        unsafe {
            (BigShort, LittleShort) = shorts;
            (BigLong, LittleLong) = longs;
            (BigFloat, LittleFloat) = floats;
        }
    }
}

/// # Safety
/// Call at startup, before any other thread accesses the engine globals.
#[no_mangle]
pub unsafe extern "C" fn ByteOrder_Init() {
    let order = DetectByteorder();
    // SAFETY: startup guarantees exclusive access to flags and dispatch slots.
    unsafe { init_order(order) };
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn signed_swaps_preserve_high_bits() {
        assert_eq!(ShortSwap(i16::MIN), 0x80);
        assert_eq!(ShortSwap(0x12fe), -494);
        assert_eq!(LongSwap(i32::MIN), 0x80);
        assert_eq!(LongSwap(0x1234_56fe) as u32, 0xfe56_3412);
    }

    #[test]
    fn float_swaps_preserve_bit_patterns() {
        for (bits, reversed) in [
            (0x8000_0000, 0x0000_0080), // negative zero / subnormal
            (0x7f80_0000, 0x0000_807f), // infinity
            (0xffc1_2345, 0x4523_c1ff), // negative NaN with payload
            (0x7f80_0001, 0x0100_807f), // signaling NaN
        ] {
            let swapped = FloatSwap(f32::from_bits(bits));
            assert_eq!(swapped.to_bits(), reversed);
            assert_eq!(FloatSwap(swapped).to_bits(), bits);
        }
    }

    #[test]
    fn runtime_dispatch_and_host_detection() {
        // SAFETY: only this test accesses the globals. Finish with native order.
        unsafe {
            let f = f32::from_bits(0xffc1_2345);
            for (order, big, little) in [
                (BIG_ENDIAN, 0xffc1_2345u32, 0x4523_c1ffu32),
                (LITTLE_ENDIAN, 0x4523_c1ff, 0xffc1_2345),
            ] {
                init_order(order);
                assert_eq!({ host_bigendian }, c_int::from(order == BIG_ENDIAN));
                assert_eq!(BigShort.unwrap()(0x2345), if order == BIG_ENDIAN { 0x2345 } else { 0x4523 });
                assert_eq!(LittleShort.unwrap()(0x2345), if order == LITTLE_ENDIAN { 0x2345 } else { 0x4523 });
                assert_eq!(BigLong.unwrap()(f.to_bits() as i32) as u32, big);
                assert_eq!(LittleLong.unwrap()(f.to_bits() as i32) as u32, little);
                assert_eq!(BigFloat.unwrap()(f).to_bits(), big);
                assert_eq!(LittleFloat.unwrap()(f).to_bits(), little);
            }
            ByteOrder_Init();
            let big = cfg!(target_endian = "big");
            assert_eq!({ host_byteorder }, if big { BIG_ENDIAN } else { LITTLE_ENDIAN });
            assert_eq!({ host_bigendian }, c_int::from(big));
        }
    }
}
