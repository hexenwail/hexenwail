// SPDX-License-Identifier: GPL-2.0-or-later
//
// Rust replacement for the entity updates of engine/hexen2/sv_main.c: the
// fat PVS (SV_AddToFatPVS, SV_FatPVS), SV_EntityUpdateSize,
// SV_EntityPriority, SV_PrepareClientEntities and SV_CleanupEnts.  #469
// slice B, of #455.
//
// Copyright (C) 1996-1997  Id Software, Inc.
// Copyright (C) 1997-1998  Raven Software Corp.
// Copyright (C) 2026 Hexenwail contributors.
//
// SV_PrepareClientEntities writes one client's entity updates for this
// frame, as deltas against the reference frame the client last
// acknowledged: an svc_reference header, an update for each entity in the
// client's fat PVS that changed, and an svc_clear_edicts trailer naming the
// entities the client should drop.  It records what it sent in
// sv.states[client].frames[current_frame], the client's next reference.
// sv_netsort (Ironwail's) decides which updates survive when they do not
// all fit: a measuring pass totals the bytes each priority bin wants, and
// the write pass sheds the bins past the budget.  The C original's comments
// explain each rule; this keeps them where the logic is the C's own, and
// the C original moved verbatim into engine/rust/sv_main/tests/
// sv_main_ents_h2.c.
//
// Hexen II only, like sv_main_sound.rs.  HexenWorld's entity updates are
// its sv_ents.c, now sv_ents_hw.rs, #469's slice G.
//
// LAYOUTS
//
// The harness checks the shared frame and baseline records directly against
// the Hexen II headers. The packet writer reads the live map and settings,
// and uses world_hull.rs for visibility limits and monster flags.
//
// C SEMANTICS KEPT
//
//   * A float stored to a byte (or char) member -- frame, colormap, skin,
//     effects, drawflags, the class-dependent model name's digit -- is what
//     the compiler emits for it on x86: a 32-bit cvttss2si (cvt_c) and its
//     low byte.  `(int)` of a double -- scale*100.0, abslight*255.0, the
//     alpha encoding's Q_rint -- is cvttsd2si (cvt_c_f64).  `(long)` of the
//     flags is the target's own `long`, 64-bit on LP64 and 32-bit on
//     Windows (cvt_c_long).
//   * The origin delta is a float compared against the double 0.1; the
//     priority is the C library's sqrt over doubles, rounded to float.
//   * The struct copies (`*set_ent = *ref_ent` and the rest) copy every
//     field; padding is not part of the contract, and the harness compares
//     with padding canonicalised.
//   * EDICT_NUM, SV_ModelIndex, Mod_LeafPVS, GetEdictFieldValue and
//     PR_GetString are the engine's C, called as the C calls them.
//
// DEPARTURES FROM THE C
//
//   * FL_CLASS_DEPENDENT, in undefined behaviour only.  It rewrites the
//     model name's fifth character from the end.  The C strcpy's the name
//     into a MAX_QPATH buffer and indexes strlen-5, so a name of MAX_QPATH
//     or more overflows the stack and one under five characters writes
//     before the buffer.  The port copies at most MAX_QPATH-1 characters
//     and skips the rewrite for a name under five; it does what the C does
//     for every name the C handles defined.
//   * SV_EntityPriority's clamp, on a key that is not a number -- see it
//     below.  sv_main.c's `dist >= NETSORT_BINS - 1' is false for a NaN, so
//     it returned (int) of one, INT_MIN, and the measuring pass indexed
//     binbytes[] with it, some 8 GB below the array, and the server died.
//     The port takes a non-finite key as the least important bin, which is
//     what Ironwail's own `(int) q_min (dist, 255.f)' does, and what a box
//     its priority cannot be computed for deserves.  A crash becomes a shed
//     entity.  The harness's C reference, sv_main_ents_h2.c, carries the
//     same clamp (#471), so the two are compared on NaN boxes like any
//     other input.

use crate::sv_settings_h2::{sv_netsort, sv_update_misc, sv_update_missiles, sv_update_monsters, sv_update_player};
use crate::server_client_h2::{sv, sv_protocol, svs, ServerClient};
use core::ffi::{c_char, c_int, c_long, c_uint};

use crate::msg_io::{MSG_WriteByte, MSG_WriteCoord, MSG_WriteShort};
use crate::sv_main_sound::{js_protocol19, write_angle};
use crate::sizebuf::SizeBufC;
use crate::c_cast::{cvt_c, cvt_c_long};
use crate::sv_appearance::{entalpha_encode, light_byte, percent_byte};
use crate::edict_h2::Edict;
use crate::world_hull::facts;

use crate::server_client_h2::map::{ClientFrames, ClientState2, EntityState2, MAX_CLIENT_STATES, MAX_FRAMES};

