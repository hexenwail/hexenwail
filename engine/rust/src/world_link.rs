// SPDX-License-Identifier: GPL-2.0-or-later
//
// Rust replacement for the area linking of engine/hexen2/world.c and
// engine/hexenworld/server/world.c: SV_CreateAreaNode, SV_ClearWorld,
// SV_UnlinkEdict, SV_TouchLinks, SV_FindTouchedLeafs and SV_LinkEdict.
// Phase 7 step 4, the third world.c slice (#455, #294), after world_trace.rs
// and world_hull.rs.
//
// Copyright (C) 1996-1997  Id Software, Inc.
// Copyright (C) 1997-1998  Raven Software Corp.
// Copyright (C) 2026 Hexenwail contributors.
//
// An entity is linked into the area-node tree whenever it moves: its absolute
// box is recomputed, the BSP leaves it touches are recorded for PVS culling,
// it is hung on the first area node its box crosses, and, when the caller
// asks, every trigger it now overlaps has its QuakeC touch function run.  The
// two C copies are textually identical, so one module serves both protocols;
// what differs between them is layout -- edict_t's progs fields, sv_globals_t,
// server_t, and the renderer's mnode_t/mleaf_t/qmodel_t -- which comes from
// engine/rust/world_target.c, as for world_hull.rs.  The C originals moved
// verbatim into engine/rust/world_link/tests/, the reference half of the
// differential harness.
//
// SHARED STORAGE
//
// world_area.rs supplies the shared tree storage. Only the forward cursor
// is ever published; the C backward cursor stays null for the whole game.
//
// RE-ENTRANCY
//
// SV_TouchLinks runs QuakeC, and QuakeC can unlink, relink or remove any
// entity -- including the next one in the list being walked.  The C guards
// that by publishing the loop's `lnext` through sv_link_next, which
// SV_UnlinkEdict advances past an entity it removes.  The port keeps that
// exactly: `lnext` is a local whose address is published the same way and
// read back after every call into QuakeC, so the walk resumes where the C's
// would.
//
// FLOAT TO INT
//
// `(int)ent->v.flags` goes through c_cast.rs's cvt_c, the conversion the
// target's C performs (see world_hull.rs).

#![deny(unsafe_op_in_unsafe_fn)]

use core::ffi::{c_char, c_int, c_uint};

use crate::link_ops::{ClearLink, InsertLinkBefore, LinkC, RemoveLink};
use crate::mathlib::{BoxOnPlaneSide, MPlane, Vec3};
use crate::world_area::{abs_bounds, areanodes, edict_from_area, split, tree, AreaNode, AREA_NODES};
use crate::world_area::tree::Bounds;
use crate::world_hull::{edict_to_prog, facts, flags, v, World_SvEdicts, SV_InitBoxHull};
use crate::world_trace::CONTENTS_SOLID;

/// `_PRINT_NORMAL`, engine/h2shared/printsys.h.
use crate::print_flags::PRINT_NORMAL;

extern "C" {
    fn World_SvWorldModel() -> *mut u8;
    fn World_SvTime() -> f64;
    fn World_GlobalSelf() -> *mut c_int;
    fn World_GlobalOther() -> *mut c_int;
    fn World_GlobalTime() -> *mut f32;

    fn CON_Printf(flags: c_uint, fmt: *const c_char, ...);
}

pub(crate) use crate::vm_callback::{execute, VmResult};

static mut SV_LINK_NEXT: *mut *mut LinkC = core::ptr::null_mut();

#[forbid(unsafe_code)]
mod linking {
    use super::{c_int, Bounds, Vec3, VmResult};
    use core::mem::MaybeUninit;

    /// Preorder in the fixed, complete area tree. With d splits left, the
    /// first child's subtree occupies 2^d - 1 slots.
    pub(super) fn build(
        slot: usize, depth: usize, bounds: Bounds,
        init: &mut impl FnMut(usize, c_int, f32, Option<[usize; 2]>),
    ) {
        if depth == 0 {
            init(slot, -1, 0.0, None);
            return;
        }
        let Bounds { min, max } = bounds;
        let size = [max[0] - min[0], max[1] - min[1]];
        let axis = if size[0] > size[1] { 0 } else { 1 };
        // The sum is float, then C's double literal promotes the product.
        let dist = (0.5f64 * (max[axis] + min[axis]) as f64) as f32;
        let children = [slot + 1, slot + (1 << depth)];
        init(slot, axis as c_int, dist, Some(children));
        let mut front = bounds;
        front.min[axis] = dist;
        build(children[0], depth - 1, front, init);
        let mut back = bounds;
        back.max[axis] = dist;
        build(children[1], depth - 1, back, init);
    }

