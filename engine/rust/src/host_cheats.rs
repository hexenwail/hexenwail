// SPDX-License-Identifier: GPL-2.0-or-later
// Copyright (C) 1996-1997  Id Software, Inc.
// Copyright (C) 1997-1998  Raven Software Corp.
// Copyright (C) 2001 contributors of the Anvil of Thyrion project
// Copyright (C) 2005-2012  O.Sezer <sezero@users.sourceforge.net>
// Copyright (C) 2026 Hexenwail contributors.

use crate::cmd::{cmd_source, Cmd_Argc, Cmd_Argv, SRC_COMMAND};
use crate::host_rules::skill;
use crate::player_h2::sv_player;
use crate::server_client_h2::sv_globals;
use core::ffi::c_char;

const WALK: f32 = 3.0;
const FLY: f32 = 5.0;
const NOCLIP: f32 = 8.0;
const GODMODE: i32 = 64;
const NOTARGET: i32 = 128;

extern "C" {
    fn SV_ClientPrintf(flags: u32, fmt: *const c_char, ...);
    #[cfg(not(feature = "h2ded_target"))]
    fn Cmd_ForwardToServer();
    fn atof(value: *const c_char) -> f64;
    fn atoi(value: *const c_char) -> i32;
}

// Even a listen server routes a typed player command through its connection.
pub(crate) unsafe fn player_command() -> bool {
    if cmd_source != SRC_COMMAND {
        return true;
    }
    #[cfg(not(feature = "h2ded_target"))]
    Cmd_ForwardToServer();
    false
}

pub(crate) unsafe fn allowed(allow_coop: bool) -> bool {
    player_command()
        && *sv_globals.deathmatch == 0.0
        && (allow_coop || *sv_globals.coop == 0.0)
        && skill.integer <= 2
}

unsafe fn report(fmt: *const c_char, on: bool) {
    let state = if on { c"ON" } else { c"OFF" };
    SV_ClientPrintf(0, fmt, state.as_ptr());
}

unsafe fn toggle_flag(mask: i32, fmt: *const c_char) {
    let flags = (*sv_player).v.flags as i32 ^ mask;
    (*sv_player).v.flags = flags as f32;
    report(fmt, (*sv_player).v.flags as i32 & mask != 0);
}

#[no_mangle]
pub unsafe extern "C" fn Host_God_f() {
    if allowed(false) {
        toggle_flag(GODMODE, c"godmode %s\n".as_ptr());
    }
}

#[no_mangle]
pub unsafe extern "C" fn Host_Notarget_f() {
    if allowed(true) {
        toggle_flag(NOTARGET, c"notarget %s\n".as_ptr());
    }
}

#[no_mangle]
pub unsafe extern "C" fn Host_Noclip_f() {
    if allowed(false) {
        let on = (*sv_player).v.movetype != NOCLIP;
        (*sv_player).v.movetype = if on { NOCLIP } else { WALK };
        report(c"noclip %s\n".as_ptr(), on);
    }
}

// Change only movetype: impulse 39 and the Ring of Flight own their effects.
#[no_mangle]
pub unsafe extern "C" fn Host_Fly_f() {
    if !allowed(false) {
        return;
    }
    let on = match Cmd_Argc() {
        1 => (*sv_player).v.movetype != FLY,
        2 => atof(Cmd_Argv(1)) != 0.0,
        _ => {
            SV_ClientPrintf(
                0,
                c"fly [value] : toggle fly mode. values: 0 = off, 1 = on\n".as_ptr(),
            );
            return;
        }
    };
    (*sv_player).v.movetype = if on { FLY } else { WALK };
    report(c"flymode %s\n".as_ptr(), on);
}

#[no_mangle]
pub unsafe extern "C" fn Host_Give_f() {
    if !allowed(true) {
        return;
    }
    match *Cmd_Argv(1) as u8 {
        item @ b'2'..=b'9' => {
            (*sv_player).v.items = ((*sv_player).v.items as i32 | (1 << (item - b'2'))) as f32;
        }
        b'h' => (*sv_player).v.health = atoi(Cmd_Argv(2)) as f32,
        _ => {}
    }
}
