// SPDX-License-Identifier: GPL-2.0-or-later
// Command-line prefix of quakeparms_t from engine/h2shared/host_state.h.
// Copyright (C) 1996-1997 Id Software, Inc.
// Copyright (C) 1997-1998 Raven Software Corp.
// Copyright (C) 2026 Hexenwail contributors.

#![forbid(unsafe_code)]

use core::ffi::{c_char, c_int};
use core::mem::{align_of, offset_of, size_of};

// Standalone network builds do not link the zone allocator. Only read through
// argv; the host owns the full structure and its trailing memory fields.
#[repr(C)]
pub(crate) struct HostArgs {
    basedir: *const c_char,
    userdir: *const c_char,
    pub argc: c_int,
    pub argv: *mut *mut c_char,
}

const _: () = {
    let ptr = size_of::<*const c_char>();
    let align = align_of::<*mut *mut c_char>();
    assert!(offset_of!(HostArgs, basedir) == 0);
    assert!(offset_of!(HostArgs, userdir) == ptr);
    assert!(offset_of!(HostArgs, argc) == 2 * ptr);
    assert!(offset_of!(HostArgs, argv) == (2 * ptr + size_of::<c_int>()).next_multiple_of(align));
};
