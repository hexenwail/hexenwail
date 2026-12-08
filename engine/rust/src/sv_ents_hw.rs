// SPDX-License-Identifier: GPL-2.0-or-later
//
// Rust replacement for the first parts of engine/hexenworld/server/sv_ents.c:
// the fat PVS (SV_AddToFatPVS, SV_FatPVS) and the packed missile and raven
// updates (SV_AddMissileUpdate, SV_EmitMissileUpdate, SV_EmitRavenUpdate,
// SV_EmitPackedEntities), #469 slice G1; the packet entity delta encoding
// (SV_ResolveAlphaField, SV_WriteDelta, SV_EmitPacketEntities), slice G2.
// Of #455.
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
// The packet entities themselves are SV_EmitPacketEntities's: a delta of the
// frame being built against the one the client last acknowledged (or against
// each edict's baseline when it has none), entity by entity through
// SV_WriteDelta, which sends only the fields that changed.  The C originals
// moved verbatim into engine/rust/sv_ents_hw/tests/sv_ents_hw_g1.c and
// sv_ents_hw_g2.c, and the differential harnesses beside them hold this
// module to them byte for byte.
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
// G2: SV_ResolveAlphaField keeps its server.h prototype (sv_init.c's
// SV_SpawnServer calls it per map); SV_EmitPacketEntities, static in C, is
// exported for SV_WriteEntitiesToClient and declared in server.h;
// SV_WriteDelta stays private.  sv_alpha_field_ofs, which
// SV_WriteEntitiesToClient reads per entity, is sv_ents_hw_target.c's storage
// now (extern in server.h), so that caller still reads a global.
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
// G2: entity_state_t and packet_entities_t hold ints, floats and one byte,
// so they are mirrored below as #[repr(C)]; g2_harness.c checks them against
// HexenWorld's protocol.h.  The client_t, client_frame_t, ddef_t, edict
// baseline and entvars model members, the U_ bits, the svc numbers,
// UPDATE_MASK, FL_CLASS_DEPENDENT, MAX_PLAYER_CLASS, MAX_QPATH and
// PROTOCOL_VERSION_HEXENWAIL_1 come from sv_ents_hw_target.c.  EDICT_NUM,
// SV_ModelIndex, PR_GetString, ED_NumFieldDefs and ED_FieldDefAt are the
// engine's C, called as the C calls them.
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
//   * SV_WriteDelta: the origin difference is a float, compared with the
//     double 0.1 (so a float 0.1f apart, which is above 0.1, sets the bit);
//     angles compare as floats, so -0.0 equals 0.0 and a NaN never equals
//     anything.  The class digit is `playerclass + 48' stored to a char.  Every
//     bit is decided before the entity number is checked, so SV_ModelIndex's
//     SV_Error for a model not precached comes before "Unset entity number",
//     and both before U_REMOVE's Sys_Error, as in C.
//   * SV_EmitPacketEntities calls EDICT_NUM before SV_WriteDelta reads the
//     old state.  The C passes both as arguments, and only EDICT_NUM has a
//     side effect, so this is the C's behaviour whatever its argument order.
//     It matters at the merge's end marker: with no delta frame, `from' is
//     NULL, and the one way to reach `from->entities[...]' there is a new
//     entity numbered 9999, which EDICT_NUM rejects first (HexenWorld's
//     sv_max_edicts is 768).  `&pack->entities[i]' is formed with wrapping
//     arithmetic so NULL is never dereferenced to form it.
//   * Undefined in the C and unreachable, and the port does the same: a new
//     entity numbered above 9999 never ends the merge (the old side's end
//     marker is smaller, so the loop removes forever until the index
//     overflows), and an old frame of more than 64 entities is read past.
//     Frames are built from edict numbers under 768, at most 64 of them.
//   * The arithmetic is the C source's in IEEE; the engine's -O2 -ffast-math
//     build of SV_WriteDelta agrees with it on every finite input the harness
//     tries and parts from it only on NaN and infinite origins and angles
//     (counted in run_g2_harness.sh, not enforced).
//
// DEPARTURES FROM THE C
//
//   * SV_FatPVS, in undefined behaviour only.  It clears and fills
//     (numleafs + 31) >> 3 bytes of a MAX_MAP_LEAFS/8 (8191-byte) buffer,
//     so a world of 65505 or more visible leafs, which only a BSP2 map can
//     have, wrote past the C's static array into whatever the compiler laid
//     out after it.  The port stops the server with SV_Error there instead.
//     Every world the C handles defined, the port handles the same.
//   * FL_CLASS_DEPENDENT, in undefined behaviour only, as sv_main_ents.rs
//     does for Hexen II.  SV_WriteDelta strcpy's the model name into a
//     MAX_QPATH buffer and writes the class digit at strlen-5, so a name of
//     MAX_QPATH or more characters overflowed the stack and one under five
//     wrote before the buffer.  The port copies at most MAX_QPATH-1
//     characters and skips the digit for a name under five; every name the C
//     handles defined, it handles the same (g2_harness.c's directed cases).

