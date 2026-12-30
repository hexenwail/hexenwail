// SPDX-License-Identifier: GPL-2.0-or-later
// Copyright (C) 2026 Hexenwail contributors.
// See draw_charset.h for the conchars.lmp layout.
#![deny(unsafe_op_in_unsafe_fn)]

use core::{ffi::c_int, ptr, slice};
include!(concat!(env!("OUT_DIR"), "/conchars.rs"));

const WIDTH: usize = 256;
const FIRST: usize = 256;
const HALF: usize = WIDTH * 64;

#[forbid(unsafe_code)]
fn offset(size: usize, g: c_int) -> Option<usize> {
    if !(0..512).contains(&g) {
        return None;
    }
    let glyph = g as usize;
    let start = (glyph / 32) * 8 * WIDTH + (glyph % 32) * 8;
    (size >= start + 7 * WIDTH + 8).then_some(start)
}

#[forbid(unsafe_code)]
fn hash(atlas: &[u8], start: usize) -> u64 {
    let mut h = 0xcbf29ce484222325u64;
    for y in 0..8 {
        for x in 0..8 {
            h = (h ^ atlas[start + y * WIDTH + x] as u64).wrapping_mul(0x100000001b3);
        }
    }
    h
}

/// # Safety
/// A non-null atlas must be readable for the supplied positive byte count.
#[no_mangle]
pub unsafe extern "C" fn Charset_GlyphHash(atlas: *const u8, size: c_int, g: c_int) -> u64 {
    if atlas.is_null() || size <= 0 {
        return 0;
    }
    let Some(start) = offset(size as usize, g) else { return 0 };
    // SAFETY: The caller provides the atlas, and offset checked the last row.
    hash(unsafe { slice::from_raw_parts(atlas, size as usize) }, start)
}

/// # Safety
/// For a positive size, non-null `orig` and `out` must be readable and
/// writable respectively for that many bytes; in-place copies are allowed.
/// Non-null tables must contain 256 hashes and 16384 replacement bytes,
/// disjoint from the output.
#[no_mangle]
pub unsafe extern "C" fn Charset_Remap(
    out: *mut u8,
    orig: *const u8,
    size: c_int,
    stock: *const u64,
    replacement: *const u8,
) -> c_int {
    if out.is_null() || orig.is_null() || size <= 0 {
        return 0;
    }
    if !ptr::eq(out, orig) {
        // SAFETY: Both ranges have size bytes; copy permits overlap.
        unsafe { ptr::copy(orig, out, size as usize) };
    }
    if stock.is_null() || replacement.is_null() {
        return 0;
    }
    // SAFETY: Copying (or in-place use) leaves the entire output initialized.
    // The two fixed-size tables are read-only and separate from this buffer.
    let (out, stock, replacement) = unsafe {
        (slice::from_raw_parts_mut(out, size as usize),
         &*stock.cast::<[u64; FIRST]>(), &*replacement.cast::<[u8; HALF]>())
    };
    remap(out, stock, replacement)
}

#[forbid(unsafe_code)]
fn remap(out: &mut [u8], stock: &[u64; FIRST], replacement: &[u8; HALF]) -> c_int {
    let mut changed = 0;
    for (i, &expected) in stock.iter().enumerate() {
        let Some(start) = offset(out.len(), (FIRST + i) as c_int) else {
            break;
        };
        // Preserve any glyph the mod has repainted.
        if hash(out, start) != expected {
            continue;
        }
        let mut differs = false;
        for row in 0..8 {
            let pos = start + row * WIDTH;
            let dst = &mut out[pos..pos + 8];
            let src = &replacement[pos - HALF..pos - HALF + 8];
            if dst != src {
                dst.copy_from_slice(src);
                differs = true;
            }
        }
        changed += differs as c_int;
    }
    changed
}

/// # Safety
/// Non-null buffers must cover `size` bytes as for `Charset_Remap`.
#[no_mangle]
pub unsafe extern "C" fn Draw_ApplyCharsetVariant(
    out: *mut u8,
    orig: *const u8,
    size: c_int,
    variant: c_int,
) -> c_int {
    let (stock, replacement) = if variant == 1 {
        (RED_HASH.as_ptr(), YELLOW_HI.as_ptr())
    } else {
        (ptr::null(), ptr::null())
    };
    // SAFETY: The built-in variant uses immutable tables of the required sizes.
    unsafe { Charset_Remap(out, orig, size, stock, replacement) }
}