/// sv_main.c's frame markers.
const CLIENT_FRAME_INIT: u8 = 255;
const CLIENT_FRAME_RESET: u8 = 254;
/// sv_main.c's `NETSORT_MAX_UPDATE` and `NETSORT_BINS`.
const NETSORT_MAX_UPDATE: c_int = 24;
const NETSORT_BINS: c_int = 256;
/// `0xff000000`: flag bits QuakeC may not set.
const FLAGS_INVALID: u32 = 0xff00_0000;

use crate::edict_h2::EntityState;

const ZERO_STATE2: EntityState2 = EntityState2 {
    flags: 0,
    index: 0,
    origin: [0.0; 3],
    angles: [0.0; 3],
    modelindex: 0,
    frame: 0,
    colormap: 0,
    skin: 0,
    effects: 0,
    scale: 0,
    drawflags: 0,
    abslight: 0,
    alpha: 0,
};

// Hexen II protocol.h, server.h and model.h.
const EF_NODRAW: c_int = 0x80;
const EF_MUZZLEFLASH: c_int = 2;
const FL_CLIENT: c_int = 8;
const FL_CLASS_DEPENDENT: c_int = 1 << 21;
const MOVETYPE_STEP: c_int = 4;
const MOVETYPE_FLYMISSILE: c_int = 9;
const MOVETYPE_BOUNCE: c_int = 10;
const MOVETYPE_BOUNCEMISSILE: c_int = 11;
const CONTENTS_SOLID: c_int = -2;
use crate::server_client_h2::map::MAX_QPATH;
const CLEAR_LIMIT: c_int = 2;
const MAX_CLEAR_EDICTS_PER_MSG: c_int = 255;
const ENT_CLEARED: c_int = 2;
const ENTALPHA_DEFAULT: c_int = 0;
const SVC_REFERENCE: c_int = 47;
const SVC_CLEAR_EDICTS: c_int = 48;
const U_MOREBITS: c_int = 1 << 0;
const U_ORIGIN1: c_int = 1 << 1;
const U_ANGLE1: c_int = 1 << 8;
const U_ANGLE2: c_int = 1 << 4;
const U_ANGLE3: c_int = 1 << 9;
const U_NOLERP: c_int = 1 << 5;
const U_FRAME: c_int = 1 << 6;
const U_SIGNAL: c_int = 1 << 7;
const U_MODEL: c_int = 1 << 10;
const U_CLEAR_ENT: c_int = 1 << 11;
const U_LONGENTITY: c_int = 1 << 14;
const U_MOREBITS2: c_int = 1 << 15;
const U_SKIN: c_int = 1 << 16;
const U_EFFECTS: c_int = 1 << 17;
const U_SCALE: c_int = 1 << 18;
const U_COLORMAP: c_int = 1 << 19;
const U_ALPHA: c_int = 1 << 20;

// Opcode, count byte and at most one short per cleared entity.
const TRAILER_RESERVE: c_int = 2 + 2 * MAX_CLEAR_EDICTS_PER_MSG;

// The reference-frame replay checks these against the Hexen II headers.
macro_rules! accessor {
    ($name:ident, $e:expr) => {
        #[no_mangle]
        pub extern "C" fn $name() -> usize {
            $e
        }
    };
}
accessor!(SvMainEnts_EntityState_sizeof, core::mem::size_of::<EntityState>());
accessor!(SvMainEnts_EntityState_offsetof_modelindex, core::mem::offset_of!(EntityState, modelindex));
accessor!(SvMainEnts_EntityState_offsetof_alpha, core::mem::offset_of!(EntityState, alpha));
accessor!(SvMainEnts_EntityState_offsetof_clear_count, core::mem::offset_of!(EntityState, clear_count));
accessor!(SvMainEnts_EntityState2_sizeof, core::mem::size_of::<EntityState2>());
accessor!(SvMainEnts_EntityState2_offsetof_index, core::mem::offset_of!(EntityState2, index));
accessor!(SvMainEnts_EntityState2_offsetof_origin, core::mem::offset_of!(EntityState2, origin));
accessor!(SvMainEnts_EntityState2_offsetof_modelindex, core::mem::offset_of!(EntityState2, modelindex));
accessor!(SvMainEnts_EntityState2_offsetof_alpha, core::mem::offset_of!(EntityState2, alpha));
accessor!(SvMainEnts_ClientFrames_sizeof, core::mem::size_of::<ClientFrames>());
accessor!(SvMainEnts_ClientFrames_offsetof_count, core::mem::offset_of!(ClientFrames, count));
accessor!(SvMainEnts_ClientState2_sizeof, core::mem::size_of::<ClientState2>());

/// printsys.h: Con_Printf is _PRINT_NORMAL, Con_DPrintf _PRINT_DEVEL.
const PRINT_NORMAL: c_uint = 0;
const PRINT_DEVEL: c_uint = 2;

#[cfg(feature = "sv_main_connect")]
use crate::sv_main_connect::SV_ModelIndex;
#[cfg(not(feature = "sv_main_connect"))]
extern "C" {
    fn SV_ModelIndex(name: *const c_char) -> c_int;
}

