// SPDX-License-Identifier: GPL-2.0-or-later
// Derived from engine/h2shared/pr_cmds.c.
// Copyright (C) 1996-1997  Id Software, Inc.
// Copyright (C) 1997-1998  Raven Software Corp.
// Copyright (C) 2026 Hexenwail contributors.
//
// These leaves finish before any host call. The C driver owns the hull and
// interpreter saves around traces, linking and trigger reentry. Parameters
// start at OFS_PARM0; every argument occupies three words, even a scalar.

#![deny(unsafe_op_in_unsafe_fn)]

use crate::c_cast::cvt_c;

#[repr(C)]
pub struct TraceArgs {
    mins: *mut f32,
    maxs: *mut f32,
    mode: i32,
    ignore: i32,
}

/// # Safety
/// `args` starts the live three-word parameter slots (four for a line, six
/// for an area). The host keeps the returned bounds or `zero` vector alive
/// through the trace. The last two scalar words hold a float and an edict.
#[no_mangle]
pub unsafe extern "C" fn VM_TraceArgs(args: *mut f32, zero: *mut f32, area: i32) -> TraceArgs {
    let (mins, maxs, mode) = if area != 0 {
        // SAFETY: Slots two and three are the caller's area bounds.
        let (mins, maxs) = unsafe { (args.add(6), args.add(9)) };
        (mins, maxs, 12)
    } else {
        (zero, zero, 6)
    };
    // SAFETY: Both forms end with the mode and ignored edict one slot apart.
    let (mode, ignore) = unsafe { (*args.add(mode), *args.add(mode + 3).cast::<i32>()) };
    TraceArgs { mins, maxs, mode: cvt_c(mode), ignore }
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

mod movement {
    #![forbid(unsafe_code)]
    use super::ClientCheck;
    #[cfg(not(feature = "world_trace_hw"))]
    use super::{Goal, GoalRules};

    pub(super) fn check_client(
        clients: i32, last: i32, elapsed: f64, interval: f64,
        inspect: impl Fn(i32, bool) -> Option<(bool, bool)>,
    ) -> ClientCheck {
        let refresh = elapsed >= interval;
        let stop = last.max(1).min(clients);
        let next = |i| if i == clients { 1 } else { i + 1 };
        let mut index = if refresh { next(stop) } else { last };
        loop {
            // A full lap falls back to the old slot, even if NOTARGET. A
            // cached check also ignores that flag until the next refresh.
            let filter = refresh && index != stop;
            let alive = match inspect(index, filter) {
                None => false, // Leave the bad index for the host's EDICT_NUM diagnostic.
                Some((alive, hidden)) if filter && (!alive || hidden) => {
                    index = next(index);
                    continue;
                }
                Some((alive, _)) => alive,
            };
            return ClientCheck { index, refresh: refresh as i32, alive: alive as i32 };
        }
    }

    pub(super) fn pvs_size(leaves: i32, size: usize) -> usize {
        (leaves.wrapping_add(7) as usize >> 3).min(size)
    }

    pub(super) fn visible_bit(leaf: i32, limit: i32) -> Option<(usize, u8)> {
        // The first leaf is solid and has no bit in the PVS.
        let bit = leaf.wrapping_sub(1) as usize;
        (bit < limit as usize).then_some((bit >> 3, 1 << (bit & 7)))
    }

    #[cfg(not(feature = "world_trace_hw"))]
    pub(super) fn pursuit(
        rules: &GoalRules, distance: f32, target: i32, argc: i32, flags: i32,
        movetype: f32, enemy: i32, goal: i32, stride: core::num::NonZeroI32, count: i32,
    ) -> Goal {
        let eligible = if argc == 2 {
            movetype == rules.step as f32
                && flags & rules.onground != 0
                && flags & (rules.partial | rules.fly | rules.swim) == 0
        } else {
            target != 0 && flags & rules.fly != 0 && flags & rules.swim == 0
        };
        let mut plan = Goal { action: 0, visible: 0, destination: core::ptr::null() };
        if distance <= 0.0 || enemy != goal || (target != 0 && target != enemy) || !eligible {
            return plan; // classic movetogoal
        }
        let stride = stride.get();
        if enemy <= 0 || enemy % stride != 0 || enemy / stride >= count {
            plan.action = 1; // accepted overload, but no live chase
            return plan;
        }
        plan.action = 2;
        plan.visible = (target != 0) as i32;
        plan
    }
}

/// # Safety
/// `edicts` spans `capacity` slots of `stride` bytes. `fields` gives aligned
/// offsets for the free word and, for occupied clients, health and flags.
/// The host keeps these slots stable until this leaf returns.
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
    movement::check_client(clients, last, elapsed, interval, |index, filter| {
        if index < 0 || index >= capacity { return None; }
        // SAFETY: This slot is within the host's allocation. Read health only
        // after checking the free flag, using the supplied target layout.
        let ent = unsafe { edicts.add(index as usize * stride as usize) };
        let alive = unsafe {
            *ent.add(fields.free).cast::<i32>() == 0
                && !(*ent.add(fields.health).cast::<f32>() <= 0.0)
        };
        // SAFETY: Only a live client being considered for refresh needs flags.
        let hidden = filter && alive
            && cvt_c(unsafe { *ent.add(fields.flags).cast::<f32>() }) & fields.notarget != 0;
        Some((alive, hidden))
    })
}

