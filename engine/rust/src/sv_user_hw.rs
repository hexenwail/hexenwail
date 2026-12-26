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

use crate::c_cast::cvt_c;
use crate::mathlib::Vec3;
use crate::movement::{model_roll, set_model_facing};
use crate::msg_io::UsercmdC;
use crate::pmove::{movevars, onground, pmove, realtime, waterlevel, watertype, PlayerMove, MAX_PHYSENTS};
use crate::pmovetst::player_mins;
use crate::sv_buttons::Buttons;
use crate::vm_callback::{execute, VmResult};
use crate::world_area::{areanodes, edict_from_area, AreaNode};
use crate::world_hull::{facts, v};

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
    solid_bbox: c_int,
    solid_slidebox: c_int,
    frame_time: f64,
}

extern "C" {
    static SvUserHw_TargetFacts: TargetFacts;
    static SvUserHw_RollSpeed: *const f32;
    static SvUserHw_RollAngle: *const f32;
    fn World_SvModels() -> *mut *mut u8;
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
    fn NUM_FOR_EDICT(ent: *mut u8) -> c_int;
    #[cfg(not(feature = "vm_callbacks"))]
    fn SV_RunThink(ent: *mut u8) -> c_int;
    #[cfg(feature = "vm_callbacks")]
    fn Phys_TryRunThink(ent: *mut u8, out: *mut c_int) -> c_int;
    #[cfg(not(feature = "vm_callbacks"))]
    fn SV_LinkEdict(ent: *mut u8, touch_triggers: c_int);
    #[cfg(feature = "vm_callbacks")]
    fn World_TryLinkEdict(ent: *mut u8, touch_triggers: c_int) -> c_int;
    #[cfg(not(feature = "vm_callbacks"))]
    fn SV_RunNewmis();
    #[cfg(feature = "vm_callbacks")]
    fn Phys_TryRunNewmis() -> c_int;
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

unsafe fn apply_input(cmd: &UsercmdC) {
    let f = &SvUserHw_TargetFacts;
    let fixed = *scalar(f.fixangle) != 0.0;
    if !fixed {
        *vector(f.v_angle) = cmd.angles;
    }
    let buttons = Buttons(cmd.buttons.into());
    *scalar(f.button0) = buttons.attack();
    *scalar(f.button2) = buttons.jump();
    let flags = cvt_c(*scalar(f.flags2));
    let dwarf = *scalar(f.playerclass) == f.class_dwarf as f32;
    *scalar(f.flags2) = buttons.flags2(flags, f.fl2_crouched, dwarf);
    if cmd.impulse != 0 {
        *scalar(f.impulse) = cmd.impulse as f32;
    }
    if *scalar(f.health) > 0.0 {
        let angles = vector(f.angles);
        if !fixed {
            set_model_facing(&mut *angles, cmd.angles[0], cmd.angles[1]);
        }
        (*angles)[2] = model_roll(*angles, *vector(f.velocity), *SvUserHw_RollAngle, *SvUserHw_RollSpeed);
    }
    host_frametime = (cmd.msec as f64 * 0.001).min(f.frame_time);
}

unsafe fn think(function: c_int, name: *const c_char) -> VmResult<()> {
    *World_GlobalTime() = World_SvTime() as f32;
    *World_GlobalSelf() = prog(sv_player);
    execute(function, name)?;
    Ok(())
}

// The order is observable: equal-fraction impacts and the fixed physent
// budget both favor earlier links. Visit the node, then high and low sides.
unsafe fn add_links_to_pmove(node: *mut AreaNode, mins: &Vec3, maxs: &Vec3, player: c_int) {
    let f = facts();
    let head = &raw mut (*node).solid_edicts;
    let mut link = (*head).next;
    while link != head {
        let ent = edict_from_area(link);
        link = (*link).next;
        if ent == sv_player || *v(ent, f.v_owner).cast::<c_int>() == player {
            continue;
        }
        let solid = *v(ent, f.v_solid);
        let bsp = solid == f.solid_bsp as f32;
        if !bsp && solid != SvUserHw_TargetFacts.solid_bbox as f32
            && solid != SvUserHw_TargetFacts.solid_slidebox as f32
        {
            continue;
        }
        // Unlike the split planes, touching box faces count as overlaps.
        let lo = &*v(ent, f.v_absmin).cast::<Vec3>();
        let hi = &*v(ent, f.v_absmax).cast::<Vec3>();
        if (0..3).any(|i| lo[i] > maxs[i] || hi[i] < mins[i]) {
            continue;
        }

        let pe = &raw mut pmove.physents[pmove.numphysent as usize];
        pmove.numphysent += 1;
        (*pe).origin = *v(ent, f.v_origin).cast::<Vec3>();
        (*pe).angles = *v(ent, f.v_angles).cast::<Vec3>();
        (*pe).info = NUM_FOR_EDICT(ent);
        if bsp {
            let index = cvt_c(*v(ent, f.v_modelindex));
            (*pe).model = *World_SvModels().wrapping_offset(index as isize);
        } else {
            (*pe).model = core::ptr::null();
            (*pe).mins = *v(ent, f.v_mins).cast::<Vec3>();
            (*pe).maxs = *v(ent, f.v_maxs).cast::<Vec3>();
        }
        if pmove.numphysent == MAX_PHYSENTS as c_int {
            return;
        }
    }

    if (*node).axis == -1 {
        return;
    }
    let axis = (*node).axis as usize;
    if maxs[axis] > (*node).dist {
        add_links_to_pmove((*node).children[0], mins, maxs, player);
    }
    if pmove.numphysent < MAX_PHYSENTS as c_int && mins[axis] < (*node).dist {
        add_links_to_pmove((*node).children[1], mins, maxs, player);
    }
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
    pmove.movetype = cvt_c(*scalar(f.movetype));
    pmove.crouched = (*scalar(f.hull) == f.hull_crouch as f32) as c_int;
    pmove.teleport_time = (realtime + (*scalar(f.teleport_time) as f64 - World_SvTime())) as f32;
    movevars.entgravity = *scalar(f.gravity);
    movevars.maxspeed = *host_client.add(f.maxspeed).cast::<f32>();

    let mins = pmove.origin.map(|x| x - 256.0);
    let maxs = pmove.origin.map(|x| x + 256.0);
    add_links_to_pmove(areanodes(), &mins, &maxs, prog(sv_player));
    PlayerMove();

    *host_client.add(f.oldbuttons).cast::<c_int>() = pmove.oldbuttons;
    *host_client.add(f.waterjumptime).cast::<f32>() = pmove.waterjumptime;
    *scalar(f.waterlevel) = waterlevel as f32;
    *scalar(f.watertype) = watertype as f32;
    let flags = cvt_c(*scalar(f.flags));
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

unsafe fn link_and_touch(touched: &mut TouchSet) -> VmResult<()> {
    crate::vm_call!(SV_LinkEdict, World_TryLinkEdict, sv_player, 1)?;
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
            execute(player_touch, c"touch".as_ptr())?;
        }
        let other_touch = *ent.add(touch).cast::<c_int>();
        let bit = 1 << (n % 8);
        let byte = &mut touched[n as usize / 8];
        if other_touch != 0 && *byte & bit == 0 {
            *World_GlobalSelf() = prog(ent);
            *World_GlobalOther() = prog(sv_player);
            execute(other_touch, c"touch".as_ptr())?;
            *byte |= bit;
        }
        i += 1;
    }
    Ok(())
}

