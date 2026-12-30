// SPDX-License-Identifier: GPL-2.0-or-later
//
// Rust replacement for the rest of engine/hexen2/world.c and
// engine/hexenworld/server/world.c: SV_Move and what serves it
// (SV_ClipMoveToEntity, SV_ClipToLinks, SV_MoveBounds, world.c's move_type),
// SV_PointContents and SV_TestEntityPosition.  The fourth and last world.c
// slice of #455 (#294); after it world.c holds only sv_areanodes' storage.
//
// Copyright (C) 1996-1997  Id Software, Inc.
// Copyright (C) 1997-1998  Raven Software Corp.
// Copyright (C) 2026 Hexenwail contributors.
//
// SV_Move is the engine's one swept-box query: clip the move against the
// world, then against every entity linked in the area nodes the move's box
// crosses, and return the nearest impact. The C references in
// engine/rust/world_move/tests/ include the overlap fix (#1323).
//
// THE TWO C ORIGINALS
//
// Both originals abort on a stale trigger link. Skip it and notify developers.
// The remaining difference is selected by world_trace_hw:
//   * Hexen II's SOLID_GHOST, clipped only by a MOVE_MISSILE whose mover has
//     a nonzero `ghost_damage` field -- HexenWorld has no SOLID_GHOST.
//
// Two functions are compiled out of every build, so they are in the
// fixtures as text and not ported: SV_TruePointContents, under
// `#ifdef QUAKE2`, which nothing defines; and HexenWorld's
// SV_TestPlayerPosition, under `#if 0 /* no callers */`.
//
// LAYOUTS AND C STATE
//
// As for the earlier slices, edict_t, entvars_t, qmodel_t and server_t come
// through engine/rust/world_target.c.  trace_t is returned by value across
// the C ABI, as the C functions return it.
//
// FLOAT TO INT
//
// `(int)touch->v.flags` goes through c_cast.rs's cvt_c.

#![deny(unsafe_op_in_unsafe_fn)]

use core::ffi::{c_char, c_int, c_void};

use crate::mathlib::Vec3;
use crate::movement::{local_segment, trace_angles};
use crate::world_area::{abs_bounds, areanodes, edict_from_area, split, tree, AreaNode};
use crate::world_area::tree::Bounds;
use crate::world_hull::{facts, flags, prog_to_edict, v, World_SvEdicts, WorldTargetFacts, SV_HullForEntity};
use crate::world_trace::{Hull, Trace, CONTENTS_WATER, SV_HullPointContents, SV_RecursiveHullCheck};

/// common/bspfile.h.
const CONTENTS_CURRENT_0: c_int = -9;
const CONTENTS_CURRENT_DOWN: c_int = -14;
const PRINT_DEVEL: core::ffi::c_uint = 2; // printsys.h

extern "C" {
    static pr_edict_size: c_int;
    fn CON_Printf(flags: core::ffi::c_uint, fmt: *const c_char, ...);
    fn PR_GetString(num: c_int) -> *const c_char;
    fn World_SvTime() -> f64;
    fn World_SvWorldModel() -> *mut u8;
}

#[cfg(not(feature = "world_trace_hw"))]
extern "C" {
    /// progs.h: `eval_t *GetEdictFieldValue (edict_t *ed, const char *field)`.
    /// eval_t is a union whose `_float` is at offset 0.
    fn GetEdictFieldValue(ed: *mut u8, field: *const c_char) -> *mut f32;
}

/// world.c's `moveclip_t`, private to these functions.
#[repr(C)]
struct MoveClip {
    bounds: Bounds,
    mins: *mut f32,
    maxs: *mut f32,
    monster: Bounds,
    start: *mut f32,
    end: *mut f32,
    trace: Trace,
    type_: c_int,
    passedict: *mut u8,
}

#[forbid(unsafe_code)]
mod collision {
    use super::{
        c_int, c_void, Bounds, Trace, Vec3, WorldTargetFacts, CONTENTS_CURRENT_0,
        CONTENTS_CURRENT_DOWN, CONTENTS_WATER,
    };
    use super::edicts::Edict;

    #[inline]
    pub(super) fn contents(cont: c_int) -> c_int {
        if cont <= CONTENTS_CURRENT_0 && cont >= CONTENTS_CURRENT_DOWN {
            CONTENTS_WATER
        } else {
            cont
        }
    }