/// # Safety
/// `row` is writable for `size` bytes; `pvs` is a separate readable row for
/// `leaves` bits, rounded up to whole bytes and capped at `size`.
#[no_mangle]
pub unsafe extern "C" fn VM_CachePVS(row: *mut u8, size: usize, pvs: *const u8, leaves: i32) {
    let count = movement::pvs_size(leaves, size);
    // SAFETY: The clamped row prefix fits both disjoint host buffers.
    unsafe { core::ptr::copy_nonoverlapping(pvs, row, count) };
}

/// # Safety
/// `limit` is nonnegative and `row` holds that many readable visibility bits.
#[no_mangle]
pub unsafe extern "C" fn VM_CheckVisible(row: *const u8, leaf: i32, limit: i32) -> i32 {
    let Some((byte, mask)) = movement::visible_bit(leaf, limit) else { return 0 };
    // SAFETY: Only a bit below the supplied limit selects a byte.
    let value = unsafe { *row.add(byte) };
    (value & mask != 0) as i32
}

#[repr(C)]
pub struct Command {
    slot: i32,
    text: i32,
}

/// # Safety
/// `args` addresses the local string handle in slot zero or, for a valid
/// client, the remote string handle in slot one. Handles are not resolved here.
#[no_mangle]
pub unsafe extern "C" fn VM_Command(
    args: *const i32, local: i32, client: i32, clients: i32,
) -> Command {
    if local != 0 {
        // SAFETY: Local commands take the string in the first slot.
        Command { slot: -1, text: unsafe { *args } }
    } else if client < 1 || client > clients {
        // Diagnose the recipient before even looking up the string.
        Command { slot: -2, text: 0 }
    } else {
        // SAFETY: The validated recipient precedes the remote string slot.
        Command { slot: client - 1, text: unsafe { *args.add(3) } }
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

/// # Safety
/// C checks arity before querying jsp_monstermovement. `argc` is two or
/// three; `args` contains that many live three-word slots. The host keeps
/// the optional third slot available while using the returned destination.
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
    // SAFETY: Both overloads have a distance and a target handle.
    let (distance, target) = unsafe { (*args, *args.add(3).cast::<i32>()) };
    let mut plan = movement::pursuit(rules, distance, target, argc, cvt_c(flags),
                                     movetype, enemy, goal, stride, count);
    if plan.action == 2 && argc == 3 {
        // SAFETY: Only the three-argument overload includes a destination.
        plan.destination = unsafe { args.add(6) };
    }
    plan
}

/// # Safety
/// `args` has four live parameter slots; `delta` is writable for one vector.
/// The trace flag is read after the vector store, including for aliased slots.
#[no_mangle]
pub unsafe extern "C" fn VM_MoveStep(args: *const f32, delta: *mut [f32; 3]) -> i32 {
    // SAFETY: Read the first word of each coordinate slot before writing.
    let step = unsafe { [*args, *args.add(3), *args.add(6)] };
    // SAFETY: The host supplies the output vector and fourth scalar slot.
    unsafe { delta.write(step) };
    cvt_c(unsafe { *args.add(9) })
}
