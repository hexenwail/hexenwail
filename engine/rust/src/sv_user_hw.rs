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

#![deny(unsafe_op_in_unsafe_fn)]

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

crate::vm_import!(feature = "world_link", world_link::link_edict,
    SV_LinkEdict, World_TryLinkEdict, (ent: *mut u8, touch_triggers: c_int));
crate::vm_import!(all(feature = "sv_phys_move", feature = "world_trace_hw"), sv_phys_move::run_newmis,
    SV_RunNewmis, Phys_TryRunNewmis, ());
crate::vm_import!(feature = "sv_phys", sv_phys::run_think,
    SV_RunThink, Phys_TryRunThink, (ent: *mut u8) -> c_int);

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
}

#[forbid(unsafe_code)]
mod replay {
    use super::{c_int, model_roll, set_model_facing, TouchSet, UsercmdC, Vec3, VmResult};

    pub(super) enum Command {
        Last,
        Oldest,
        Old,
        New,
    }

    // Re-read the live drop count after every successful recovery step.
    pub(super) fn commands(
        drops: impl Fn() -> c_int,
        mut run: impl FnMut(Command) -> VmResult<()>,
    ) -> VmResult<()> {
        if drops() < 20 {
            while drops() > 2 {
                run(Command::Last)?;
            }
            if drops() > 1 {
                run(Command::Oldest)?;
            }
            if drops() > 0 {
                run(Command::Old)?;
            }
        }
        run(Command::New)
    }

    // Both branches of each recursive split use the truncated half. Only
    // the first leaf receives the impulse. Never shorten the saved command.
    pub(super) fn split(mut part: UsercmdC, mut step: impl FnMut(&UsercmdC) -> VmResult<()>) -> VmResult<()> {
        let mut count = 1;
        while part.msec > 50 {
            part.msec /= 2;
            count *= 2;
        }
        for _ in 0..count {
            step(&part)?;
            part.impulse = 0;
        }
        Ok(())
    }

    pub(super) fn facing(
        angles: &mut Vec3, cmd: &UsercmdC, fixed: bool, velocity: Vec3, roll: f32, speed: f32,
    ) {
        if !fixed {
            set_model_facing(angles, cmd.angles[0], cmd.angles[1]);
        }
        angles[2] = model_roll(*angles, velocity, roll, speed);
    }

    pub(super) fn overlaps(lo: &Vec3, hi: &Vec3, mins: &Vec3, maxs: &Vec3) -> bool {
        // Unlike the split planes, touching box faces count as overlaps.
        !(0..3).any(|i| lo[i] > maxs[i] || hi[i] < mins[i])
    }

    pub(super) fn sides(axis: usize, dist: f32, mins: &Vec3, maxs: &Vec3) -> (bool, bool) {
        (maxs[axis] > dist, mins[axis] < dist)
    }

    pub(super) fn pending(touched: &TouchSet, n: c_int, callback: c_int) -> Option<(usize, u8)> {
        let bit = 1 << (n % 8);
        let byte = n as usize / 8;
        (callback != 0 && touched[byte] & bit == 0).then_some((byte, bit))
    }

    pub(super) fn origin(mins: Vec3, standard_mins: Vec3, origin: Vec3) -> (Vec3, Vec3) {
        let offset: Vec3 = core::array::from_fn(|i| mins[i] - standard_mins[i]);
        (offset, core::array::from_fn(|i| origin[i] + offset[i]))
    }
}

#[inline]
fn target() -> &'static TargetFacts {
    // SAFETY: sv_user_hw_target.c exports a constant repr(C) layout table.
    unsafe { &SvUserHw_TargetFacts }
}

/// # Safety
/// The server thread has the current edict base installed; `ent` is one
/// of this level's edicts. QuakeC offsets are bytes, not edict numbers.
#[inline]
unsafe fn prog(ent: *mut u8) -> c_int {
    // SAFETY: the accessor reads the current server's edict base.
    let base = unsafe { World_SvEdicts() };
    (ent as isize).wrapping_sub(base as isize) as c_int
}

