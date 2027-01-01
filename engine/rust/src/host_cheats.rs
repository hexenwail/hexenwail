// SPDX-License-Identifier: GPL-2.0-or-later
// Copyright (C) 1996-1997  Id Software, Inc.
// Copyright (C) 1997-1998  Raven Software Corp.
// Copyright (C) 2001 contributors of the Anvil of Thyrion project
// Copyright (C) 2005-2012  O.Sezer <sezero@users.sourceforge.net>
// Copyright (C) 2026 Hexenwail contributors.

#![deny(unsafe_op_in_unsafe_fn)]

use crate::cmd::{cmd_source, Cmd_Argc, Cmd_Argv, SRC_COMMAND};
use crate::cvar::game::skill;
use crate::player_h2::sv_player;
use crate::server_client_h2::sv_globals;
use crate::player_commands::cheats;
use core::ffi::CStr;

use crate::world_consts::FL_NOTARGET;

#[forbid(unsafe_code)]
mod rules {
    use crate::movetypes::qc::{FLY, WALK};

    pub(super) fn allowed(allow_coop: bool, coop: impl FnOnce() -> f32, skill: i32) -> bool {
        (allow_coop || coop() == 0.0) && skill <= 2
    }

    // Change only movetype: impulse 39 and the Ring of Flight own their effects.
    pub(super) fn fly(movetype: &mut f32, setting: Option<f64>) -> bool {
        let on = match setting {
            None => *movetype != FLY,
            Some(value) => value != 0.0,
        };
        *movetype = if on { FLY } else { WALK };
        on
    }
}

use crate::libc_ffi::{atof, atoi, h2_print::SV_ClientPrintf};

/// Even a listen server routes a typed player command through its connection.
///
/// # Safety
/// Run on the host thread inside command dispatch, with live command arguments.
pub(crate) unsafe fn player_command() -> bool {
    // SAFETY: dispatch owns the command source until a nested command runs.
    if unsafe { cmd_source } != SRC_COMMAND {
        return true;
    }
    #[cfg(not(feature = "h2ded_target"))]
    // SAFETY: forwarding consumes the current arguments; don't use them afterwards.
    unsafe { crate::host_client_commands::forward_to_server() };
    false
}

/// # Safety
/// As for `player_command`; client commands require the active map's QC globals.
pub(crate) unsafe fn allowed(allow_coop: bool) -> bool {
    // SAFETY: only peer commands can inspect the map's globals. Don't read
    // them after forwarding, or consult coop when that mode is permitted.
    if !unsafe { player_command() } || unsafe { *sv_globals.deathmatch } != 0.0 {
        return false;
    }
    // SAFETY: dispatch still owns the peer and the bound QC slots.
    rules::allowed(allow_coop, || unsafe { *sv_globals.coop }, unsafe { skill.integer })
}

/// # Safety
/// The current client must be live and `message` must contain no conversions.
unsafe fn report(message: &CStr) {
    // SAFETY: the caller supplies a terminated, plain message for this client.
    unsafe { SV_ClientPrintf(0, message.as_ptr()) };
}

/// # Safety
/// Host command dispatch must bind the current client, player and QC globals
/// for peer commands, or supply a live console command for forwarding.
#[no_mangle]
pub unsafe extern "C" fn Host_God_f() {
    // SAFETY: only the admitted peer owns the field, released before printing.
    if unsafe { allowed(false) } {
        let msg = cheats::god(unsafe { &mut (*sv_player).v.flags }, |v| v as i32);
        unsafe { report(msg) };
    }
}

/// # Safety
/// Requires the same host dispatch context as `Host_God_f`.
#[no_mangle]
pub unsafe extern "C" fn Host_Notarget_f() {
    // SAFETY: only the admitted peer owns the field, released before printing.
    if unsafe { allowed(true) } {
        let on = cheats::toggle_flag(unsafe { &mut (*sv_player).v.flags }, FL_NOTARGET, |v| v as i32);
        unsafe { report(if on { c"notarget ON\n" } else { c"notarget OFF\n" }) };
    }
}

/// # Safety
/// Requires the same host dispatch context as `Host_God_f`.
#[no_mangle]
pub unsafe extern "C" fn Host_Noclip_f() {
    // SAFETY: dispatch owns the player only on the accepted path.
    if unsafe { allowed(false) } {
        // SAFETY: the borrow ends before the client print callback.
        let msg = cheats::noclip(unsafe { &mut (*sv_player).v.movetype });
        unsafe { report(msg) };
    }
}

/// # Safety
/// Requires the same host dispatch context as `Host_God_f`.
#[no_mangle]
pub unsafe extern "C" fn Host_Fly_f() {
    // SAFETY: dispatch binds the player only for the accepted peer path.
    if !unsafe { allowed(false) } {
        return;
    }
    // SAFETY: the two-argument form supplies a terminated token to atof.
    let setting = match unsafe { Cmd_Argc() } {
        1 => None,
        2 => Some(unsafe { atof(Cmd_Argv(1)) }),
        _ => {
            // SAFETY: literal format with no conversions for the current peer.
            unsafe { report(c"fly [value] : toggle fly mode. values: 0 = off, 1 = on\n") };
            return;
        }
    };
    // SAFETY: finish the exclusive movetype edit before printing to the peer.
    let on = rules::fly(unsafe { &mut (*sv_player).v.movetype }, setting);
    unsafe { report(if on { c"flymode ON\n" } else { c"flymode OFF\n" }) };
}

/// # Safety
/// Requires the same host dispatch context as `Host_God_f`.
#[no_mangle]
pub unsafe extern "C" fn Host_Give_f() {
    // SAFETY: only an accepted peer has a writable player edict.
    if !unsafe { allowed(true) } {
        return;
    }
    // SAFETY: Cmd_Argv returns a terminated empty string for missing arguments.
    let key = unsafe { *Cmd_Argv(1) as u8 };
    cheats::give(
        key,
        1,
        |v| v as i32,
        // SAFETY: only the non-reentrant weapon update borrows the items field.
        || unsafe { &mut (*sv_player).v.items },
        // SAFETY: parse the terminated amount before accessing the current player.
        || unsafe { (*sv_player).v.health = atoi(Cmd_Argv(2)) as f32 },
    );
}
