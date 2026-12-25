// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Hexenwail contributors.
//
// The two opt-in forms of Hexen II builtin 67. Behavioural contract:
// https://github.com/KoMiKoZa/jsHexen2-progs/tree/4e7dd19#advanced-monster-movement
// The progs choose when to chase, whom to pursue and where to hover. Only
// the server knows which steps fit the actor's hull and have floor support.

use super::{
    cos, edict_to_prog, facts, flags, move_ent, set_move_trace, sin, sv_close_enough, v,
    move_step, PF_changeyaw, Trace, TraceGlobals, World_TraceGlobals, YAW,
};
use crate::movement::{length_f32, STEP_SIZE};
use crate::world_link::{link_edict, VmResult};
use core::ffi::c_int;

type Point = [f32; 3];

extern "C" {
    fn World_SvTime() -> f64;
    fn atan2(y: f64, x: f64) -> f64;
}

fn delta(to: Point, from: Point) -> Point {
    [to[0] - from[0], to[1] - from[1], to[2] - from[2]]
}

fn along(p: Point, d: Point, scale: f32) -> Point {
    [p[0] + d[0] * scale, p[1] + d[1] * scale, p[2] + d[2] * scale]
}

unsafe fn origin(ent: *mut u8) -> Point {
    *v(ent, facts().v_origin).cast::<Point>()
}

// Short-lived hints, not part of an edict, a save or network state. Keep
// these bounded independently of max_edicts. A collision costs a replan,
// never a route borrowed from another actor. Use VM offsets, not addresses,
// so the same game behaves the same regardless of address randomization.
const SLOTS: usize = 256;
const DEPTH: usize = 16;

#[derive(Clone, Copy)]
struct Route {
    actor: c_int,
    enemy: c_int,
    flight: bool,
    time: f64,
    retry: f64,
    goal: Point,
    // Reconstructed backwards, popped as we reach each bend.
    points: [Point; DEPTH],
    count: usize,
}

const EMPTY: Route = Route {
    actor: 0, enemy: 0, flight: false, time: 0.0, retry: 0.0,
    goal: [0.0; 3], points: [[0.0; 3]; DEPTH], count: 0,
};
static mut ROUTES: [Route; SLOTS] = [EMPTY; SLOTS];

fn slot(actor: c_int) -> usize {
    (actor as u32).wrapping_mul(0x9e37_79b9) as usize >> (32 - SLOTS.ilog2())
}

/// Called on edict release and on map load (NULL). Like the rest of
/// sv_move this runs on the server thread only.
#[no_mangle]
pub unsafe extern "C" fn SV_ClearPursuit(ent: *mut u8) {
    if ent.is_null() {
        ROUTES = [EMPTY; SLOTS];
    } else {
        let actor = edict_to_prog(ent);
        let r = &mut ROUTES[slot(actor)];
        if r.actor == actor {
            r.actor = 0;
        }
    }
}

unsafe fn sweep(ent: *mut u8, mut a: Point, mut b: Point) -> Trace {
    move_ent(ent, a.as_mut_ptr(), b.as_mut_ptr())
}

fn clear(t: &Trace) -> bool {
    t.fraction == 1.0 && t.startsolid == 0 && t.allsolid == 0
}

// SV_movestep checks the landing vertically. Also sweep the horizontal
// span so a long stride can't hop a thin obstacle. A riser can be crossed
// only if there is room to step up and across under the ceiling.
unsafe fn walk(ent: *mut u8, mut step: Point, publish: c_int) -> VmResult<bool> {
    let a = origin(ent);
    let b = along(a, step, 1.0);
    let hit = sweep(ent, a, b);
    if !clear(&hit) {
        let up = [a[0], a[1], a[2] + STEP_SIZE];
        if !clear(&sweep(ent, a, up)) || !clear(&sweep(ent, up, along(up, step, 1.0))) {
            if publish != 0 {
                set_move_trace(&hit);
            }
            return Ok(false);
        }
    }
    Ok(move_step(ent, step.as_mut_ptr(), 0, 1, publish)? != 0)
}

// The dispatch excludes partial ground, fliers and swimmers. Therefore a
// non-linking movestep writes just origin and groundentity. Never set the
// trace globals, touch triggers or leave an actor at a hypothetical point.
unsafe fn probe(ent: *mut u8, start: Point, step: Point) -> VmResult<Option<Point>> {
    let f = facts();
    let pos = v(ent, f.v_origin).cast::<Point>();
    let floor = v(ent, f.v_groundentity).cast::<c_int>();
    let saved = (*pos, *floor);
    *pos = start;
    let ok = walk(ent, step, 0)?;
    let end = *pos;
    (*pos, *floor) = saved;
    Ok(ok.then_some(end))
}

