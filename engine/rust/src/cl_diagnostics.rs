// SPDX-License-Identifier: GPL-2.0-or-later
// Copyright (C) 1996-1997  Id Software, Inc.
// Copyright (C) 1997-1998  Raven Software Corp.
// Copyright (C) 2026 Hexenwail contributors.
// Client console diagnostics from hexen2/cl_main.c.

use super::{Entities, Entity, Light, Vec3};
use crate::c_cast::cvt_c;
use crate::client_static::cls;
use crate::cmd::{Cmd_AddCommand, Cmd_Argc, Cmd_Argv};
use crate::cvar::{CvarC, Cvar_SetValueQuick};
use crate::world_trace::{Hull, Trace, SV_RecursiveHullCheck};
use core::{ffi::c_char, ptr};

#[repr(C)]
struct Diagnostics {
    layout: *const Entities,
    entities: *mut u8,
    count: *const i32,
    view: *const i32,
    angles: *const Vec3,
    eye: *const Vec3,
    time: *const f64,
    world: *const *mut u8,
    frame: usize,
    name: usize,
    hulls: usize,
}

extern "C" {
    static CL_Diagnostics: Diagnostics;
    static mut cl_dlights: [Light; 128];
    static mut sensitivity: CvarC;
    fn CON_Printf(flags: u32, format: *const c_char, ...);
    fn q_strcasecmp(left: *const c_char, right: *const c_char) -> i32;
}

impl Diagnostics {
    unsafe fn entity(&self, index: i32) -> Entity<'_> {
        (*self.layout).slot(self.entities, index as usize)
    }
}

unsafe extern "C" fn lights() {
    if cls.state != 2 { return; }
    let f = &CL_Diagnostics;
    let now = *f.time;
    CON_Printf(0, c"--- r_dlightinfo: cl.time=%.2f ---\n".as_ptr(), now);
    let mut active = 0;
    for i in 0..128 {
        let dl = &cl_dlights[i];
        if f64::from(dl.die) < now || dl.radius == 0.0 { continue; }
        active += 1;
        let [r, g, b, _] = dl.color.map(f64::from);
        let [x, y, z] = dl.origin.map(f64::from);
        CON_Printf(0, c"[%2d] key=%-4d r=%5.1f ttl=%6.3f col=(%.2f,%.2f,%.2f) org=(%.0f,%.0f,%.0f)".as_ptr(),
            i as i32, dl.key, f64::from(dl.radius), f64::from(dl.die - now as f32), r, g, b, x, y, z);
        if dl.key > 0 && dl.key < *f.count {
            let mut ent = f.entity(dl.key);
            let model = *ent.model();
            if model.is_null() {
                CON_Printf(0, c" ent=<no model>".as_ptr());
            } else {
                CON_Printf(0, c" ent=%s ef=%08x be=%02x".as_ptr(), model.add(f.name),
                    *ent.effects() as u32, u32::from(*ent.baseline()));
            }
        }
        CON_Printf(0, c"\n".as_ptr());
    }
    CON_Printf(0, c"--- %d active dlights ---\n".as_ptr(), active);
}

unsafe extern "C" fn entities() {
    if cls.state != 2 { return; }
    let f = &CL_Diagnostics;
    for i in 0..*f.count {
        CON_Printf(0, c"%3i:".as_ptr(), i);
        let mut ent = f.entity(i);
        let model = *ent.model();
        if model.is_null() {
            CON_Printf(0, c"EMPTY\n".as_ptr());
            continue;
        }
        let frame = *ent.base.add(f.frame).cast::<i32>();
        let [x, y, z] = ent.origin().map(f64::from);
        let [p, yaw, roll] = ent.angle().map(f64::from);
        CON_Printf(0, c"%s:%2i  (%5.1f,%5.1f,%5.1f) [%5.1f %5.1f %5.1f]\n".as_ptr(),
            model.add(f.name), frame, x, y, z, p, yaw, roll);
    }
}

unsafe extern "C" fn viewpos() {
    if cls.state != 2 { return; }
    let f = &CL_Diagnostics;
    let [x, y, z] = f.entity(*f.view).origin().map(cvt_c);
    let [pitch, yaw, roll] = (*f.angles).map(cvt_c);
    CON_Printf(0, c"Viewpos: (%i %i %i) %i %i %i\n".as_ptr(), x, y, z, pitch, yaw, roll);
}

unsafe extern "C" fn tracepos() {
    let f = &CL_Diagnostics;
    if cls.state != 2 || (*f.world).is_null() {
        CON_Printf(0, c"Tracepos: not connected\n".as_ptr());
        return;
    }
    let mut start = *f.eye;
    let mut end = [0.0; 3];
    crate::mathlib::AngleVectors((*f.angles).as_ptr(), end.as_mut_ptr(), ptr::null_mut(), ptr::null_mut());
    for i in 0..3 { end[i] = start[i] + 8192.0 * end[i]; }
    // Hull zero only. A miss leaves fraction untouched, unlike a hit at (0,0,0).
    let mut hit = Trace::sweep(end, ptr::null_mut());
    SV_RecursiveHullCheck((*f.world).add(f.hulls).cast::<Hull>(), 0, 0.0, 1.0,
        start.as_mut_ptr(), end.as_mut_ptr(), &mut hit);
    if hit.fraction == 1.0 {
        CON_Printf(0, c"Tracepos: trace didn't hit anything\n".as_ptr());
    } else {
        let [x, y, z] = hit.endpos.map(cvt_c);
        CON_Printf(0, c"Tracepos: (%i %i %i)\n".as_ptr(), x, y, z);
    }
}

unsafe extern "C" fn sensitivity_save() {
    static mut SAVED: f32 = 3.0;
    if Cmd_Argc() != 2 {
        CON_Printf(0, c"sensitivity_save <save/restore>\n".as_ptr());
    } else if q_strcasecmp(Cmd_Argv(1), c"save".as_ptr()) == 0 {
        SAVED = sensitivity.value;
    } else if q_strcasecmp(Cmd_Argv(1), c"restore".as_ptr()) == 0 {
        Cvar_SetValueQuick(&raw mut sensitivity, SAVED);
    }
}

#[no_mangle]
pub unsafe extern "C" fn CL_InitDiagnostics() {
    Cmd_AddCommand(c"entities".as_ptr(), Some(entities));
    Cmd_AddCommand(c"r_dlightinfo".as_ptr(), Some(lights));
    Cmd_AddCommand(c"sensitivity_save".as_ptr(), Some(sensitivity_save));
    Cmd_AddCommand(c"viewpos".as_ptr(), Some(viewpos));
    Cmd_AddCommand(c"r_pos".as_ptr(), Some(viewpos));
    Cmd_AddCommand(c"tracepos".as_ptr(), Some(tracepos));
}