use core::ffi::{c_char, c_int};

use crate::msg_io::{MSG_WriteAngle, MSG_WriteByte, MSG_WriteCoord, MSG_WriteLong, MSG_WriteShort};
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
    // slice G2
    pub v_model: usize,
    pub edict_baseline: usize,
    pub client_protocol: usize,
    pub client_playerclass: usize,
    pub client_delta_sequence: usize,
    pub client_frames: usize,
    pub client_frame_size: usize,
    pub client_frame_entities: usize,
    pub ddef_ofs: usize,
    pub ddef_s_name: usize,
    pub contents_solid: c_int,
    pub msg_nails: c_int,
    pub msg_packmissile: c_int,
    // slice G2
    pub msg_packetentities: c_int,
    pub msg_deltapacketentities: c_int,
    pub update_mask: c_int,
    pub fl_class_dependent: c_int,
    pub max_player_class: c_int,
    pub max_qpath: c_int,
    pub protocol_hexenwail_1: c_int,
    pub u_origin1: c_int,
    pub u_origin2: c_int,
    pub u_origin3: c_int,
    pub u_angle1: c_int,
    pub u_angle2: c_int,
    pub u_angle3: c_int,
    pub u_frame: c_int,
    pub u_remove: c_int,
    pub u_morebits: c_int,
    pub u_morebits2: c_int,
    pub u_scale: c_int,
    pub u_colormap: c_int,
    pub u_skin: c_int,
    pub u_effects: c_int,
    pub u_model16: c_int,
    pub u_model: c_int,
    pub u_sound: c_int,
    pub u_drawflags: c_int,
    pub u_abslight: c_int,
    pub u_alpha: c_int,
}

/// HexenWorld's protocol.h `MAX_PACKET_ENTITIES`; the harness checks the
/// mirrored size against the header's.
const MAX_PACKET_ENTITIES: usize = 64;

/// HexenWorld's protocol.h `entity_state_t`: ints, floats and one byte, so
/// one layout on every target.  The harness checks it against the header.
#[repr(C)]
pub struct EntityStateHw {
    pub number: c_int,
    pub flags: c_int,
    pub origin: [f32; 3],
    pub angles: [f32; 3],
    pub modelindex: c_int,
    pub frame: c_int,
    pub colormap: c_int,
    pub skinnum: c_int,
    pub effects: c_int,
    pub scale: c_int,
    pub drawflags: c_int,
    pub abslight: c_int,
    pub wpn_sound: c_int,
    pub alpha: u8,
}