    pub(super) fn absolute(
        origin: Vec3, local: Bounds, angles: Option<Vec3>, item: bool,
    ) -> Bounds {
        let mut bounds = local;
        if angles.is_some_and(|a| a != [0.0; 3]) {
            // Expand a rotating brush to the largest absolute component.
            let mut radius = 0.0;
            for i in 0..3 {
                for v in [local.min[i], local.max[i]] {
                    let magnitude = (v as f64).abs() as f32;
                    if magnitude > radius {
                        radius = magnitude;
                    }
                }
            }
            for i in 0..3 {
                bounds.min[i] = origin[i] - radius;
                bounds.max[i] = origin[i] + radius;
            }
        } else {
            for i in 0..3 {
                bounds.min[i] = origin[i] + local.min[i];
                bounds.max[i] = origin[i] + local.max[i];
            }
        }
        if item {
            // Items can be picked up from shelves; don't expand vertically.
            bounds.min[0] -= 15.0;
            bounds.min[1] -= 15.0;
            bounds.max[0] += 15.0;
            bounds.max[1] += 15.0;
        } else {
            for i in 0..3 {
                bounds.min[i] -= 1.0;
                bounds.max[i] += 1.0;
            }
        }
        bounds
    }

    /// The links and edicts are opaque identities. Only a successful touch
    /// can replace the saved successor, and either box may change each time.
    pub(super) fn triggers<L: Eq, E: Copy + Eq>(
        head: L, mut link: L, ent: E,
        next: impl Fn(L) -> Option<(L, E)>,
        function: impl Fn(E) -> Option<c_int>,
        bounds: impl Fn(E) -> Bounds,
        invoke: impl Fn(L, E, c_int) -> VmResult<L>,
    ) -> VmResult<()> {
        while link != head {
            let Some((successor, touch)) = next(link) else { break };
            link = successor;
            if touch == ent {
                continue;
            }
            let Some(callback) = function(touch) else { continue };
            if bounds(ent).overlaps(&bounds(touch)) {
                link = invoke(link, touch, callback)?;
            }
        }
        Ok(())
    }

    #[inline]
    pub(super) fn axial(bounds: &Bounds, axis: usize, dist: f32) -> Option<c_int> {
        if axis >= 3 {
            None
        } else if dist <= bounds.min[axis] {
            Some(1)
        } else if dist >= bounds.max[axis] {
            Some(2)
        } else {
            Some(3)
        }
    }

    pub(super) enum Bsp<N> {
        Solid,
        Leaf(isize),
        Split(c_int, [N; 2]),
    }

    /// Visit the front subtree first, stopping as soon as the edict's PVS
    /// array fills. Never inspect the (possibly uninitialized) unused tail.
    pub(super) fn leaves<N: Copy>(
        mut node: N, out: &mut [MaybeUninit<c_int>], leaf_size: usize,
        read: &impl Fn(N) -> Bsp<N>,
    ) -> usize {
        let mut count = 0;
        while count < out.len() {
            match read(node) {
                Bsp::Solid => break,
                Bsp::Leaf(offset) => {
                    out[count].write((offset / leaf_size as isize - 1) as c_int);
                    count += 1;
                    break;
                }
                Bsp::Split(1, children) => node = children[0],
                Bsp::Split(2, children) => node = children[1],
                Bsp::Split(_, children) => {
                    count += leaves(children[0], &mut out[count..], leaf_size, read);
                    node = children[1];
                }
            }
        }
        count
    }
}

/// `void SV_ClearWorld (void)`.
///
/// # Safety
/// The server thread must exclusively own the area tree and box hull. The
/// current world model and target facts must be valid, with a complete tree
/// of `area_depth` splits fitting in `AREA_NODES`.
#[no_mangle]
pub unsafe extern "C" fn SV_ClearWorld() {
    // SAFETY: exclusive map initialization, before any links are inserted.
    let (nodes, world, f) = unsafe {
        SV_InitBoxHull();
        let nodes = areanodes();
        core::ptr::write_bytes(nodes, 0, AREA_NODES);
        (nodes, World_SvWorldModel(), facts())
    };
    // SAFETY: both model corners are initialized target vec3 fields.
    let bounds = unsafe {
        Bounds {
            min: *world.add(f.model_mins).cast::<Vec3>(),
            max: *world.add(f.model_maxs).cast::<Vec3>(),
        }
    };
    linking::build(0, f.area_depth as usize, bounds, &mut |slot, axis, dist, children| {
        // SAFETY: preorder slots and children lie in the fixed tree above.
        // Build intrusive links in place, never moving a linked sentinel.
        unsafe {
            let node = nodes.add(slot);
            ClearLink(&raw mut (*node).trigger_edicts);
            ClearLink(&raw mut (*node).solid_edicts);
            (*node).axis = axis;
            (*node).dist = dist;
            if let Some(indices) = children {
                (*node).children = [nodes.add(indices[0]), nodes.add(indices[1])];
            }
        }
    });
}

