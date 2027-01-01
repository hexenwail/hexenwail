// SPDX-License-Identifier: GPL-2.0-or-later
// Copyright (C) 1996-1997  Id Software, Inc.
// Copyright (C) 1997-1998  Raven Software Corp.
// Copyright (C) 2026 Hexenwail contributors.
// Client console diagnostics from hexen2/cl_main.c.

#![deny(unsafe_op_in_unsafe_fn)]

use super::Vec3;
use crate::cl_init::sensitivity;
use crate::cl_storage::{cl, cl_dlights, cl_entities};
use crate::c_cast::cvt_c;
use crate::client_static::cls;
use crate::cmd::{Cmd_AddCommand, Cmd_Argc, Cmd_Argv};
use crate::cvar::Cvar_SetValueQuick;
use crate::world_trace::{Hull, Trace, SV_RecursiveHullCheck};
use core::{ffi::c_char, ptr};

#[repr(C)]
struct Diagnostics {
    eye: *const Vec3,
    name: usize,
    hulls: usize,
}

use crate::libc_ffi::{CON_Printf, q_strcasecmp};
use crate::print_flags::PRINT_NORMAL;
extern "C" {
    static CL_Diagnostics: Diagnostics;
}

mod policy {
    #![forbid(unsafe_code)]

    use crate::server_client_h2::map::MAX_EDICTS;

    pub(super) fn entities(count: i32) -> core::ops::Range<i32> {
        0..count.min(MAX_EDICTS)
    }

    pub(super) fn view(index: i32) -> Option<usize> {
        // A view can be selected before its first entity update.
        (0..MAX_EDICTS).contains(&index).then_some(index as usize)
    }

    pub(super) fn active(die: f32, radius: f32, now: f64) -> bool {
        !(f64::from(die) < now || radius == 0.0)
    }
}

/// # Safety
/// Engine-thread diagnostic; connected entities must reference live renderer
/// models with terminated names at the platform-provided offset.
unsafe extern "C" fn lights() {
    // SAFETY: the engine owns client state and the fixed light pool. Borrow
    // only to take the length, never over a console callback.
    if unsafe { cls.state } != 2 { return; }
    let now = unsafe { cl.time };
    let slots = unsafe { (&*(&raw const cl_dlights)).len() };
    // SAFETY: static format, with a double for the timestamp.
    unsafe { CON_Printf(PRINT_NORMAL, c"--- r_dlightinfo: cl.time=%.2f ---\n".as_ptr(), now) };
    let mut active = 0;
    for i in 0..slots {
        // SAFETY: i is in the permanent pool. Copy the printed values before
        // calling out so the console may reenter the renderer.
        let dl = unsafe { &cl_dlights[i] };
        if !policy::active(dl.die, dl.radius, now) { continue; }
        active += 1;
        let key = dl.key;
        let radius = f64::from(dl.radius);
        let ttl = f64::from(dl.die - now as f32);
        let [r, g, b, _] = dl.color.map(f64::from);
        let [x, y, z] = dl.origin.map(f64::from);
        // SAFETY: static format, promoted numeric arguments only.
        unsafe {
            CON_Printf(PRINT_NORMAL, c"[%2d] key=%-4d r=%5.1f ttl=%6.3f col=(%.2f,%.2f,%.2f) org=(%.0f,%.0f,%.0f)".as_ptr(),
                i as i32, key, radius, ttl, r, g, b, x, y, z);
        }
        // SAFETY: consult the current count after the console callback.
        if key > 0 && policy::entities(unsafe { cl.num_entities }).contains(&key) {
            // SAFETY: key is bounded by both the count and the pool capacity.
            let ent = unsafe { &cl_entities[key as usize] };
            let model = ent.model;
            if model.is_null() {
                // SAFETY: static format with no substitutions.
                unsafe { CON_Printf(PRINT_NORMAL, c" ent=<no model>".as_ptr()) };
            } else {
                let effects = ent.effects as u32;
                let flags = u32::from(ent.baseline.flags);
                // SAFETY: model is live; C supplies offsetof(qmodel_t, name).
                // The two hex arguments are unsigned ints, not bytes.
                unsafe {
                    CON_Printf(PRINT_NORMAL, c" ent=%s ef=%08x be=%02x".as_ptr(),
                        model.add(CL_Diagnostics.name), effects, flags);
                }
            }
        }
        // SAFETY: static format with no substitutions.
        unsafe { CON_Printf(PRINT_NORMAL, c"\n".as_ptr()) };
    }
    // SAFETY: active is an int bounded by the fixed light pool.
    unsafe { CON_Printf(PRINT_NORMAL, c"--- %d active dlights ---\n".as_ptr(), active) };
}

