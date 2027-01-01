// SPDX-License-Identifier: GPL-2.0-or-later
// Copyright (C) 1996-1997  Id Software, Inc.
// Copyright (C) 1997-1998  Raven Software Corp.
// Copyright (C) 2026  Contributors of the uHexen2 project
// Copyright (C) 2026 Hexenwail contributors.
//
// Lightstyle animation and shared brush lightmaps for GL, GLES and software.
// The render thread owns the style values, surfaces and frame-local mark pool.

#![deny(unsafe_op_in_unsafe_fn)]

use crate::brush_types::{Plane, Style};
use crate::cvar::CvarC;
use crate::shared_consts::H2_MAX_LIGHTSTYLES;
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
    static mut cl_lightstyle: [Style; H2_MAX_LIGHTSTYLES];
    static mut d_lightstylevalue: [i32; H2_MAX_LIGHTSTYLES];
    static r_dlightmark_layout: Layout;
}
use crate::libc_ffi::CON_Printf;

#[forbid(unsafe_code)]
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

#[forbid(unsafe_code)]
fn level(letter: c_char) -> i32 {
    (i32::from(letter) - i32::from(b'a')) * 22
}

#[forbid(unsafe_code)]
fn animate(
    styles: &[Style; H2_MAX_LIGHTSTYLES], values: &mut [i32; H2_MAX_LIGHTSTYLES],
    time: f64, flat: i32, lerp: bool,
) {
    // Most maps use only the low slots. Clear stale values from the last map.
    let count = styles.iter().rposition(|s| s.len != 0).map_or(0, |i| i + 1);
    values[count..].fill(256);
    let mut clocks = [None; 3];
    for (style, value) in styles[..count].iter().zip(values) {
        let (rate, frames) = style.frames();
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

/// # Safety
/// Run on the render thread with initialized clock, cvars and bounded
/// network lightstyles. No other code may access the output during animation.
#[no_mangle]
pub unsafe extern "C" fn R_AnimateLight() {
    // SAFETY: engine storage owns the live client clock.
    #[cfg(feature = "engine_storage")]
    let time = unsafe { cl.time };
    // SAFETY: standalone renderers bind the same clock by pointer.
    #[cfg(not(feature = "engine_storage"))]
    let time = unsafe { *r_lightstyle_time };
    // SAFETY: the renderer owns disjoint arrays and cvars, and animate
    // performs no engine calls while they are borrowed.
    let (styles, values, flat, lerp) = unsafe {
        (&*ptr::addr_of!(cl_lightstyle), &mut *ptr::addr_of_mut!(d_lightstylevalue),
         r_flatlightstyles.integer, r_lerplightstyles.integer != 0)
    };
    animate(styles, values, time, flat, lerp);
}

use crate::Vec3;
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
struct Cursor {
    frame: Option<i32>,
    used: usize,
}

#[forbid(unsafe_code)]
impl Cursor {
    fn reserve(&mut self, frame: i32) -> Option<usize> {
        if self.frame != Some(frame) {
            self.frame = Some(frame);
            self.used = 0;
        }
        if self.used == CAPACITY { return None; }
        let slot = self.used;
        self.used += 1;
        Some(slot)
    }
}

static mut CURSOR: Cursor = Cursor { frame: None, used: 0 };
static mut UNKNOWN: Mark = EMPTY;
static mut WARNED: bool = false;

// Only allocate when a second entity marks this surface. R_MarkLights
// clears its list before the first mark of each frame. Never borrow the
// entire pool: other surfaces still hold pointers into its occupied prefix.
/// # Safety
/// The renderer exclusively owns the cursor and all marks from previous
/// frames have expired. `entity` must remain live throughout this frame.
unsafe fn alloc(entity: Entity, bits: Bits, frame: i32) -> Option<*mut Mark> {
    // SAFETY: no engine calls or other cursor users during reservation.
    let cursor = unsafe { &mut *ptr::addr_of_mut!(CURSOR) };
    let slot = cursor.reserve(frame)?;
    // SAFETY: reserve returns an unused in-bounds slot. Publish it only
    // after initialization, leaving other surfaces' marks alone.
    let mark = unsafe { ptr::addr_of_mut!(POOL).cast::<Mark>().add(slot) };
    // SAFETY: this frame has not yet exposed a pointer to this slot.
    unsafe { mark.write(Mark { entity, bits, next: ptr::null_mut() }) };
    Some(mark)
}

/// # Safety
/// Call on the render thread between maps, with no outstanding mark users.
#[no_mangle]
pub unsafe extern "C" fn R_DlightMark_NewMap() {
    // SAFETY: the new map can reuse the previous map's frame stamp.
    unsafe { CURSOR.frame = None };
}

/// # Safety
/// `surface` and its exclusive `head` slot belong to the active renderer.
/// The chain contains only live marks from `frame`, not the overflow
/// sentinel. `light` indexes the four mask words and `entity` lives this frame.
unsafe fn record(surface: *mut u8, head: &mut *mut Mark, entity: Entity, light: usize, frame: i32) -> Option<()> {
    if head.is_null() {
        // All bits set before the first conflict belonged to the first entity.
        // SAFETY: native offsets identify the initialized first owner and
        // mask, disjoint from head. The renderer owns the current mark pool.
        let (first, bits) = unsafe {
            let layout = &r_dlightmark_layout;
            (*surface.add(layout.entity).cast::<Entity>(), *surface.add(layout.bits).cast::<Bits>())
        };
        // SAFETY: the first owner's lifetime spans this frame.
        *head = unsafe { alloc(first, bits, frame) }?;
    }
    let mut tail = head;
    for _ in 0..CAPACITY {
        if tail.is_null() {
            // SAFETY: only this frame's unoccupied pool suffix can be allocated.
            *tail = unsafe { alloc(entity, [0; 4], frame) }?;
        }
        // SAFETY: the link names an initialized current-frame mark. Only
        // this traversal mutates it, and no borrow survives a callback.
        let mark = unsafe { &mut **tail };
        if mark.entity == entity {
            mark.bits[light >> 5] |= 1 << (light & 31);
            return Some(());
        }
        tail = &mut mark.next;
    }
    None
}

/// # Safety
/// Run on the render thread after the surface's first mark this frame and
/// before adding `light` (0..MAX_DLIGHTS) to its mask. The native layout, entities
/// and current-frame mark links must remain live and exclusively managed.
#[no_mangle]
pub unsafe extern "C" fn R_DlightMark_Shared(surface: *mut u8, light: i32, entity: Entity, frame: i32) {
    // SAFETY: DLIGHTMARK_LAYOUT points to this surface's exclusive head slot.
    let head = unsafe { &mut *surface.add(r_dlightmark_layout.marks).cast::<*mut Mark>() };
    let unknown = ptr::addr_of_mut!(UNKNOWN);
    // SAFETY: the sentinel is never traversed; other chains belong to frame.
    if *head == unknown || unsafe { record(surface, head, entity, light as usize, frame) }.is_some() {
        return;
    }
    *head = unknown;
    // SAFETY: render-thread only. Set both the sentinel and warning latch
    // before the console callback, with no live mark or cursor borrows.
    if !unsafe { ptr::addr_of_mut!(WARNED).replace(true) } {
        use crate::print_flags::PRINT_DEVEL;
        // SAFETY: the static format takes exactly one promoted C int.
        unsafe {
            CON_Printf(PRINT_DEVEL, c"R_DlightMark_Shared: more than %d shared-submodel marks in a frame; \
                some dlights skip the one-sided test (GitHub #496)\n".as_ptr(), CAPACITY as i32);
        }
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

#[forbid(unsafe_code)]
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

/// # Safety
/// Supply a live surface with this frame's marks and native layout, a light
/// index in 0..MAX_DLIGHTS, readable world coordinates and a separate writable vec3.
/// The model transform must return normally and leave the BSP, entities
/// and frame-local pool live throughout the walk.
#[no_mangle]
pub unsafe extern "C" fn R_DlightSurfaceOrigin(
    surface: *const u8, light: i32, world: *const Vec3, out: *mut Vec3,
) -> i32 {
    // SAFETY: the renderer exports constant native offsets and a transform.
    let layout = unsafe { &r_dlightmark_layout };
    // SAFETY: both ownership fields were set when this surface was marked.
    let (first, mut mark) = unsafe {
        (*surface.add(layout.entity).cast::<Entity>(), *surface.add(layout.marks).cast::<*const Mark>())
    };
    let known = mark != ptr::addr_of!(UNKNOWN);
    if mark.is_null() || !known {
        // Pool overflow: keep the first space, but skip the one-sided test
        // rather than drop a light that may have come through another copy.
        // SAFETY: first is the live original owner (null for the world);
        // the caller supplies distinct input and output vectors.
        unsafe { (layout.model_origin)(first, world, out) };
        return known as i32;
    }
    // The copies share one lightmap. Only entities that marked this light
    // compete, and a strict comparison preserves first-marked order on ties.
    let mut best = None;
    for _ in 0..CAPACITY {
        if mark.is_null() { break; }
        // SAFETY: a non-null, non-sentinel link identifies a live pool slot.
        // Copy what we need rather than holding a reference in the callback.
        let (entity, word, next) = unsafe {
            ((*mark).entity, (*mark).bits[light as usize >> 5], (*mark).next)
        };
        if word & (1 << (light & 31)) != 0 {
            let mut origin = [0.0; 3];
            // SAFETY: the mark's entity is live, and origin is a fresh vec3.
            unsafe { (layout.model_origin)(entity, world, &mut origin) };
            // SAFETY: native offsets select the face's plane, leading pair
            // of texinfo axes and two i32 pairs. Borrow only for this score.
            let face = unsafe {
                Face {
                    plane: &**surface.add(layout.plane).cast::<*const Plane>(),
                    axes: &**surface.add(layout.texinfo).cast::<*const [[f32; 4]; 2]>(),
                    mins: &*surface.add(layout.mins).cast::<[i32; 2]>(),
                    extents: &*surface.add(layout.extents).cast::<[i32; 2]>(),
                }
            };
            let distance = face.distance_sq(origin);
            if best.is_none_or(|previous| distance < previous) {
                best = Some(distance);
                // SAFETY: the destination is separate from world and the BSP.
                unsafe { out.write(origin) };
            }
        }
        mark = next;
    }
    if best.is_none() {
        // SAFETY: no copy marked the light; the first owner is still live.
        unsafe { (layout.model_origin)(first, world, out) };
    }
    1
}
