// SPDX-License-Identifier: GPL-2.0-or-later
// Derived from engine/h2shared/pr_cmds.c.
// Copyright (C) 1996-1997  Id Software, Inc.
// Copyright (C) 1997-1998  Raven Software Corp.
// Copyright (C) 2026 Hexenwail contributors.

//! Frame, direction and sample operands. C owns entity addressing, the
//! ordered random stream and any operation which could abort the current VM.

use core::ffi::{c_char, CStr};

type Vector = [f32; 3];

extern "C" {
    fn cos(angle: f64) -> f64;
    fn sin(angle: f64) -> f64;
}

#[no_mangle]
pub extern "C" fn VM_Degrees(angle: f32, sine: i32) -> f32 {
    // The C builtin rounds to float before calling the double-precision libm.
    let radians = (angle as f64 * core::f64::consts::PI * 2.0 / 360.0) as f32;
    unsafe {
        (if sine != 0 { sin(radians.into()) } else { cos(radians.into()) }) as f32
    }
}

/// # Safety
/// `frame` points to a writable entity frame or weaponframe word.
#[no_mangle]
pub unsafe extern "C" fn VM_Frame(frame: *mut f32, start: f32, end: f32, rewind: i32, hw: i32) -> f32 {
    let current = *frame;
    let mut back = rewind != 0;
    if hw != 0 && !back {
        if start > end {
            back = true;
        } else if !(start < end) {
            *frame = if current == end { start } else { end };
            return 1.0;
        }
    }
    let outside = if back { current > start || current < end } else { current < start || current > end };
    if outside {
        *frame = start;
        0.0
    } else if current == end {
        *frame = start;
        1.0
    } else {
        *frame += if back { -1.0 } else { 1.0 };
        if *frame == end { 2.0 } else { 0.0 }
    }
}

/// # Safety
/// `frame` points to a writable weaponframe. Unlike a normal frame, a single
/// frame range does not force an out-of-range value back into the cycle.
#[no_mangle]
pub unsafe extern "C" fn VM_WeaponFrame(frame: *mut f32, start: f32, end: f32) -> f32 {
    let current = *frame;
    if (end > start && (current > end || current < start)) || (end < start && (current < end || current > start)) {
        *frame = start;
        return 1.0; // started
    }
    if current == end {
        *frame = start;
        return 2.0; // wrapped
    }
    if start > end {
        *frame -= 1.0;
    } else if start < end {
        *frame += 1.0;
    }
    if *frame == end { 3.0 } else { 0.0 }
}

/// # Safety
/// Pointers address three consecutive floats; output may overlap input.
#[no_mangle]
pub unsafe extern "C" fn VM_ConcatV(out: *mut Vector, input: *const Vector, range: *const Vector) {
    let mut result = *input;
    for (v, r) in result.iter_mut().zip(*range) {
        // Preserve the ordered comparisons even for negative ranges and NaNs.
        if *v < -r { *v = -r; }
        if *v > r { *v = r; }
    }
    out.write(result);
}

/// # Safety
/// Each vector is three contiguous floats. For a fixed factor `random` is
/// null and `max` is unused. Otherwise the host supplies three ordered draws.
#[no_mangle]
pub unsafe extern "C" fn VM_Factor(out: *mut Vector, min: *const Vector, max: *const Vector, random: *const Vector,
                                  right: *const Vector, forward: *const Vector, up: *const Vector) {
    let mut scale = *min;
    if !random.is_null() {
        for i in 0..3 {
            scale[i] += ((*max)[i] - scale[i]) * (*random)[i];
        }
    }
    out.write(core::array::from_fn(|i| (*right)[i] * scale[0] + (*forward)[i] * scale[1] + (*up)[i] * scale[2]));
}

/// # Safety
/// Each input contains three floats. `angles` is writable, yaw is preserved.
#[no_mangle]
pub unsafe extern "C" fn VM_Slope(angles: *mut Vector, pitch: f32, new: *const Vector, forward: *const Vector, right: *const Vector) {
    let dot = |a: Vector, b: Vector| a[0] * b[0] + a[1] * b[1] + a[2] * b[2];
    let sign = if dot(*new, *right) < 0.0 { 1.0 } else { -1.0 };
    let d = dot(*new, *forward);
    (*angles)[0] = d * pitch;
    (*angles)[2] = ((1.0 - f64::from(d).abs()) * f64::from(pitch) * sign) as f32;
}

/// # Safety
/// `sample` is a terminated engine string. Empty samples reach the separate
/// precache diagnostic, as in PF_localsound.
#[no_mangle]
pub unsafe extern "C" fn VM_LocalSample(sample: *const c_char) -> i32 {
    CStr::from_ptr(sample).to_bytes().iter().all(|&b| b.is_ascii_alphanumeric() || matches!(b, b'_' | b'-' | b'.' | b'/')) as i32
}

#[repr(C)]
pub struct Entry {
    name: *const c_char,
    number: i32,
    callback: Option<unsafe extern "C" fn()>,
}

/// # Safety
/// The engine supplies its own binding table, and any non-null name points
/// into the active image's validated strings.
#[no_mangle]
pub unsafe extern "C" fn VM_QuakeEntry(first: i32, parm: i32, locals: i32, name: *const c_char, entries: *const Entry, count: usize) -> i32 {
    let table = core::slice::from_raw_parts(entries, count);
    let index = if first == 0 && parm == 0 && locals == 0 && !name.is_null() {
        let name = CStr::from_ptr(name).to_bytes();
        table.iter().position(|row| !row.name.is_null() && name.eq_ignore_ascii_case(CStr::from_ptr(row.name).to_bytes()))
    } else if first < 0 {
        table.iter().position(|row| row.number > 0 && -row.number == first)
    } else {
        None
    };
    index.map_or(-1, |i| i as i32)
}
