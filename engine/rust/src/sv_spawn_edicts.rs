// SPDX-License-Identifier: GPL-2.0-or-later
//
// SV_SpawnServer's edict setup and settling, shared by Hexen II (sv_main.c) and
// HexenWorld (sv_init.c). The world uses the same QuakeC values in both.
//
// Copyright (C) 1996-1997  Id Software, Inc.
// Copyright (C) 1997-1998  Raven Software Corp.
// Copyright (C) 2026 Hexenwail contributors.

#![deny(unsafe_op_in_unsafe_fn)]

use super::{host_frametime, pr_edict_size, EDICT_NUM, Hunk_AllocName, PR_SetEngineString};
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

/// H2 latches a per-map ceiling; HW always allocates its full fixed arena.
///
/// # Safety
/// The new program must have established its edict stride. The server
/// thread owns the hunk and supplies this map's supported slot count.
pub(super) unsafe fn allocate(limit: c_int) -> *mut u8 {
    // SAFETY: read the current VM stride at allocation, in C int arithmetic.
    unsafe { Hunk_AllocName(limit.wrapping_mul(pr_edict_size), c"edicts".as_ptr()).cast() }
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

/// Spawn entities with precaching open. Only on success may H2 mark the
/// server active or HW resolve model numbers. Close precaching before the
/// first physics frame, advancing HW realtime for each frame's physics gate.
///
/// # Safety
/// The server thread owns the initialized world, VM, state and clocks.
/// Entity text must remain readable through spawn callbacks. The clocks
/// must remain writable across physics calls, which may change their values.
pub(super) unsafe fn spawn_and_settle(
    data: *const c_char,
    finish_loading: impl FnOnce(),
    state: *mut c_int,
    active: c_int,
    step: f64,
    realtime: Option<*mut f64>,
    mut physics: impl FnMut() -> crate::vm_callback::VmResult<()>,
) -> crate::vm_callback::VmResult<()> {
    // SAFETY: the live model owns the text. A VM error stops before any
    // completion callback, state change, physics frame or baseline.
    unsafe { crate::vm_call!(ED_LoadFromFile, ED_TryLoadFromFile, data)?; }
    finish_loading();
    // SAFETY: the server owns both fields throughout the transition.
    unsafe {
        *state = active;
        host_frametime = step;
    }
    rules::settle(|| {
        if let Some(clock) = realtime {
            // SAFETY: the clock remains live, but may have changed since the last frame.
            unsafe { *clock += step; }
        }
        physics()
    })
}
