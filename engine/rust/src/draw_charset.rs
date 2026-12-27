// SPDX-License-Identifier: GPL-2.0-or-later
// Copyright (C) 2026 Hexenwail contributors.
// See draw_charset.h for the conchars.lmp layout.
use core::{ffi::c_int, ptr};
include!(concat!(env!("OUT_DIR"), "/conchars.rs"));

const WIDTH: usize = 256;
const FIRST: usize = 256;
const HALF: usize = WIDTH * 64;

fn offset(size: c_int, g: c_int) -> Option<usize> {
    if !(0..512).contains(&g) {
        return None;
    }
    let glyph = g as usize;
    let start = (glyph / 32) * 8 * WIDTH + (glyph % 32) * 8;
    (size >= (start + 7 * WIDTH + 8) as c_int).then_some(start)
}

unsafe fn hash(p: *const u8) -> u64 {
    let mut h = 0xcbf29ce484222325u64;
    for y in 0..8 {
        for x in 0..8 {
            h = (h ^ *p.add(y * WIDTH + x) as u64).wrapping_mul(0x100000001b3);
        }
    }
    h
}

#[no_mangle]
pub unsafe extern "C" fn Charset_GlyphHash(atlas: *const u8, size: c_int, g: c_int) -> u64 {
    if atlas.is_null() {
        return 0;
    }
    offset(size, g).map_or(0, |start| hash(atlas.add(start)))
}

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
        ptr::copy(orig, out, size as usize);
    }
    if stock.is_null() || replacement.is_null() {
        return 0;
    }
    let mut changed = 0;
    for i in 0..FIRST {
        let Some(start) = offset(size, (FIRST + i) as c_int) else {
            break;
        };
        // Preserve any glyph the mod has repainted.
        if hash(out.add(start)) != *stock.add(i) {
            continue;
        }
        let mut differs = false;
        for row in 0..8 {
            let pos = start + row * WIDTH;
            let dst = out.add(pos).cast::<[u8; 8]>();
            let src = replacement.add(pos - HALF).cast::<[u8; 8]>();
            if *dst != *src {
                *dst = *src;
                differs = true;
            }
        }
        changed += differs as c_int;
    }
    changed
}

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
    Charset_Remap(out, orig, size, stock, replacement)
}