/// `void SV_UnlinkEdict (edict_t *ent)`.
///
/// # Safety
/// `ent` is a writable server edict, either unlinked or in a valid intrusive
/// list. Only the simulation thread may modify the lists or published cursor.
#[no_mangle]
pub unsafe extern "C" fn SV_UnlinkEdict(ent: *mut u8) {
    // SAFETY: the target offset addresses the edict's embedded link.
    let a = unsafe { ent.add(facts().edict_area).cast::<LinkC>() };
    // SAFETY: prev is initialized even when not linked.
    if unsafe { (*a).prev.is_null() } {
        return;
    }
    // SAFETY: RemoveLink updates the live neighbours but leaves a's links
    // intact. A published cursor points to the active walk's stack slot.
    unsafe {
        RemoveLink(a);
        if !SV_LINK_NEXT.is_null() && *SV_LINK_NEXT == a {
            *SV_LINK_NEXT = (*a).next;
        }
        (*a).next = core::ptr::null_mut();
        (*a).prev = core::ptr::null_mut();
    }
}

/// # Safety
/// Both edicts and the VM globals are live on the simulation thread.
/// `function` is the trigger's nonzero touch function. The VM must return
/// cancellation through the checked callback boundary where applicable.
unsafe fn touch_callback(ent: *mut u8, touch: *mut u8, function: c_int) -> VmResult<()> {
    // SAFETY: snapshot scalar values, not pointers into the VM's globals.
    let (old_self, old_other) = unsafe {
        let saved = (*World_GlobalSelf(), *World_GlobalOther());
        *World_GlobalSelf() = edict_to_prog(touch);
        *World_GlobalOther() = edict_to_prog(ent);
        *World_GlobalTime() = World_SvTime() as f32;
        saved
    };
    // SAFETY: no edict or VM references survive the reentrant call. Keep
    // failing self/other for the driver on cancellation, as on a C abort.
    unsafe { execute(function, c"touch".as_ptr()) }?;
    // SAFETY: reacquire the live globals after successful execution.
    unsafe {
        *World_GlobalSelf() = old_self;
        *World_GlobalOther() = old_other;
    }
    Ok(())
}

/// # Safety
/// `head` is a live trigger sentinel, `ent` a server edict and `lnext` the
/// walk's published stack slot. Callbacks may unlink or move edicts but
/// the arena and tree must remain live. Each resumed cursor must be null,
/// `head` or an edict link, never a different list's sentinel.
unsafe fn touch_list(ent: *mut u8, head: *mut LinkC, lnext: *mut *mut LinkC) -> VmResult<()> {
    // SAFETY: the sentinel is initialized and the target table immutable.
    let (f, first) = unsafe { (facts(), (*head).next) };
    linking::triggers(
        head, first, ent,
        |link| {
            if link.is_null() {
                // SAFETY: a nested walk removed the link; both strings are static.
                unsafe {
                    CON_Printf(PRINT_NORMAL, c"%s: encountered NULL link!\n".as_ptr(), c"SV_TouchLinks".as_ptr());
                }
                return None;
            }
            // SAFETY: a non-sentinel link belongs to a live edict slot.
            Some(unsafe { ((*link).next, edict_from_area(link)) })
        },
        |touch| {
            // SAFETY: reload the function and solid kind from this slot;
            // a previous touch may have changed either without relinking.
            let function = unsafe { *v(touch, f.v_touch).cast::<c_int>() };
            // SAFETY: solid is a scalar in the same target layout.
            (function != 0 && unsafe { *v(touch, f.v_solid) } == f.solid_trigger as f32)
                .then_some(function)
        },
        // SAFETY: the mover and each candidate have live absolute bounds.
        |e| unsafe { abs_bounds(e) },
        |next, touch, function| {
            // SAFETY: only this raw pointer accesses the published slot.
            // A nested walk takes over publication; don't republish on return.
            unsafe { *lnext = next };
            // SAFETY: both edicts and the function came from this walk.
            unsafe { touch_callback(ent, touch, function) }?;
            // SAFETY: the stack slot is still live and may have been updated.
            Ok(unsafe { core::ptr::read_volatile(lnext) })
        },
    )
}

