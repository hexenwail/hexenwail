// SPDX-License-Identifier: GPL-2.0-or-later
// quakeparms_t from engine/h2shared/host_state.h.
// Copyright (C) 1996-1997 Id Software, Inc.
// Copyright (C) 1997-1998 Raven Software Corp.
// Copyright (C) 2026 Hexenwail contributors.

#![forbid(unsafe_code)]

use core::ffi::{c_char, c_int, c_void};
use core::mem::{align_of, offset_of, size_of};

// Shared by standalone ports as well as the full engine, independently of zone.
#[repr(C)]
pub struct QuakeParmsC {
    pub basedir: *const c_char,
    pub userdir: *const c_char,
    pub argc: c_int,
    pub argv: *mut *mut c_char,
    pub membase: *mut c_void,
    pub memsize: c_int,
    pub errstate: c_int,
}

const _: () = {
    let ptr = size_of::<*const c_char>();
    let align = align_of::<*mut *mut c_char>();
    let int = size_of::<c_int>();
    let argv = (2 * ptr + int).next_multiple_of(align);
    let memsize = argv + 2 * ptr;
    assert!(offset_of!(QuakeParmsC, basedir) == 0);
    assert!(offset_of!(QuakeParmsC, userdir) == ptr);
    assert!(offset_of!(QuakeParmsC, argc) == 2 * ptr);
    assert!(offset_of!(QuakeParmsC, argv) == argv);
    assert!(offset_of!(QuakeParmsC, membase) == argv + ptr);
    assert!(offset_of!(QuakeParmsC, memsize) == memsize);
    assert!(offset_of!(QuakeParmsC, errstate) == memsize + int);
    assert!(size_of::<QuakeParmsC>() == (memsize + 2 * int).next_multiple_of(align));
};
