// SPDX-License-Identifier: GPL-2.0-or-later
//
// Rust replacement for common/strlcat.c.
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
// common/strlcat.c comes from OpenBSD under the ISC licence above.  That
// licence permits this port to be distributed under the GPL, as the rest of
// the engine is; the notice is kept because the ISC licence requires it in
// every copy.
//
// q_strlcat is a bounded byte-string append with no allocation or global state.
// The destination must name a string of at most `siz` bytes and the source must
// be NUL-terminated; as in the C original, overlapping source and destination
// are outside the function's contract.

#![deny(unsafe_op_in_unsafe_fn)]

use core::ffi::{c_char, CStr};

/// A missing terminator within the bound leaves no room for any write.
#[forbid(unsafe_code)]
fn append_len(slen: usize, remaining: usize) -> Option<usize> {
    let room = remaining.checked_sub(1)?;
    Some(slen.min(room))
}

/// `q_strlcat` from common/strlcat.c.
///
/// Appends `src` to the string in `dst` of size `siz`, at most `siz - 1` bytes
/// total.  Always NUL-terminates unless `siz` is no larger than the initial
/// length of `dst`.  Returns `strlen(src) + MIN(siz, strlen(initial dst))`; a
/// result `>= siz` means the append truncated.
///
/// # Safety
/// `src` must be a stable, readable NUL-terminated string in one allocation.
/// For nonzero `siz`, `dst` must be a disjoint buffer of `siz` writable bytes,
/// initialized through its first NUL or the bound, whichever comes first.
/// For zero `siz`, `dst` may be null.
#[no_mangle]
pub unsafe extern "C" fn q_strlcat(
    dst: *mut c_char,
    src: *const c_char,
    siz: usize,
) -> usize {
    // Do not form a slice over the possibly uninitialized suffix of dst.
    let mut dlen = 0;
    while dlen < siz {
        // SAFETY: the bound holds and no preceding byte was NUL, so this
        // byte is initialized. A null, zero-size dst never enters the loop.
        if unsafe { *dst.add(dlen) } == 0 {
            break;
        }
        dlen += 1;
    }

    // SAFETY: the source is a separate live string through its first NUL.
    let slen = unsafe { CStr::from_ptr(src) }.to_bytes().len();
    let Some(n) = append_len(slen, siz - dlen) else {
        return dlen + slen;
    };
    // SAFETY: n <= slen and dlen + n < siz. The append starts at the
    // destination NUL and the disjoint source need not include any slack.
    unsafe {
        let d = dst.add(dlen);
        core::ptr::copy_nonoverlapping(src, d, n);
        *d.add(n) = 0;
    }
    dlen + slen
}