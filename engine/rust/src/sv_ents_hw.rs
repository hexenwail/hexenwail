// SPDX-License-Identifier: GPL-2.0-or-later
//
// Rust replacement for the first part of engine/hexenworld/server/sv_ents.c:
// the fat PVS (SV_AddToFatPVS, SV_FatPVS) and the packed missile and raven
// updates (SV_AddMissileUpdate, SV_EmitMissileUpdate, SV_EmitRavenUpdate,
// SV_EmitPackedEntities).  #469 slice G1, of #455.
//
// Copyright (C) 1996-1997  Id Software, Inc.
// Copyright (C) 1997-1998  Raven Software Corp.
// Copyright (C) 2026 Hexenwail contributors.
//
// SV_WriteEntitiesToClient, still C, builds each client's packet entities
// from the edicts in that client's fat PVS.  Three kinds of edict skip the
// delta-compressed packet entities: magic missiles (the ice mace's shards
// too), sent as svc_packmissile, five bytes each; and the two raven models,
// sent as svc_nails, which HexenWorld overloads for them, six bytes each.
// SV_AddMissileUpdate files a visible edict on one of three lists of 32;
// SV_EmitPackedEntities writes the lists out after the packet entities.
// The C original moved verbatim into engine/rust/sv_ents_hw/tests/
// sv_ents_hw_g1.c, and the differential harness beside it holds this module
// to it byte for byte.
//
// HexenWorld only: hwsv alone links the sv_ents_hw feature.  Hexen II's fat
// PVS is sv_main_ents.rs's, private to that module.
//
// INTERFACE
//
// In C the six functions and their state were sv_ents.c's statics.  Three are
// exported now, for the still-C SV_WriteEntitiesToClient: SV_FatPVS,
// SV_AddMissileUpdate and SV_EmitPackedEntities.  The three counters stay
// private here, so the three assignments that emptied the lists at the start
// of each client's frame became one call, SV_ClearPackedEntities.  Their
// prototypes are in hexenworld/server/server.h.
//
// LAYOUTS
//
// The edict, node and world model members, and the world model itself, come
// from world_target.c (world_hull.rs's facts); the frame and scale members,
// the world model's leaf count, CONTENTS_SOLID, the two svc numbers and the
// fat PVS storage from engine/rust/sv_ents_hw_target.c, compiled with hwsv's
// headers.  sv_magicmissmodel, sv_ravenmodel and sv_raven2model are
// sv_send.c's ints, read where SV_AddMissileUpdate read them.
//
// C SEMANTICS KEPT
//
//   * `(int)` of a float is cvt_c, the 32-bit cvttss2si, so an origin past
//     the int range packs INT_MIN's bits as the C does.  `>> 1` and the
//     shifts that pack the bytes are arithmetic shifts of a C int, and each
//     packed byte is the low eight bits of its int expression.
//   * Comparing the float modelindex with an int model index converts the
//     int to float.
//   * The arithmetic is the C source's in IEEE single and double: the origin
//     plus 4096 in float, `16 * angle / 360' as a float multiply then a
//     float divide, the ice mace test `fabs(scale - 0.1) < 0.05' in double,
//     the plane distance in float, left to right.  The engine compiles its C
//     with -ffast-math, and GCC 16 at -O2 reads `16 * a / 360' as one
//     multiply by the float nearest 16/360; the harness builds the C that way
//     too and counts where the two readings part (see run_g1_harness.sh).
//     This module takes the source, as world_trace.rs does.
//   * The lists hold at most 32 each; the 33rd edict of a kind is still
//     "added" (it skips the packet entities) and is never sent, as in C.
//
// DEPARTURE FROM THE C
//
//   * SV_FatPVS, in undefined behaviour only.  It clears and fills
//     (numleafs + 31) >> 3 bytes of a MAX_MAP_LEAFS/8 (8191-byte) buffer,
//     so a world of 65505 or more visible leafs, which only a BSP2 map can
//     have, wrote past the C's static array into whatever the compiler laid
//     out after it.  The port stops the server with SV_Error there instead.
//     Every world the C handles defined, the port handles the same.

