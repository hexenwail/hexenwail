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

impl Style {
    pub fn frames(&self) -> (usize, &[c_char]) {
        match &self.map[..self.len as usize] {
            [prefix, rest @ ..] if (b'1'..=b'3').contains(&(*prefix as u8)) => {
                ((*prefix as u8 - b'1') as usize, rest)
            }
            map => (0, map),
        }
    }
}

// H2 and HW transmit a rate selector before the frames. Exclude it from
// the flat light levels just as the animation clock does.
#[no_mangle]
pub unsafe extern "C" fn CL_SetLightstyle(style: &mut Style, map: *const c_char) {
    let mut len = 0;
    while len < style.map.len() - 1 && *map.add(len) != 0 {
        style.map[len] = *map.add(len);
        len += 1;
    }
    style.map[len] = 0;
    style.len = len as i32;
    let (_, frames) = style.frames();
    let (average, peak) = if let Some(&first) = frames.first() {
        let mut total = 0;
        let mut peak = first;
        for &frame in frames {
            total += i32::from(frame);
            peak = peak.max(frame);
        }
        ((total / frames.len() as i32) as c_char, peak)
    } else {
        let normal = (b'a' + 11) as c_char;
        (normal, normal)
    };
    style.average = average;
    style.peak = peak;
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
