// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Hexenwail contributors.

// Host_PacketError records recoverable exits until C regains control.
#[repr(i32)]
pub(crate) enum Disposition { Drop = 1, Fatal, EndGame }

extern "C" {
    pub(crate) fn Host_PacketError(kind: Disposition, message: *const core::ffi::c_char) -> i32;
}

// Build from the terminator back so even INT_MIN needs no scratch copy.
#[forbid(unsafe_code)]
pub(crate) fn prepend_decimal(dst: &mut [u8], value: impl Into<i64>) -> usize {
    let value = value.into();
    let mut start = dst.len();
    let mut n = value.unsigned_abs();
    loop {
        start -= 1;
        dst[start] = b'0' + (n % 10) as u8;
        n /= 10;
        if n == 0 { break; }
    }
    if value < 0 {
        start -= 1;
        dst[start] = b'-';
    }
    start
}
