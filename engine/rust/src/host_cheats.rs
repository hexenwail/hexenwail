// SPDX-License-Identifier: GPL-2.0-or-later
// Copyright (C) 1996-1997  Id Software, Inc.
// Copyright (C) 1997-1998  Raven Software Corp.
// Copyright (C) 2001 contributors of the Anvil of Thyrion project
// Copyright (C) 2005-2012  O.Sezer <sezero@users.sourceforge.net>
// Copyright (C) 2026 Hexenwail contributors.

#![deny(unsafe_op_in_unsafe_fn)]

use crate::cmd::{cmd_source, Cmd_Argc, Cmd_Argv, SRC_COMMAND};
use crate::host_rules::skill;
use crate::player_h2::sv_player;
use crate::server_client_h2::sv_globals;
use crate::player_commands::cheats::{self, Give};
use core::ffi::{c_char, CStr};

const WALK: f32 = 3.0;
const FLY: f32 = 5.0;
const NOCLIP: f32 = 8.0;
const GODMODE: i32 = 64;
const NOTARGET: i32 = 128;

#[forbid(unsafe_code)]
mod rules {
    use super::{FLY, WALK};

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

    pub(super) fn add_item(items: &mut f32, mask: i32) {
        *items = (*items as i32 | mask) as f32;
    }
}

extern "C" {
    fn SV_ClientPrintf(flags: u32, fmt: *const c_char, ...);
    fn atof(value: *const c_char) -> f64;
    fn atoi(value: *const c_char) -> i32;
}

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
/// The current client must be live and `fmt` take exactly one string.
unsafe fn report(fmt: &CStr, on: bool) {
    let state = if on { c"ON" } else { c"OFF" };
    // SAFETY: the format and selected state are terminated for the call.
    unsafe { SV_ClientPrintf(0, fmt.as_ptr(), state.as_ptr()) };
}

/// # Safety
/// Dispatch must own the player's edict. `fmt` must meet `report`'s contract.
unsafe fn toggle_flag(mask: i32, fmt: &CStr) {
    // SAFETY: no engine calls while the player's flag word is borrowed.
    let on = cheats::toggle_flag(unsafe { &mut (*sv_player).v.flags }, mask, |v| v as i32);
    // SAFETY: the caller supplied the format for this client.
    unsafe { report(fmt, on) };
}

/// # Safety
/// Host command dispatch must bind the current client, player and QC globals
/// for peer commands, or supply a live console command for forwarding.
#[no_mangle]
pub unsafe extern "C" fn Host_God_f() {
    // SAFETY: the command gate admits only a bound peer; one %s for its state.
    if unsafe { allowed(false) } {
        unsafe { toggle_flag(GODMODE, c"godmode %s\n") };
    }
}

/// # Safety
/// Requires the same host dispatch context as `Host_God_f`.
#[no_mangle]
pub unsafe extern "C" fn Host_Notarget_f() {
    // SAFETY: the command gate admits only a bound peer; one %s for its state.
    if unsafe { allowed(true) } {
        unsafe { toggle_flag(NOTARGET, c"notarget %s\n") };
    }
}

/// # Safety
/// Requires the same host dispatch context as `Host_God_f`.
#[no_mangle]
pub unsafe extern "C" fn Host_Noclip_f() {
    // SAFETY: dispatch owns the player only on the accepted path.
    if unsafe { allowed(false) } {
        // SAFETY: the borrow ends before the client print callback.
        let on = cheats::noclip(unsafe { &mut (*sv_player).v.movetype }, NOCLIP, WALK);
        unsafe { report(c"noclip %s\n", on) };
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
            unsafe {
                SV_ClientPrintf(
                    0,
                    c"fly [value] : toggle fly mode. values: 0 = off, 1 = on\n".as_ptr(),
                );
            }
            return;
        }
    };
    // SAFETY: finish the exclusive movetype edit before printing to the peer.
    let on = rules::fly(unsafe { &mut (*sv_player).v.movetype }, setting);
    unsafe { report(c"flymode %s\n", on) };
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
    match cheats::give(unsafe { *Cmd_Argv(1) } as u8, 1) {
        // SAFETY: these edits don't reenter the engine while borrowing the player.
        Give::Item(mask) => rules::add_item(unsafe { &mut (*sv_player).v.items }, mask),
        Give::Health => unsafe { (*sv_player).v.health = atoi(Cmd_Argv(2)) as f32 },
        Give::Ignore => {}
    }
}