/// # Safety
/// The server thread has a live current host_client.
#[inline]
unsafe fn spectator() -> c_int {
    // SAFETY: the target supplies the aligned client_t int offset.
    unsafe { *host_client.add(target().spectator).cast() }
}

/// # Safety
/// `offset` names a float in the current, live player's edict.
#[inline]
unsafe fn scalar(offset: usize) -> *mut f32 {
    // SAFETY: the offset is edict-relative, within the live player.
    unsafe { sv_player.add(offset).cast() }
}

/// # Safety
/// `offset` names a vec3_t in the current, live player's edict.
#[inline]
unsafe fn vector(offset: usize) -> *mut Vec3 {
    // SAFETY: the offset is edict-relative, within the live player.
    unsafe { sv_player.add(offset).cast() }
}

/// # Safety
/// The server thread owns the current player's fields and frame clock.
/// `cmd` is disjoint from those fields and the roll cvars are initialized.
unsafe fn apply_input(cmd: &UsercmdC) {
    let f = target();
    // SAFETY: read and write the exact typed fields from this target.
    let fixed = unsafe { *scalar(f.fixangle) != 0.0 };
    if !fixed {
        unsafe { *vector(f.v_angle) = cmd.angles };
    }
    let buttons = Buttons(cmd.buttons.into());
    // SAFETY: these are distinct writable QuakeC floats. No callback runs
    // between sampling player class and applying the crouch flag.
    unsafe {
        *scalar(f.button0) = buttons.attack();
        *scalar(f.button2) = buttons.jump();
        let flags = cvt_c(*scalar(f.flags2));
        let dwarf = *scalar(f.playerclass) == f.class_dwarf as f32;
        *scalar(f.flags2) = buttons.flags2(flags, f.fl2_crouched, dwarf);
    }
    if cmd.impulse != 0 {
        // SAFETY: preserve the existing player impulse on a zero input.
        unsafe { *scalar(f.impulse) = cmd.impulse as f32 };
    }
    // SAFETY: the player owns separate angle and velocity vectors; the
    // target's cvar pointers remain readable during this calculation.
    if unsafe { *scalar(f.health) > 0.0 } {
        unsafe {
            replay::facing(
                &mut *vector(f.angles), cmd, fixed, *vector(f.velocity),
                *SvUserHw_RollAngle, *SvUserHw_RollSpeed,
            );
        }
    }
    // SAFETY: only the server thread advances the command clock.
    unsafe { host_frametime = (cmd.msec as f64 * 0.001).min(f.frame_time) };
}

/// # Safety
/// The current server VM and player are installed. `function` is a VM
/// entry point and `name` is a terminated diagnostic name.
unsafe fn think(function: c_int, name: *const c_char) -> VmResult<()> {
    // SAFETY: the VM exposes writable time/self slots for this invocation.
    unsafe {
        *World_GlobalTime() = World_SvTime() as f32;
        *World_GlobalSelf() = prog(sv_player);
    }
    // SAFETY: transfer control without retaining any VM or edict borrows.
    unsafe { execute(function, name) }
}

