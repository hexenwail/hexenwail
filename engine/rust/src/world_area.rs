// SPDX-License-Identifier: GPL-2.0-or-later
//
// The area tree shared by world linking, swept traces and HexenWorld replay.
// Copyright (C) 1996-1997  Id Software, Inc.
// Copyright (C) 1997-1998  Raven Software Corp.
// Copyright (C) 2026 Hexenwail contributors.

#![deny(unsafe_op_in_unsafe_fn)]

use core::ffi::c_int;

use crate::link_ops::LinkC;
use crate::world_hull::facts;

// h2shared/world.h; checked by world_link's ABI probes.
pub(crate) const AREA_NODES: usize = 32;

#[repr(C)]
pub(crate) struct AreaNode {
    pub axis: c_int,
    pub dist: f32,
    pub children: [*mut AreaNode; 2],
    pub trigger_edicts: LinkC,
    pub solid_edicts: LinkC,
}

// One zero-initialized area tree per engine, shared with the C server.
// All fields are numbers or nullable raw pointers. The single simulation
// thread rebuilds the links in SV_ClearWorld before traversing them.
#[cfg(feature = "engine_storage")]
#[no_mangle]
// SAFETY: every field is a number or a nullable raw pointer, including
// both links. This is the C array's pre-SV_ClearWorld representation.
static mut sv_areanodes: [AreaNode; AREA_NODES] = unsafe { core::mem::zeroed() };

#[cfg(not(feature = "engine_storage"))]
extern "C" {
    static mut sv_areanodes: [AreaNode; AREA_NODES];
}

/// # Safety
/// Access the shared array only on the server thread, with the target's
/// `sv_areanodes` storage linked. Its lists are usable only after clear.
#[inline(always)]
pub(crate) unsafe fn areanodes() -> *mut AreaNode {
    (&raw mut sv_areanodes).cast::<AreaNode>()
}

/// `EDICT_FROM_AREA(l)`: the edict whose `area` member `l` is.
///
/// # Safety
/// `l` must be an edict's embedded area link, not a node's list head.
/// The linked target facts must match the server's edict layout.
#[inline(always)]
pub(crate) unsafe fn edict_from_area(l: *mut LinkC) -> *mut u8 {
    // SAFETY: the immutable target table describes this link's container.
    l.cast::<u8>().wrapping_sub(unsafe { facts() }.edict_area)
}

#[forbid(unsafe_code)]
pub(crate) mod tree {
    use crate::mathlib::Vec3;

    #[repr(C)]
    #[derive(Clone, Copy)]
    pub(crate) struct Bounds {
        pub min: Vec3,
        pub max: Vec3,
    }

    impl Bounds {
        #[inline]
        pub(crate) fn overlaps(&self, other: &Self) -> bool {
            // Strict separation: touching edges still need an exact test.
            !((self.min[0] > other.max[0]) | (self.max[0] < other.min[0])
                | (self.min[1] > other.max[1]) | (self.max[1] < other.min[1])
                | (self.min[2] > other.max[2]) | (self.max[2] < other.min[2]))
        }
    }

    pub(crate) struct Split<N> {
        pub axis: usize,
        pub dist: f32,
        pub children: [N; 2],
    }

    impl<N: Copy> Split<N> {
        #[inline]
        pub(crate) fn sides(&self, min: f32, max: f32) -> [Option<N>; 2] {
            [(max > self.dist).then_some(self.children[0]),
             (min < self.dist).then_some(self.children[1])]
        }
    }

    /// Link at the first plane crossed, or the leaf containing the box.
    #[cfg(feature = "world_link")]
    pub(crate) fn crossing<N: Copy>(
        mut node: N, bounds: &Bounds, split: impl Fn(N) -> Option<Split<N>>,
    ) -> N {
        while let Some(s) = split(node) {
            if bounds.min[s.axis] > s.dist {
                node = s.children[0];
            } else if bounds.max[s.axis] < s.dist {
                node = s.children[1];
            } else {
                break;
            }
        }
        node
    }

    /// Visit the node before deciding which sides still intersect. Both
    /// server walks descend child 1 first, then tail-recurse on child 0.
    // Available for all server walks: world_link, world_move, sv_user_hw
    pub(crate) fn walk<N: Copy, E>(
        mut node: N, visit: &mut impl FnMut(N) -> Result<[Option<N>; 2], E>,
    ) -> Result<(), E> {
        loop {
            match visit(node)? {
                [Some(front), Some(back)] => {
                    walk(back, visit)?;
                    node = front;
                }
                [Some(child), None] | [None, Some(child)] => node = child,
                [None, None] => return Ok(()),
            }
        }
    }
}

/// # Safety
/// `node` must be in the initialized server area tree. Its topology is
/// fixed from SV_ClearWorld until the next map, even during trigger calls.
#[inline]
pub(crate) unsafe fn split(node: *mut AreaNode) -> Option<tree::Split<*mut AreaNode>> {
    // SAFETY: the node is live; only internal nodes have a split and children.
    let axis = unsafe { (*node).axis };
    if axis == -1 {
        return None;
    }
    // SAFETY: SV_ClearWorld filled both children and the distance for this axis.
    let (dist, children) = unsafe { ((*node).dist, (*node).children) };
    Some(tree::Split { axis: axis as usize, dist, children })
}

/// # Safety
/// `ent` must address a server edict with initialized absolute bounds in
/// the linked target layout. Read on the server thread between callbacks.
#[inline]
pub(crate) unsafe fn abs_bounds(ent: *mut u8) -> tree::Bounds {
    use crate::world_hull::v;
    // SAFETY: the edict's two target vec3 fields are readable now. Copy
    // their values; a later callback may change either box.
    let f = unsafe { facts() };
    tree::Bounds {
        // SAFETY: each offset identifies three contiguous aligned floats.
        min: unsafe { *v(ent, f.v_absmin).cast() },
        // SAFETY: as above for the upper corner.
        max: unsafe { *v(ent, f.v_absmax).cast() },
    }
}