/// # Safety
/// `root` heads the initialized area tree. `ent` and all linked edict
/// storage must remain live during synchronous, possibly nested VM calls.
unsafe fn sv_touch_links(ent: *mut u8, root: *mut AreaNode) -> VmResult<()> {
    // SAFETY: immutable layout facts survive all VM calls.
    let f = unsafe { facts() };
    tree::walk(root, &mut |node| {
        let mut slot = core::ptr::null_mut();
        let lnext = &raw mut slot;
        // SAFETY: walk only follows initialized children. Keep the slot
        // published exactly for this list, including during callbacks.
        let result = unsafe {
            SV_LINK_NEXT = lnext;
            touch_list(ent, &raw mut (*node).trigger_edicts, lnext)
        };
        // SAFETY: unpublish before propagating cancellation or descending.
        unsafe { SV_LINK_NEXT = core::ptr::null_mut(); }
        result?;
        // SAFETY: the tree topology is fixed, but the edict may have moved.
        let Some(s) = (unsafe { split(node) }) else { return Ok([None; 2]) };
        // SAFETY: internal area splits select x or y in the current vec3s.
        let (min, max) = unsafe {
            (*v(ent, f.v_absmin).add(s.axis), *v(ent, f.v_absmax).add(s.axis))
        };
        Ok(s.sides(min, max))
    })
}

