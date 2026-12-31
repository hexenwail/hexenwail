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

// C's %f spells NaNs in lowercase and preserves the sign bit.
pub(crate) struct Fixed(pub f64);

impl core::fmt::Display for Fixed {
    fn fmt(&self, f: &mut core::fmt::Formatter<'_>) -> core::fmt::Result {
        if self.0.is_nan() {
            // Numeric precision must not truncate the token, but width still applies.
            f.pad_integral(!self.0.is_sign_negative(), "", "nan")
        } else {
            core::fmt::Display::fmt(&self.0, f)
        }
    }
}

// Keep snprintf's prefix on overflow, including room for the final NUL.
#[forbid(unsafe_code)]
pub(crate) fn trace_text(buf: &mut [u8], args: core::fmt::Arguments<'_>) {
    struct Output<'a> { buf: &'a mut [u8], used: usize }
    impl core::fmt::Write for Output<'_> {
        fn write_str(&mut self, text: &str) -> core::fmt::Result {
            let n = text.len().min(self.buf.len() - 1 - self.used);
            self.buf[self.used..self.used + n].copy_from_slice(&text.as_bytes()[..n]);
            self.used += n;
            if n == text.len() { Ok(()) } else { Err(core::fmt::Error) }
        }
    }
    let mut out = Output { buf, used: 0 };
    let _ = core::fmt::write(&mut out, args);
    out.buf[out.used] = 0;
}
