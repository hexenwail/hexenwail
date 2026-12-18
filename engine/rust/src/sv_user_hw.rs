// SPDX-License-Identifier: GPL-2.0-or-later
//
// HexenWorld command replay, from engine/hexenworld/server/sv_user.c.
// Copyright (C) 1996-1997  Id Software, Inc.
// Copyright (C) 1997-1998  Raven Software Corp.
// Copyright (C) 2026 Hexenwail contributors.
//
// A spawned client's clc_move holds three commands. All steps, including
// recovery and subdivision, share one touch set and one post-think. QuakeC
// can change the player during any callback: keep raw pointers to the C
// storage and read the movement inputs *after* pre-think and RunThink.

use core::ffi::{c_char, c_int};

use crate::mathlib::{AngleVectors, Vec3};
use crate::msg_io::UsercmdC;
use crate::pmove::{movevars, onground, pmove, realtime, waterlevel, watertype, PlayerMove};
use crate::pmovetst::{dot, player_mins};

// Checked by sv_user_hw_target.c against MAX_EDICTS.
type TouchSet = [u8; 768 / 8];

#[repr(C)]
struct TargetFacts {
    spectator: usize,
    lastcmd: usize,
    oldbuttons: usize,
    waterjumptime: usize,
    maxspeed: usize,
    fixangle: usize,
    v_angle: usize,
    button0: usize,
    button2: usize,
    playerclass: usize,
    flags2: usize,
    impulse: usize,
    health: usize,
    angles: usize,
    velocity: usize,
    origin: usize,
    mins: usize,
    hasted: usize,
    movetype: usize,
    hull: usize,
    teleport_time: usize,
    gravity: usize,
    waterlevel: usize,
    watertype: usize,
    flags: usize,
    groundentity: usize,
    touch: usize,
    class_dwarf: c_int,
    fl2_crouched: c_int,
    hull_crouch: c_int,
    fl_onground: c_int,
    frame_time: f64,
}

extern "C" {
    static SvUserHw_TargetFacts: TargetFacts;
    static SvUserHw_RollSpeed: *const f32;
    static SvUserHw_RollAngle: *const f32;
    fn SvUserHw_AddLinksToPmove(mins: *const f32, maxs: *const f32);
    fn SvUserHw_PlayerPreThink() -> c_int;
    fn SvUserHw_PlayerPostThink() -> c_int;
    fn World_SvEdicts() -> *mut u8;
    fn World_SvWorldModel() -> *mut u8;
    fn World_SvTime() -> f64;
    fn World_GlobalSelf() -> *mut c_int;
    fn World_GlobalOther() -> *mut c_int;
    fn World_GlobalTime() -> *mut f32;
    fn Phys_FrameTimeGlobal() -> *mut f32;

    static mut net_drop: c_int;
    static mut host_frametime: f64;
    static mut host_client: *mut u8;
    static mut sv_player: *mut u8;
    static mut SpectatorThink: c_int;
    fn EDICT_NUM(n: c_int) -> *mut u8;
    fn PR_ExecuteProgram(fnum: c_int, name: *const c_char);
    fn SV_RunThink(ent: *mut u8) -> c_int;
    fn SV_LinkEdict(ent: *mut u8, touch_triggers: c_int);
    fn SV_RunNewmis();
}

#[inline]
unsafe fn prog(ent: *mut u8) -> c_int {
    ent.offset_from(World_SvEdicts()) as c_int
}

#[inline]
unsafe fn spectator() -> c_int {
    *host_client.add(SvUserHw_TargetFacts.spectator).cast()
}

#[inline]
unsafe fn scalar(offset: usize) -> *mut f32 {
    sv_player.add(offset).cast()
}

#[inline]
unsafe fn vector(offset: usize) -> *mut Vec3 {
    sv_player.add(offset).cast()
}

// Match the target's float-to-int conversion for QuakeC fields (world_hull.rs).
#[inline]
fn integer(value: f32) -> c_int {
    #[cfg(any(target_arch = "x86", target_arch = "x86_64"))]
    if value.is_nan() || value >= 2147483648.0 {
        return c_int::MIN;
    }
    value as c_int
}