/// The order is observable: equal-fraction impacts and the fixed physent
/// budget both favor earlier links. Visit the node, then high and low sides.
///
/// # Safety
/// `node` belongs to the live, stable server area tree with circular lists
/// of valid edicts and valid BSP model indices. The server thread owns
/// pmove, and at least one physent slot remains on entry.
unsafe fn add_links_to_pmove(node: *mut AreaNode, mins: &Vec3, maxs: &Vec3, player: c_int) {
    // SAFETY: the world layout describes these edicts. The node contains
    // the sentinel for this circular list, not itself an edict link.
    let f = unsafe { facts() };
    let head = unsafe { &raw mut (*node).solid_edicts };
    let mut link = unsafe { (*head).next };
    while link != head {
        // SAFETY: every non-sentinel link is embedded in a live edict.
        let ent = unsafe { edict_from_area(link) };
        link = unsafe { (*link).next };
        if unsafe { ent == sv_player || *v(ent, f.v_owner).cast::<c_int>() == player } {
            continue;
        }
        // SAFETY: the world layout supplies the solid float offset.
        let solid = unsafe { *v(ent, f.v_solid) };
        let bsp = solid == f.solid_bsp as f32;
        if !bsp && solid != target().solid_bbox as f32
            && solid != target().solid_slidebox as f32
        {
            continue;
        }
        // SAFETY: these two edict vectors are stable until the overlap
        // check returns. Do not borrow the edict while populating pmove.
        let overlaps = unsafe {
            replay::overlaps(&*v(ent, f.v_absmin).cast(), &*v(ent, f.v_absmax).cast(), mins, maxs)
        };
        if !overlaps {
            continue;
        }

        // SAFETY: entry and traversal enforce the fixed physent budget.
        // Keep only a raw slot address across the edict-number lookup.
        let pe = unsafe { &raw mut pmove.physents[pmove.numphysent as usize] };
        unsafe {
            pmove.numphysent += 1;
            (*pe).origin = *v(ent, f.v_origin).cast::<Vec3>();
            (*pe).angles = *v(ent, f.v_angles).cast::<Vec3>();
            (*pe).info = NUM_FOR_EDICT(ent);
        }
        if bsp {
            // SAFETY: a linked BSP edict names a live model table entry.
            let index = unsafe { cvt_c(*v(ent, f.v_modelindex)) };
            unsafe { (*pe).model = *World_SvModels().wrapping_offset(index as isize) };
        } else {
            // SAFETY: copy the box vectors into the reserved pmove slot.
            unsafe {
                (*pe).model = core::ptr::null();
                (*pe).mins = *v(ent, f.v_mins).cast::<Vec3>();
                (*pe).maxs = *v(ent, f.v_maxs).cast::<Vec3>();
            }
        }
        // SAFETY: we own the physent count for the traversal.
        if unsafe { pmove.numphysent == MAX_PHYSENTS as c_int } {
            return;
        }
    }

    // SAFETY: only internal nodes have an initialized split distance.
    let axis = unsafe { (*node).axis };
    if axis == -1 {
        return;
    }
    let (high, low) = replay::sides(axis as usize, unsafe { (*node).dist }, mins, maxs);
    if high {
        // SAFETY: only internal nodes have selected children. A slot remains.
        unsafe { add_links_to_pmove((*node).children[0], mins, maxs, player) };
    }
    // SAFETY: the high child may have consumed the last slot.
    if low && unsafe { pmove.numphysent < MAX_PHYSENTS as c_int } {
        unsafe { add_links_to_pmove((*node).children[1], mins, maxs, player) };
    }
}

