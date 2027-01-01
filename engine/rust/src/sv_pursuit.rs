// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Hexenwail contributors.
//
// The two opt-in forms of Hexen II builtin 67. Behavioural contract:
// https://github.com/KoMiKoZa/jsHexen2-progs/tree/4e7dd19#advanced-monster-movement
// The progs choose when to chase, whom to pursue and where to hover. Only
// the server knows which steps fit the actor's hull and have floor support.

#![deny(unsafe_op_in_unsafe_fn)]

use super::{edict_to_prog, server::trig, steps, Actor, Point, Trace, VmResult};
use crate::movement::STEP_SIZE;
use crate::vector::length_f32;
use core::ffi::c_int;

use crate::libc_ffi::World_SvTime;

fn heading(y: f32, x: f32) -> f64 {
    // SAFETY: Scalar libm call with the engine's double ABI.
    crate::libm_math::atan2(y as f64, x as f64)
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

mod search {
    #![forbid(unsafe_code)]

    use super::*;

    pub(super) fn slot(actor: c_int) -> usize {
        (actor as u32).wrapping_mul(0x9e37_79b9) as usize >> (32 - SLOTS.ilog2())
    }

    fn delta(to: Point, from: Point) -> Point {
        [to[0] - from[0], to[1] - from[1], to[2] - from[2]]
    }

    fn along(p: Point, d: Point, scale: f32) -> Point {
        [p[0] + d[0] * scale, p[1] + d[1] * scale, p[2] + d[2] * scale]
    }

    fn clear(t: &Trace) -> bool {
        t.fraction == 1.0 && t.startsolid == 0 && t.allsolid == 0
    }

    // Also sweep horizontally so a long stride can't hop a thin obstacle.
    // Cross a riser only if there is room to step up and across.
    fn walk(actor: Actor, step: Point, publish: bool) -> VmResult<bool> {
        let a = actor.slot().origin();
        let b = along(a, step, 1.0);
        let hit = actor.sweep(a, b);
        if !clear(&hit) {
            let up = [a[0], a[1], a[2] + STEP_SIZE];
            if !clear(&actor.sweep(a, up)) || !clear(&actor.sweep(up, along(up, step, 1.0))) {
                if publish {
                    actor.publish(&hit);
                }
                return Ok(false);
            }
        }
        Ok(steps::try_step(actor, step, false, true, publish)? != 0)
    }

    // Dispatch excludes partial ground, fliers and swimmers. A non-linking
    // trial writes only origin and groundentity, never triggers or globals.
    fn probe(actor: Actor, start: Point, step: Point) -> VmResult<Option<Point>> {
        let slot = actor.slot();
        let saved = (slot.origin(), actor.floor());
        slot.set_origin(start);
        let ok = walk(actor, step, false)?;
        let end = slot.origin();
        slot.set_origin(saved.0);
        actor.set_floor(saved.1);
        Ok(ok.then_some(end))
    }

    fn remaining(p: Point, target: Point) -> f32 {
        let [x, y, z] = delta(p, target).map(f32::abs);
        // Eight neighbours. Prefer a real descent to pacing above the target.
        x.max(y) + 0.414 * x.min(y) + 2.0 * z
    }

    // Local best-first search after a direct step fails. Mark a cell only
    // on success: an unsafe drop may be reachable from a lower stair.
    fn detour(actor: Actor, route: &mut Route, start: Point) -> VmResult<()> {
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
                // Don't cut diagonally across a missing cardinal neighbour:
                // a shorter animation stride would land over the drop.
                if dx != 0 && dy != 0 && (!seen[(node.cell as i32 + dx) as usize]
                    || !seen[(node.cell as i32 + dy * SIDE as i32) as usize]) {
                    continue;
                }
                let step = [dx as f32 * STRIDE, dy as f32 * STRIDE, 0.0];
                let Some(p) = probe(actor, node.p, step)? else { continue };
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

    fn pursue(actor: Actor, route: &mut Route, dist: f32) -> VmResult<bool> {
        let slot = actor.slot();
        let pos = slot.origin();
        let target = if route.count == 0 { route.goal } else { route.points[route.count - 1] };
        let [x, y, _] = delta(target, pos);
        let distance = length_f32([x, y, 0.0]);
        let publish = slot.flags() & actor.layout().fl_set_trace != 0;
        if distance > 0.01 {
            let mut yaw = heading(y, x).to_degrees() as f32;
            if yaw < 0.0 {
                yaw += 360.0;
            }
            actor.turn(yaw);
            let facing = actor.facing();
            let error = (yaw - facing).abs();
            let turn = error.min(360.0 - error);
            if turn >= 90.0 {
                return Ok(true); // turn in place rather than running backwards
            }
            let stride = (dist * (1.0 - turn / 120.0)).min(distance);
            // At a planned bend the clearance guarantee only covers the
            // segment we actually probed. Curve only on open ground.
            let step = if route.count == 0 && turn > 0.01 {
                let (cos, sin) = trig((facing as f64).to_radians());
                [stride * cos as f32, stride * sin as f32, 0.0]
            } else {
                [x * (stride / distance), y * (stride / distance), 0.0]
            };
            if walk(actor, step, publish)? {
                if route.count > 0 && distance - stride < 0.01 {
                    route.count -= 1;
                }
                return Ok(true);
            }
        }
        // A closed door or moving platform may have invalidated a waypoint.
        route.count = 0;
        if route.time >= route.retry {
            detour(actor, route, pos)?;
            if route.count == 0 {
                route.retry = route.time + 0.5;
            }
        }
        Ok(route.count != 0)
    }

    // Test vertical and lateral escapes against the full flying hull.
    // Prefer the shortest offset which opens a forward lane.
    fn flight_bend(actor: Actor, pos: Point, dir: Point, ahead: f32) -> Option<Point> {
        let flat = length_f32([dir[0], dir[1], 0.0]);
        let side = if flat > 0.001 { [-dir[1] / flat, dir[0] / flat, 0.0] } else { [1.0, 0.0, 0.0] };
        let up = [-dir[2] * side[1], dir[2] * side[0], flat];
        for reach in [24.0, 48.0, 80.0, 128.0] {
            for axis in [up, side] {
                for sign in [1.0, -1.0] {
                    let bend = along(pos, axis, reach * sign);
                    if clear(&actor.sweep(pos, bend)) && clear(&actor.sweep(bend, along(bend, dir, ahead))) {
                        return Some(bend);
                    }
                }
            }
        }
        None
    }

    fn fly(actor: Actor, route: &mut Route, dist: f32) -> bool {
        let slot = actor.slot();
        let pos = slot.origin();
        let d = delta(route.goal, pos);
        let remaining = length_f32(d);
        if remaining < 0.01 {
            route.count = 0;
            return true;
        }
        let dir = d.map(|x| x / remaining);
        let ahead = remaining.min(dist.max(64.0));
        let direct = actor.sweep(pos, along(pos, dir, ahead));
        if !clear(&direct) && route.count == 0 {
            let Some(bend) = flight_bend(actor, pos, dir, ahead) else {
                if slot.flags() & actor.layout().fl_set_trace != 0 {
                    actor.publish(&direct);
                }
                return false;
            };
            route.points[0] = bend;
            route.count = 1;
        }
        let target = if route.count == 0 { route.goal } else { route.points[0] };
        let d = delta(target, pos);
        let len = length_f32(d);
        let end = if len <= dist { target } else { along(pos, d, dist / len) };
        let t = actor.sweep(pos, end);
        if slot.flags() & actor.layout().fl_set_trace != 0 {
            actor.publish(&t);
        }
        if !clear(&t) {
            route.count = 0;
            return false;
        }
        slot.set_origin(t.endpos);
        if len <= dist {
            route.count = 0;
        }
        true
    }

    pub(super) fn advance(
        r: &mut Route, actor: Actor, enemy: Actor, ids: (c_int, c_int),
        dist: f32, visible: bool, destination: Option<Point>, now: f64,
    ) -> VmResult<bool> {
        let flight = destination.is_some();
        if (r.actor, r.enemy) != ids || r.flight != flight || now < r.time || now - r.time > 1.5 {
            if !visible {
                return Ok(false);
            }
            *r = Route { actor: ids.0, enemy: ids.1, flight, ..EMPTY };
        }
        r.time = now;
        if let Some(point) = destination {
            r.goal = point;
            return Ok(fly(actor, r, dist));
        }
        if visible {
            if steps::close_enough(actor, enemy, dist) {
                r.count = 0;
                return Ok(false);
            }
            let mut goal = enemy.slot().origin();
            // Compare feet, not two different monsters' origin conventions.
            goal[2] += enemy.foot_offset() - actor.foot_offset();
            if length_f32(delta(goal, r.goal)) > 96.0 {
                r.count = 0;
            }
            r.goal = goal;
        }
        pursue(actor, r, dist)
    }
}

/// Called on edict release and on map load (NULL). Like the rest of
/// sv_move this runs on the server thread only.
///
/// # Safety
/// Run outside any active non-linking search. `ent` must be null or a
/// slot in the installed arena. A touch may clear routes during relink.
#[no_mangle]
pub unsafe extern "C" fn SV_ClearPursuit(ent: *mut u8) {
    if ent.is_null() {
        // SAFETY: On map load no search owns any route.
        unsafe { ROUTES = [EMPTY; SLOTS] };
    } else {
        // SAFETY: The slot remains installed through the release hook.
        let actor = unsafe { edict_to_prog(ent) };
        // SAFETY: Only the server thread owns the cache; no search is live.
        let r = unsafe { &mut ROUTES[search::slot(actor)] };
        if r.actor == actor {
            r.actor = 0;
        }
    }
}

crate::vm_export!(SV_PursueGoal, Move_TryPursueGoal, pursue_goal(ent: *mut u8, enemy: *mut u8, dist: f32, visible: c_int, destination: *const f32) -> c_int);

/// The extended builtin's two forms. A null destination is a ground chase;
/// a hidden enemy supplies no new position.
///
/// # Safety
/// The server thread must supply installed actor and opponent slots, a
/// loaded world and VM, and either null or a readable destination vec3.
/// Ground chases require a fully supported walker. Propagate link failure.
unsafe fn pursue_goal(ent: *mut u8, enemy: *mut u8, dist: f32, visible: c_int, destination: *const f32) -> VmResult<c_int> {
    // SAFETY: Both addresses identify slots in the active edict arena.
    let (actor, opponent) = unsafe { (Actor::new(ent), Actor::new(enemy)) };
    actor.reset_plane();
    // SAFETY: The arena and server time are installed for this builtin.
    let ids = unsafe { (edict_to_prog(ent), edict_to_prog(enemy)) };
    let now = unsafe { World_SvTime() };
    // SAFETY: The optional destination names three readable floats.
    let goal = (!destination.is_null()).then(|| unsafe { *destination.cast::<Point>() });
    let slot = actor.slot();
    let before = slot.origin();
    let ok = {
        // SAFETY: The server thread owns this cache slot. Search uses
        // non-linking probes only; no borrow survives the reentrant link.
        let route = unsafe { &mut ROUTES[search::slot(ids.0)] };
        search::advance(route, actor, opponent, ids, dist, visible != 0, goal, now)?
    };
    if ok && slot.origin() != before {
        actor.link()?;
    }
    Ok(ok as c_int)
}