unsafe fn calc_roll(angles: Vec3, velocity: Vec3) -> f32 {
    let mut forward = [0.0; 3];
    let mut right = [0.0; 3];
    AngleVectors(angles.as_ptr(), forward.as_mut_ptr(), right.as_mut_ptr(), core::ptr::null_mut());
    let side = dot(velocity, right);
    let mut roll = *SvUserHw_RollAngle;
    if side.abs() < *SvUserHw_RollSpeed {
        roll = side.abs() * roll / *SvUserHw_RollSpeed;
    }
    if side < 0.0 { -roll } else { roll }
}

unsafe fn apply_input(cmd: &UsercmdC) {
    let f = &SvUserHw_TargetFacts;
    let fixed = *scalar(f.fixangle) != 0.0;
    if !fixed {
        *vector(f.v_angle) = cmd.angles;
    }
    *scalar(f.button0) = (cmd.buttons & 1) as f32;
    *scalar(f.button2) = ((cmd.buttons & 2) >> 1) as f32;
    let flags = integer(*scalar(f.flags2));
    *scalar(f.flags2) = if cmd.buttons & 4 != 0 || *scalar(f.playerclass) == f.class_dwarf as f32 {
        flags | f.fl2_crouched
    } else {
        flags & !f.fl2_crouched
    } as f32;
    if cmd.impulse != 0 {
        *scalar(f.impulse) = cmd.impulse as f32;
    }
    if *scalar(f.health) > 0.0 {
        let angles = vector(f.angles);
        if !fixed {
            (*angles)[0] = -cmd.angles[0] / 3.0;
            (*angles)[1] = cmd.angles[1];
        }
        (*angles)[2] = calc_roll(*angles, *vector(f.velocity)) * 4.0;
    }
    host_frametime = (cmd.msec as f64 * 0.001).min(f.frame_time);
}

unsafe fn think(function: c_int, name: *const c_char) {
    *World_GlobalTime() = World_SvTime() as f32;
    *World_GlobalSelf() = prog(sv_player);
    PR_ExecuteProgram(function, name);
}

unsafe fn move_player(cmd: *const UsercmdC) {
    let f = &SvUserHw_TargetFacts;
    let offset: Vec3 = core::array::from_fn(|i| (*vector(f.mins))[i] - player_mins[i]);
    pmove.origin = core::array::from_fn(|i| (*vector(f.origin))[i] + offset[i]);
    pmove.velocity = *vector(f.velocity);
    pmove.angles = *vector(f.v_angle);
    pmove.spectator = spectator();
    // The jump timer belongs to the client, not the global movement buffer
    // or Hexen II's separate teleport lock (#652).
    pmove.waterjumptime = *host_client.add(f.waterjumptime).cast::<f32>();
    pmove.numphysent = 1;
    pmove.physents[0].model = World_SvWorldModel();
    pmove.cmd = cmd.read();
    pmove.dead = (*scalar(f.health) <= 0.0) as c_int;
    pmove.oldbuttons = *host_client.add(f.oldbuttons).cast::<c_int>();
    pmove.hasted = *scalar(f.hasted);
    pmove.movetype = integer(*scalar(f.movetype));
    pmove.crouched = (*scalar(f.hull) == f.hull_crouch as f32) as c_int;
    pmove.teleport_time = (realtime + (*scalar(f.teleport_time) as f64 - World_SvTime())) as f32;
    movevars.entgravity = *scalar(f.gravity);
    movevars.maxspeed = *host_client.add(f.maxspeed).cast::<f32>();

    let mins = pmove.origin.map(|x| x - 256.0);
    let maxs = pmove.origin.map(|x| x + 256.0);
    SvUserHw_AddLinksToPmove(mins.as_ptr(), maxs.as_ptr());
    PlayerMove();

    *host_client.add(f.oldbuttons).cast::<c_int>() = pmove.oldbuttons;
    *host_client.add(f.waterjumptime).cast::<f32>() = pmove.waterjumptime;
    *scalar(f.waterlevel) = waterlevel as f32;
    *scalar(f.watertype) = watertype as f32;
    let flags = integer(*scalar(f.flags));
    if onground != -1 {
        *scalar(f.flags) = (flags | f.fl_onground) as f32;
        let ground = EDICT_NUM(pmove.physents[onground as usize].info);
        *sv_player.add(f.groundentity).cast::<c_int>() = prog(ground);
    } else {
        *scalar(f.flags) = (flags & !f.fl_onground) as f32;
    }
    *vector(f.origin) = core::array::from_fn(|i| pmove.origin[i] - offset[i]);
    *vector(f.velocity) = pmove.velocity;
    *vector(f.v_angle) = pmove.angles;
}

