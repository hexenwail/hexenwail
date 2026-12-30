// SPDX-License-Identifier: GPL-2.0-or-later
// Copyright (C) 1996-1997  Id Software, Inc.
// Copyright (C) 1997-1998  Raven Software Corp.
// Copyright (C) 2001 contributors of the Anvil of Thyrion project
// Copyright (C) 2005-2012  O.Sezer <sezero@users.sourceforge.net>
// Copyright (C) 2026 Hexenwail contributors.

#![deny(unsafe_op_in_unsafe_fn)]

use crate::client_static::cls;
use crate::host_frame::host_frametime;
use crate::host_rules::{sv_autosave, sv_autosave_interval};
use crate::player_h2::sv_player;
use crate::quakestore::PATH_MAX;
use crate::server_client_h2::{map::MAX_QPATH, sv, sv_globals, svs, PRINT_DEVEL};
use crate::vm_callback::VmResult;
use core::ffi::c_char;

extern "C" {
    fn sqrt(value: f64) -> f64;
    fn Sys_mkdir(path: *const c_char, crash: i32) -> i32;
    fn q_snprintf(dst: *mut c_char, len: usize, fmt: *const c_char, ...) -> i32;
    fn CON_Printf(flags: u32, fmt: *const c_char, ...);
}

fn speed_squared_root(value: f64) -> f32 {
    // SAFETY: libm takes and returns a scalar; it cannot re-enter the host.
    unsafe { sqrt(value) as f32 }
}

#[forbid(unsafe_code)]
mod scoring {
    use crate::edict_h2::EntVars;
    use crate::server_client_h2::map::Autosave;

    // Record damage, attacks and pickups even on frames that won't qualify.
    pub(super) fn score(
        state: &mut Autosave,
        v: &EntVars,
        interval: f32,
        now: f64,
        frame: f64,
        secrets: Option<f32>,
    ) -> Option<f32> {
        if let Some(secrets) = secrets {
            if secrets != state.prev_secrets {
                state.prev_secrets = secrets;
                state.secret_boost = 1.0;
            } else {
                state.secret_boost = (state.secret_boost - frame as f32 / 1.5).max(0.0);
            }
        }
        let change = if state.prev_health == 0.0 { 0.0 } else { v.health - state.prev_health };
        state.prev_health = v.health;
        if change < 0.0
            && (change < -3.0 || v.health < 100.0 || v.watertype == -4.0 || v.watertype == -5.0)
        {
            state.hurt_time = now;
        }
        if v.button0 != 0.0 {
            state.shoot_time = now;
        }
        if v.movetype == 8.0 || crate::c_cast::cvt_c(v.flags) & (64 | 128) != 0 {
            state.cheat += frame;
            return None;
        }
        let elapsed = now - state.time - state.cheat;
        if now - state.hurt_time < 3.0
            || now - state.shoot_time < 3.0
            || elapsed < 3.0
            || crate::c_cast::cvt_c(v.movetype) == 0
        {
            return None;
        }
        let [x, y, z] = v.velocity;
        let speed = super::speed_squared_root((x * x + y * y + z * z) as f64);
        if speed > 100.0 {
            return None;
        }
        // This is only an atomic poll, never a wait or a host callback.
        #[cfg(not(target_arch = "wasm32"))]
        if crate::host_async::Host_IsSaving() != 0 {
            return None;
        }
        // Raven uses four additive pieces, not Quake's armortype * armorvalue.
        let armor = v.armor_amulet + v.armor_bracer + v.armor_breastplate + v.armor_helmet;
        let mut score = elapsed as f32 / interval;
        score *= (v.health + armor).min(100.0) / 100.0;
        score += change.max(0.0) / 100.0;
        score -= speed / 100.0 * 0.25;
        score += state.secret_boost * 0.25;
        let tele = 1.0 - (now - v.teleport_time as f64) as f32 / 1.5;
        score += tele.clamp(0.0, 1.0) * 0.5;
        if score < 1.0 {
            return None;
        }
        state.time = now;
        state.cheat = 0.0;
        Some(score)
    }
}

/// # Safety
/// The host frame owns the server, its current player (if any), and, at
/// full signon, the VM secrets counter. No concurrent map change is allowed.
unsafe fn score() -> Option<f32> {
    // SAFETY: read the frame gates before touching player or VM storage.
    let interval = unsafe { sv_autosave_interval.value };
    // SAFETY: these are host-thread globals, read without a callback.
    if unsafe {
        sv.active == 0
            || sv_autosave.integer == 0
            || interval <= 0.0
            || svs.maxclients != 1
            || sv.paused != 0
            || crate::cl_storage::cl.intermission != 0
    } {
        return None;
    }
    // SAFETY: null means no player; a live edict is disjoint from map state.
    let player = unsafe { sv_player.as_ref() }?;
    if player.free != 0 || player.v.health <= 0.0 {
        return None;
    }
    // SAFETY: signon publishes the VM pointer. Only the non-reentrant score
    // calculation borrows the player and the frame's exclusive map fields.
    let (state, now, frame, secrets) = unsafe {
        let secrets = if cls.signon == 4 { Some(*sv_globals.found_secrets) } else { None };
        (&mut *(&raw mut sv.map.autosave), sv.time, host_frametime, secrets)
    };
    scoring::score(state, &player.v, interval, now, frame, secrets)
}

/// # Safety
/// Run on the simulation thread with `score`'s frame guarantees, a terminated
/// map name and a host that catches frame aborts beneath checked save calls.
pub(crate) unsafe fn check() -> VmResult<()> {
    // SAFETY: no frame borrow survives scoring or enters the nested save.
    let Some(score) = (unsafe { score() }) else {
        return Ok(());
    };
    // Slots are directories. Sys_mkdir doesn't create the parent for us.
    let mut dir = [0; PATH_MAX];
    let mut error = 0;
    // SAFETY: the filesystem receives private output storage and a literal.
    unsafe {
        crate::quakefs::FS_MakePath_BUF(
            3, &mut error, dir.as_mut_ptr(), dir.len(), c"autosave".as_ptr(),
        );
    }
    if error != 0 {
        return Ok(());
    }
    // SAFETY: successful path construction terminated the directory.
    unsafe { Sys_mkdir(dir.as_ptr(), 0) };
    let mut name = [0; MAX_QPATH];
    // SAFETY: %s reads the live map name and writes a bounded local string.
    unsafe {
        q_snprintf(
            name.as_mut_ptr(), name.len(), c"autosave/%s".as_ptr(),
            (&raw const sv.name).cast::<c_char>(),
        );
    }
    // SAFETY: name remains on this frame throughout save callbacks.
    if unsafe { crate::host_save::named(name.as_ptr(), 1) }? != 0 {
        // SAFETY: a terminated local name and promoted double match the format.
        unsafe {
            CON_Printf(
                PRINT_DEVEL, c"Autosaved to %s (score %.2f)\n".as_ptr(),
                name.as_ptr(), score as f64,
            );
        }
    }
    Ok(())
}