use core::ffi::{c_char, c_int};

use crate::msg_io::MSG_WriteByte;
use crate::sizebuf::SizeBufC;
use crate::world_hull::{cvt_c, facts};

/// sv_ents.c's `MAX_MISSILES`: the length of each of the three lists.
const MAX_MISSILES: usize = 32;

/// sv_ents_hw_target.h's `sv_ents_hw_facts_t`.
#[repr(C)]
pub struct SvEntsHwFacts {
    pub model_numleafs: usize,
    pub v_frame: usize,
    pub v_scale: usize,
    pub fatpvs_size: usize,
    pub contents_solid: c_int,
    pub msg_nails: c_int,
    pub msg_packmissile: c_int,
}

// Layout accessors, for engine/rust/tests/abi_layout.c.
macro_rules! accessor {
    ($name:ident, $e:expr) => {
        #[no_mangle]
        pub extern "C" fn $name() -> usize {
            $e
        }
    };
}
accessor!(SvEntsHwFacts_sizeof, core::mem::size_of::<SvEntsHwFacts>());
accessor!(SvEntsHwFacts_offsetof_fatpvs_size, core::mem::offset_of!(SvEntsHwFacts, fatpvs_size));
accessor!(SvEntsHwFacts_offsetof_contents_solid, core::mem::offset_of!(SvEntsHwFacts, contents_solid));
accessor!(SvEntsHwFacts_offsetof_msg_packmissile, core::mem::offset_of!(SvEntsHwFacts, msg_packmissile));

extern "C" {
    static SvEntsHw_TargetFacts: SvEntsHwFacts;
    fn SvEntsHw_FatPvs() -> *mut u8;
    fn World_SvWorldModel() -> *mut u8;

    /// sv_send.c's model indices, set per map by SV_FindModelNumbers.
    static sv_magicmissmodel: c_int;
    static sv_ravenmodel: c_int;
    static sv_raven2model: c_int;

    fn Mod_LeafPVS(leaf: *mut u8, model: *mut u8) -> *mut u8;
    /// engine/hexenworld/server/host.h, FUNC_NORETURN.
    fn SV_Error(fmt: *const c_char, ...) -> !;
}

#[inline(always)]
unsafe fn hf() -> &'static SvEntsHwFacts {
    &*(&raw const SvEntsHw_TargetFacts)
}

/// `ent->v.<member>` for a float member.
#[inline(always)]
unsafe fn vf(ent: *mut u8, member: usize) -> f32 {
    *ent.add(facts().edict_v + member).cast::<f32>()
}

// --- the fat PVS --------------------------------------------------------------

/// sv_ents.c's `static int fatbytes`.
static mut FATBYTES: c_int = 0;

/// SV_AddToFatPVS: OR in the PVS of every leaf within 8 units of `org`.
unsafe fn add_to_fat_pvs(org: *const f32, mut node: *mut u8) {
    let f = facts();
    loop {
        // if this is a leaf, accumulate the pvs bits
        let contents = *node.add(f.node_contents).cast::<c_int>();
        if contents < 0 {
            if contents != hf().contents_solid {
                let pvs = Mod_LeafPVS(node, World_SvWorldModel());
                let fat = SvEntsHw_FatPvs();
                let n = *(&raw const FATBYTES);
                let mut i: c_int = 0;
                while i < n {
                    *fat.add(i as usize) |= *pvs.add(i as usize);
                    i += 1;
                }
            }
            return;
        }

        let plane = *node.add(f.node_plane).cast::<*const f32>();
        // mplane_t: normal[3] then dist
        let d = (*org * *plane + *org.add(1) * *plane.add(1) + *org.add(2) * *plane.add(2))
            - *plane.add(3);
        let children = node.add(f.node_children).cast::<*mut u8>();
        if d > 8.0 {
            node = *children;
        } else if d < -8.0 {
            node = *children.add(1);
        } else {
            // go down both
            add_to_fat_pvs(org, *children);
            node = *children.add(1);
        }
    }
}

