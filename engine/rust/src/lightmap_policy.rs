// SPDX-License-Identifier: GPL-2.0-or-later
// Copyright (C) 1996-1997  Id Software, Inc.
// Copyright (C) 1997-1998  Raven Software Corp.
// Copyright (C) 2026  Contributors of the uHexen2 project
// Copyright (C) 2026 Hexenwail contributors.
//
// Lightstyle animation and shared brush lightmaps for GL, GLES and software.
// The render thread owns the style values, surfaces and frame-local mark pool.

use crate::brush_types::{Plane, Style};
use crate::cvar::CvarC;
use core::{array, ffi::c_char, ptr};

#[no_mangle]
pub static mut r_lerplightstyles: CvarC = CvarC::new(c"r_lerplightstyles", c"1", 1); // CVAR_ARCHIVE
#[no_mangle]
pub static mut r_flatlightstyles: CvarC = CvarC::new(c"r_flatlightstyles", c"0", 0);

#[cfg(feature = "engine_storage")]
use crate::cl_storage::{cl, cl_lightstyle};

extern "C" {
    #[cfg(not(feature = "engine_storage"))]
    static r_lightstyle_time: *const f64;
    #[cfg(not(feature = "engine_storage"))]
    static mut cl_lightstyle: [Style; 256];
    static mut d_lightstylevalue: [i32; 256];
    static r_dlightmark_layout: Layout;
    fn CON_Printf(flags: u32, fmt: *const c_char, ...);
}

fn clock(time: f64, rate: usize, interpolate: bool) -> (u32, f32) {
    // The client clock is double. Round once to float *before* splitting
    // the frame and fraction. INT_MAX itself rounds up to 2^31 in float.
    let ticks = (time * (10 * (rate + 1)) as f64) as f32;
    if !(0.0..=f64::from(i32::MAX)).contains(&f64::from(ticks)) {
        return (0, 0.0);
    }
    let frame = ticks as i32;
    (frame as u32, if interpolate { ticks - frame as f32 } else { 0.0 })
}

fn level(letter: c_char) -> i32 {
    (i32::from(letter) - i32::from(b'a')) * 22
}

fn animate(styles: &[Style; 256], values: &mut [i32; 256], time: f64, flat: i32, lerp: bool) {
    // Most maps use only the low slots. Clear stale values from the last map.
    let count = styles.iter().rposition(|s| s.len != 0).map_or(0, |i| i + 1);
    values[count..].fill(256);
    let mut clocks = [None; 3];
    for (style, value) in styles[..count].iter().zip(values) {
        let map = &style.map[..style.len as usize];
        let (rate, frames) = match map {
            [prefix, rest @ ..] if (b'1'..=b'3').contains(&(*prefix as u8)) => {
                ((*prefix as u8 - b'1') as usize, rest)
            }
            _ => (0, map),
        };
        *value = match frames {
            [] => 256, // empty or prefix only, even in flat modes
            _ if flat == 1 => level(style.average),
            _ if flat == 2 => level(style.peak),
            [only] => level(*only),
            _ => {
                // Only animated styles need a clock. Share one per rate per frame.
                let (frame, fraction) = *clocks[rate].get_or_insert_with(|| clock(time, rate, lerp));
                let pos = (frame % frames.len() as u32) as usize;
                let current = level(frames[pos]);
                if fraction == 0.0 {
                    current
                } else {
                    let next = level(*frames.get(pos + 1).unwrap_or(&frames[0]));
                    (current as f32 + (next - current) as f32 * fraction) as i32
                }
            }
        };
    }
}

#[no_mangle]
pub unsafe extern "C" fn R_AnimateLight() {
    // CL_SetLightstyleLevels and the network readers use the same bounded map.
    #[cfg(feature = "engine_storage")]
    let time = cl.time;
    #[cfg(not(feature = "engine_storage"))]
    let time = *r_lightstyle_time;
    animate(&*ptr::addr_of!(cl_lightstyle), &mut *ptr::addr_of_mut!(d_lightstylevalue),
            time, r_flatlightstyles.integer, r_lerplightstyles.integer != 0);
}

type Vec3 = [f32; 3];
type Entity = *const u8;
type Bits = [u32; 4];

// The renderers have different msurface_t layouts and GL adjusts player
// pitch. Borrow their actual field offsets and model transform (client.h).
#[repr(C)]
struct Layout {
    bits: usize,
    entity: usize,
    marks: usize,
    plane: usize,
    texinfo: usize,
    mins: usize,
    extents: usize,
    model_origin: unsafe extern "C" fn(Entity, *const Vec3, *mut Vec3),
}

#[repr(C)]
struct Mark {
    entity: Entity,
    bits: Bits,
    next: *mut Mark,
}

const EMPTY: Mark = Mark { entity: ptr::null(), bits: [0; 4], next: ptr::null_mut() };
const CAPACITY: usize = 1024;
static mut POOL: [Mark; CAPACITY] = [const { EMPTY }; CAPACITY];
static mut FRAME: i32 = -1;
static mut USED: usize = 0;
static mut UNKNOWN: Mark = EMPTY;
static mut WARNED: bool = false;

