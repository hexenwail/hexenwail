// SPDX-License-Identifier: GPL-2.0-or-later
// Utility byte order from common/q_endian.c and utils/common/byteordr.c.
// Copyright (C) 1996-1997  Id Software, Inc.
// Copyright (C) 2007-2016  O.Sezer <sezero@users.sourceforge.net>
// Copyright (C) 2005-2012 O.Sezer <sezero@users.sourceforge.net>
// Copyright (C) 2026 Hexenwail contributors.

use core::ffi::{c_char, c_int};

// q_endian.h fixes ENDIAN_RUNTIME_DETECT to zero: the C callers use macros
// for native order and call these three routines only for the reverse order.
#[no_mangle]
pub extern "C" fn ShortSwap(value: i16) -> i16 {
    value.swap_bytes()
}

#[no_mangle]
pub extern "C" fn LongSwap(value: i32) -> i32 {
    value.swap_bytes()
}

#[no_mangle]
pub extern "C" fn FloatSwap(value: f32) -> f32 {
    f32::from_bits(value.to_bits().swap_bytes())
}

const BIG: c_int = 4321;
const LITTLE: c_int = 1234;

#[no_mangle]
pub static mut host_byteorder: c_int = 0;
#[no_mangle]
pub static mut host_bigendian: c_int = 0;

#[no_mangle]
pub extern "C" fn DetectByteorder() -> c_int {
    if cfg!(target_endian = "little") { LITTLE } else { BIG }
}

/// # Safety
/// Called by the single-threaded tool entry point before starting any workers.
#[no_mangle]
pub unsafe extern "C" fn ByteOrder_Init() {
    host_byteorder = DetectByteorder();
    host_bigendian = (host_byteorder == BIG).into();
}

/// # Safety
/// Same as `ByteOrder_Init`. The argument comes from the C compiler, not
/// Cargo's host (which may differ from the target in cross builds).
#[no_mangle]
pub unsafe extern "C" fn ValidateByteorder(compiled: c_int) {
    extern "C" {
        fn COM_Error(message: *const c_char, ...) -> !;
    }
    ByteOrder_Init();
    if host_byteorder != compiled {
        let name = |order| match order {
            LITTLE => c"LE",
            BIG => c"BE",
            3412 => c"PDP",
            _ => c"Unknown",
        };
        COM_Error(
            c"Detected byte order %s doesn't match compiled %s order!".as_ptr(),
            name(host_byteorder).as_ptr(), name(compiled).as_ptr(),
        );
    }
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn target_order_and_swaps() {
        assert_eq!(DetectByteorder(), if u16::from_ne_bytes([1, 0]) == 1 { 1234 } else { 4321 });
        for n in 0..=u16::MAX {
            let [lo, hi] = n.to_le_bytes();
            assert_eq!(ShortSwap(n as i16), i16::from_le_bytes([hi, lo]));
        }
        // Both signs of zero, infinity, NaN payloads and non-symmetric words.
        for word in [0u32, 0x80000000, 0x7f800000, 0x7fa12345, 0x89abcdef, 0x12345678] {
            let [a, b, c, d] = word.to_le_bytes();
            let expected = u32::from_le_bytes([d, c, b, a]);
            assert_eq!(LongSwap(word as i32) as u32, expected);
            assert_eq!(FloatSwap(f32::from_bits(word)).to_bits(), expected);
        }
    }
}
