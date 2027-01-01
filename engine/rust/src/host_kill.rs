// SPDX-License-Identifier: GPL-2.0-or-later
// Copyright (C) 1996-1997  Id Software, Inc.
// Copyright (C) 1997-1998  Raven Software Corp.
// Copyright (C) 2001 contributors of the Anvil of Thyrion project
// Copyright (C) 2005-2012  O.Sezer <sezero@users.sourceforge.net>
// Copyright (C) 2026 Hexenwail contributors.

#![deny(unsafe_op_in_unsafe_fn)]

use super::player_commands::already_dead;
#[cfg(not(feature = "engine_storage"))]
use super::sv_player;
use crate::libc_ffi::h2_print::SV_ClientPrintf;
#[cfg(feature = "engine_storage")]
use crate::player_h2::sv_player;
use crate::server_client_h2::{sv, sv_globals, PRINT_NORMAL};
use crate::vm_callback::execute;

/// # Safety
/// Dispatch on the host thread with live command arguments. For a client
/// command the current player, edict pool and VM globals must be installed.
/// The replay dispatches only client commands. The dispatcher must handle
/// VM cancellation on return.
#[no_mangle]
pub unsafe extern "C" fn Host_Kill_f() {
    #[cfg(feature = "engine_storage")]
    // SAFETY: routing consumes this command or leaves a live server player.
    if !unsafe { crate::host_cheats::player_command() } {
        return;
    }
    // SAFETY: the current client has a live player edict in this map.
    if unsafe { already_dead((*sv_player).v.health, (*sv_player).v.deadflag, 0.0) } {
        // SAFETY: the current client owns the reply stream; no format arguments.
        unsafe { SV_ClientPrintf(PRINT_NORMAL, c"Can't suicide -- already dead!\n".as_ptr()) };
        return;
    }
    // SAFETY: install the current player's byte offset and time while the
    // map and program are live. Only copied values cross the reentrant call.
    let function = unsafe {
        *sv_globals.time = sv.time as f32;
        *sv_globals.self_entity = crate::edict_offset(sv.map.edicts.cast(), sv_player.cast());
        *sv_globals.client_kill
    };
    // SAFETY: the VM arguments are installed. Return immediately so the
    // dispatcher observes any recorded failure before further host work.
    let _ = unsafe { execute(function, c"ClientKill".as_ptr()) };
}