    pub(super) fn blocker(trace: &Trace, world: impl FnOnce() -> *mut u8) -> *mut u8 {
        if trace.startsolid != 0 {
            // H2's elevator nudge needs the actual blocker. HW callers only
            // test for null, and retain the original world sentinel.
            #[cfg(not(feature = "world_trace_hw"))]
            if !trace.ent.is_null() {
                return trace.ent.cast();
            }
            return world();
        }
        core::ptr::null_mut()
    }

    #[inline]
    pub(super) fn finish(
        trace: &mut Trace, ent: *mut u8, offset: Vec3, angles: Option<Vec3>,
        start_local: Vec3, left_water: bool,
    ) {
        if left_water {
            trace.endpos = start_local;
            trace.fraction = 0.0;
        }
        trace.rotate_impact(angles);
        if trace.fraction != 1.0 {
            for i in 0..3 {
                trace.endpos[i] += offset[i];
            }
        }
        if trace.fraction < 1.0 || trace.startsolid != 0 {
            trace.ent = ent.cast::<c_void>();
        }
    }

    pub(super) fn warning_due(now: f64, last: f64) -> bool {
        // One budget for all traces. A map load can rewind server time.
        !(now >= last && now - last < 5.0)
    }

    pub(super) fn monster_box(
        f: &WorldTargetFacts, type_: c_int, normal: impl FnOnce() -> Bounds,
    ) -> Bounds {
        if type_ == f.move_missile || type_ == f.move_phase {
            Bounds { min: [-15.0; 3], max: [15.0; 3] }
        } else {
            normal()
        }
    }

    /// SV_MoveBounds: one unit of padding around the entire sweep. Keep
    /// the original comparison order even for equal or unordered endpoints.
    pub(super) fn swept(start: Vec3, end: Vec3, size: &Bounds) -> Bounds {
        let mut bounds = Bounds { min: [0.0; 3], max: [0.0; 3] };
        for i in 0..3 {
            let (lo, hi) = if end[i] > start[i] {
                (start[i], end[i])
            } else {
                (end[i], start[i])
            };
            bounds.min[i] = lo + size.min[i] - 1.0;
            bounds.max[i] = hi + size.max[i] + 1.0;
        }
        bounds
    }

    fn merge(best: &mut Trace, mut trace: Trace, touch: Edict) {
        // An exit from an overlap must preserve startsolid without erasing
        // a nearer impact (e.g. peeling away from an actor into a wall).
        if trace.allsolid != 0
            || trace.fraction < best.fraction
            || (trace.startsolid != 0 && best.fraction == 1.0)
        {
            trace.ent = touch.pointer().cast();
            if best.startsolid != 0 {
                trace.startsolid = 1;
            }
            *best = trace;
        } else if trace.startsolid != 0 {
            best.startsolid = 1;
        }
    }

    /// False prunes just this subtree. Check allsolid at the C walk's
    /// original point, after broad phase but before owner and ghost tests.
    pub(super) fn clip_list(
        f: &WorldTargetFacts, type_: c_int, pass: Option<Edict>, bounds: &Bounds,
        best: &mut Trace, contacts: impl Iterator<Item = Edict>,
        mut sweep: impl FnMut(Edict, bool) -> Trace,
    ) -> bool {
        let bsp_only = type_ == f.move_nomonsters || type_ == f.move_phase;
        for touch in contacts {
            let solid = touch.solid();
            if solid == f.solid_not as f32 || Some(touch) == pass {
                continue;
            }
            if solid == f.solid_trigger as f32 {
                // Gamecode changed solid without relinking. Don't mutate the list.
                touch.warn(pass);
                continue;
            }
            if bsp_only && solid != f.solid_bsp as f32 {
                continue;
            }
            if !bounds.overlaps(&touch.bounds()) {
                continue;
            }
            if pass.is_some_and(|p| p.width() != 0.0 && touch.width() == 0.0) {
                continue;
            }
            if best.allsolid != 0 {
                return false;
            }
            if let Some(p) = pass {
                if touch.owner() == p.pointer() || p.owner() == touch.pointer() {
                    continue;
                }
            }
            #[cfg(not(feature = "world_trace_hw"))]
            if solid == f.solid_ghost as f32
                && (type_ != f.move_missile || !pass.is_some_and(Edict::ghost_damage))
            {
                continue;
            }
            merge(best, sweep(touch, touch.flags() & f.fl_monster != 0), touch);
        }
        true
    }
}