/// SV_FatPVS: the inclusive OR of the PVS of every leaf within 8 units of
/// `org`.
#[no_mangle]
pub unsafe extern "C" fn SV_FatPVS(org: *const f32) -> *mut u8 {
    let world = World_SvWorldModel();
    let n = (*world.add(hf().model_numleafs).cast::<c_int>()).wrapping_add(31) >> 3;
    // The one departure (see the header): the C wrote past its buffer here.
    // A negative count, which no world has, would have been a memset of
    // ~2^64 bytes; it stops here too.
    if n as u32 as usize > hf().fatpvs_size {
        SV_Error(
            c"SV_FatPVS: %i fat PVS bytes, more than the %i there is room for".as_ptr(),
            n,
            hf().fatpvs_size as c_int,
        );
    }
    *(&raw mut FATBYTES) = n;
    core::ptr::write_bytes(SvEntsHw_FatPvs(), 0, n as usize);
    add_to_fat_pvs(org, *world.add(facts().model_nodes).cast::<*mut u8>());
    SvEntsHw_FatPvs()
}

// --- the packed missiles and ravens -------------------------------------------

/// sv_ents.c's `static edict_t *missiles[MAX_MISSILES]`, `*ravens[...]`,
/// `*raven2s[...]` and `static int nummissiles, numravens, numraven2s`.
static mut MISSILES: [*mut u8; MAX_MISSILES] = [core::ptr::null_mut(); MAX_MISSILES];
static mut RAVENS: [*mut u8; MAX_MISSILES] = [core::ptr::null_mut(); MAX_MISSILES];
static mut RAVEN2S: [*mut u8; MAX_MISSILES] = [core::ptr::null_mut(); MAX_MISSILES];
static mut NUMMISSILES: c_int = 0;
static mut NUMRAVENS: c_int = 0;
static mut NUMRAVEN2S: c_int = 0;

/// What SV_WriteEntitiesToClient did before its entity loop:
/// `nummissiles = 0; numravens = 0; numraven2s = 0;`.
#[no_mangle]
pub unsafe extern "C" fn SV_ClearPackedEntities() {
    *(&raw mut NUMMISSILES) = 0;
    *(&raw mut NUMRAVENS) = 0;
    *(&raw mut NUMRAVEN2S) = 0;
}

/// Append `ent` to `list` unless it is full.
#[inline(always)]
unsafe fn add_to(list: *mut [*mut u8; MAX_MISSILES], count: *mut c_int, ent: *mut u8) {
    if *count == MAX_MISSILES as c_int {
        return;
    }
    (*list)[*count as usize] = ent;
    *count += 1;
}

/// SV_AddMissileUpdate: true if `ent` is one of the three packed models,
/// whether or not its list had room.
#[no_mangle]
pub unsafe extern "C" fn SV_AddMissileUpdate(ent: *mut u8) -> c_int {
    let modelindex = vf(ent, facts().v_modelindex);
    if modelindex == *(&raw const sv_magicmissmodel) as f32 {
        add_to(&raw mut MISSILES, &raw mut NUMMISSILES, ent);
        return 1;
    }
    if modelindex == *(&raw const sv_ravenmodel) as f32 {
        add_to(&raw mut RAVENS, &raw mut NUMRAVENS, ent);
        return 1;
    }
    if modelindex == *(&raw const sv_raven2model) as f32 {
        add_to(&raw mut RAVEN2S, &raw mut NUMRAVEN2S, ent);
        return 1;
    }
    0
}