/// HexenWorld's protocol.h `packet_entities_t`.
#[repr(C)]
pub struct PacketEntitiesHw {
    pub num_entities: c_int,
    pub entities: [EntityStateHw; MAX_PACKET_ENTITIES],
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
accessor!(SvEntsHwFacts_offsetof_ddef_s_name, core::mem::offset_of!(SvEntsHwFacts, ddef_s_name));
accessor!(SvEntsHwFacts_offsetof_contents_solid, core::mem::offset_of!(SvEntsHwFacts, contents_solid));
accessor!(SvEntsHwFacts_offsetof_msg_packmissile, core::mem::offset_of!(SvEntsHwFacts, msg_packmissile));
accessor!(SvEntsHwFacts_offsetof_u_alpha, core::mem::offset_of!(SvEntsHwFacts, u_alpha));
// The mirrored entity_state_t and packet_entities_t, for g2_harness.c.
accessor!(SvEntsHw_EntityState_sizeof, core::mem::size_of::<EntityStateHw>());
accessor!(SvEntsHw_EntityState_offsetof_origin, core::mem::offset_of!(EntityStateHw, origin));
accessor!(SvEntsHw_EntityState_offsetof_modelindex, core::mem::offset_of!(EntityStateHw, modelindex));
accessor!(SvEntsHw_EntityState_offsetof_wpn_sound, core::mem::offset_of!(EntityStateHw, wpn_sound));
accessor!(SvEntsHw_EntityState_offsetof_alpha, core::mem::offset_of!(EntityStateHw, alpha));
accessor!(SvEntsHw_PacketEntities_sizeof, core::mem::size_of::<PacketEntitiesHw>());
accessor!(SvEntsHw_PacketEntities_offsetof_entities, core::mem::offset_of!(PacketEntitiesHw, entities));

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

