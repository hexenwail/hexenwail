// SPDX-License-Identifier: GPL-2.0-or-later
//
// Rust replacement for common/strlcpy.c.
//
// Copyright (c) 1998 Todd C. Miller <Todd.Miller@courtesan.com>
// Copyright (C) 2026 Hexenwail contributors.
//
// Permission to use, copy, modify, and distribute this software for any
// purpose with or without fee is hereby granted, provided that the above
// copyright notice and this permission notice appear in all copies.
//
// THE SOFTWARE IS PROVIDED "AS IS" AND THE AUTHOR DISCLAIMS ALL WARRANTIES
// WITH REGARD TO THIS SOFTWARE INCLUDING ALL IMPLIED WARRANTIES OF
// MERCHANTABILITY AND FITNESS. IN NO EVENT SHALL THE AUTHOR BE LIABLE FOR
// ANY SPECIAL, DIRECT, INDIRECT, OR CONSEQUENTIAL DAMAGES OR ANY DAMAGES
// WHATSOEVER RESULTING FROM LOSS OF USE, DATA OR PROFITS, WHETHER IN AN
// ACTION OF CONTRACT, NEGLIGENCE OR OTHER TORTIOUS ACTION, ARISING OUT OF
// OR IN CONNECTION WITH THE USE OR PERFORMANCE OF THIS SOFTWARE.
//
// common/strlcpy.c comes from OpenBSD under the ISC licence above.  That
// licence permits this port to be distributed under the GPL, as the rest of
// the engine is; the notice is kept because the ISC licence requires it in
// every copy.
//
// q_strlcpy is a bounded byte-string copy with no allocation or global state.
// The source must name a NUL-terminated C string; as in the C original,
// overlapping source and destination are outside the function's contract.

#![deny(unsafe_op_in_unsafe_fn)]

use core::ffi::{c_char, CStr};

/// Reserve the terminator first. None means not even a NUL can be written.
#[forbid(unsafe_code)]
fn copy_len(slen: usize, siz: usize) -> Option<usize> {
    let room = siz.checked_sub(1)?;
    Some(slen.min(room))
}

/// `q_strlcpy` from common/strlcpy.c.
///
/// Returns the full source length, even on truncation.
///
/// # Safety
/// `src` must be a stable, readable NUL-terminated string in one allocation.
/// For nonzero `siz`, `dst` must be writable for `siz` disjoint bytes; they
/// need not be initialized. For zero `siz`, `dst` may be null.
#[no_mangle]
pub unsafe extern "C" fn q_strlcpy(
    dst: *mut c_char,
    src: *const c_char,
    siz: usize,
) -> usize {
    // SAFETY: the caller supplies a live string through the first NUL.
    let slen = unsafe { CStr::from_ptr(src) }.to_bytes().len();
    if let Some(n) = copy_len(slen, siz) {
        // SAFETY: n <= slen and n < siz. The ranges are disjoint and the
        // destination has room for both the prefix and the terminator.
        unsafe {
            core::ptr::copy_nonoverlapping(src, dst, n);
            *dst.add(n) = 0;
        }
    }
    slen
}
