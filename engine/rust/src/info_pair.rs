// SPDX-License-Identifier: GPL-2.0-or-later
// Copyright (C) 1996-1997  Id Software, Inc.
// Copyright (C) 2026 Hexenwail contributors.

use core::ffi::c_char;

pub(super) const WIDTH: usize = 512;
const SEP: c_char = b'\\' as c_char;

// The integrated client treats the width limit itself as a field boundary.
// hwsv requires a real separator after the key; reject overlong fields rather
// than writing past a scratch slot. A malformed key must leave the slot alone.
unsafe fn field(mut p: *const c_char, dest: *mut c_char) -> *const c_char {
    let mut n = 0;
    while n < WIDTH - 1 && *p != 0 && *p != SEP {
        *dest.add(n) = *p;
        n += 1;
        p = p.add(1);
    }
    *dest.add(n) = 0;
    p
}

// Input points just past the optional leading separator. Leave the next
// separator for the caller. Both outputs have WIDTH bytes; every complete
// pair writes the value slot, including pairs whose key does not match.
pub(super) unsafe fn read<const CLIENT: bool>(
    p: *const c_char,
    key: &mut [c_char; WIDTH],
    value: *mut c_char,
) -> Option<*const c_char> {
    let mut p = field(p, key.as_mut_ptr());
    if *p == SEP {
        p = p.add(1);
    } else if !CLIENT {
        return None;
    }
    let end = field(p, value);
    (CLIENT || *end == SEP || *end == 0).then_some(end)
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
        unsafe {
            assert!(read::<false>(c"name".as_ptr(), &mut key, slot.as_mut_ptr()).is_none());
            assert_eq!(slot[0], 1);
            let end = read::<true>(c"name".as_ptr(), &mut key, slot.as_mut_ptr()).unwrap();
            assert_eq!((*end, slot[0]), (0, 0));
            assert_eq!(CStr::from_ptr(key.as_ptr()), c"name");
        }
    }

    #[test]
    fn client_resumes_at_width_but_server_rejects_overflow() {
        let mut input = [b'x' as c_char; WIDTH + 3];
        input[1] = SEP;
        input[WIDTH + 2] = 0;
        let mut key = [0; WIDTH];
        let mut slot = [1; WIDTH + 1];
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
