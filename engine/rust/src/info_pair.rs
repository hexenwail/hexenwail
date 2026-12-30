// SPDX-License-Identifier: GPL-2.0-or-later
// Copyright (C) 1996-1997  Id Software, Inc.
// Copyright (C) 2026 Hexenwail contributors.
#![deny(unsafe_op_in_unsafe_fn)]

use core::ffi::c_char;

pub(super) const WIDTH: usize = 512;
const SEP: c_char = b'\\' as c_char;

mod parse {
    #![forbid(unsafe_code)]

    use super::{c_char, SEP, WIDTH};

    // Copy forward, stopping before the delimiter. Reserve the last byte for
    // NUL and leave the rest of the slot (observable on later calls) alone.
    pub(super) fn field(
        mut byte: impl FnMut(usize) -> c_char,
        mut put: impl FnMut(usize, c_char),
    ) -> (usize, c_char) {
        let mut n = 0;
        let mut c = byte(n);
        while n < WIDTH - 1 && c != 0 && c != SEP {
            put(n, c);
            n += 1;
            c = byte(n);
        }
        put(n, 0);
        (n, c)
    }
}

/// Read a field into local scratch, returning its length and boundary byte.
///
/// # Safety
/// `p` must point to a readable C string disjoint from `dest`.
pub(super) unsafe fn field(p: *const c_char, dest: &mut [c_char; WIDTH]) -> (usize, c_char) {
    // SAFETY: the scanner reads sequentially through at most the first NUL.
    parse::field(|n| unsafe { *p.add(n) }, |n, c| dest[n] = c)
}

/// Input starts past the optional leading separator. Leave the next separator
/// for the caller. Every complete pair writes the slot, even on a mismatch.
///
/// # Safety
/// `p` must point to a readable C string, `value` to WIDTH writable bytes.
/// Both must be disjoint from `key`. Serialize scratch access; if `p` points
/// into that slot, the forward writes must not clobber unread input.
pub(super) unsafe fn read<const CLIENT: bool>(
    p: *const c_char,
    key: &mut [c_char; WIDTH],
    value: *mut c_char,
) -> Option<*const c_char> {
    // SAFETY: key is separate caller scratch; `p` starts a C string.
    let (len, boundary) = unsafe { field(p, key) };
    // The integrated client also treats NUL and the width limit as field
    // boundaries. A malformed server key must leave the value slot alone.
    if !CLIENT && boundary != SEP {
        return None;
    }
    let start = p.wrapping_add(len + usize::from(boundary == SEP));
    // SAFETY: only a real separator was consumed, so start is at or before
    // NUL. The scanner never reads past NUL and writes only indices < WIDTH.
    // Keep the two pointers raw: the caller can feed back its scratch slot.
    let (len, boundary) = parse::field(
        |n| unsafe { *start.add(n) },
        |n, c| unsafe { *value.add(n) = c },
    );
    (CLIENT || boundary == SEP || boundary == 0).then_some(start.wrapping_add(len))
}

#[cfg(test)]
mod tests {
    use super::*;
    use core::ffi::CStr;

    #[test]
    fn dangling_key_only_clears_client_scratch() {
        let mut key = [0; WIDTH];
        let mut slot = [0; WIDTH];
        slot[0] = 1;
        // SAFETY: the literal and the two full-width scratch arrays are disjoint.
        unsafe {
            assert!(read::<false>(c"name".as_ptr(), &mut key, slot.as_mut_ptr()).is_none());
            assert_eq!(slot[0], 1);
            let end = read::<true>(c"name".as_ptr(), &mut key, slot.as_mut_ptr()).unwrap();
            assert_eq!((*end, slot[0]), (0, 0));
            assert_eq!(CStr::from_ptr(key.as_ptr()), c"name");
        }
    }

    #[test]
    fn scratch_input_keeps_the_unread_pair_and_cursor() {
        let mut key = [0; WIDTH];
        let mut slot = [0; WIDTH];
        for (out, &byte) in slot.iter_mut().zip(b"k\\abcdef\\next\\two") {
            *out = byte as c_char;
        }
        let p = slot.as_mut_ptr();
        // SAFETY: the terminated input shares a full-width slot with the
        // output. Writes trail the read cursor and key is separate scratch.
        let end = unsafe { read::<false>(p, &mut key, p) }.unwrap();
        // SAFETY: read terminated the slot and returned a cursor into it.
        assert_eq!(unsafe { CStr::from_ptr(p) }, c"abcdef");
        assert_eq!(end, p.wrapping_add(8).cast_const());
        // SAFETY: the next pair begins after the separator at offset 8.
        let end = unsafe { read::<false>(end.wrapping_add(1), &mut key, p) }.unwrap();
        // SAFETY: the second read also terminates the slot.
        assert_eq!(unsafe { CStr::from_ptr(p) }, c"two");
        assert_eq!(end, p.wrapping_add(17).cast_const());
    }

    #[test]
    fn client_resumes_at_width_but_server_rejects_overflow() {
        let mut input = [b'x' as c_char; WIDTH + 3];
        input[1] = SEP;
        input[WIDTH + 2] = 0;
        let mut key = [0; WIDTH];
        let mut slot = [1; WIDTH + 1];
        // SAFETY: input stays NUL-terminated, both outputs have WIDTH bytes
        // and the expected cursor is inside input.
        unsafe {
            let end = read::<true>(input.as_ptr(), &mut key, slot.as_mut_ptr()).unwrap();
            assert_eq!(end, input.as_ptr().add(WIDTH + 1));
            assert!(read::<false>(input.as_ptr(), &mut key, slot.as_mut_ptr()).is_none());
            assert_eq!(&slot[WIDTH - 1..], &[0, 1]);
            input[WIDTH + 1] = SEP;
            assert_eq!(read::<false>(input.as_ptr(), &mut key, slot.as_mut_ptr()), Some(end));
        }
    }
}
