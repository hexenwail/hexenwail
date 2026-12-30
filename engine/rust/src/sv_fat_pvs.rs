// SPDX-License-Identifier: GPL-2.0-or-later
//
// Fat PVS from Hexen II's sv_main.c and HexenWorld's sv_ents.c.
// Copyright (C) 1996-1997  Id Software, Inc.
// Copyright (C) 1997-1998  Raven Software Corp.
// Copyright (C) 2026 Hexenwail contributors.

use core::ffi::{c_char, c_int};

use super::{Mod_LeafPVS, PR_GetString, FAT_PVS};
use crate::world_hull::facts;

// MAX_MAP_LEAFS from bspfile.h; each server owns a separate scratch row.
pub(super) const CAPACITY: usize = 65535 / 8;

pub(super) unsafe fn eye(origin: *const f32, view_ofs: *const f32) -> [f32; 3] {
    core::array::from_fn(|i| *origin.add(i) + *view_ofs.add(i))
}

// PR_GetString can report a VM error. Never look up an unmodelled entity.
pub(super) unsafe fn has_model(modelindex: f32, model: impl FnOnce() -> c_int) -> bool {
    modelindex != 0.0 && *PR_GetString(model()) != 0
}

pub(super) unsafe fn build(
    org: *const f32,
    world: *mut u8,
    numleafs: c_int,
    solid: c_int,
    error: unsafe extern "C" fn(*const c_char, ...) -> !,
) -> *mut u8 {
    // Both engines use +31, not +7. Reject oversized or negative row sizes
    // before borrowing the active prefix; the replay checks the untouched tail.
    let n = numleafs.wrapping_add(31) >> 3;
    if n as usize > CAPACITY {
        error(
            c"SV_FatPVS: %i fat PVS bytes, more than the %i there is room for".as_ptr(),
            n,
            CAPACITY as c_int,
        );
    }
    let fat = core::slice::from_raw_parts_mut((&raw mut FAT_PVS).cast(), n as usize);
    let root = *world.add(facts().model_nodes).cast::<*mut u8>();
    if !walk(org, world, solid, root, fat, false) {
        fat.fill(0); // only solid leaves
    }
    fat.as_mut_ptr()
}

unsafe fn walk(
    org: *const f32,
    world: *mut u8,
    solid: c_int,
    mut node: *mut u8,
    fat: &mut [u8],
    mut filled: bool,
) -> bool {
    let f = facts();
    loop {
        let contents = *node.add(f.node_contents).cast::<c_int>();
        if contents < 0 {
            if contents != solid {
                // Consume the scratch row before the next Mod_LeafPVS call.
                // The first row replaces a clear followed by an OR into zeroes.
                let pvs = Mod_LeafPVS(node, world);
                let row = core::slice::from_raw_parts(pvs, fat.len());
                if !filled {
                    fat.copy_from_slice(row);
                    return true;
                }
                for (dst, src) in fat.iter_mut().zip(row) {
                    *dst |= *src;
                }
            }
            return filled;
        }

        // mplane_t: normal[3] then dist. Keep C's left-associated dot product.
        let plane = *node.add(f.node_plane).cast::<*const f32>();
        let d = (*org * *plane + *org.add(1) * *plane.add(1) + *org.add(2) * *plane.add(2)) - *plane.add(3);
        let children = node.add(f.node_children).cast::<*mut u8>();
        if d > 8.0 {
            node = *children;
        } else if d < -8.0 {
            node = *children.add(1);
        } else {
            filled = walk(org, world, solid, *children, fat, filled);
            node = *children.add(1);
        }
    }
}

// Preserve the C loop's final i != n: a zero count is hidden, a negative
// count is visible. Only H2 bypasses the test for a full list.
#[inline(always)]
pub(super) unsafe fn touches_pvs(ent: *const u8, pvs: *const u8) -> bool {
    let w = facts();
    let n = *ent.add(w.edict_num_leafs).cast::<c_int>();
    let leafnums = ent.add(w.edict_leafnums).cast::<c_int>();
    let mut i: c_int = 0;
    while i < n {
        let l = *leafnums.add(i as usize);
        if *pvs.wrapping_offset((l >> 3) as isize) as c_int & (1 << (l & 7)) != 0 {
            break;
        }
        i += 1;
    }
    i != n
}