extern "C" {
    static SvMain_ModelNumleafs: usize;

    fn EDICT_NUM(n: c_int) -> *mut u8;
    fn Mod_LeafPVS(leaf: *mut u8, model: *mut u8) -> *mut u8;
    fn GetEdictFieldValue(ed: *mut u8, field: *const c_char) -> *mut f32;
    fn PR_GetString(num: c_int) -> *const c_char;
    fn strlen(s: *const c_char) -> usize;
    fn sqrt(x: f64) -> f64;
    fn CON_Printf(flags: c_uint, fmt: *const c_char, ...);
    fn Host_Error(error: *const c_char, ...) -> !;
}

/// A float stored to a byte or char: the low byte of the int conversion.
#[inline(always)]
fn f2b(f: f32) -> u8 {
    cvt_c(f) as u8
}

// --- the fat PVS ------------------------------------------------------------

#[path = "sv_fat_pvs.rs"]
mod visibility;

// The frozen replay seeds and compares the untouched tail as well as the row.
#[cfg_attr(not(feature = "engine_storage"), export_name = "h2_replay_pvs")]
static mut FAT_PVS: [u8; visibility::CAPACITY] = [0; visibility::CAPACITY];


/// SV_FatPVS: the inclusive OR of the PVS of all leafs within 8 units of
/// `org`.
unsafe fn fat_pvs(org: &[f32; 3]) -> *mut u8 {
    let world = sv.map.worldmodel.cast::<u8>();
    let numleafs = *world.add(SvMain_ModelNumleafs).cast::<c_int>();
    let n = numleafs.wrapping_add(31) >> 3;
    if n as usize > visibility::CAPACITY {
        Host_Error(
            c"SV_FatPVS: %i fat PVS bytes, more than the %i there is room for".as_ptr(),
            n,
            visibility::CAPACITY as c_int,
        );
    }
    let fat = core::slice::from_raw_parts_mut((&raw mut FAT_PVS).cast(), n as usize);
    visibility::fill(org.as_ptr(), world, CONTENTS_SOLID, fat);
    fat.as_mut_ptr()
}

// --- sizes and priorities ---------------------------------------------------

/// SV_EntityUpdateSize: the exact size of the update the writer below emits
/// for `bits`.  Kept in step with that write block.
fn entity_update_size(bits: c_int, js: bool) -> c_int {
    let angle_bytes = if js { 4 } else { 1 };
    let mut len = 1; // bits | U_SIGNAL
    if bits & U_MOREBITS != 0 {
        len += 1;
    }
    if bits & U_MOREBITS2 != 0 {
        len += 1;
    }
    len += if bits & U_LONGENTITY != 0 { 2 } else { 1 }; // entity number

    let fields: [(c_int, c_int); 13] = [
        (U_MODEL, 2),
        (U_FRAME, 1),
        (U_COLORMAP, 1),
        (U_SKIN, 2), // skin + drawflags
        (U_EFFECTS, 1),
        (U_ORIGIN1, 2),
        (U_ANGLE1, angle_bytes),
        (U_ORIGIN1 << 1, 2), // U_ORIGIN2
        (U_ANGLE2, angle_bytes),
        (U_ORIGIN1 << 2, 2), // U_ORIGIN3
        (U_ANGLE3, angle_bytes),
        (U_SCALE, 2), // scale + abslight
        (U_ALPHA, 1), // bit 20: either alpha or jsHexen2's deadline
    ];
    for (bit, n) in fields {
        if bits & bit != 0 {
            len += n;
        }
    }
    len
}

/// SV_EntityPriority: Ironwail's key, the scaled fourth root of the squared
/// distance from `org` to the box over the box's squared diagonal.  Lower
/// is more important; the client's own entity is 0.
unsafe fn entity_priority(ent: *mut Edict, org: &[f32; 3], is_clent: bool) -> c_int {
    if is_clent {
        return 0;
    }
    let absmin = &(*ent).v.absmin;
    let absmax = &(*ent).v.absmax;
    let mut dist: f32 = 0.0;
    let mut size: f32 = 0.0;
    for i in 0..3 {
        // CLAMP(absmin, org, absmax)
        let x = org[i];
        let c = if x < absmin[i] {
            absmin[i]
        } else if x > absmax[i] {
            absmax[i]
        } else {
            x
        };
        let mut delta = c - org[i];
        dist += delta * delta;
        delta = absmax[i] - absmin[i];
        size += delta * delta;
    }

    if size < 1.0 {
        size = 1.0;
    }

    dist = (8.0f64 * sqrt(sqrt((dist / size) as f64))) as f32;
    // `!(dist < NETSORT_BINS - 1`, and not `dist >= NETSORT_BINS - 1`: the
    // two are equal for every number, and differ for a NaN, which is what
    // this test is for.  A NaN box (QuakeC's setorigin on 0/0, or
    // absmax - absmin of two infinities) leaves the key NaN, and (int) of
    // one is INT_MIN, which the measuring pass writes binbytes[INT_MIN]
    // with, far below the array: sv_main.c died there.  The entity becomes
    // the least important in the frame instead.  See the header.
    if !(dist < (NETSORT_BINS - 1) as f32) {
        return NETSORT_BINS - 1;
    }
    cvt_c(dist)
}

