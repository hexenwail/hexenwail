// SPDX-License-Identifier: GPL-2.0-or-later
// Copyright (C) 1996-1997  Id Software, Inc.
// Copyright (C) 1997-1998  Raven Software Corp.
// Copyright (C) 2001 contributors of the Anvil of Thyrion project
// Copyright (C) 2005-2012  O.Sezer <sezero@users.sourceforge.net>
// Copyright (C) 2026 Hexenwail contributors.

#![deny(unsafe_op_in_unsafe_fn)]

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

#[forbid(unsafe_code)]
mod bounds {
    pub(super) fn slot(modelindex: f32) -> Option<usize> {
        let index = modelindex as usize;
        (1..super::MAX_MODELS).contains(&index).then_some(index)
    }

    // max maps NaN to zero. Preserve fractional frames below the upper bound.
    pub(super) fn frame(value: f32, count: i32) -> f32 {
        if value >= count as f32 {
            (count - 1) as f32
        } else {
            value.max(0.0)
        }
    }
}

/// # Safety
/// The host thread must own the server and its active map's QC string pool.
unsafe fn viewthing() -> Option<*mut Edict> {
    // Both the count and the edicts can outlive a disconnect (#805).
    // SAFETY: only the active server publishes a usable edict range.
    if unsafe { sv.active } != 0 {
        for i in 0..unsafe { sv.map.num_edicts } {
            // SAFETY: the slot is in range; PR_GetString resolves the QC
            // offset to a terminated name, compared before the next lookup.
            let ent = unsafe { EDICT_NUM(i) }.cast::<Edict>();
            if unsafe { CStr::from_ptr(PR_GetString((*ent).v.classname)) } == c"viewthing" {
                return Some(ent);
            }
        }
    }
    // SAFETY: fixed literal without format arguments.
    unsafe { CON_Printf(PRINT_NORMAL, c"No viewthing on map\n".as_ptr()) };
    None
}

/// # Safety
/// `ent` must be a current map edict and the client precache initialized.
unsafe fn slot(ent: *mut Edict) -> Option<*mut *mut u8> {
    // SAFETY: read the live edict before borrowing any precache storage.
    let index = bounds::slot(unsafe { (*ent).v.modelindex })?;
    // SAFETY: Host_ModelSlots exposes exactly MAX_MODELS pointers.
    Some(unsafe { Host_ModelSlots().add(index) })
}

/// # Safety
/// Run in host command dispatch with a live client precache. Successful model
/// loads must preserve the active map; C catches load failures before return.
#[no_mangle]
pub unsafe extern "C" fn Host_Viewmodel_f() {
    // Mod_FindName treats an empty name as fatal even for optional loads.
    // SAFETY: dispatch supplies terminated tokens; the message has no conversions.
    if unsafe { Cmd_Argc() < 2 || *Cmd_Argv(1) == 0 } {
        unsafe { CON_Printf(PRINT_NORMAL, c"usage: viewmodel <modelname>\n".as_ptr()) };
        return;
    }
    // SAFETY: the active-map check precedes every edict access.
    let Some(ent) = (unsafe { viewthing() }) else {
        return;
    };
    // SAFETY: the selected edict is live; no reentrant calls since the lookup.
    let Some(dst) = (unsafe { slot(ent) }) else {
        unsafe { CON_Printf(PRINT_NORMAL, c"viewthing has no model slot\n".as_ptr()) };
        return;
    };
    let mut model = ptr::null_mut();
    // SAFETY: C consumes the name and writes only the local output. On
    // cancellation don't touch the edict, precache or command tokens again.
    if unsafe { Host_TryLoadModel(Cmd_Argv(1), &mut model) } != 0 {
        return;
    }
    if model.is_null() {
        // SAFETY: fetch the terminated token again for this one %s.
        unsafe { CON_Printf(PRINT_NORMAL, c"Can't load %s\n".as_ptr(), Cmd_Argv(1)) };
        return;
    }
    // SAFETY: normal load completion preserves the map and its checked slot.
    unsafe {
        (*ent).v.frame = 0.0;
        *dst = model;
    }
}

/// # Safety
/// Requires the host command context and precache of `Host_Viewmodel_f`.
unsafe fn frame(step: i32) {
    // SAFETY: viewthing checks the active map before resolving an edict.
    let Some(ent) = (unsafe { viewthing() }) else {
        return;
    };
    // SAFETY: slot validates the index of this live edict before dereference.
    let model = unsafe { slot(ent) }.map_or(ptr::null_mut(), |p| unsafe { *p });
    let count = if model.is_null() {
        0
    } else {
        // SAFETY: the occupied precache slot owns a loaded model.
        unsafe { Host_AliasFrames(model) }
    };
    if count <= 0 {
        // SAFETY: literal message, no conversions.
        unsafe { CON_Printf(PRINT_NORMAL, c"viewthing has no alias model\n".as_ptr()) };
        return;
    }
    let value = if step == 0 {
        // SAFETY: even a missing argument supplies an empty C string.
        (unsafe { atoi(Cmd_Argv(1)) }) as f32
    } else {
        // SAFETY: the metadata lookup doesn't replace the map.
        unsafe { (*ent).v.frame + step as f32 }
    };
    let value = bounds::frame(value, count);
    // SAFETY: commit to the selected edict before any cache-loading callback.
    unsafe { (*ent).v.frame = value };
    if step != 0 {
        let mut name = ptr::null();
        // SAFETY: a positive alias count and clamped frame bound the C lookup.
        // Consume its cache-owned name immediately and only after success.
        if unsafe { Host_TryFrameName(model, value as i32, &mut name) } == 0 && !name.is_null() {
            unsafe { CON_Printf(PRINT_NORMAL, c"frame %i: %s\n".as_ptr(), value as i32, name) };
        }
    }
}

/// # Safety
/// Requires the host command context and precache of `Host_Viewmodel_f`.
#[no_mangle]
pub unsafe extern "C" fn Host_Viewframe_f() {
    // SAFETY: dispatch supplies the viewframe token and current map state.
    unsafe { frame(0) };
}

/// # Safety
/// Requires the host command context and precache of `Host_Viewmodel_f`.
#[no_mangle]
pub unsafe extern "C" fn Host_Viewnext_f() {
    // SAFETY: dispatch owns the current map and model cache.
    unsafe { frame(1) };
}

/// # Safety
/// Requires the host command context and precache of `Host_Viewmodel_f`.
#[no_mangle]
pub unsafe extern "C" fn Host_Viewprev_f() {
    // SAFETY: dispatch owns the current map and model cache.
    unsafe { frame(-1) };
}
