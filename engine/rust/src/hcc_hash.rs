// SPDX-License-Identifier: GPL-2.0-or-later
// HCC symbol table lookup, from utils/hcc/crchash.c.
// Copyright (C) 1996-1997  Id Software, Inc.
// Copyright (C) 1997-1998  Raven Software Corp.
// Copyright (C) 2026 Hexenwail contributors.

use crate::crc::{step, CRC_INIT_VALUE};
use core::ffi::{c_char, c_int, CStr};

// The table is allocated by pr_comp.c with HASH_TABLE_SIZE from crchash.h.
const HASH_TABLE_SIZE: u16 = 9973;

/// # Safety
/// `key` is a live NUL-terminated HCC symbol or literal, not necessarily UTF-8.
#[no_mangle]
pub unsafe extern "C" fn COM_Hash(key: *const c_char) -> c_int {
    let mut bytes = CStr::from_ptr(key).to_bytes().iter();
    let mut hash = CRC_INIT_VALUE;
    // Alternate ends of the *whole* key. On long names only the middle is
    // skipped; on odd-length names the centre byte contributes exactly once.
    for _ in 0..10 {
        let Some(&front) = bytes.next() else { break };
        hash = step(hash, front);
        let Some(&back) = bytes.next_back() else { break };
        hash = step(hash, back);
    }
    (hash % HASH_TABLE_SIZE).into()
}
