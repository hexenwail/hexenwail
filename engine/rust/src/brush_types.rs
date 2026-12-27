// SPDX-License-Identifier: GPL-2.0-or-later
// Native client BSP and lightstyle records shared by the client and renderers.
// Copyright (C) 1996-1997  Id Software, Inc.
// Copyright (C) 1997-1998  Raven Software Corp.
// Copyright (C) 2026 Hexenwail contributors.

use core::ffi::{c_char, c_void};

#[repr(C)]
pub struct Style {
    pub len: i32,
    pub map: [c_char; 64],
    pub average: c_char,
    pub peak: c_char,
}

#[repr(C)]
pub struct Plane {
    pub normal: [f32; 3],
    pub dist: f32,
    pub kind: u8,
    pub signbits: u8,
    pub pad: [u8; 2],
}

#[repr(C)]
pub struct Node {
    pub contents: i32,
    pub visframe: i32,
    pub bounds: [f32; 6],
    pub parent: *mut Node,
    pub plane: *mut Plane,
    pub children: [*mut Node; 2],
    pub surfaces: [u32; 2],
}
#[repr(C)]
pub struct Leaf {
    pub contents: i32,
    pub visframe: i32,
    pub bounds: [f32; 6],
    pub parent: *mut Node,
    pub vis: *mut u8,
    pub efrags: *mut c_void,
    pub marks: *mut *mut u8,
    pub count: i32,
    pub key: i32,
    pub ambient: [u8; 4],
}