/// # Safety
/// The server thread owns the client, player and pmove state, with a
/// linked collision world and model table. `cmd` is a live, aligned
/// usercmd disjoint from pmove. PlayerMove must return valid touch and
/// ground indices into the collected physents.
unsafe fn move_player(cmd: *const UsercmdC) {
    let f = target();
    // SAFETY: sample the live player only after all pre-movement callbacks.
    let (offset, origin) = unsafe {
        replay::origin(*vector(f.mins), player_mins, *vector(f.origin))
    };
    // SAFETY: the server owns pmove; these client and player fields match
    // the target table and the command is still readable at this step.
    unsafe {
        pmove.origin = origin;
        pmove.velocity = *vector(f.velocity);
        pmove.angles = *vector(f.v_angle);
        pmove.spectator = spectator();
        // The jump timer belongs to the client, not the global movement
        // buffer or Hexen II's separate teleport lock (#652).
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
    }

    let mins = origin.map(|x| x - 256.0);
    let maxs = origin.map(|x| x + 256.0);
    // SAFETY: only slot zero is occupied. Traverse the live tree and hand
    // the completed pmove buffer to physics without borrowing it.
    unsafe { add_links_to_pmove(areanodes(), &mins, &maxs, prog(sv_player)) };
    unsafe { PlayerMove() };

    // SAFETY: reacquire live client/player fields after movement. Copy
    // the result scalars without retaining a pmove reference.
    let (flags, ground) = unsafe {
        *host_client.add(f.oldbuttons).cast::<c_int>() = pmove.oldbuttons;
        *host_client.add(f.waterjumptime).cast::<f32>() = pmove.waterjumptime;
        *scalar(f.waterlevel) = waterlevel as f32;
        *scalar(f.watertype) = watertype as f32;
        (cvt_c(*scalar(f.flags)), onground)
    };
    if ground != -1 {
        // SAFETY: PlayerMove selected a collected slot containing a live
        // edict number. Store its VM byte offset, not the number.
        unsafe {
            *scalar(f.flags) = (flags | f.fl_onground) as f32;
            let ent = EDICT_NUM(pmove.physents[ground as usize].info);
            *sv_player.add(f.groundentity).cast::<c_int>() = prog(ent);
        }
    } else {
        // SAFETY: the player owns this flag word; leave groundentity alone.
        unsafe { *scalar(f.flags) = (flags & !f.fl_onground) as f32 };
    }
    // SAFETY: copy the movement results into the player's distinct vectors.
    unsafe {
        *vector(f.origin) = core::array::from_fn(|i| pmove.origin[i] - offset[i]);
        *vector(f.velocity) = pmove.velocity;
        *vector(f.v_angle) = pmove.angles;
    }
}

/// # Safety
/// The VM is installed and both edicts and the callback are live. No VM
/// or player references may survive the callback.
unsafe fn touch(function: c_int, this: *mut u8, other: *mut u8) -> VmResult<()> {
    // SAFETY: the active VM owns writable self/other slots.
    unsafe {
        *World_GlobalSelf() = prog(this);
        *World_GlobalOther() = prog(other);
    }
    // SAFETY: the VM may reenter the engine; propagate cancellation directly.
    unsafe { execute(function, c"touch".as_ptr()) }
}

/// # Safety
/// The server owns the current player's edict and the completed pmove
/// contact list. Each contact identifies an allocated edict slot that
/// remains addressable across callbacks, even when its fields change.
unsafe fn link_and_touch(touched: &mut TouchSet) -> VmResult<()> {
    // SAFETY: link the live player before visiting contacts.
    unsafe { link_edict(sv_player, 1)? };
    let member = target().touch;
    let mut i = 0;
    // SAFETY: reacquire each index from the current pmove buffer after
    // callbacks; no borrow into that buffer escapes the lookup.
    while i < unsafe { pmove.numtouch } {
        let n = unsafe { pmove.physents[pmove.touchindex[i as usize] as usize].info };
        let ent = unsafe { EDICT_NUM(n) };
        // The player's callback runs on every contact. The other side may
        // change during it, and runs only once per edict for this packet.
        // SAFETY: the target supplies the edict-relative function offset.
        let player_touch = unsafe { *sv_player.add(member).cast::<c_int>() };
        if player_touch != 0 {
            // SAFETY: both contact slots belong to the active world.
            unsafe { touch(player_touch, sv_player, ent)? };
        }
        // SAFETY: reread the other side's function after the player callback.
        let other_touch = unsafe { *ent.add(member).cast::<c_int>() };
        if let Some((byte, bit)) = replay::pending(touched, n, other_touch) {
            // SAFETY: use the current player, not a pre-callback snapshot.
            unsafe { touch(other_touch, ent, sv_player)? };
            touched[byte] |= bit;
        }
        i += 1;
    }
    Ok(())
}