// The only constructors take the caller's pass slot or follow the server's
// solid list. Keep these handles private to a synchronous, non-VM query.
mod edicts {
    use super::*;

    #[derive(Clone, Copy, Eq, PartialEq)]
    pub(super) struct Edict(*mut u8);

    /// # Safety
    /// `pass` is null or a live edict in the active query's server arena.
    pub(super) unsafe fn passedict(pass: *mut u8) -> Option<Edict> {
        (!pass.is_null()).then_some(Edict(pass))
    }

    /// # Safety
    /// `node` must be in the current area tree and the solid list must
    /// remain intact with all edict slots readable until the query returns.
    pub(super) unsafe fn solids(node: *mut AreaNode) -> impl Iterator<Item = Edict> {
        // SAFETY: take a raw pointer to the initialized sentinel, not a
        // borrow of the node or of any of its links.
        let head = unsafe { &raw mut (*node).solid_edicts };
        // SAFETY: the sentinel is live even for an empty list.
        let mut link = unsafe { (*head).next };
        core::iter::from_fn(move || {
            if link == head {
                return None;
            }
            // SAFETY: every non-sentinel link is embedded in a live edict.
            let (touch, next) = unsafe { (edict_from_area(link), (*link).next) };
            link = next;
            Some(Edict(touch))
        })
    }

    impl Edict {
        pub(super) fn pointer(self) -> *mut u8 {
            self.0
        }

        pub(super) fn solid(self) -> f32 {
            // SAFETY: the query's linked table identifies the solid field.
            let member = unsafe { facts() }.v_solid;
            // SAFETY: this slot is readable throughout the query.
            unsafe { *v(self.0, member) }
        }

        pub(super) fn bounds(self) -> Bounds {
            // SAFETY: the linked slot's absolute box is initialized.
            unsafe { abs_bounds(self.0) }
        }

        pub(super) fn width(self) -> f32 {
            // SAFETY: the query's linked table identifies the size field.
            let member = unsafe { facts() }.v_size;
            // SAFETY: size[0] is the first float in the target size vector.
            unsafe { *v(self.0, member) }
        }

        pub(super) fn owner(self) -> *mut u8 {
            // SAFETY: read an entity offset; only compare the resulting address.
            let owner = unsafe { *v(self.0, facts().v_owner).cast::<c_int>() };
            // SAFETY: the query keeps the active edict arena installed.
            unsafe { prog_to_edict(owner) }
        }

        pub(super) fn flags(self) -> c_int {
            // SAFETY: read from the live slot in this query's target layout.
            unsafe { flags(self.0) }
        }

        #[cfg(not(feature = "world_trace_hw"))]
        pub(super) fn ghost_damage(self) -> bool {
            // SAFETY: query the current mover and a static field name.
            let value = unsafe { GetEdictFieldValue(self.0, c"ghost_damage".as_ptr()) };
            // SAFETY: a found eval_t starts with the field's float value.
            !value.is_null() && unsafe { *value } != 0.0
        }

        pub(super) fn warn(self, pass: Option<Self>) {
            let pass = pass.map_or(core::ptr::null_mut(), Self::pointer);
            // SAFETY: both handles belong to the same live query and arena.
            unsafe { warn_stale_trigger(self.0, pass) };
        }
    }
}

/// # Safety
/// On the simulation thread, the current world model must have a live
/// hull at `i` in the linked target layout.
#[inline(always)]
pub(crate) unsafe fn world_hull(i: usize) -> *mut Hull {
    // SAFETY: current model and immutable target facts are installed.
    let (model, f) = unsafe { (World_SvWorldModel(), facts()) };
    let offset = f.model_hulls + i * f.hull_size;
    // SAFETY: i is in the model's inline hull array.
    unsafe { model.add(offset).cast() }
}

/// `int SV_PointContents (vec3_t p)`.
///
/// # Safety
/// `p` points to three readable floats. The simulation thread must have
/// installed a valid world point hull, including its planes and clipnodes.
#[no_mangle]
pub unsafe extern "C" fn SV_PointContents(p: *mut f32) -> c_int {
    // SAFETY: hull zero is the current world's point hull; p is a vec3.
    let cont = unsafe { SV_HullPointContents(world_hull(0), 0, p) };
    collision::contents(cont)
}

