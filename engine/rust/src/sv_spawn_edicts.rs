// SPDX-License-Identifier: GPL-2.0-or-later
//
// SV_SpawnServer's edict setup and settling, shared by Hexen II (sv_main.c) and
// HexenWorld (sv_init.c). The world uses the same QuakeC values in both.
//
// Copyright (C) 1996-1997  Id Software, Inc.
// Copyright (C) 1997-1998  Raven Software Corp.
// Copyright (C) 2026 Hexenwail contributors.

#![deny(unsafe_op_in_unsafe_fn)]

use super::{EDICT_NUM, PR_SetEngineString};
#[cfg(not(feature = "vm_callbacks"))]
use crate::libc_ffi::ED_LoadFromFile;
use core::ffi::{c_char, c_float, c_int};

#[cfg(feature = "vm_callbacks")]
extern "C" {
    fn ED_TryLoadFromFile(data: *const c_char) -> c_int;
}

#[forbid(unsafe_code)]
mod rules {
    use super::c_int;

    pub(super) fn reserved(clients: c_int, temp_edicts: c_int) -> c_int {
        clients.wrapping_add(1).wrapping_add(temp_edicts)
    }

    pub(super) fn settle(
        mut frame: impl FnMut() -> crate::vm_callback::VmResult<()>,
    ) -> crate::vm_callback::VmResult<()> {
        for _ in 0..2 {
            frame()?;
        }
        Ok(())
    }
}

/// Reserve world, player and temporary slots before looking up any edict.
/// H2 reads the live client limit and array; HW has a fixed set of slots.
///
/// # Safety
/// The server owns `num_edicts` and has allocated edicts for all live
/// client slots. Each `maxclients` read must describe the current array.
pub(super) unsafe fn reserve_clients(
    num_edicts: *mut c_int,
    temp_edicts: c_int,
    maxclients: impl Fn() -> c_int,
    assign: impl Fn(c_int, *mut u8),
) {
    // SAFETY: the caller supplies the live count field, writable before lookup.
    unsafe { *num_edicts = rules::reserved(maxclients(), temp_edicts) };
    let mut i = 0;
    while i < maxclients() {
        // SAFETY: slot zero is the world; i is below the freshly read limit.
        let ent = unsafe { EDICT_NUM(i + 1) };
        assign(i, ent);
        i += 1;
    }
}

/// Only the caller knows the target's edict layout and whether to clear VM extensions.
///
/// # Safety
/// Supply writable fields of edict zero, stable through string registration,
/// and the loaded model's NUL-terminated name for the life of the map.
pub(super) unsafe fn init_world(
    free: *mut c_int,
    model: *mut c_int,
    modelindex: *mut c_float,
    solid: *mut c_float,
    movetype: *mut c_float,
    model_name: *const c_char,
) {
    const SOLID_BSP: c_float = 4.0;
    const MOVETYPE_PUSH: c_float = crate::movetypes::MOVETYPE_PUSH as c_float;
    // SAFETY: the world is allocated and must be live before registration.
    unsafe { *free = 0 };
    // SAFETY: the loader owns this string throughout the map.
    let index = unsafe { PR_SetEngineString(model_name) };
    // SAFETY: registration returned with the world fields still writable.
    unsafe {
        *model = index;
        *modelindex = 1.0;
        *solid = SOLID_BSP;
        *movetype = MOVETYPE_PUSH;
    }
}

/// Spawn the current map's entities while precaching is open. Propagate
/// cancellation before either server can activate the level.
///
/// # Safety
/// The server thread must own the initialized world edict and VM globals.
/// The model's entity text must remain readable through all spawn callbacks.
pub(super) unsafe fn load_entities(data: *const c_char) -> crate::vm_callback::VmResult<()> {
    // SAFETY: both loaders parse the same map-owned text and may reenter the VM.
    unsafe { crate::vm_call!(ED_LoadFromFile, ED_TryLoadFromFile, data) }
}

/// Close precaching before physics. Set the frame duration once, but advance
/// HW realtime before each call or its physics gate can skip the frame.
/// A VM failure stops here, before the next clock advance or any baselines.
///
/// # Safety
/// The server thread owns the state and clock fields. The optional clock
/// must stay writable across physics calls, which may change its value.
pub(super) unsafe fn activate_and_settle(
    state: *mut c_int,
    active: c_int,
    frametime: *mut f64,
    step: f64,
    realtime: Option<*mut f64>,
    mut physics: impl FnMut() -> crate::vm_callback::VmResult<()>,
) -> crate::vm_callback::VmResult<()> {
    // SAFETY: publish the two caller-owned fields before the first callback.
    unsafe {
        *state = active;
        *frametime = step;
    }
    rules::settle(|| {
        if let Some(clock) = realtime {
            // SAFETY: the clock remains live, but may have changed since the last frame.
            unsafe { *clock += step; }
        }
        physics()
    })
}
