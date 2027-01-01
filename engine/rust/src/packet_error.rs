// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Hexenwail contributors.

// Host_PacketError records recoverable exits until C regains control.
#[repr(i32)]
pub(crate) enum Disposition { Drop = 1, Fatal, EndGame }

extern "C" {
    pub(crate) fn Host_PacketError(kind: Disposition, message: *const core::ffi::c_char) -> i32;
    fn Host_TryPacketAlloc(bytes: i32, name: *const core::ffi::c_char, out: *mut *mut u8) -> i32;
}

/// Allocate signon tables and CSQC globals without publishing a failed allocation.
///
/// # Safety
/// The client owns the writable slot across the checked host call. The table
/// must fit a signed byte count and accept hunk alignment and zero initialization.
pub(crate) unsafe fn allocate_table<T>(slot: *mut *mut T, count: usize, name: &core::ffi::CStr) -> i32 {
    let bytes = count * core::mem::size_of::<T>();
    let mut allocation = core::ptr::null_mut();
    // SAFETY: the host catches allocation failures and writes only the local pointer.
    let status = unsafe { Host_TryPacketAlloc(bytes as i32, name.as_ptr(), &mut allocation) };
    if status == 0 {
        // SAFETY: success supplies a cleared hunk for the entire table.
        unsafe { *slot = allocation.cast() };
    }
    status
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

// Write reports and wire commands backwards in the final buffer. Reserve
// each label plus 11 bytes per signed field, both suffixes and the NUL.
#[forbid(unsafe_code)]
pub(crate) fn numeric_report<'a>(
    text: &'a mut [u8], fields: &[(&[u8], i32)], tail: &[u8], hint: &[u8],
) -> &'a [u8] {
    let mut start = text.len() - 1;
    text[start] = 0;
    start -= hint.len();
    text[start..start + hint.len()].copy_from_slice(hint);
    start -= tail.len();
    text[start..start + tail.len()].copy_from_slice(tail);
    for &(label, number) in fields.iter().rev() {
        let digits = prepend_decimal(&mut text[..start], number);
        start = digits - label.len();
        text[start..digits].copy_from_slice(label);
    }
    &text[start..]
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