/// `edict_t *SV_TestEntityPosition (edict_t *ent)`.
///
/// # Safety
/// `ent` must be a live edict with readable origin and bounds in a server
/// satisfying `SV_Move`'s requirements.
#[no_mangle]
pub unsafe extern "C" fn SV_TestEntityPosition(ent: *mut u8) -> *mut u8 {
    // SAFETY: read the addresses of this edict's target vec3 fields.
    let (origin, mins, maxs) = unsafe {
        let f = facts();
        (v(ent, f.v_origin), v(ent, f.v_mins), v(ent, f.v_maxs))
    };
    // SAFETY: a zero-length move may use the same input vector twice.
    let trace = unsafe { SV_Move(origin, mins, maxs, origin, 0, ent) };
    collision::blocker(&trace, || {
        // SAFETY: the active arena's first slot is worldspawn.
        unsafe { World_SvEdicts() }
    })
}

/// `static trace_t SV_ClipMoveToEntity (edict_t *ent, vec3_t start,
/// vec3_t mins, vec3_t maxs, vec3_t end, edict_t *move_ent)`.
///
/// # Safety
/// `ent` must be a live collision target in the current world. All four
/// input vectors are readable and the mover, models and scratch hull must
/// satisfy `SV_HullForEntity` for this target. No simultaneous hull queries.
unsafe fn sv_clip_move_to_entity(
    ent: *mut u8,
    start: *mut f32,
    mins: *mut f32,
    maxs: *mut f32,
    end: *mut f32,
    move_ent: *mut u8,
    type_: c_int,
) -> Trace {
    // SAFETY: inputs are readable vec3s and target facts are immutable.
    let (f, start, end) = unsafe { (facts(), *start.cast::<Vec3>(), *end.cast::<Vec3>()) };
    let mut trace = Trace::sweep(end, core::ptr::null_mut());
    let mut offset = [0.0; 3];
    // SAFETY: the local offset cannot alias the caller's input bounds.
    let hull = unsafe { SV_HullForEntity(ent, mins, maxs, offset.as_mut_ptr(), move_ent) };
    let model_angles = || {
        // SAFETY: read current model fields without borrowing the edict.
        if unsafe { *v(ent, f.v_solid) } == f.solid_bsp as f32 {
            // SAFETY: brush angles are an initialized target vec3.
            trace_angles(unsafe { *v(ent, f.v_angles).cast::<Vec3>() })
        } else {
            None
        }
    };
    let (mut start_l, mut end_l) = local_segment(start, end, offset, model_angles());
    // SAFETY: the selected hull is still current. Both endpoints and the
    // trace output are distinct locals valid for the synchronous walk.
    unsafe {
        SV_RecursiveHullCheck(
            hull, (*hull).firstclipnode, 0.0, 1.0,
            start_l.as_mut_ptr(), end_l.as_mut_ptr(), &mut trace,
        );
    }
    // SAFETY: the trace owns its endpoint; the world point hull is live.
    let left_water = type_ == f.move_water
        && unsafe { SV_PointContents(trace.endpos.as_mut_ptr()) } != CONTENTS_WATER;
    collision::finish(&mut trace, ent, offset, model_angles(), start_l, left_water);
    trace
}

/// # Safety
/// `ent` and non-null `pass` must belong to the same live server arena.
/// The simulation thread owns warning state and the matching string table.
#[cold]
unsafe fn warn_stale_trigger(ent: *mut u8, pass: *mut u8) {
    static mut LAST_WARNING: f64 = f64::NEG_INFINITY;
    // SAFETY: only the simulation thread reads or updates this budget.
    let (now, last) = unsafe { (World_SvTime(), LAST_WARNING) };
    if !collision::warning_due(now, last) {
        return;
    }
    // SAFETY: the active server supplies one nonzero stride for the arena.
    let (f, base, stride) = unsafe {
        LAST_WARNING = now;
        (facts(), World_SvEdicts(), pr_edict_size)
    };
    let number = |e: *mut u8| {
        // SAFETY: both non-null edicts are slots in the same allocation.
        let offset = unsafe { e.offset_from(base) };
        (offset / stride as isize) as c_int
    };
    let classname = |e| {
        // SAFETY: classname is a string index in the active VM.
        unsafe { PR_GetString(*v(e, f.v_classname).cast::<c_int>()) }
    };
    // SAFETY: the linked edict's target fields are readable.
    let (origin, owner, movetype) = unsafe {
        (*v(ent, f.v_origin).cast::<Vec3>(), *v(ent, f.v_owner).cast::<c_int>(), *v(ent, f.v_movetype))
    };
    let name = classname(ent);
    let (pass_num, pass_name) = if pass.is_null() {
        (-1, c"none".as_ptr())
    } else {
        (number(pass), classname(pass))
    };
    // SAFETY: the format matches the promoted arguments; both strings
    // remain live for the diagnostic.
    unsafe {
        CON_Printf(
            PRINT_DEVEL,
            c"SV_ClipToLinks: skipping trigger #%d (%s) origin=(%.1f %.1f %.1f) owner=#%d movetype=%g passedict=#%d (%s)\n".as_ptr(),
            number(ent), name, origin[0] as f64, origin[1] as f64, origin[2] as f64,
            owner / stride, movetype as f64, pass_num, pass_name,
        );
    }
}