fn remaining(p: Point, target: Point) -> f32 {
    let [x, y, z] = delta(p, target).map(f32::abs);
    // Eight neighbours. Prefer a real descent to pacing above the target.
    x.max(y) + 0.414 * x.min(y) + 2.0 * z
}

// Local best-first search, only after a direct step fails. The fixed grid
// bounds both the stack and trace work. Mark a cell only on *success*: a
// drop that is unsafe from the ledge can be reached from a lower stair.
unsafe fn detour(ent: *mut u8, route: &mut Route, start: Point) -> VmResult<()> {
    const STRIDE: f32 = 16.0;
    const SIDE: usize = DEPTH * 2 + 1;
    const LIMIT: usize = 160;
    const DIRS: [(i32, i32); 8] = [(1,0), (0,1), (-1,0), (0,-1), (1,1), (-1,1), (-1,-1), (1,-1)];
    #[derive(Clone, Copy)]
    struct Node {
        p: Point,
        cell: usize,
        parent: usize,
        depth: usize,
        priority: f32,
    }
    let root = Node { p: start, cell: SIDE * SIDE / 2, parent: 0, depth: 0, priority: 0.0 };
    let mut nodes = [root; LIMIT];
    let mut seen = [false; SIDE * SIDE];
    seen[root.cell] = true;
    let mut count = 1;
    let mut best = 0;
    let initial = remaining(start, route.goal);
    let mut score = initial;
    // Don't discard the route at a bend before reaching the first stair.
    let down = start[2] > route.goal[2] + STEP_SIZE;
    'search: while count < LIMIT {
        let mut index = 0;
        for i in 1..count {
            if nodes[i].priority < nodes[index].priority {
                index = i;
            }
        }
        let node = nodes[index];
        if node.priority == f32::INFINITY {
            break;
        }
        nodes[index].priority = f32::INFINITY;
        if node.depth == DEPTH {
            continue;
        }
        for (dx, dy) in DIRS {
            let cell = (node.cell as i32 + dx + dy * SIDE as i32) as usize;
            if seen[cell] {
                continue;
            }
            // Cardinal neighbours were probed first. Don't cut diagonally
            // across a missing one: the destination may have support even
            // though a shorter animation stride would land over the drop.
            if dx != 0 && dy != 0 && (!seen[(node.cell as i32 + dx) as usize]
                || !seen[(node.cell as i32 + dy * SIDE as i32) as usize]) {
                continue;
            }
            let step = [dx as f32 * STRIDE, dy as f32 * STRIDE, 0.0];
            let Some(p) = probe(ent, node.p, step)? else { continue };
            seen[cell] = true;
            let left = remaining(p, route.goal);
            let depth = node.depth + 1;
            nodes[count] = Node { p, cell, parent: index, depth, priority: left + depth as f32 * STRIDE * 0.8 };
            if left < score {
                score = left;
                best = count;
                if left + 2.0 * STRIDE <= initial && (!down || p[2] < start[2] - 1.0) {
                    break 'search;
                }
            }
            count += 1;
            if count == LIMIT {
                break 'search;
            }
        }
    }
    while best != 0 {
        let node = nodes[best];
        route.points[route.count] = node.p;
        route.count += 1;
        best = node.parent;
    }
    Ok(())
}

unsafe fn pursue(ent: *mut u8, route: &mut Route, dist: f32) -> VmResult<bool> {
    let f = facts();
    let pos = origin(ent);
    let target = if route.count == 0 { route.goal } else { route.points[route.count - 1] };
    let [x, y, _] = delta(target, pos);
    let distance = length_f32([x, y, 0.0]);
    let publish = ((flags(ent) & f.fl_set_trace) != 0) as c_int;
    if distance > 0.01 {
        let mut yaw = atan2(y as f64, x as f64).to_degrees() as f32;
        if yaw < 0.0 {
            yaw += 360.0;
        }
        *v(ent, f.v_ideal_yaw) = yaw;
        PF_changeyaw();
        let facing = *v(ent, f.v_angles).add(YAW);
        let error = (yaw - facing).abs();
        let turn = error.min(360.0 - error);
        if turn >= 90.0 {
            return Ok(true); // turn in place rather than running backwards
        }
        let stride = (dist * (1.0 - turn / 120.0)).min(distance);
        // Run through a curve on open ground. At a planned bend the
        // clearance guarantee only covers the segment we actually probed.
        let step = if route.count == 0 && turn > 0.01 {
            let angle = (facing as f64).to_radians();
            [stride * cos(angle) as f32, stride * sin(angle) as f32, 0.0]
        } else {
            [x * (stride / distance), y * (stride / distance), 0.0]
        };
        if walk(ent, step, publish)? {
            if route.count > 0 && distance - stride < 0.01 {
                route.count -= 1;
            }
            return Ok(true);
        }
    }
    // A closed door or a moving platform may have invalidated a waypoint.
    route.count = 0;
    if route.time >= route.retry {
        detour(ent, route, pos)?;
        if route.count == 0 {
            route.retry = route.time + 0.5;
        }
    }
    Ok(route.count != 0)
}