unsafe fn step(cmd: *const UsercmdC, touched: &mut TouchSet) -> VmResult<()> {
    apply_input(&*cmd);
    if spectator() == 0 {
        *Phys_FrameTimeGlobal() = host_frametime as f32;
        think(SvUserHw_PlayerPreThink(), c"PlayerPreThink".as_ptr())?;
        #[cfg(not(feature = "vm_callbacks"))]
        SV_RunThink(sv_player);
        #[cfg(feature = "vm_callbacks")]
        {
            // Replay ignores RunThink's survival result, not VM cancellation.
            let mut alive = 0;
            crate::vm_callback::status(Phys_TryRunThink(sv_player, &mut alive))?;
        }
    }
    move_player(cmd);
    if spectator() == 0 {
        link_and_touch(touched)?;
    }
    Ok(())
}

unsafe fn run_cmd(cmd: *const UsercmdC, touched: &mut TouchSet) -> VmResult<()> {
    if (*cmd).msec <= 50 {
        step(cmd, touched)?;
        return Ok(());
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
        step(&part, touched)?;
        part.impulse = 0;
    }
    Ok(())
}

crate::vm_export!(SV_ReplayCommands, SV_TryReplayCommands, replay_commands(client: *mut u8,
    oldest: *const UsercmdC,
    oldcmd: *const UsercmdC,
    newcmd: *const UsercmdC));

unsafe fn replay_commands(client: *mut u8,
    oldest: *const UsercmdC,
    oldcmd: *const UsercmdC,
    newcmd: *const UsercmdC) -> VmResult<()> {
    let mut touched: TouchSet = [0; 768 / 8];
    let last = client.add(SvUserHw_TargetFacts.lastcmd).cast::<UsercmdC>();
    if net_drop < 20 {
        while net_drop > 2 {
            run_cmd(last, &mut touched)?;
            net_drop -= 1;
        }
        if net_drop > 1 {
            run_cmd(oldest, &mut touched)?;
        }
        if net_drop > 0 {
            run_cmd(oldcmd, &mut touched)?;
        }
    }
    run_cmd(newcmd, &mut touched)?;

    if spectator() == 0 {
        think(SvUserHw_PlayerPostThink(), c"PlayerPostThink".as_ptr())?;
        crate::vm_call!(SV_RunNewmis, Phys_TryRunNewmis)?;
    } else if SpectatorThink != 0 {
        think(SpectatorThink, c"SpectatorThink".as_ptr())?;
    }
    last.write(newcmd.read());
    (*last).buttons = 0; // Don't repeat fire on lag.
    Ok(())
}
