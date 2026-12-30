// SPDX-License-Identifier: GPL-2.0-or-later
// Copyright (C) 1996-1997  Id Software, Inc.
// Copyright (C) 1997-1998  Raven Software Corp.
// Copyright (C) 2026 Hexenwail contributors.

#![deny(unsafe_op_in_unsafe_fn)]

use crate::sizebuf::SizeBufC;
use core::ffi::{c_char, c_int, c_void};

// Persistent client state (client_static_t in hexen2/client.h). Unlike cl,
// this survives a signon and has the same fields on both renderer paths.
pub(crate) const COMMAND_SIZE: usize = 1024;
pub(crate) const DEMO_STEM_SIZE: usize = COMMAND_SIZE - b"exec \"start.cfg\"".len();
pub(crate) const DEMO_LABEL_SIZE: usize = 29;
pub(crate) const MAX_DEMOS: usize = 8;
pub(crate) const MAX_DEMONAME: usize = COMMAND_SIZE - b"playdemo \"\"".len();
#[repr(C)]
pub struct ClientStatic {
    pub state: c_int,
    pub spawnparms: [c_char; 2048],
    pub demonum: c_int,
    pub demos: [[c_char; MAX_DEMONAME]; MAX_DEMOS],
    pub demorecording: c_int,
    pub demoplayback: c_int,
    pub demoseeking: c_int,
    pub timedemo: c_int,
    pub forcetrack: c_int,
    pub demofile: *mut c_void,
    pub demofh: crate::quakefs::FSHandleC,
    pub demopath: [c_char; DEMO_STEM_SIZE],
    pub demofilename: [c_char; DEMO_LABEL_SIZE],
    pub demoactivity: f64,
    pub demospeed: f32,
    pub basedemospeed: f32,
    pub demopaused: c_int,
    pub td_lastframe: c_int,
    pub td_startframe: c_int,
    pub td_starttime: f32,
    pub signon: c_int,
    pub netcon: *mut c_void,
    pub message: SizeBufC,
}

// SAFETY: ClientStatic, FSHandleC and SizeBufC contain only numbers, raw
// pointers and arrays thereof. Zero is the C startup state, not an open handle.
#[no_mangle]
pub static mut cls: ClientStatic = unsafe { core::mem::zeroed() };

/// # Safety
/// Read the persistent client state on the engine thread only.
pub unsafe fn dedicated() -> bool {
    // SAFETY: the engine thread serializes all connection state changes.
    unsafe { cls.state == 0 } // ca_dedicated
}