// Only allocate when a second entity marks this surface. R_MarkLights
// clears its list before the first mark of each frame. Never borrow the
// entire pool: other surfaces still hold pointers into its occupied prefix.
unsafe fn alloc(entity: Entity, bits: Bits, frame: i32) -> Option<*mut Mark> {
    if FRAME != frame {
        FRAME = frame;
        USED = 0;
    }
    if USED == CAPACITY {
        return None;
    }
    let mark = ptr::addr_of_mut!(POOL).cast::<Mark>().add(USED);
    USED += 1;
    mark.write(Mark { entity, bits, next: ptr::null_mut() });
    Some(mark)
}

#[no_mangle]
pub unsafe extern "C" fn R_DlightMark_NewMap() {
    FRAME = -1; // the new map can reuse the previous map's frame stamp
}

unsafe fn record(surface: *mut u8, head: &mut *mut Mark, entity: Entity, light: usize, frame: i32) -> Option<()> {
    let layout = &r_dlightmark_layout;
    if head.is_null() {
        // All bits set before the first conflict belonged to the first entity.
        let first = *surface.add(layout.entity).cast::<Entity>();
        let bits = *surface.add(layout.bits).cast::<Bits>();
        *head = alloc(first, bits, frame)?;
    }
    let mut tail = head;
    while !tail.is_null() && (**tail).entity != entity {
        tail = &mut (**tail).next;
    }
    if tail.is_null() {
        *tail = alloc(entity, [0; 4], frame)?;
    }
    (**tail).bits[light >> 5] |= 1 << (light & 31);
    Some(())
}

#[no_mangle]
pub unsafe extern "C" fn R_DlightMark_Shared(surface: *mut u8, light: i32, entity: Entity, frame: i32) {
    let head = &mut *surface.add(r_dlightmark_layout.marks).cast::<*mut Mark>();
    let unknown = ptr::addr_of_mut!(UNKNOWN);
    if *head == unknown || record(surface, head, entity, light as usize, frame).is_some() {
        return;
    }
    *head = unknown;
    if !WARNED {
        WARNED = true;
        const PRINT_DEVEL: u32 = 2;
        CON_Printf(PRINT_DEVEL, c"R_DlightMark_Shared: more than %d shared-submodel marks in a frame; \
            some dlights skip the one-sided test (GitHub #496)\n".as_ptr(), CAPACITY as i32);
    }
}

// Squared distance to the face's texel rectangle. Keep the dot products,
// projection and overhangs in float, in the same order as the marking pass.
struct Face<'a> {
    plane: &'a Plane,
    axes: &'a [[f32; 4]; 2],
    mins: &'a [i32; 2],
    extents: &'a [i32; 2],
}

impl Face<'_> {
    fn distance_sq(&self, origin: Vec3) -> f32 {
        let n = self.plane.normal;
        let dist = origin[0] * n[0] + origin[1] * n[1] + origin[2] * n[2] - self.plane.dist;
        let impact: Vec3 = array::from_fn(|i| origin[i] - n[i] * dist);
        let overhang = |i: usize| {
            let [x, y, z, offset] = self.axes[i];
            let l = impact[0] * x + impact[1] * y + impact[2] * z + offset - self.mins[i] as f32;
            let extent = self.extents[i] as f32;
            if l < 0.0 { l } else if l > extent { l - extent } else { 0.0 }
        };
        let (s, t) = (overhang(0), overhang(1));
        s * s + t * t + dist * dist
    }
}

#[no_mangle]
pub unsafe extern "C" fn R_DlightSurfaceOrigin(
    surface: *const u8, light: i32, world: *const Vec3, out: *mut Vec3,
) -> i32 {
    let layout = &r_dlightmark_layout;
    let first = *surface.add(layout.entity).cast::<Entity>();
    let mut mark = *surface.add(layout.marks).cast::<*const Mark>();
    let known = mark != ptr::addr_of!(UNKNOWN);
    if mark.is_null() || !known {
        // Pool overflow: keep the first space, but skip the one-sided test
        // rather than drop a light that may have come through another copy.
        (layout.model_origin)(first, world, out);
        return known as i32;
    }
    let face = Face {
        plane: &**surface.add(layout.plane).cast::<*const Plane>(),
        axes: &**surface.add(layout.texinfo).cast::<*const [[f32; 4]; 2]>(),
        mins: &*surface.add(layout.mins).cast::<[i32; 2]>(),
        extents: &*surface.add(layout.extents).cast::<[i32; 2]>(),
    };
    // The copies share one lightmap. Only entities that marked this light
    // compete, and a strict comparison preserves first-marked order on ties.
    let mut best = None;
    while let Some(m) = mark.as_ref() {
        if m.bits[light as usize >> 5] & (1 << (light & 31)) != 0 {
            let mut origin = [0.0; 3];
            (layout.model_origin)(m.entity, world, &mut origin);
            let distance = face.distance_sq(origin);
            if best.is_none_or(|previous| distance < previous) {
                best = Some(distance);
                *out = origin;
            }
        }
        mark = m.next;
    }
    if best.is_none() {
        (layout.model_origin)(first, world, out);
    }
    1
}
