// SPDX-License-Identifier: GPL-2.0-or-later
//
// Fat PVS from Hexen II's sv_main.c and HexenWorld's sv_ents.c.
// Copyright (C) 1996-1997  Id Software, Inc.
// Copyright (C) 1997-1998  Raven Software Corp.
// Copyright (C) 2026 Hexenwail contributors.

#![deny(unsafe_op_in_unsafe_fn)]

use core::ffi::{c_char, c_int};

use super::{Mod_LeafPVS, PR_GetString, FAT_PVS};
use crate::shared_consts::MAX_MAP_LEAFS;
use crate::world_consts::CONTENTS_SOLID;
use crate::world_hull::facts;

// Each server owns a separate scratch row. Unlike the decompression
// cache, its capacity rounds down to whole bytes.
pub(super) const CAPACITY: usize = MAX_MAP_LEAFS / 8;

mod row {
    #![forbid(unsafe_code)]

    // mplane_t starts with normal[3] then dist. Keep C's left association.
    #[inline]
    pub(super) fn distance(org: &[f32; 3], plane: &[f32; 4]) -> f32 {
        let [x, y, z, dist] = *plane;
        crate::vector::plane_distance(*org, [x, y, z], dist)
    }

    #[inline]
    pub(super) fn merge(fat: &mut [u8], row: &[u8], filled: bool) {
        if !filled {
            // First row replaces a clear followed by an OR into zeroes.
            fat.copy_from_slice(row);
        } else {
            for (dst, src) in fat.iter_mut().zip(row) {
                *dst |= *src;
            }
        }
    }

    // Zero leaves hide the entity; a negative count passes C's final i != n.
    #[inline(always)]
    pub(super) fn visible(n: i32, mut test: impl FnMut(usize) -> bool) -> bool {
        let mut i = 0;
        while i < n {
            if test(i as usize) {
                break;
            }
            i += 1;
        }
        i != n
    }
}

/// # Safety
/// Both pointers address three readable, aligned floats.
pub(super) unsafe fn eye(origin: *const f32, view_ofs: *const f32) -> [f32; 3] {
    // SAFETY: Each generated index is within both vec3s.
    core::array::from_fn(|i| unsafe { *origin.add(i) + *view_ofs.add(i) })
}

/// # Safety
/// The active VM must resolve `model()` to a readable C string or report
/// an error. Never look up an unmodelled entity.
pub(super) unsafe fn has_model(modelindex: f32, model: impl FnOnce() -> c_int) -> bool {
    // SAFETY: A successful lookup returns at least the terminal byte.
    modelindex != 0.0 && unsafe { *PR_GetString(model()) != 0 }
}

/// # Safety
/// The server owns FAT_PVS exclusively. `org` is a readable vec3 and `world`
/// has a live, finite BSP with valid planes and children in the target layout.
/// Mod_LeafPVS must return a disjoint row readable for the padded byte count.
pub(super) unsafe fn build(
    org: *const f32,
    world: *mut u8,
    error: unsafe extern "C" fn(*const c_char, ...) -> !,
) -> *mut u8 {
    // SAFETY: The count and root use the same linked qmodel_t layout.
    let layout = unsafe { facts() };
    // SAFETY: The loaded BSP supplies its initialized visible leaf count.
    let numleafs = unsafe { *world.add(layout.model_numleafs).cast::<c_int>() };
    // Both engines use +31, not +7. Bound the active prefix; the replay
    // checks the untouched tail.
    let n = numleafs.wrapping_add(31) >> 3;
    if n as usize > CAPACITY {
        // SAFETY: Both server error handlers take the same two int arguments.
        unsafe {
            error(
                c"SV_FatPVS: %i fat PVS bytes, more than the %i there is room for".as_ptr(),
                n,
                CAPACITY as c_int,
            )
        }
    }
    let base = (&raw mut FAT_PVS).cast::<u8>();
    let fat = core::ptr::slice_from_raw_parts_mut(base, n as usize);
    // SAFETY: The target facts describe this world and its BSP root.
    let root = unsafe { *world.add(layout.model_nodes).cast::<*mut u8>() };
    // SAFETY: The row was bounded above and only this traversal writes it.
    if !unsafe { walk(org, world, root, fat, false) } {
        // SAFETY: No non-solid leaf filled the active prefix.
        unsafe { (&mut *fat).fill(0) };
    }
    base
}

/// # Safety
/// `node` belongs to `world` as in `build`; `fat` is the exclusive active
/// prefix and has a row in it if `filled` is set.
unsafe fn walk(
    org: *const f32,
    world: *mut u8,
    mut node: *mut u8,
    fat: *mut [u8],
    mut filled: bool,
) -> bool {
    // SAFETY: The linked world target supplies immutable, matching offsets.
    let f = unsafe { facts() };
    loop {
        // SAFETY: Leaf and internal nodes share this header.
        let contents = unsafe { *node.add(f.node_contents).cast::<c_int>() };
        if contents < 0 {
            if contents != CONTENTS_SOLID {
                // SAFETY: A non-solid leaf of this model supplies one full
                // scratch row. Borrow neither row across a host callback.
                let pvs = unsafe { Mod_LeafPVS(node, world) };
                // SAFETY: Both rows cover fat.len() disjoint bytes until
                // the next Mod_LeafPVS call.
                unsafe { row::merge(&mut *fat, core::slice::from_raw_parts(pvs, fat.len()), filled) };
                return true;
            }
            return filled;
        }

        // SAFETY: Internal nodes have a plane and two child pointers. Both
        // float prefixes are read only for this dot product.
        let (d, children) = unsafe {
            let plane = *node.add(f.node_plane).cast::<*const f32>();
            let d = row::distance(&*org.cast(), &*plane.cast());
            (d, node.add(f.node_children).cast::<*mut u8>())
        };
        if d > 8.0 {
            // SAFETY: Front child of this internal node.
            node = unsafe { *children };
        } else if d < -8.0 {
            // SAFETY: Back child of this internal node.
            node = unsafe { *children.add(1) };
        } else {
            // SAFETY: Visit the two subtrees serially, reusing the same row.
            filled = unsafe { walk(org, world, *children, fat, filled) };
            // SAFETY: The BSP stays live through the front traversal.
            node = unsafe { *children.add(1) };
        }
    }
}

/// # Safety
/// `ent` has a readable leaf list in this target's layout. Every visited
/// leaf maps to a readable byte relative to `pvs`.
#[inline(always)]
pub(super) unsafe fn touches_pvs(ent: *const u8, pvs: *const u8) -> bool {
    // SAFETY: The facts address the leaf count and list in this edict.
    let (n, leafnums) = unsafe {
        let w = facts();
        (*ent.add(w.edict_num_leafs).cast::<c_int>(), ent.add(w.edict_leafnums).cast::<c_int>())
    };
    // SAFETY: visible visits only 0..n. Linked leaves already hold signed
    // bit indices with readable offsets relative to the supplied row.
    row::visible(n, |i| unsafe {
        let bit = *leafnums.add(i);
        crate::pvs::test(bit as isize, |byte| *pvs.wrapping_offset(byte))
    })
}