// --- the entity updates -----------------------------------------------------

// Raw indexing, as the C indexes: frames[] and states[] by values the frame
// state carries, which a Rust bounds check would turn into an abort where
// the C reads or writes past the array.  Both writers stay under
// MAX_CLIENT_STATES -- they break when bcount reaches it -- so a mutated
// `states[i]` (the checked form) is the same address and equivalent.
#[inline(always)]
unsafe fn frame(state: *mut ClientState2, i: usize) -> *mut ClientFrames {
    (&raw mut (*state).frames).cast::<ClientFrames>().add(i)
}

#[inline(always)]
unsafe fn st(frames: *mut ClientFrames, i: usize) -> *mut EntityState2 {
    (&raw mut (*frames).states).cast::<EntityState2>().add(i)
}

// Frames start zeroed. The writer appends at bcount and can back up one
// slot when it sheds a new entity. Thus states[count] can hold that last
// candidate, but everything beyond it is still zero. Preserve even that
// slot when copying a frame, without moving all 8192 entries every tick.
fn frame_extent(count: c_int) -> usize {
    (count as usize + 1).min(MAX_CLIENT_STATES)
}

/// SV_PrepareClientEntities.
#[no_mangle]
pub unsafe extern "C" fn SV_PrepareClientEntities(client: *mut ServerClient, clent: *mut Edict, msg: *mut SizeBufC) {
    let w = facts();
    let js = js_protocol19();
    let now = if js { sv.time } else { 0.0 };
    // jsHexen2 has a smaller reference-frame array. Its updates can
    // also be nine bytes larger (three floats instead of three bytes).
    let state_limit = if js { 150 } else { MAX_CLIENT_STATES as c_int };
    let max_update = NETSORT_MAX_UPDATE + if js { 9 } else { 0 };

    let mut remove_list: [i16; MAX_CLIENT_STATES] = [0; MAX_CLIENT_STATES];
    let mut binbytes: [c_int; NETSORT_BINS as usize];
    let mut build_ent: EntityState2 = ZERO_STATE2;
    let mut scratch_ref_store: EntityState2 = ZERO_STATE2;
    let mut scratch_set: EntityState2 = ZERO_STATE2;
    let scratch_ref: *mut EntityState2 = &raw mut scratch_ref_store;
    let mut new_name = [0u8; MAX_QPATH];
    let mut trailer_reserve = TRAILER_RESERVE;

    let client_num = client.offset_from(svs.clients) as usize;
    let state = sv.map.states.add(client_num);
    let reference: *mut ClientFrames = frame(state, 0);

    let current_frame = &raw mut (*client).current_frame;
    let last_frame = &raw mut (*client).last_frame;
    let current_sequence = &raw mut (*client).current_sequence;
    let last_sequence = &raw mut (*client).last_sequence;
    let max_frames_1 = (MAX_FRAMES + 1) as c_int;

    if *last_sequence != *current_sequence {
        // Old sequence
        *current_frame = (*current_frame).wrapping_add(1);
        if *current_frame as c_int > max_frames_1 {
            *current_frame = max_frames_1 as u8;
        }
    } else if *last_frame == CLIENT_FRAME_INIT || *last_frame == 0 || *last_frame as c_int == max_frames_1 {
        // Reference expired in current sequence
        *current_frame = 1;
        *current_sequence = (*current_sequence).wrapping_add(1);
    } else if *last_frame >= 1 && *last_frame <= *current_frame {
        // Promote the acknowledged frame before reusing its storage. If
        // the reference shrinks, clear only the part left over from it.
        let ack = frame(state, *last_frame as usize);
        let n = frame_extent((*ack).count);
        let old = frame_extent((*reference).count);
        core::ptr::copy_nonoverlapping(st(ack, 0), st(reference, 0), n);
        if old > n {
            core::ptr::write_bytes(st(reference, n), 0, old - n);
        }
        (*reference).count = (*ack).count;

        let mut i: c_int = 0;
        while i < (*reference).count {
            let rs = st(reference, i as usize);
            if ((*rs).flags as c_int) & ENT_CLEARED != 0 {
                let e = (*rs).index as c_int;
                let ent = EDICT_NUM(e).cast::<Edict>();
                let cc = (&raw mut (*ent).baseline.clear_count).cast::<u8>().add(client_num);
                if (*cc as c_int) < CLEAR_LIMIT {
                    *cc = (*cc).wrapping_add(1);
                } else if *cc as c_int == CLEAR_LIMIT {
                    *cc = 3;
                    (*rs).flags &= !(ENT_CLEARED as u8);
                }
            }
            i += 1;
        }
        *current_frame = 1;
        *current_sequence = (*current_sequence).wrapping_add(1);
    } else {
        // Normal frame advance
        *current_frame = (*current_frame).wrapping_add(1);
        if *current_frame as c_int > max_frames_1 {
            *current_frame = max_frames_1 as u8;
        }
    }

    let seq = *current_sequence as c_int;
    let due = |interval: c_int| interval != 0 && seq % interval == 0;
    let do_player = due(sv_update_player.integer);
    let do_monsters = due(sv_update_monsters.integer);
    let do_missiles = due(sv_update_missiles.integer);
    let do_misc = due(sv_update_misc.integer);

    let build: *mut ClientFrames = frame(state, *current_frame as usize);
    core::ptr::write_bytes(st(build, 0), 0, frame_extent((*build).count));
    (*build).count = 0;
    *last_frame = CLIENT_FRAME_RESET;

    MSG_WriteByte(msg, SVC_REFERENCE);
    MSG_WriteByte(msg, *current_frame as c_int);
    MSG_WriteByte(msg, *current_sequence as c_int);

    // find the client's PVS
    let mut org = [0.0f32; 3];
    // Snapshot generation does not run gamecode. Both the sizing and
    // writing passes walk the same edict allocation and active range.
    let edicts = sv.map.edicts;
    let stride = crate::server_client_h2::pr_edict_size as usize;
    let count = sv.map.num_edicts;
    let cameramode = (*clent).v.cameramode;
    if cameramode != 0 {
        let cam = edicts.byte_offset(cameramode as isize);
        org = (*cam).v.origin;
    } else {
        let o = &(*clent).v.origin;
        let vo = &(*clent).v.view_ofs;
        for i in 0..3 {
            org[i] = o[i] + vo[i];
        }
    }

    let pvs = fat_pvs(&org);

    // sv_netsort: see the C original.  Measuring is skipped when the frame
    // cannot overflow even if every edict sent its largest update.
    let mut netsort_cutoff: c_int = NETSORT_BINS;
    let mut measuring = sv_netsort.integer != 0
        && (*msg).cursize + count * max_update + TRAILER_RESERVE > (*msg).maxsize;

    let mut num_to_remove: i16;
    let mut num_deferred: c_int;
    let mut num_shed: c_int;
    let mut num_sorted: c_int;
    let mut shed_nearest: c_int;
    let mut bcount: c_int;

    'restart: loop {
        num_to_remove = 0;
        num_deferred = 0;
        num_shed = 0;
        num_sorted = 0;
        shed_nearest = NETSORT_BINS;
        let mut position: c_int = 0;
        bcount = 0;
        let mut cursize = (*msg).cursize;
        binbytes = [0; NETSORT_BINS as usize];

        // send over all entities (except the client) that touch the pvs
        for e in 1..count {
            if bcount >= state_limit {
                break;
            }
            let ent = edicts.byte_add(e as usize * stride);

            let mut do_remove = false;
            // don't send if flagged for NODRAW and there are no lighting effects
            if (*ent).v.effects == EF_NODRAW as f32 {
                do_remove = true;
            } else if ent != clent {
                // clent is ALWAYS sent; ignore ents without visible models
                if (*ent).v.modelindex == 0.0 || *PR_GetString((*ent).v.model) == 0 {
                    do_remove = true;
                } else {
                    let num_leafs = (*ent).num_leafs;
                    // A full list may have overflowed: send without probing the PVS.
                    do_remove = num_leafs < w.max_ent_leafs && !visibility::touches_pvs(ent.cast(), pvs);
                }
            }

            // skipA:
            let mut ignore_ent = false;
            let flagtest = cvt_c_long((*ent).v.flags);
            if !do_remove {
                let mt = (*ent).v.movetype;
                if flagtest & FL_CLIENT as c_long != 0 {
                    if !do_player {
                        ignore_ent = true;
                    }
                } else if flagtest & w.fl_monster as c_long != 0 {
                    if !do_monsters {
                        ignore_ent = true;
                    }
                } else if mt == MOVETYPE_FLYMISSILE as f32
                    || mt == MOVETYPE_BOUNCEMISSILE as f32
                    || mt == MOVETYPE_BOUNCE as f32
                {
                    if !do_missiles {
                        ignore_ent = true;
                    }
                } else if !do_misc {
                    ignore_ent = true;
                }
            }

            let mut bits: c_int = 0;

            while position < (*reference).count && e > (*st(reference, position as usize)).index as c_int {
                position += 1;
            }

            let ref_ent: *mut EntityState2;
            let found_in_list: bool;
            if position < (*reference).count && (*st(reference, position as usize)).index as c_int == e {
                found_in_list = true;
                if do_remove {
                    if (num_to_remove as c_int) < MAX_CLEAR_EDICTS_PER_MSG {
                        remove_list[num_to_remove as usize] = e as i16;
                        num_to_remove += 1;
                        continue;
                    }
                    // Remove list full: keep it in the build list as if
                    // ignored, so a later message removes it.
                    num_deferred += 1;
                    ignore_ent = true;
                }
                let r = st(reference, position as usize);
                if measuring {
                    // off a copy: measuring must not rewrite the reference
                    *scratch_ref = *r;
                    ref_ent = scratch_ref;
                } else {
                    ref_ent = r;
                }
            } else {
                if do_remove || ignore_ent {
                    continue;
                }

                let b = &(*ent).baseline;
                build_ent.index = e as i16;
                build_ent.origin = b.origin;
                build_ent.angles = b.angles;
                build_ent.modelindex = b.modelindex;
                build_ent.frame = b.frame;
                build_ent.colormap = b.colormap;
                build_ent.skin = b.skin;
                build_ent.effects = b.effects;
                build_ent.scale = b.scale;
                build_ent.drawflags = b.drawflags;
                build_ent.abslight = b.abslight;
                build_ent.alpha = b.alpha;
                // Zero, as the C's is: there build_ent is uninitialised stack,
                // and this is the line that makes the entry the C records
                // zero.  Here the value is ZERO_STATE2 at the top and
                // nothing writes its flags, so dropping the line changes
                // nothing -- a mutant that drops it is equivalent, and was
                // left alive on purpose (see the PR's mutant run).
                build_ent.flags = 0;
                ref_ent = &raw mut build_ent;

                found_in_list = false;
            }

            // the reference entry before the ENT_CLEARED reset rewrites it
            let saved_ref = *ref_ent;

            let set_ent: *mut EntityState2 = if measuring {
                &raw mut scratch_set
            } else {
                st(build, bcount as usize)
            };
            bcount += 1;
            let clear_count = clear_count_now(ent, client_num);
            if clear_count < CLEAR_LIMIT {
                *ref_ent = ZERO_STATE2;
                (*ref_ent).index = e as i16;
            }
            *set_ent = *ref_ent;

            if ignore_ent {
                continue;
            }

            // send an update
            let origin = &(*ent).v.origin;
            for i in 0..3 {
                let miss = origin[i] - (*ref_ent).origin[i];
                if (miss as f64) < -0.1 || miss as f64 > 0.1 {
                    bits |= U_ORIGIN1 << i;
                    (*set_ent).origin[i] = origin[i];
                }
            }

            let angles = &(*ent).v.angles;
            if angles[0] != (*ref_ent).angles[0] {
                bits |= U_ANGLE1;
                (*set_ent).angles[0] = angles[0];
            }
            if angles[1] != (*ref_ent).angles[1] {
                bits |= U_ANGLE2;
                (*set_ent).angles[1] = angles[1];
            }
            if angles[2] != (*ref_ent).angles[2] {
                bits |= U_ANGLE3;
                (*set_ent).angles[2] = angles[2];
            }

            if (*ent).v.movetype == MOVETYPE_STEP as f32 {
                bits |= U_NOLERP; // don't mess up the step animation
            }

            let colormap = (*ent).v.colormap;
            if (*ref_ent).colormap as f32 != colormap {
                bits |= U_COLORMAP;
                (*set_ent).colormap = f2b(colormap);
            }

            let skin = (*ent).v.skin;
            let drawflags = (*ent).v.drawflags;
            if (*ref_ent).skin as f32 != skin || (*ref_ent).drawflags as f32 != drawflags {
                bits |= U_SKIN;
                (*set_ent).skin = f2b(skin);
                (*set_ent).drawflags = f2b(drawflags);
            }

            let frame = (*ent).v.frame;
            if (*ref_ent).frame as f32 != frame {
                bits |= U_FRAME;
                (*set_ent).frame = f2b(frame);
            }

            let effects = (*ent).v.effects;
            if (*ref_ent).effects as f32 != effects {
                bits |= U_EFFECTS;
                (*set_ent).effects = f2b(effects);
            }

            if (flagtest as u64) & (FLAGS_INVALID as u64) != 0 {
                Host_Error(
                    c"Invalid flags setting for class %s".as_ptr(),
                    PR_GetString((*ent).v.classname),
                );
            }

            let mut temp_index = cvt_c((*ent).v.modelindex);
            let model = (*ent).v.model;
            if (cvt_c((*ent).v.flags) & FL_CLASS_DEPENDENT) != 0 && model != 0 {
                // strcpy into a MAX_QPATH buffer; see the header on the
                // departure for names the C overflows with
                let name = PR_GetString(model);
                let cap = new_name.len() - 1;
                let len = strlen(name).min(cap);
                core::ptr::copy_nonoverlapping(name.cast::<u8>(), new_name.as_mut_ptr(), len);
                new_name[len] = 0;
                if len >= 5 {
                    let pc = (*client).playerclass;
                    new_name[len - 5] = f2b(pc + 48.0);
                }
                temp_index = SV_ModelIndex(new_name.as_ptr().cast::<c_char>());
            }

            if (*ref_ent).modelindex as c_int != temp_index {
                bits |= U_MODEL;
                (*set_ent).modelindex = temp_index as i16;
            }

            let scale = percent_byte((*ent).v.scale);
            let abslight = light_byte((*ent).v.abslight);
            if (*ref_ent).scale as c_int != scale || (*ref_ent).abslight as c_int != abslight {
                bits |= U_SCALE;
                (*set_ent).scale = scale as u8;
                (*set_ent).abslight = abslight as u8;
            }

            // Bit 20 has two mutually exclusive layouts. The deadline is
            // per update, not part of the reference frame's alpha state.
            if js && (*ent).sendinterval != 0 {
                bits |= U_ALPHA;
            } else if sv_protocol >= crate::server_client_h2::PROTOCOL_HEXENWAIL_1 {
                let val = GetEdictFieldValue(ent.cast(), c"alpha".as_ptr());
                let newalpha = if val.is_null() {
                    ENTALPHA_DEFAULT as u8
                } else {
                    entalpha_encode(ENTALPHA_DEFAULT, *val)
                };
                if (*ref_ent).alpha != newalpha {
                    bits |= U_ALPHA;
                    (*set_ent).alpha = newalpha;
                }
            }

            if clear_count_now(ent, client_num) < CLEAR_LIMIT {
                bits |= U_CLEAR_ENT;
                (*set_ent).flags |= ENT_CLEARED as u8;
            }

            if bits == 0 && found_in_list {
                continue;
            }

            if e >= 256 {
                bits |= U_LONGENTITY;
            }
            if bits >= 256 {
                bits |= U_MOREBITS;
            }
            // 65535 is unreachable, so this test and `bits >= 65535' agree
            // on every value the code can build: the lowest bit that can
            // push `bits` past 65536 is U_SKIN (1 << 16), and with it clear
            // the most the rest can make is U_MOREBITS | U_ORIGIN1..3 |
            // U_ANGLE1..3 | U_NOLERP | U_FRAME | U_MODEL | U_CLEAR_ENT |
            // U_LONGENTITY = 20351.  U_ENT_OFF (1 << 13) is HexenWorld's and
            // this code never sets it.  Its mutant survives for that reason.
            if bits >= 65536 {
                bits |= U_MOREBITS2;
            }

            let bytes = entity_update_size(bits, js);

            // only worth the square roots when it can change the outcome
            let prio = if measuring || netsort_cutoff < NETSORT_BINS {
                entity_priority(ent, &org, ent == clent)
            } else {
                0
            };

            if measuring {
                // Total the demand; do not truncate it.  A NaN box used to
                // make prio INT_MIN (cvt_c), which sv_main.c wrote through,
                // far outside binbytes[], and died there.  entity_priority's
                // `!(dist < (NETSORT_BINS - 1) as f32)` guard takes a
                // non-finite key as the least important bin instead, so
                // prio is always in [0, NETSORT_BINS) and this indexes
                // safely (#471).
                binbytes[prio as usize] += bytes;
                continue;
            }

            // The size guard and the netsort cutoff: shed the entity, and
            // undo its build->states[] bookkeeping (see the C original).
            if prio >= netsort_cutoff || cursize + bytes + trailer_reserve > (*msg).maxsize {
                *ref_ent = saved_ref;
                num_shed += 1;
                if prio >= netsort_cutoff {
                    num_sorted += 1;
                }
                if prio < shed_nearest {
                    shed_nearest = prio;
                }

                if !found_in_list {
                    bcount -= 1;
                    continue;
                }

                *set_ent = saved_ref;
                // no U_CLEAR_ENT went out
                (*set_ent).flags &= !(ENT_CLEARED as u8);

                continue;
            }

            // write the message
            MSG_WriteByte(msg, bits | U_SIGNAL);

            if bits & U_MOREBITS != 0 {
                MSG_WriteByte(msg, bits >> 8);
            }
            if bits & U_MOREBITS2 != 0 {
                MSG_WriteByte(msg, bits >> 16);
            }

            if bits & U_LONGENTITY != 0 {
                MSG_WriteShort(msg, e);
            } else {
                MSG_WriteByte(msg, e);
            }

            if bits & U_MODEL != 0 {
                MSG_WriteShort(msg, temp_index);
            }
            if bits & U_FRAME != 0 {
                MSG_WriteByte(msg, cvt_c((*ent).v.frame));
            }
            if bits & U_COLORMAP != 0 {
                MSG_WriteByte(msg, cvt_c((*ent).v.colormap));
            }
            if bits & U_SKIN != 0 {
                // skin and drawflags
                MSG_WriteByte(msg, cvt_c((*ent).v.skin));
                MSG_WriteByte(msg, cvt_c((*ent).v.drawflags));
            }
            if bits & U_EFFECTS != 0 {
                MSG_WriteByte(msg, cvt_c((*ent).v.effects));
            }
            if bits & U_ORIGIN1 != 0 {
                MSG_WriteCoord(msg, origin[0]);
            }
            if bits & U_ANGLE1 != 0 {
                write_angle(msg, angles[0], js);
            }
            if bits & (U_ORIGIN1 << 1) != 0 {
                MSG_WriteCoord(msg, origin[1]);
            }
            if bits & U_ANGLE2 != 0 {
                write_angle(msg, angles[1], js);
            }
            if bits & (U_ORIGIN1 << 2) != 0 {
                MSG_WriteCoord(msg, origin[2]);
            }
            if bits & U_ANGLE3 != 0 {
                write_angle(msg, angles[2], js);
            }
            if js && bits & U_ALPHA != 0 {
                // Round the remaining server time, saturating rather than
                // wrapping an expired or rescheduled think around a byte.
                let remaining = (*ent).v.nextthink as f64 - now;
                MSG_WriteByte(msg, (remaining * 255.0 + 0.5) as u8 as c_int);
            }
            if bits & U_SCALE != 0 {
                MSG_WriteByte(msg, scale);
                MSG_WriteByte(msg, abslight);
            }
            if !js && bits & U_ALPHA != 0 {
                MSG_WriteByte(msg, (*set_ent).alpha as c_int);
            }

            // resync rather than add
            cursize = (*msg).cursize;
        }

        if measuring {
            // The measuring pass made the write pass's removal decisions,
            // so the trailer's size is known exactly.  GitHub #82.
            trailer_reserve = 2 + 2 * num_to_remove as c_int;
            let budget = (*msg).maxsize - trailer_reserve - (*msg).cursize;

            // the number of whole bins that fit.  `total` is read nowhere
            // past this loop: adding the bin a pass too early moves nothing
            // but `total` itself, which is why the mutant that does it is
            // equivalent and was left alive (the PR's mutant run).
            let mut total: c_int = 0;
            netsort_cutoff = 0;
            while netsort_cutoff < NETSORT_BINS {
                if total + binbytes[netsort_cutoff as usize] > budget {
                    break;
                }
                total += binbytes[netsort_cutoff as usize];
                netsort_cutoff += 1;
            }

            // admit the nearest bin even when it alone does not fit
            if netsort_cutoff == 0 {
                netsort_cutoff = 1;
            }

            measuring = false;
            continue 'restart;
        }
        break;
    }

    (*build).count = bcount;

    // the count goes out as a byte
    if num_to_remove as c_int > MAX_CLEAR_EDICTS_PER_MSG {
        num_to_remove = MAX_CLEAR_EDICTS_PER_MSG as i16;
    }

    if (*msg).cursize + 2 + 2 * num_to_remove as c_int > (*msg).maxsize {
        CON_Printf(
            PRINT_NORMAL,
            c"%s: removal trailer (%d) exceeds measured reserve (%d)\n".as_ptr(),
            c"SV_PrepareClientEntities".as_ptr(),
            2 + 2 * num_to_remove as c_int,
            trailer_reserve,
        );
        num_to_remove = (((*msg).maxsize - (*msg).cursize - 2) / 2) as i16;
        if num_to_remove < 0 {
            num_to_remove = 0;
        }
    }

    if num_deferred != 0 {
        CON_Printf(
            PRINT_DEVEL,
            c"%s: remove list full, %d edict(s) deferred\n".as_ptr(),
            c"SV_PrepareClientEntities".as_ptr(),
            num_deferred,
        );
    }

    if num_shed != 0 {
        CON_Printf(
            PRINT_DEVEL,
            c"%s: datagram full at %d/%d bytes, %d edict(s) shed (%d by netsort, cutoff bin %d), nearest shed bin %d\n"
                .as_ptr(),
            c"SV_PrepareClientEntities".as_ptr(),
            (*msg).cursize,
            (*msg).maxsize,
            num_shed,
            num_sorted,
            netsort_cutoff,
            shed_nearest,
        );
    }

    MSG_WriteByte(msg, SVC_CLEAR_EDICTS);
    MSG_WriteByte(msg, num_to_remove as c_int);
    for i in 0..num_to_remove.max(0) as usize {
        MSG_WriteShort(msg, remove_list[i] as c_int);
    }
}

/// `ent->baseline.ClearCount[client_num]`, read where the C reads it.
#[inline(always)]
unsafe fn clear_count_now(ent: *mut Edict, client_num: usize) -> c_int {
    *(&raw const (*ent).baseline.clear_count).cast::<u8>().add(client_num) as c_int
}

/// SV_CleanupEnts: the muzzle flash lasts one frame.
#[no_mangle]
pub unsafe extern "C" fn SV_CleanupEnts() {
    let edicts = sv.map.edicts;
    let stride = crate::server_client_h2::pr_edict_size as usize;
    for e in 1..sv.map.num_edicts {
        let ent = edicts.byte_add(e as usize * stride);
        let effects = &raw mut (*ent).v.effects;
        *effects = (cvt_c(*effects) & !EF_MUZZLEFLASH) as f32;
    }
}