    // slice G2
    /// sv_ents.c's `sv_alpha_field_ofs`, sv_ents_hw_target.c's storage.
    static mut sv_alpha_field_ofs: c_int;
    fn Sys_Error(fmt: *const c_char, ...) -> !;
    fn ED_NumFieldDefs() -> c_int;
    fn ED_FieldDefAt(i: c_int) -> *mut u8;
    fn PR_GetString(num: c_int) -> *const c_char;
    /// pr_edict.c's: Host_Error (SV_Error in hwsv) outside sv_max_edicts.
    fn EDICT_NUM(n: c_int) -> *mut u8;
    /// HexenWorld's sv_init.c: SV_Error for a model not precached.
    fn SV_ModelIndex(name: *const c_char) -> c_int;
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

// --- the packet entities (slice G2) -------------------------------------------

/// SV_ResolveAlphaField: find the gamecode's "alpha" field once per map,
/// after PR_LoadProgs; sv_alpha_field_ofs becomes its ddef_t's ofs, or -1.
#[no_mangle]
pub unsafe extern "C" fn SV_ResolveAlphaField() {
    let h = hf();
    *(&raw mut sv_alpha_field_ofs) = -1;

    let n = ED_NumFieldDefs();
    let mut i: c_int = 0;
    while i < n {
        let d = ED_FieldDefAt(i);
        if !d.is_null() && c_str_is(PR_GetString(*d.add(h.ddef_s_name).cast::<c_int>()), b"alpha\0") {
            *(&raw mut sv_alpha_field_ofs) = *d.add(h.ddef_ofs).cast::<c_int>();
            return;
        }
        i += 1;
    }
}

/// `!strcmp (s, want)`, `want` NUL-terminated.
#[inline(always)]
unsafe fn c_str_is(s: *const c_char, want: &[u8]) -> bool {
    let s = s.cast::<u8>();
    for (k, &w) in want.iter().enumerate() {
        if *s.add(k) != w {
            return false;
        }
    }
    true
}

/// The model index this client sees for an FL_CLASS_DEPENDENT edict: the
/// model name with its fifth character from the end replaced by the
/// client's class digit ('1' for a class out of range), looked up again.
/// See the header on the names the C overflows with.
unsafe fn class_dependent_index(model: c_int, client: *mut u8) -> c_int {
    let h = hf();
    let mut new_name = [0u8; 256];
    // strcpy into a MAX_QPATH buffer
    let name = PR_GetString(model).cast::<u8>();
    let cap = (h.max_qpath as usize).clamp(1, new_name.len()) - 1;
    let mut len = 0;
    while len < cap && *name.add(len) != 0 {
        new_name[len] = *name.add(len);
        len += 1;
    }
    new_name[len] = 0;
    if len >= 5 {
        let pc = *client.add(h.client_playerclass).cast::<c_int>();
        new_name[len - 5] = if pc <= 0 || pc > h.max_player_class {
            b'1'
        } else {
            (pc + 48) as u8
        };
    }
    SV_ModelIndex(new_name.as_ptr().cast::<c_char>())
}

/// SV_WriteDelta: one entity of a packetentities message, as a delta from
/// `from` (a baseline or the entity in the acknowledged frame).
unsafe fn write_delta(
    from: *const EntityStateHw,
    to: *const EntityStateHw,
    msg: *mut SizeBufC,
    force: bool,
    ent: *mut u8,
    client: *mut u8,
) {
    let h = hf();
    let w = facts();
    let from = &*from;
    let to = &*to;

    // send an update
    let mut bits: c_int = 0;

    for i in 0..3 {
        let miss: f32 = to.origin[i] - from.origin[i];
        if (miss as f64) < -0.1 || (miss as f64) > 0.1 {
            bits |= h.u_origin1 << i;
        }
    }

    if to.angles[0] != from.angles[0] {
        bits |= h.u_angle1;
    }
    if to.angles[1] != from.angles[1] {
        bits |= h.u_angle2;
    }
    if to.angles[2] != from.angles[2] {
        bits |= h.u_angle3;
    }
    if to.colormap != from.colormap {
        bits |= h.u_colormap;
    }
    if to.skinnum != from.skinnum {
        bits |= h.u_skin;
    }
    if to.drawflags != from.drawflags {
        bits |= h.u_drawflags;
    }
    if to.frame != from.frame {
        bits |= h.u_frame;
    }
    if to.effects != from.effects {
        bits |= h.u_effects;
    }

    let mut temp_index = to.modelindex;
    let model = *ent.add(w.edict_v + h.v_model).cast::<c_int>();
    if (cvt_c(vf(ent, w.v_flags)) & h.fl_class_dependent) != 0 && model != 0 {
        temp_index = class_dependent_index(model, client);
    }

    if temp_index != from.modelindex {
        bits |= h.u_model;
        if temp_index > 255 {
            bits |= h.u_model16;
        }
    }
    if to.scale != from.scale {
        bits |= h.u_scale;
    }
    if to.abslight != from.abslight {
        bits |= h.u_abslight;
    }

    // Protocols 24-26 have no U_ALPHA.  The gate is on the bit, so a client
    // on them gets exactly the bits it always did.
    if *client.add(h.client_protocol).cast::<c_int>() >= h.protocol_hexenwail_1 && to.alpha != from.alpha {
        bits |= h.u_alpha;
    }

    if to.wpn_sound != 0 {
        // not delta'ed, sound gets cleared after send
        bits |= h.u_sound;
    }

    if bits & 0xff0000 != 0 {
        bits |= h.u_morebits2;
    }
    if bits & 511 != 0 {
        bits |= h.u_morebits;
    }

    // write the message
    if to.number == 0 {
        SV_Error(c"Unset entity number".as_ptr());
    }
    if to.number >= 512 {
        SV_Error(c"Entity number >= 512".as_ptr());
    }

    if bits == 0 && !force {
        return; // nothing to send!
    }
    let i = to.number | (bits & !511);
    if i & h.u_remove != 0 {
        Sys_Error(c"U_REMOVE".as_ptr());
    }
    MSG_WriteShort(msg, i & 0xffff);

    if bits & h.u_morebits != 0 {
        MSG_WriteByte(msg, bits & 255);
    }
    if bits & h.u_morebits2 != 0 {
        MSG_WriteByte(msg, (bits >> 16) & 0xff);
    }
    if bits & h.u_model != 0 {
        if bits & h.u_model16 != 0 {
            MSG_WriteShort(msg, temp_index);
        } else {
            MSG_WriteByte(msg, temp_index);
        }
    }
    if bits & h.u_frame != 0 {
        MSG_WriteByte(msg, to.frame);
    }
    if bits & h.u_colormap != 0 {
        MSG_WriteByte(msg, to.colormap);
    }
    if bits & h.u_skin != 0 {
        MSG_WriteByte(msg, to.skinnum);
    }
    if bits & h.u_drawflags != 0 {
        MSG_WriteByte(msg, to.drawflags);
    }
    if bits & h.u_effects != 0 {
        MSG_WriteLong(msg, to.effects);
    }
    if bits & h.u_origin1 != 0 {
        MSG_WriteCoord(msg, to.origin[0]);
    }
    if bits & h.u_angle1 != 0 {
        MSG_WriteAngle(msg, to.angles[0]);
    }
    if bits & h.u_origin2 != 0 {
        MSG_WriteCoord(msg, to.origin[1]);
    }
    if bits & h.u_angle2 != 0 {
        MSG_WriteAngle(msg, to.angles[1]);
    }
    if bits & h.u_origin3 != 0 {
        MSG_WriteCoord(msg, to.origin[2]);
    }
    if bits & h.u_angle3 != 0 {
        MSG_WriteAngle(msg, to.angles[2]);
    }
    if bits & h.u_scale != 0 {
        MSG_WriteByte(msg, to.scale);
    }
    if bits & h.u_abslight != 0 {
        MSG_WriteByte(msg, to.abslight);
    }
    // Between U_ABSLIGHT and U_SOUND: this order defines the wire format
    // for the alpha byte (sv_ents_hw_g2.c's comment says why).
    if bits & h.u_alpha != 0 {
        MSG_WriteByte(msg, to.alpha as c_int);
    }
    if bits & h.u_sound != 0 {
        MSG_WriteShort(msg, to.wpn_sound);
    }
}

/// `&pack->entities[i]`, as the C indexes: no bounds check, and formed
/// without reading through `pack`, which is NULL for a frame with no delta
/// (see the header).
#[inline(always)]
fn entity_at(pack: *const PacketEntitiesHw, i: c_int) -> *const EntityStateHw {
    pack.cast::<u8>()
        .wrapping_add(core::mem::offset_of!(PacketEntitiesHw, entities))
        .wrapping_add((i as usize).wrapping_mul(core::mem::size_of::<EntityStateHw>()))
        .cast::<EntityStateHw>()
}

/// SV_EmitPacketEntities: `to` as a delta from the frame the client last
/// acknowledged (svc_deltapacketentities), or from the baselines when there
/// is none (svc_packetentities), ended by a zero short.
#[no_mangle]
pub unsafe extern "C" fn SV_EmitPacketEntities(client: *mut u8, to: *const PacketEntitiesHw, msg: *mut SizeBufC) {
    let h = hf();
    let from: *const PacketEntitiesHw;
    let oldmax: c_int;

    // this is the frame that we are going to delta update from
    let delta_sequence = *client.add(h.client_delta_sequence).cast::<c_int>();
    if delta_sequence != -1 {
        let fromframe = client.add(h.client_frames + (delta_sequence & h.update_mask) as usize * h.client_frame_size);
        from = fromframe.add(h.client_frame_entities).cast::<PacketEntitiesHw>();
        oldmax = (*from).num_entities;

        MSG_WriteByte(msg, h.msg_deltapacketentities);
        MSG_WriteByte(msg, delta_sequence);
    } else {
        oldmax = 0; // no delta update
        from = core::ptr::null();

        MSG_WriteByte(msg, h.msg_packetentities);
    }

    let mut newindex: c_int = 0;
    let mut oldindex: c_int = 0;
    while newindex < (*to).num_entities || oldindex < oldmax {
        let newnum = if newindex >= (*to).num_entities {
            9999
        } else {
            (*entity_at(to, newindex)).number
        };
        let oldnum = if oldindex >= oldmax {
            9999
        } else {
            (*entity_at(from, oldindex)).number
        };

        if newnum == oldnum {
            // delta update from old position
            let ent = EDICT_NUM(newnum);
            write_delta(entity_at(from, oldindex), entity_at(to, newindex), msg, false, ent, client);
            oldindex += 1;
            newindex += 1;
            continue;
        }

        if newnum < oldnum {
            // this is a new entity, send it from the baseline
            let ent = EDICT_NUM(newnum);
            write_delta(
                ent.add(h.edict_baseline).cast::<EntityStateHw>(),
                entity_at(to, newindex),
                msg,
                true,
                ent,
                client,
            );
            newindex += 1;
            continue;
        }

        // the old entity isn't present in the new message
        MSG_WriteShort(msg, oldnum | h.u_remove);
        oldindex += 1;
    }

    MSG_WriteShort(msg, 0); // end of packetentities
}