/// # Safety
/// `ent` owns writable PVS storage of the target capacity. The world model
/// supplies a valid BSP, with initialized plane and child fields on internal
/// nodes and leaves in its leaf array, disjoint from the edict.
unsafe fn sv_find_touched_leafs(ent: *mut u8, bounds: &Bounds) -> c_int {
    use linking::Bsp;
    // SAFETY: current model and target facts are live for this non-VM walk.
    let (world, f) = unsafe { (World_SvWorldModel(), facts()) };
    // SAFETY: use the model's own root and leaf base, and borrow only the
    // edict's output array; bounds are local values, not an edict borrow.
    let (root, leafs, out) = unsafe {
        let root = *world.add(f.model_nodes).cast::<*mut u8>();
        let leafs = *world.add(f.model_leafs).cast::<*mut u8>();
        let out = core::slice::from_raw_parts_mut(
            ent.add(f.edict_leafnums).cast(), f.max_ent_leafs as usize,
        );
        (root, leafs, out)
    };
    linking::leaves(root, out, f.leaf_size, &|node| {
        // SAFETY: the root and its children share the node/leaf prefix.
        let contents = unsafe { *node.add(f.node_contents).cast::<c_int>() };
        if contents == CONTENTS_SOLID {
            return Bsp::Solid;
        }
        if contents < 0 {
            return Bsp::Leaf(node as isize - leafs as isize);
        }
        // SAFETY: only internal nodes have these fields and a live plane.
        let (plane, children) = unsafe {
            (*node.add(f.node_plane).cast::<*mut MPlane>(),
             *node.add(f.node_children).cast::<[*mut u8; 2]>())
        };
        // SAFETY: the model owns this plane throughout the walk.
        let (axis, dist) = unsafe { ((*plane).r#type as usize, (*plane).dist) };
        let sides = linking::axial(bounds, axis, dist).unwrap_or_else(|| {
            // SAFETY: both corners and the oblique plane are readable.
            unsafe { BoxOnPlaneSide(bounds.min.as_ptr(), bounds.max.as_ptr(), plane) }
        });
        Bsp::Split(sides, children)
    }) as c_int
}

crate::vm_export!(SV_LinkEdict, World_TryLinkEdict, link_edict(ent: *mut u8, touch_triggers: c_int));

/// # Safety
/// On the simulation thread, `ent` must be a writable slot in the current
/// server's edict array, with valid intrusive links or a null `prev`. The
/// world, BSP and target facts must match. For trigger touches the VM must
/// be ready and keep the tree and edict storage live across callbacks.
/// Nested relinks must not redirect a pending traversal into another
/// sentinel's circular list.
pub(crate) unsafe fn link_edict(ent: *mut u8, touch_triggers: c_int) -> VmResult<()> {
    // SAFETY: target layout and edict storage are live on the server thread.
    let (f, world) = unsafe { (facts(), World_SvEdicts()) };
    // SAFETY: also handles an edict whose link is already detached.
    unsafe { SV_UnlinkEdict(ent) };
    // SAFETY: free is initialized for every slot, including unused ones.
    if ent == world || unsafe { *ent.add(f.edict_free).cast::<c_int>() } != 0 {
        return Ok(());
    }

    // SAFETY: snapshot only the inputs of this occupied slot. Non-brush
    // entities do not need angles for the absolute box.
    let (origin, local, solid, item) = unsafe {
        let local = Bounds {
            min: *v(ent, f.v_mins).cast::<Vec3>(),
            max: *v(ent, f.v_maxs).cast::<Vec3>(),
        };
        (*v(ent, f.v_origin).cast::<Vec3>(), local, *v(ent, f.v_solid), flags(ent) & f.fl_item != 0)
    };
    let angles = (solid == f.solid_bsp as f32).then(|| {
        // SAFETY: a brush's angles are a readable target vec3.
        unsafe { *v(ent, f.v_angles).cast::<Vec3>() }
    });
    let bounds = linking::absolute(origin, local, angles, item);
    // SAFETY: publish both computed vec3s in the edict, then read its model.
    let model = unsafe {
        *v(ent, f.v_absmin).cast::<Vec3>() = bounds.min;
        *v(ent, f.v_absmax).cast::<Vec3>() = bounds.max;
        *v(ent, f.v_modelindex)
    };
    let count = if model != 0.0 {
        // SAFETY: initialized world and writable edict PVS array.
        unsafe { sv_find_touched_leafs(ent, &bounds) }
    } else {
        0
    };
    // SAFETY: the target's count field accompanies this edict's leaf array.
    unsafe { *ent.add(f.edict_num_leafs).cast::<c_int>() = count };
    if solid == f.solid_not as f32 {
        return Ok(());
    }

    // SAFETY: only the initialized root and its children reach the reader.
    let root = unsafe { areanodes() };
    let node = tree::crossing(root, &bounds, |n| {
        // SAFETY: no tree mutation while finding the crossing.
        unsafe { split(n) }
    });
    // SAFETY: the edict is now detached and the chosen sentinel is live.
    unsafe {
        let head = if solid == f.solid_trigger as f32 {
            &raw mut (*node).trigger_edicts
        } else {
            &raw mut (*node).solid_edicts
        };
        InsertLinkBefore(ent.add(f.edict_area).cast(), head);
    }
    if touch_triggers != 0 {
        // SAFETY: link changes are complete; hold no edict borrows in the VM.
        unsafe { sv_touch_links(ent, root) }?;
    }
    Ok(())
}

// --- ABI cross-check surface (scripts/check-rust-abi.sh) ----------------------

#[no_mangle]
pub extern "C" fn WorldAreaNode_sizeof() -> usize {
    core::mem::size_of::<AreaNode>()
}
#[no_mangle]
pub extern "C" fn WorldAreaNode_offsetof_dist() -> usize {
    core::mem::offset_of!(AreaNode, dist)
}
#[no_mangle]
pub extern "C" fn WorldAreaNode_offsetof_children() -> usize {
    core::mem::offset_of!(AreaNode, children)
}
#[no_mangle]
pub extern "C" fn WorldAreaNode_offsetof_trigger_edicts() -> usize {
    core::mem::offset_of!(AreaNode, trigger_edicts)
}
#[no_mangle]
pub extern "C" fn WorldAreaNode_offsetof_solid_edicts() -> usize {
    core::mem::offset_of!(AreaNode, solid_edicts)
}
#[no_mangle]
pub extern "C" fn WorldAreaNodes_len() -> usize {
    AREA_NODES
}

/// Harness surface: whether the touch walk's cursor is still published.  It
/// must be null whenever no walk is running -- a stale one would point into a
/// dead stack frame, and the next SV_UnlinkEdict would write through it.  The
/// cursor is private, so the differential harness asks here, as it reads the
/// C's c_sv_link_next directly.
///
/// # Safety
/// Query only from the simulation thread that owns the walk.
#[no_mangle]
pub unsafe extern "C" fn WorldLink_WalkPending() -> c_int {
    // SAFETY: reading the thread's cursor does not dereference its slot.
    (!unsafe { SV_LINK_NEXT }.is_null()) as c_int
}
