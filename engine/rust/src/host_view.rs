// SPDX-License-Identifier: GPL-2.0-or-later
// Copyright (C) 1996-1997  Id Software, Inc.
// Copyright (C) 1997-1998  Raven Software Corp.
// Copyright (C) 2001 contributors of the Anvil of Thyrion project
// Copyright (C) 2005-2012  O.Sezer <sezero@users.sourceforge.net>
// Copyright (C) 2026 Hexenwail contributors.

use crate::cmd::{Cmd_Argc, Cmd_Argv};
use crate::edict_h2::Edict;
use crate::server_client_h2::{map::MAX_MODELS, sv, PRINT_NORMAL};
use core::ffi::{c_char, CStr};
use core::ptr;

extern "C" {
    fn EDICT_NUM(n: i32) -> *mut u8;
    fn PR_GetString(offset: i32) -> *const c_char;
    fn CON_Printf(flags: u32, fmt: *const c_char, ...);
    fn atoi(s: *const c_char) -> i32;
    fn Host_ModelSlots() -> *mut *mut u8;
    fn Host_AliasFrames(model: *mut u8) -> i32;
    fn Host_TryLoadModel(name: *const c_char, model: *mut *mut u8) -> i32;
    fn Host_TryFrameName(model: *mut u8, frame: i32, name: *mut *const c_char) -> i32;
}

unsafe fn viewthing() -> Option<*mut Edict> {
    // Both the count and the edicts can outlive a disconnect (#805).
    if sv.active != 0 {
        for i in 0..sv.map.num_edicts {
            let ent = EDICT_NUM(i).cast::<Edict>();
            if CStr::from_ptr(PR_GetString((*ent).v.classname)) == c"viewthing" {
                return Some(ent);
            }
        }
    }
    CON_Printf(PRINT_NORMAL, c"No viewthing on map\n".as_ptr());
    None
}

unsafe fn slot(ent: *mut Edict) -> Option<*mut *mut u8> {
    let index = (*ent).v.modelindex as usize;
    (1..MAX_MODELS)
        .contains(&index)
        .then(|| Host_ModelSlots().add(index))
}

#[no_mangle]
pub unsafe extern "C" fn Host_Viewmodel_f() {
    // Mod_FindName treats an empty name as fatal even for optional loads.
    if Cmd_Argc() < 2 || *Cmd_Argv(1) == 0 {
        CON_Printf(PRINT_NORMAL, c"usage: viewmodel <modelname>\n".as_ptr());
        return;
    }
    let Some(ent) = viewthing() else {
        return;
    };
    let Some(dst) = slot(ent) else {
        CON_Printf(PRINT_NORMAL, c"viewthing has no model slot\n".as_ptr());
        return;
    };
    let mut model = ptr::null_mut();
    if Host_TryLoadModel(Cmd_Argv(1), &mut model) != 0 {
        return;
    }
    if model.is_null() {
        CON_Printf(PRINT_NORMAL, c"Can't load %s\n".as_ptr(), Cmd_Argv(1));
        return;
    }
    (*ent).v.frame = 0.0;
    *dst = model;
}

unsafe fn frame(step: i32) {
    let Some(ent) = viewthing() else {
        return;
    };
    let model = slot(ent).map_or(ptr::null_mut(), |p| *p);
    let count = if model.is_null() {
        0
    } else {
        Host_AliasFrames(model)
    };
    if count <= 0 {
        CON_Printf(PRINT_NORMAL, c"viewthing has no alias model\n".as_ptr());
        return;
    }
    let value = if step == 0 {
        atoi(Cmd_Argv(1)) as f32
    } else {
        (*ent).v.frame + step as f32
    };
    // max maps NaN to zero. Preserve fractional frames below the upper bound.
    let value = if value >= count as f32 {
        (count - 1) as f32
    } else {
        value.max(0.0)
    };
    (*ent).v.frame = value;
    if step != 0 {
        let mut name = ptr::null();
        if Host_TryFrameName(model, value as i32, &mut name) == 0 && !name.is_null() {
            CON_Printf(PRINT_NORMAL, c"frame %i: %s\n".as_ptr(), value as i32, name);
        }
    }
}

#[no_mangle]
pub unsafe extern "C" fn Host_Viewframe_f() {
    frame(0);
}
#[no_mangle]
pub unsafe extern "C" fn Host_Viewnext_f() {
    frame(1);
}
#[no_mangle]
pub unsafe extern "C" fn Host_Viewprev_f() {
    frame(-1);
}