/// `static void SV_ClipToLinks (areanode_t *node, moveclip_t *clip)`.
///
/// # Safety
/// `root` and its solid lists must be initialized and stable for this
/// synchronous query. `clip` contains the caller's live `SV_Move` inputs.
unsafe fn sv_clip_to_links(root: *mut AreaNode, clip: &mut MoveClip) {
    // SAFETY: pass is null or an edict in this active server arena.
    let (f, pass) = unsafe { (facts(), edicts::passedict(clip.passedict)) };
    let result: Result<(), core::convert::Infallible> = tree::walk(root, &mut |node| {
        // SAFETY: traversal only visits the root and its initialized children.
        let contacts = unsafe { edicts::solids(node) };
        let descend = collision::clip_list(
            f, clip.type_, pass, &clip.bounds, &mut clip.trace, contacts,
            |touch, monster| {
                let (mins, maxs) = if monster {
                    (clip.monster.min.as_mut_ptr(), clip.monster.max.as_mut_ptr())
                } else {
                    (clip.mins, clip.maxs)
                };
                let ent = touch.pointer();
                // SAFETY: the iterator yielded a live target. For linked
                // contacts C selects the hull using that target as mover.
                unsafe {
                    sv_clip_move_to_entity(ent, clip.start, mins, maxs, clip.end, ent, clip.type_)
                }
            },
        );
        if !descend {
            return Ok([None; 2]);
        }
        // SAFETY: clipping does not change the area tree's topology.
        let Some(s) = (unsafe { split(node) }) else { return Ok([None; 2]) };
        Ok(s.sides(clip.bounds.min[s.axis], clip.bounds.max[s.axis]))
    });
    let Ok(()) = result;
}

/// `trace_t SV_Move (vec3_t start, vec3_t mins, vec3_t maxs, vec3_t end,
/// int type, edict_t *passedict)`.
///
/// # Safety
/// Call on the simulation thread with four readable vec3s (which may
/// alias), a live world, initialized area lists and exclusive scratch hull.
/// Non-null `passedict` must be a live edict; world brush selection requires
/// a readable mover. All model and hull indices used by the query must be
/// valid. The edict arena, links and vectors must stay live until return.
#[no_mangle]
pub unsafe extern "C" fn SV_Move(
    start: *mut f32,
    mins: *mut f32,
    maxs: *mut f32,
    end: *mut f32,
    type_: c_int,
    passedict: *mut u8,
) -> Trace {
    // SAFETY: the server's first edict is the world. The query owns the
    // scratch hull for this trace and all subsequent linked contacts.
    let (f, world) = unsafe { (facts(), World_SvEdicts()) };
    // SAFETY: the caller supplies all inputs for world hull selection.
    let trace = unsafe { sv_clip_move_to_entity(world, start, mins, maxs, end, passedict, type_) };
    let monster = collision::monster_box(f, type_, || {
        // SAFETY: both caller corners contain three readable floats.
        unsafe { Bounds { min: *mins.cast::<Vec3>(), max: *maxs.cast::<Vec3>() } }
    });
    // SAFETY: snapshot the readable endpoints, permitting aliases.
    let (from, to) = unsafe { (*start.cast::<Vec3>(), *end.cast::<Vec3>()) };
    let mut clip = MoveClip {
        bounds: collision::swept(from, to, &monster),
        mins, maxs, monster, start, end, trace, type_, passedict,
    };
    // SAFETY: the active area tree and query inputs remain live. The
    // private move type travels with this clip rather than a global.
    unsafe { sv_clip_to_links(areanodes(), &mut clip) };
    clip.trace
}