// Test vertical and lateral escapes against the full flying hull. Prefer
// the shortest offset which opens a forward lane, not a random side each
// frame. The caller already faced the opponent and chose an altitude.
unsafe fn flight_bend(ent: *mut u8, pos: Point, dir: Point, ahead: f32) -> Option<Point> {
    let flat = length_f32([dir[0], dir[1], 0.0]);
    let side = if flat > 0.001 { [-dir[1] / flat, dir[0] / flat, 0.0] } else { [1.0, 0.0, 0.0] };
    let up = [-dir[2] * side[1], dir[2] * side[0], flat];
    for reach in [24.0, 48.0, 80.0, 128.0] {
        for axis in [up, side] {
            for sign in [1.0, -1.0] {
                let bend = along(pos, axis, reach * sign);
                if clear(&sweep(ent, pos, bend)) && clear(&sweep(ent, bend, along(bend, dir, ahead))) {
                    return Some(bend);
                }
            }
        }
    }
    None
}

unsafe fn fly(ent: *mut u8, route: &mut Route, dist: f32) -> VmResult<bool> {
    let pos = origin(ent);
    let d = delta(route.goal, pos);
    let remaining = length_f32(d);
    if remaining < 0.01 {
        route.count = 0;
        return Ok(true);
    }
    let dir = d.map(|x| x / remaining);
    let ahead = remaining.min(dist.max(64.0));
    let direct = sweep(ent, pos, along(pos, dir, ahead));
    if !clear(&direct) && route.count == 0 {
        let Some(bend) = flight_bend(ent, pos, dir, ahead) else {
            if flags(ent) & facts().fl_set_trace != 0 {
                set_move_trace(&direct);
            }
            return Ok(false);
        };
        route.points[0] = bend;
        route.count = 1;
    }
    let target = if route.count == 0 { route.goal } else { route.points[0] };
    let d = delta(target, pos);
    let len = length_f32(d);
    let end = if len <= dist { target } else { along(pos, d, dist / len) };
    let t = sweep(ent, pos, end);
    if flags(ent) & facts().fl_set_trace != 0 {
        set_move_trace(&t);
    }
    if !clear(&t) {
        route.count = 0;
        return Ok(false);
    }
    *v(ent, facts().v_origin).cast::<Point>() = t.endpos;
    if len <= dist {
        route.count = 0;
    }
    Ok(true)
}

crate::vm_export!(SV_PursueGoal, Move_TryPursueGoal, pursue_goal(ent: *mut u8, enemy: *mut u8, dist: f32, visible: c_int, destination: *const f32) -> c_int);

// The extended builtin's two forms. NULL destination is a ground chase;
// a hidden enemy supplies no new position. No cache borrow may survive a
// link: it can run QuakeC which can free this very edict or start a chase.
unsafe fn pursue_goal(ent: *mut u8, enemy: *mut u8, dist: f32, visible: c_int, destination: *const f32) -> VmResult<c_int> {
    let mut g = core::mem::MaybeUninit::<TraceGlobals>::uninit();
    World_TraceGlobals(g.as_mut_ptr());
    *g.assume_init().plane_normal.cast::<Point>() = [0.0; 3];
    let actor = edict_to_prog(ent);
    let opponent = edict_to_prog(enemy);
    let flight = !destination.is_null();
    let now = World_SvTime();
    let r = &mut ROUTES[slot(actor)];
    if r.actor != actor || r.enemy != opponent || r.flight != flight || now < r.time || now - r.time > 1.5 {
        if visible == 0 {
            return Ok(0);
        }
        *r = Route { actor, enemy: opponent, flight, ..EMPTY };
    }
    r.time = now;
    let before = origin(ent);
    let ok = if flight {
        r.goal = *destination.cast::<Point>();
        fly(ent, r, dist)?
    } else {
        if visible != 0 {
            if sv_close_enough(ent, enemy, dist) {
                r.count = 0;
                return Ok(0);
            }
            let mut goal = origin(enemy);
            // Compare feet, not two different monsters' origin conventions.
            goal[2] += *v(enemy, facts().v_mins).add(2) - *v(ent, facts().v_mins).add(2);
            if length_f32(delta(goal, r.goal)) > 96.0 {
                r.count = 0;
            }
            r.goal = goal;
        }
        pursue(ent, r, dist)?
    };
    if ok && origin(ent) != before {
        link_edict(ent, 1)?;
    }
    Ok(ok as c_int)
}