unsafe fn link_and_touch(touched: &mut TouchSet) {
    SV_LinkEdict(sv_player, 1);
    let touch = SvUserHw_TargetFacts.touch;
    let mut i = 0;
    while i < pmove.numtouch {
        let n = pmove.physents[pmove.touchindex[i as usize] as usize].info;
        let ent = EDICT_NUM(n);
        // The player's callback runs on every contact. The other side may
        // change during it, and runs only once per edict for this packet.
        let player_touch = *sv_player.add(touch).cast::<c_int>();
        if player_touch != 0 {
            *World_GlobalSelf() = prog(sv_player);
            *World_GlobalOther() = prog(ent);
            PR_ExecuteProgram(player_touch, c"touch".as_ptr());
        }
        let other_touch = *ent.add(touch).cast::<c_int>();
        let bit = 1 << (n % 8);
        let byte = &mut touched[n as usize / 8];
        if other_touch != 0 && *byte & bit == 0 {
            *World_GlobalSelf() = prog(ent);
            *World_GlobalOther() = prog(sv_player);
            PR_ExecuteProgram(other_touch, c"touch".as_ptr());
            *byte |= bit;
        }
        i += 1;
    }
}

unsafe fn step(cmd: *const UsercmdC, touched: &mut TouchSet) {
    apply_input(&*cmd);
    if spectator() == 0 {
        *Phys_FrameTimeGlobal() = host_frametime as f32;
        think(SvUserHw_PlayerPreThink(), c"PlayerPreThink".as_ptr());
        SV_RunThink(sv_player);
    }
    move_player(cmd);
    if spectator() == 0 {
        link_and_touch(touched);
    }
}

unsafe fn run_cmd(cmd: *const UsercmdC, touched: &mut TouchSet) {
    if (*cmd).msec <= 50 {
        step(cmd, touched);
        return;
    }
    // Both branches of each recursive split use the truncated half. Only
    // the first leaf receives the impulse. Never shorten the saved command.
    let mut part = cmd.read();
    let mut count = 1;
    while part.msec > 50 {
        part.msec /= 2;
        count *= 2;
    }
    for _ in 0..count {
        step(&part, touched);
        part.impulse = 0;
    }
}

#[no_mangle]
pub unsafe extern "C" fn SV_ReplayCommands(
    client: *mut u8,
    oldest: *const UsercmdC,
    oldcmd: *const UsercmdC,
    newcmd: *const UsercmdC,
) {
    let mut touched: TouchSet = [0; 768 / 8];
    let last = client.add(SvUserHw_TargetFacts.lastcmd).cast::<UsercmdC>();
    if net_drop < 20 {
        while net_drop > 2 {
            run_cmd(last, &mut touched);
            net_drop -= 1;
        }
        if net_drop > 1 {
            run_cmd(oldest, &mut touched);
        }
        if net_drop > 0 {
            run_cmd(oldcmd, &mut touched);
        }
    }
    run_cmd(newcmd, &mut touched);

    if spectator() == 0 {
        think(SvUserHw_PlayerPostThink(), c"PlayerPostThink".as_ptr());
        SV_RunNewmis();
    } else if SpectatorThink != 0 {
        think(SpectatorThink, c"SpectatorThink".as_ptr());
    }
    last.write(newcmd.read());
    (*last).buttons = 0; // Don't repeat fire on lag.
}