/// `(int)(ent->v.origin[i] + 4096) >> 1` for the three axes: 12 bits each
/// on the wire, at two-unit resolution.
#[inline(always)]
unsafe fn packed_origin(ent: *mut u8) -> [c_int; 3] {
    let o = ent.add(facts().edict_v + facts().v_origin).cast::<f32>();
    [
        cvt_c(*o + 4096.0) >> 1,
        cvt_c(*o.add(1) + 4096.0) >> 1,
        cvt_c(*o.add(2) + 4096.0) >> 1,
    ]
}

/// `ent->v.angles[i]`.
#[inline(always)]
unsafe fn angle(ent: *mut u8, i: usize) -> f32 {
    *ent.add(facts().edict_v + facts().v_angles).cast::<f32>().add(i)
}

/// The first five bytes of every packed record: x, y and z in 12 bits each,
/// and `top` in the high nibble of the fifth.
#[inline(always)]
fn pack_xyz(xyz: [c_int; 3], top: c_int) -> [u8; 5] {
    let [x, y, z] = xyz;
    [
        x as u8,
        ((x >> 8) | (y << 4)) as u8,
        (y >> 4) as u8,
        z as u8,
        ((z >> 8) | (top << 4)) as u8,
    ]
}

#[inline(always)]
unsafe fn write_bytes(msg: *mut SizeBufC, bytes: &[u8]) {
    for &b in bytes {
        MSG_WriteByte(msg, b as c_int);
    }
}

/// SV_EmitMissileUpdate: svc_packmissile, the count, and five bytes per
/// missile, the high nibble of the last its type.
unsafe fn emit_missile_update(msg: *mut SizeBufC) {
    let n = *(&raw const NUMMISSILES);
    if n == 0 {
        return;
    }

    MSG_WriteByte(msg, hf().msg_packmissile);
    MSG_WriteByte(msg, n);

    let missiles = &*(&raw const MISSILES);
    for &ent in &missiles[..n as usize] {
        let scale = vf(ent, hf().v_scale);
        let kind = if ((scale as f64) - 0.1).abs() < 0.05 {
            1 // assume ice mace
        } else {
            2 // assume magic missile
        };
        write_bytes(msg, &pack_xyz(packed_origin(ent), kind));
    }
}

/// SV_EmitRavenUpdate: svc_nails (overloaded for ravens), then each list as
/// its count and six bytes per raven.  Written when either list has any;
/// an empty first list still writes its zero count.
unsafe fn emit_raven_update(msg: *mut SizeBufC) {
    let nr = *(&raw const NUMRAVENS);
    let nr2 = *(&raw const NUMRAVEN2S);
    if nr == 0 && nr2 == 0 {
        return;
    }

    MSG_WriteByte(msg, hf().msg_nails); // svc nails overloaded for ravens
    MSG_WriteByte(msg, nr);

    let ravens = &*(&raw const RAVENS);
    for &ent in &ravens[..nr as usize] {
        let p = cvt_c(16.0 * angle(ent, 0) / 360.0) & 15;
        let frame = cvt_c(vf(ent, hf().v_frame)) & 7;
        let yaw = cvt_c(32.0 * angle(ent, 1) / 360.0) & 31;
        let b = pack_xyz(packed_origin(ent), p);
        write_bytes(msg, &[b[0], b[1], b[2], b[3], b[4], (yaw | (frame << 5)) as u8]);
    }
    MSG_WriteByte(msg, nr2);

    let raven2s = &*(&raw const RAVEN2S);
    for &ent in &raven2s[..nr2 as usize] {
        let p = cvt_c(16.0 * angle(ent, 0) / 360.0) & 15;
        let yaw = cvt_c(256.0 * angle(ent, 1) / 360.0) & 255;
        let b = pack_xyz(packed_origin(ent), p);
        write_bytes(msg, &[b[0], b[1], b[2], b[3], b[4], yaw as u8]);
    }
}

/// SV_EmitPackedEntities: the missiles, then the ravens.
#[no_mangle]
pub unsafe extern "C" fn SV_EmitPackedEntities(msg: *mut SizeBufC) {
    emit_missile_update(msg);
    emit_raven_update(msg);
}
