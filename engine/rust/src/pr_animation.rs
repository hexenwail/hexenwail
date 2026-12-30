// SPDX-License-Identifier: GPL-2.0-or-later
// Derived from engine/h2shared/pr_cmds.c.
// Copyright (C) 1996-1997  Id Software, Inc.
// Copyright (C) 1997-1998  Raven Software Corp.
// Copyright (C) 2026 Hexenwail contributors.

//! Frame, direction and sample operands. C owns entity addressing, the
//! ordered random stream and any operation which could abort the current VM.

#![deny(unsafe_op_in_unsafe_fn)]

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
    // SAFETY: Both libm functions accept every double and retain no state.
    unsafe {
        (if sine != 0 { sin(radians.into()) } else { cos(radians.into()) }) as f32
    }
}

mod animation {
    #![forbid(unsafe_code)]
    use super::Vector;

    pub(super) fn frame(frame: &mut f32, start: f32, end: f32, rewind: i32, hw: i32) -> f32 {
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

    // Unlike a normal frame, a single-frame range does not force an
    // out-of-range weaponframe back into the cycle.
    pub(super) fn weapon(frame: &mut f32, start: f32, end: f32) -> f32 {
        let current = *frame;
        if (end > start && (current > end || current < start))
            || (end < start && (current < end || current > start)) {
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

    pub(super) fn concat(mut input: Vector, range: Vector) -> Vector {
        for (v, r) in input.iter_mut().zip(range) {
            // Preserve the ordered comparisons even for negative ranges and NaNs.
            if *v < -r { *v = -r; }
            if *v > r { *v = r; }
        }
        input
    }

    pub(super) fn factor(mut scale: Vector, draws: Option<(Vector, Vector)>,
                         right: Vector, forward: Vector, up: Vector) -> Vector {
        if let Some((max, random)) = draws {
            for i in 0..3 {
                scale[i] += (max[i] - scale[i]) * random[i];
            }
        }
        core::array::from_fn(|i| right[i] * scale[0] + forward[i] * scale[1] + up[i] * scale[2])
    }

    pub(super) fn slope(pitch: f32, new: Vector, forward: Vector, right: Vector) -> (f32, f32) {
        let dot = |a: Vector, b: Vector| a[0] * b[0] + a[1] * b[1] + a[2] * b[2];
        let sign = if dot(new, right) < 0.0 { 1.0 } else { -1.0 };
        let d = dot(new, forward);
        (d * pitch, ((1.0 - f64::from(d).abs()) * f64::from(pitch) * sign) as f32)
    }

    pub(super) fn local_sample(sample: &[u8]) -> bool {
        sample.iter().all(|&b| b.is_ascii_alphanumeric() || matches!(b, b'_' | b'-' | b'.' | b'/'))
    }
}

/// # Safety
/// `frame` points to one exclusively accessible, initialized entity frame.
#[no_mangle]
pub unsafe extern "C" fn VM_Frame(frame: *mut f32, start: f32, end: f32, rewind: i32, hw: i32) -> f32 {
    // SAFETY: Only this leaf accesses the frame; the borrow ends before VM reentry.
    animation::frame(unsafe { &mut *frame }, start, end, rewind, hw)
}

/// # Safety
/// `frame` points to one exclusively accessible, initialized weaponframe.
#[no_mangle]
pub unsafe extern "C" fn VM_WeaponFrame(frame: *mut f32, start: f32, end: f32) -> f32 {
    // SAFETY: The host lends the weaponframe for this callback-free update.
    animation::weapon(unsafe { &mut *frame }, start, end)
}

/// # Safety
/// `input` and `range` are readable vectors. `out` is writable and may overlap either.
#[no_mangle]
pub unsafe extern "C" fn VM_ConcatV(out: *mut Vector, input: *const Vector, range: *const Vector) {
    // SAFETY: Both complete inputs are readable before the potentially aliasing store.
    let result = animation::concat(unsafe { *input }, unsafe { *range });
    // SAFETY: The output slot holds a full vector.
    unsafe { out.write(result) };
}

/// # Safety
/// `out` is writable and may overlap any readable input vector. For a fixed
/// factor `random` is null and `max` unused. Otherwise both are readable
/// vectors, with three ordered draws in `random`.
#[no_mangle]
pub unsafe extern "C" fn VM_Factor(out: *mut Vector, min: *const Vector, max: *const Vector, random: *const Vector,
                                  right: *const Vector, forward: *const Vector, up: *const Vector) {
    let draws = if random.is_null() {
        None
    } else {
        // SAFETY: Only the randomized form provides these two vectors.
        Some(unsafe { (*max, *random) })
    };
    // SAFETY: Both forms supply the minimum and the three basis vectors.
    let (min, right, forward, up) = unsafe { (*min, *right, *forward, *up) };
    let result = animation::factor(min, draws, right, forward, up);
    // SAFETY: All input reads precede this write to the VM result vector.
    unsafe { out.write(result) };
}

/// # Safety
/// Each input is a readable vector. `angles` is writable and may overlap inputs.
#[no_mangle]
pub unsafe extern "C" fn VM_Slope(angles: *mut Vector, pitch: f32, new: *const Vector, forward: *const Vector, right: *const Vector) {
    // SAFETY: Snapshot the three input vectors before touching any output word.
    let (new, forward, right) = unsafe { (*new, *forward, *right) };
    let (tilt, roll) = animation::slope(pitch, new, forward, right);
    // SAFETY: Both words belong to the output vector; do not touch yaw.
    unsafe {
        (*angles)[0] = tilt;
        (*angles)[2] = roll;
    }
}

/// # Safety
/// `sample` is a terminated engine string. Empty samples reach the separate
/// precache diagnostic, as in PF_localsound.
#[no_mangle]
pub unsafe extern "C" fn VM_LocalSample(sample: *const c_char) -> i32 {
    // SAFETY: The sample is readable through its NUL throughout this leaf.
    let sample = unsafe { CStr::from_ptr(sample) };
    animation::local_sample(sample.to_bytes()) as i32
}

#[repr(C)]
pub struct Entry {
    name: *const c_char,
    number: i32,
    callback: Option<unsafe extern "C" fn()>,
}

/// # Safety
/// `entries` addresses a non-null, immutable table of `count` initialized
/// entries. Any non-null name, including each row name, is a terminated
/// string in immutable storage for this call.
#[no_mangle]
pub unsafe extern "C" fn VM_QuakeEntry(first: i32, parm: i32, locals: i32, name: *const c_char, entries: *const Entry, count: usize) -> i32 {
    // SAFETY: The host supplies its binding table and count together.
    let table = unsafe { core::slice::from_raw_parts(entries, count) };
    let index = if first == 0 && parm == 0 && locals == 0 && !name.is_null() {
        // SAFETY: A non-null query points into the active image's validated strings.
        let name = unsafe { CStr::from_ptr(name) }.to_bytes();
        table.iter().position(|row| {
            if row.name.is_null() { return false; }
            // SAFETY: A named binding carries a terminated name, not a callback.
            let binding = unsafe { CStr::from_ptr(row.name) }.to_bytes();
            name.eq_ignore_ascii_case(binding)
        })
    } else if first < 0 {
        table.iter().position(|row| row.number > 0 && -row.number == first)
    } else {
        None
    };
    index.map_or(-1, |i| i as i32)
}
