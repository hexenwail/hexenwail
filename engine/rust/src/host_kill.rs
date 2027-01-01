// SPDX-License-Identifier: GPL-2.0-or-later
// Copyright (C) 1996-1997  Id Software, Inc.
// Copyright (C) 1997-1998  Raven Software Corp.
// Copyright (C) 2001 contributors of the Anvil of Thyrion project
// Copyright (C) 2005-2012  O.Sezer <sezero@users.sourceforge.net>
// Copyright (C) 2026 Hexenwail contributors.

#![deny(unsafe_op_in_unsafe_fn)]

#[cfg(feature = "engine_storage")]
use crate::libc_ffi::h2_print::SV_ClientPrintf;
#[cfg(not(feature = "engine_storage"))]
use core::ffi::c_char;

// The command replay compiles this file as its crate root.
#[cfg(not(feature = "engine_storage"))]
#[forbid(unsafe_code)]
mod player_commands;

mod policy {
    #![forbid(unsafe_code)]

    pub(super) fn kill_time(health: f32, deadflag: f32, time: f64) -> Option<f32> {
        if crate::player_commands::already_dead(health, deadflag, 0.0) {
            None
        } else {
            Some(time as f32)
        }
    }
}

/// # Safety
/// Dispatch on the host thread with live command arguments. For a client
/// command the current player, edict pool and VM globals must be installed.
#[cfg(feature = "engine_storage")]
#[no_mangle]
pub unsafe extern "C" fn Host_Kill_f() {
    use crate::player_h2::sv_player;
    use crate::server_client_h2::{sv, sv_globals};
    // SAFETY: routing consumes this command or leaves a live server player.
    if !unsafe { crate::host_cheats::player_command() } {
        return;
    }
    // SAFETY: the routed player's edict belongs to this map. Pass values and
    // raw VM slots only, since ClientKill may replace the active player.
    unsafe {
        client_kill(
            (*sv_player).v.health,
            (*sv_player).v.deadflag,
            sv.time,
            (sv_player as usize).wrapping_sub(sv.map.edicts as usize) as i32,
            sv_globals.time,
            sv_globals.self_entity,
            *sv_globals.client_kill,
        );
    }
}

// The command replay supplies these fields from its own host layout. Neither
// host holds a reference into the VM across a re-entrant ClientKill call.
/// # Safety
/// Run in the current client's command context. For a live player, provide
/// writable time and self slots and the loaded program's ClientKill index.
/// The dispatcher must handle VM cancellation after this function returns.
#[cfg_attr(not(feature = "engine_storage"), export_name = "Host_ClientKill")]
pub unsafe extern "C" fn client_kill(
    health: f32,
    deadflag: f32,
    time: f64,
    entity: i32,
    vm_time: *mut f32,
    vm_self: *mut i32,
    function: i32,
) {
    #[cfg(not(feature = "engine_storage"))]
    extern "C" {
        fn SV_ClientPrintf(flags: u32, fmt: *const c_char, ...);
    }
    let Some(time) = policy::kill_time(health, deadflag, time) else {
        // SAFETY: the current client owns the reply stream; no format arguments.
        unsafe { SV_ClientPrintf(0, c"Can't suicide -- already dead!\n".as_ptr()) };
        return;
    };
    // SAFETY: both caller-supplied globals are writable before VM entry.
    unsafe {
        *vm_time = time;
        *vm_self = entity;
    }
    // Cmd_TryInvoke observes any recorded failure on return; do not unwind
    // through the Rust dispatcher or perform more work after the VM call.
    #[cfg(feature = "engine_storage")]
    // SAFETY: arguments are installed and no borrow crosses VM entry.
    let _ = unsafe { crate::vm_callback::execute(function, c"ClientKill".as_ptr()) };
    #[cfg(not(feature = "engine_storage"))]
    {
        extern "C" {
            fn PR_TryExecuteProgram(function: i32, name: *const c_char) -> i32;
        }
        // SAFETY: the replay supplies the same slots and checked VM entry.
        unsafe { PR_TryExecuteProgram(function, c"ClientKill".as_ptr()) };
    }
}
