// SPDX-License-Identifier: GPL-2.0-or-later
//
// Rust replacement for engine/h2shared/quakefs.c.
//
// Copyright (C) 1996-1997  Id Software, Inc.
// Copyright (C) 2005-2012  O.Sezer <sezero@users.sourceforge.net>
// Copyright (C) 2026 Hexenwail contributors.

#![forbid(unsafe_code)]

use core::ffi::{c_int, c_long, c_void};

/// `fshandle_t` from quakefs.h.
#[repr(C)]
pub struct FSHandleC {
    pub file: *mut CFile,
    pub pak: c_int,
    pub start: c_long,
    pub length: c_long,
    pub pos: c_long,
    pub data: *mut u8,
}

/// `FILE` is opaque to the port: it is only ever passed to libc.
pub type CFile = c_void;
