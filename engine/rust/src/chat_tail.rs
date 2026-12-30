// SPDX-License-Identifier: GPL-2.0-or-later
// Copyright (C) 1996-1997  Id Software, Inc.
// Copyright (C) 1997-1998  Raven Software Corp.
// Copyright (C) 2001 contributors of the Anvil of Thyrion project
// Copyright (C) 2005-2012  O.Sezer <sezero@users.sourceforge.net>
// Copyright (C) 2026 Hexenwail contributors.

#![deny(unsafe_op_in_unsafe_fn)]

use core::ffi::c_char;

/// Skip an opening quote. Never strip a closing quote before truncation:
/// the cut may remove it.
///
/// # Safety
/// `args` must be a readable C string. The returned tail borrows the same
/// storage; consume it before a command callback can replace `Cmd_Args`.
pub(crate) unsafe fn open(args: *const c_char) -> (*const c_char, bool) {
    // SAFETY: even an empty C string has a readable first byte.
    let quoted = unsafe { *args } == b'"' as c_char;
    (args.wrapping_add(quoted as usize), quoted)
}

#[forbid(unsafe_code)]
pub(crate) fn end(mut text: &[c_char], mut quoted: bool, trim_lines: bool) -> usize {
    while let Some((&last, rest)) = text.split_last() {
        match last as u8 {
            b'\r' | b'\n' if trim_lines => (),
            b'"' if quoted => quoted = false,
            _ => break,
        }
        text = rest;
    }
    text.len()
}

/// HW user and operator chat both append to a prefix.
///
/// # Safety
/// `tail` must remain a readable NUL-terminated string disjoint from `text`
/// for this call. `text` must already contain a NUL-terminated prefix.
#[cfg(any(feature = "sv_ucmd_hw", feature = "sv_ccmds_hw"))]
pub(crate) unsafe fn append(text: &mut [c_char], tail: *const c_char, quoted: bool) {
    #[cfg(feature = "strlcat")]
    use crate::strlcat::q_strlcat;
    #[cfg(not(feature = "strlcat"))]
    extern "C" {
        fn q_strlcat(dst: *mut c_char, src: *const c_char, size: usize) -> usize;
    }
    // SAFETY: the prefix buffer is exclusive and the caller supplies a
    // separate, live tail. Only inspect bytes that survived truncation.
    let attempted = unsafe { q_strlcat(text.as_mut_ptr(), tail, text.len()) };
    let len = attempted.min(text.len() - 1);
    let stop = end(&text[..len], quoted, false);
    text[stop] = 0;
}

#[cfg(test)]
#[test]
fn closing_quote_depends_on_opening_quote_and_host_line_policy() {
    for (args, h2, hw) in [
        (c"\"hi\"\r\n", 2, 5),
        (c"\"hi\r\n\"", 2, 4),
        (c"hi\"", 3, 3),
        (c"\"hi\"\"", 3, 3),
        (c"\"truncated", 9, 9),
        (c"\"", 0, 0),
    ] {
        // SAFETY: the literal is NUL-terminated and lives through the test.
        let (p, quoted) = unsafe { open(args.as_ptr()) };
        let bytes = &args.to_bytes()[quoted as usize..];
        assert_eq!(p, bytes.as_ptr().cast());
        // SAFETY: p matches the suffix above and c_char has byte alignment.
        let text = unsafe { core::slice::from_raw_parts(p, bytes.len()) };
        assert_eq!(end(text, quoted, true), h2);
        assert_eq!(end(text, quoted, false), hw);
    }
}