/// # Safety
/// Engine-thread diagnostic; non-null entity models must be live and named.
unsafe extern "C" fn entities() {
    // SAFETY: the command dispatcher serializes reads of client state.
    if unsafe { cls.state } != 2 { return; }
    for i in policy::entities(unsafe { cl.num_entities }) {
        // SAFETY: static format with one int. Acquire the entity only after
        // this call so the prefix may trigger another console command.
        unsafe { CON_Printf(PRINT_NORMAL, c"%3i:".as_ptr(), i) };
        // SAFETY: the bounded range cannot outgrow the permanent entity pool.
        let ent = unsafe { &cl_entities[i as usize] };
        let model = ent.model;
        if model.is_null() {
            // SAFETY: static format with no substitutions.
            unsafe { CON_Printf(PRINT_NORMAL, c"EMPTY\n".as_ptr()) };
            continue;
        }
        let [x, y, z] = ent.origin.map(f64::from);
        let [p, yaw, roll] = ent.angles.map(f64::from);
        let frame = ent.frame;
        // SAFETY: C supplies the live model's name offset. No pool borrow
        // survives this call; all floating-point arguments are promoted.
        unsafe {
            CON_Printf(PRINT_NORMAL, c"%s:%2i  (%5.1f,%5.1f,%5.1f) [%5.1f %5.1f %5.1f]\n".as_ptr(),
                model.add(CL_Diagnostics.name), frame, x, y, z, p, yaw, roll);
        }
    }
}

/// # Safety
/// Called on the engine thread with initialized client storage.
unsafe extern "C" fn viewpos() {
    // SAFETY: connection and view selection belong to this engine thread.
    if unsafe { cls.state } != 2 { return; }
    let Some(index) = policy::view(unsafe { cl.view_entity }) else { return };
    // SAFETY: view was checked against the pool; both vectors are copied.
    let [x, y, z] = unsafe { cl_entities[index].origin }.map(cvt_c);
    let [pitch, yaw, roll] = unsafe { cl.view_angles }.map(cvt_c);
    // SAFETY: six int arguments match the static format.
    unsafe { CON_Printf(PRINT_NORMAL, c"Viewpos: (%i %i %i) %i %i %i\n".as_ptr(), x, y, z, pitch, yaw, roll) };
}

/// # Safety
/// Engine-thread command; the renderer must supply a live eye vector and
/// a valid hull-zero tree for a non-null connected world.
unsafe extern "C" fn tracepos() {
    // SAFETY: connection and world are read on their owning thread.
    if unsafe { cls.state != 2 || cl.world.is_null() } {
        // SAFETY: static format with no substitutions.
        unsafe { CON_Printf(PRINT_NORMAL, c"Tracepos: not connected\n".as_ptr()) };
        return;
    }
    // SAFETY: C exports the address of r_refdef.vieworg; take a value copy.
    let mut start = unsafe { *CL_Diagnostics.eye };
    let mut end = [0.0; 3];
    // SAFETY: input and output are disjoint three-float vectors. The right
    // and up outputs are optional and the routine retains no pointers.
    unsafe {
        crate::mathlib::AngleVectors((&raw const cl.view_angles).cast(), end.as_mut_ptr(), ptr::null_mut(), ptr::null_mut());
    }
    end = crate::vector::advance(start, 8192.0, end);
    // Hull zero only. A miss leaves fraction untouched, unlike a hit at (0,0,0).
    let mut hit = Trace::sweep(end, ptr::null_mut());
    // SAFETY: C supplies offsetof(qmodel_t, hulls) for this renderer. The
    // connected world owns hull zero; both vectors and trace are stack locals.
    unsafe {
        SV_RecursiveHullCheck(cl.world.add(CL_Diagnostics.hulls).cast::<Hull>(), 0, 0.0, 1.0,
            start.as_mut_ptr(), end.as_mut_ptr(), &mut hit);
    }
    if hit.fraction == 1.0 {
        // SAFETY: static format with no substitutions.
        unsafe { CON_Printf(PRINT_NORMAL, c"Tracepos: trace didn't hit anything\n".as_ptr()) };
    } else {
        let [x, y, z] = hit.endpos.map(cvt_c);
        // SAFETY: three int arguments match the static format.
        unsafe { CON_Printf(PRINT_NORMAL, c"Tracepos: (%i %i %i)\n".as_ptr(), x, y, z) };
    }
}

/// # Safety
/// Called by the engine command dispatcher with sensitivity registered.
unsafe extern "C" fn sensitivity_save() {
    static mut SAVED: f32 = 3.0;
    // SAFETY: dispatch owns the token array until the next command.
    if unsafe { Cmd_Argc() } != 2 {
        // SAFETY: static format with no substitutions.
        unsafe { CON_Printf(PRINT_NORMAL, c"sensitivity_save <save/restore>\n".as_ptr()) };
        return;
    }
    // SAFETY: the current token and literals are terminated; neither
    // comparison invokes the dispatcher.
    let action = unsafe { Cmd_Argv(1) };
    if unsafe { q_strcasecmp(action, c"save".as_ptr()) } == 0 {
        // SAFETY: both globals are owned by the engine thread.
        unsafe { SAVED = sensitivity.value };
    } else if unsafe { q_strcasecmp(action, c"restore".as_ptr()) } == 0 {
        // SAFETY: pass the registered cvar address and a copy of SAVED.
        unsafe { Cvar_SetValueQuick(&raw mut sensitivity, SAVED) };
    }
}

/// # Safety
/// Register once on the engine thread during command system startup.
pub(crate) unsafe fn init() {
    for (name, callback) in [
        (c"entities", entities as unsafe extern "C" fn()),
        (c"r_dlightinfo", lights),
        (c"sensitivity_save", sensitivity_save),
        (c"viewpos", viewpos),
        (c"r_pos", viewpos),
        (c"tracepos", tracepos),
    ] {
        // SAFETY: permanent names and C callbacks registered during startup.
        unsafe { Cmd_AddCommand(name.as_ptr(), Some(callback)) };
    }
}