/// # Safety
/// `cmd` stays readable across callbacks. The current player and client,
/// VM, movement world and contact storage satisfy replay_commands' contract.
unsafe fn step(cmd: *const UsercmdC, touched: &mut TouchSet) -> VmResult<()> {
    // SAFETY: the command borrow ends before any QuakeC invocation.
    unsafe { apply_input(&*cmd) };
    if unsafe { spectator() == 0 } {
        // SAFETY: the live VM exposes the frame-time slot and entry point.
        unsafe { *Phys_FrameTimeGlobal() = host_frametime as f32 };
        unsafe { think(SvUserHw_PlayerPreThink(), c"PlayerPreThink".as_ptr())? };
        // Replay ignores RunThink's survival result, not VM cancellation.
        // SAFETY: reload the player after pre-think.
        unsafe { run_think(sv_player)? };
    }
    // SAFETY: movement reads the live player, command and collision world.
    unsafe { move_player(cmd) };
    if unsafe { spectator() == 0 } {
        // SAFETY: movement produced the current contact list.
        unsafe { link_and_touch(touched)? };
    }
    Ok(())
}

/// # Safety
/// Same as step: a live command and server replay context must remain
/// available for every substep, including after successful callbacks.
unsafe fn run_cmd(cmd: *const UsercmdC, touched: &mut TouchSet) -> VmResult<()> {
    // SAFETY: an unsplit command can be the client's live lastcmd, so
    // keep the original address across pre-think rather than a copy.
    if unsafe { (*cmd).msec <= 50 } {
        return unsafe { step(cmd, touched) };
    }
    // SAFETY: split only a private copy. Its address stays valid until
    // each synchronous step returns and is never published to the VM.
    let part = unsafe { cmd.read() };
    replay::split(part, |part| unsafe { step(part, touched) })
}

crate::vm_export!(SV_ReplayCommands, SV_TryReplayCommands, replay_commands(client: *mut u8,
    oldest: *const UsercmdC,
    oldcmd: *const UsercmdC,
    newcmd: *const UsercmdC));

/// # Safety
/// Run serialized on the server thread for the current spawned `client`.
/// It owns writable lastcmd storage. All three aligned commands remain
/// readable for the replay. The host client, player, VM, pmove and world
/// are live; callbacks may update fields but must preserve the allocations,
/// valid edict/model indices and current server context on normal return.
pub(crate) unsafe fn replay_commands(client: *mut u8,
    oldest: *const UsercmdC,
    oldcmd: *const UsercmdC,
    newcmd: *const UsercmdC) -> VmResult<()> {
    let mut touched: TouchSet = [0; 768 / 8];
    // SAFETY: the C layout identifies the client's aligned saved command.
    let last = unsafe { client.add(target().lastcmd).cast::<UsercmdC>() };
    replay::commands(
        // SAFETY: the current packet owns this counter. Consume a drop only
        // after a successful step, even if the VM changed it during replay.
        || unsafe { net_drop },
        |which| {
            use replay::Command;
            let cmd = match which {
                Command::Last => last.cast_const(),
                Command::Oldest => oldest,
                Command::Old => oldcmd,
                Command::New => newcmd,
            };
            // SAFETY: every selected command is valid across the entire step.
            unsafe { run_cmd(cmd, &mut touched)? };
            if matches!(which, Command::Last) {
                // SAFETY: the server thread owns the live drop count.
                unsafe { net_drop -= 1 };
            }
            Ok(())
        },
    )?;

    // SAFETY: check the current client again after all replay callbacks.
    if unsafe { spectator() == 0 } {
        // SAFETY: the VM and world are live; finish both calls before
        // committing lastcmd. Either can cancel the packet.
        unsafe { think(SvUserHw_PlayerPostThink(), c"PlayerPostThink".as_ptr())? };
        unsafe { run_newmis()?; }
    } else {
        // SAFETY: read the installed spectator function on the server thread.
        let function = unsafe { SpectatorThink };
        if function != 0 {
            unsafe { think(function, c"SpectatorThink".as_ptr())? };
        }
    }
    // SAFETY: both original command slots are still live. Read first so
    // the copy also works if the source is already the saved command.
    unsafe {
        last.write(newcmd.read());
        (*last).buttons = 0; // Don't repeat fire on lag.
    }
    Ok(())
}
