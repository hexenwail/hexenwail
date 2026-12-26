// SPDX-License-Identifier: GPL-2.0-or-later
// Derived from engine/h2shared/pr_cmds.c.
// Copyright (C) 1996-1997  Id Software, Inc.
// Copyright (C) 1997-1998  Raven Software Corp.
// Copyright (C) 2026 Hexenwail contributors.
//
// These leaves finish before any host call. The C driver owns the hull and
// interpreter saves around traces, linking and trigger reentry. Parameters
// start at OFS_PARM0; every argument occupies three words, even a scalar.

use crate::c_cast::cvt_c;
use core::ptr;

#[repr(C)]
pub struct TraceArgs {
    mins: *mut f32,
    maxs: *mut f32,
    mode: i32,
    ignore: i32,
}

#[no_mangle]
pub unsafe extern "C" fn VM_TraceArgs(args: *mut f32, zero: *mut f32, area: i32) -> TraceArgs {
    let (mins, maxs, mode) = if area != 0 {
        (args.add(6), args.add(9), 12)
    } else {
        (zero, zero, 6)
    };
    TraceArgs {
        mins,
        maxs,
        mode: cvt_c(*args.add(mode)),
        ignore: *args.add(mode + 3).cast::<i32>(),
    }
}

// Byte offsets from the target's edict_t, never the compile-time size of an
// edict: the live program can extend the variable area on either protocol.
#[repr(C)]
pub struct ClientFields {
    free: usize,
    health: usize,
    flags: usize,
    notarget: i32,
}

#[repr(C)]
pub struct ClientCheck {
    index: i32,
    refresh: i32,
    alive: i32,
}

#[no_mangle]
pub unsafe extern "C" fn VM_CheckClient(
    fields: &ClientFields,
    edicts: *const u8,
    stride: i32,
    capacity: i32,
    clients: i32,
    last: i32,
    elapsed: f64,
    interval: f64,
) -> ClientCheck {
    let refresh = elapsed >= interval;
    let stop = last.max(1).min(clients);
    let next = |i| if i == clients { 1 } else { i + 1 };
    let mut index = if refresh { next(stop) } else { last };
    loop {
        // Pass a bad index back to the host's checked EDICT_NUM diagnostic.
        let mut alive = false;
        if index >= 0 && index < capacity {
            let ent = edicts.add(index as usize * stride as usize);
            alive = *ent.add(fields.free).cast::<i32>() == 0
                && !(*ent.add(fields.health).cast::<f32>() <= 0.0);
            // A full lap falls back to the old slot, even if NOTARGET. A
            // cached check also ignores that flag until the next refresh.
            if refresh && index != stop
                && (!alive || cvt_c(*ent.add(fields.flags).cast::<f32>()) & fields.notarget != 0)
            {
                index = next(index);
                continue;
            }
        }
        return ClientCheck { index, refresh: refresh as i32, alive: alive as i32 };
    }
}

#[no_mangle]
pub unsafe extern "C" fn VM_CachePVS(row: *mut u8, size: usize, pvs: *const u8, leaves: i32) {
    let count = (leaves.wrapping_add(7) as usize >> 3).min(size);
    ptr::copy_nonoverlapping(pvs, row, count);
}

#[no_mangle]
pub unsafe extern "C" fn VM_CheckVisible(row: *const u8, leaf: i32, limit: i32) -> i32 {
    // The first leaf is solid and has no bit in the PVS.
    let bit = leaf.wrapping_sub(1) as usize;
    (bit < limit as usize && *row.add(bit >> 3) & (1 << (bit & 7)) != 0) as i32
}

#[repr(C)]
pub struct Command {
    slot: i32,
    text: i32,
}

#[no_mangle]
pub unsafe extern "C" fn VM_Command(
    args: *const i32, local: i32, client: i32, clients: i32,
) -> Command {
    if local != 0 {
        Command { slot: -1, text: *args }
    } else if client < 1 || client > clients {
        // Diagnose the recipient before even looking up the string.
        Command { slot: -2, text: 0 }
    } else {
        Command { slot: client - 1, text: *args.add(3) }
    }
}

#[cfg(not(feature = "world_trace_hw"))]
#[repr(C)]
pub struct GoalRules {
    step: i32,
    onground: i32,
    partial: i32,
    fly: i32,
    swim: i32,
}

#[cfg(not(feature = "world_trace_hw"))]
#[repr(C)]
pub struct Goal {
    action: i32,
    visible: i32,
    destination: *const f32,
}

// C checks arity before querying jsp_monstermovement. A one-argument call
// must never inspect a stale target or destination from an earlier call.
#[cfg(not(feature = "world_trace_hw"))]
#[no_mangle]
pub unsafe extern "C" fn VM_Pursuit(
    rules: &GoalRules,
    args: *const f32,
    argc: i32,
    flags: f32,
    movetype: f32,
    enemy: i32,
    goal: i32,
    stride: core::num::NonZeroI32,
    count: i32,
) -> Goal {
    let flags = cvt_c(flags);
    let target = *args.add(3).cast::<i32>();
    let eligible = if argc == 2 {
        movetype == rules.step as f32
            && flags & rules.onground != 0
            && flags & (rules.partial | rules.fly | rules.swim) == 0
    } else {
        target != 0 && flags & rules.fly != 0 && flags & rules.swim == 0
    };
    let mut plan = Goal { action: 0, visible: 0, destination: ptr::null() };
    if *args <= 0.0 || enemy != goal || (target != 0 && target != enemy) || !eligible {
        return plan; // classic movetogoal
    }
    let stride = stride.get();
    if enemy <= 0 || enemy % stride != 0 || enemy / stride >= count {
        plan.action = 1; // accepted overload, but no live chase
        return plan;
    }
    plan.action = 2;
    plan.visible = (target != 0) as i32;
    if argc == 3 {
        plan.destination = args.add(6);
    }
    plan
}

#[no_mangle]
pub unsafe extern "C" fn VM_MoveStep(args: *const f32, delta: *mut [f32; 3]) -> i32 {
    delta.write([*args, *args.add(3), *args.add(6)]);
    cvt_c(*args.add(9))
}
