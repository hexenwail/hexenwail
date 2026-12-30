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

#![deny(unsafe_op_in_unsafe_fn)]

use crate::sv_settings_h2::{sv_netsort, sv_update_misc, sv_update_missiles, sv_update_monsters, sv_update_player};
use crate::server_client_h2::{sv, sv_protocol, svs, ServerClient};
use core::ffi::{c_char, c_int, c_long, c_uint};

use crate::msg_io::{MSG_WriteByte, MSG_WriteCoord, MSG_WriteShort};
use crate::sv_main_sound::js_protocol19;
use crate::server_client_h2::write_angle;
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

use crate::server_client_h2::{PRINT_DEVEL, PRINT_NORMAL};

#[cfg(feature = "sv_main_connect")]
use crate::sv_main_connect::SV_ModelIndex;
#[cfg(not(feature = "sv_main_connect"))]
extern "C" {
    fn SV_ModelIndex(name: *const c_char) -> c_int;
}

extern "C" {
    fn EDICT_NUM(n: c_int) -> *mut u8;
    fn Mod_LeafPVS(leaf: *mut u8, model: *mut u8) -> *mut u8;
    fn GetEdictFieldValue(ed: *mut u8, field: *const c_char) -> *mut f32;
    fn PR_GetString(num: c_int) -> *const c_char;
    fn strlen(s: *const c_char) -> usize;
    fn sqrt(x: f64) -> f64;
    fn CON_Printf(flags: c_uint, fmt: *const c_char, ...);
    fn Host_Error(error: *const c_char, ...) -> !;
}

use update::{entity_priority, entity_update_size, frame_extent};

// --- the fat PVS ------------------------------------------------------------

#[path = "sv_fat_pvs.rs"]
mod visibility;

// The frozen replay seeds and compares the untouched tail as well as the row.
#[cfg_attr(not(feature = "engine_storage"), export_name = "h2_replay_pvs")]
static mut FAT_PVS: [u8; visibility::CAPACITY] = [0; visibility::CAPACITY];

/// SV_FatPVS: the inclusive OR of the PVS of all leafs within 8 units of
/// `org`.
///
/// # Safety
/// The live server owns the PVS scratch row and has a loaded BSP whose
/// nodes, planes and decompressed leaf rows match the linked model target.
unsafe fn fat_pvs(org: &[f32; 3]) -> *mut u8 {
    // SAFETY: The active map provides a world model in this target's layout.
    let world = unsafe { sv.map.worldmodel.cast::<u8>() };
    // SAFETY: Read the leaf count from that model before walking its BSP.
    let numleafs = unsafe { crate::sv_model_h2::numleafs(world) };
    // SAFETY: This snapshot owns the scratch row; org is one complete vec3.
    unsafe { visibility::build(org.as_ptr(), world, numleafs, CONTENTS_SOLID, Host_Error) }
}

// --- sizes and priorities ---------------------------------------------------

mod update {
    #![forbid(unsafe_code)]

    use super::*;
    use crate::edict_h2::EntVars;

    /// A float stored to a byte or char: the low byte of the int conversion.
    #[inline(always)]
    fn f2b(f: f32) -> u8 {
        cvt_c(f) as u8
    }

    /// SV_EntityUpdateSize: the exact size of the update the writer below emits
    /// for `bits`.  Kept in step with that write block.
    pub(super) fn entity_update_size(bits: c_int, js: bool) -> c_int {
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
    pub(super) fn entity_priority(
        absmin: &[f32; 3], absmax: &[f32; 3], org: &[f32; 3],
        sqrt: impl Fn(f64) -> f64,
    ) -> c_int {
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

    // Frames start zeroed. The writer appends at bcount and can back up one
    // slot when it sheds a new entity. Thus states[count] can hold that last
    // candidate, but everything beyond it is still zero. Preserve even that
    // slot when copying a frame, without moving all 8192 entries every tick.
    pub(super) fn frame_extent(count: c_int) -> usize {
        (count as usize + 1).min(MAX_CLIENT_STATES)
    }

    pub(super) enum Advance {
        Next(u8),
        Restart,
        Promote,
    }

    pub(super) fn advance(frame: u8, ack: u8, same_sequence: bool) -> Advance {
        let end = (MAX_FRAMES + 1) as u8;
        if same_sequence {
            if ack == CLIENT_FRAME_INIT || ack == 0 || ack == end {
                return Advance::Restart;
            }
            if ack <= frame {
                return Advance::Promote;
            }
        }
        Advance::Next(frame.wrapping_add(1).min(end))
    }

    pub(super) struct Schedule {
        player: bool,
        monsters: bool,
        missiles: bool,
        misc: bool,
    }

    impl Schedule {
        pub(super) fn new(sequence: u8, intervals: [c_int; 4]) -> Self {
            let [player, monsters, missiles, misc] = intervals.map(|interval| {
                interval != 0 && sequence as c_int % interval == 0
            });
            Self { player, monsters, missiles, misc }
        }

        pub(super) fn due(&self, flags: c_long, monster: c_int, mt: f32) -> bool {
            if flags & FL_CLIENT as c_long != 0 {
                self.player
            } else if flags & monster as c_long != 0 {
                self.monsters
            } else if mt == MOVETYPE_FLYMISSILE as f32 || mt == MOVETYPE_BOUNCEMISSILE as f32
                || mt == MOVETYPE_BOUNCE as f32
            {
                self.missiles
            } else {
                self.misc
            }
        }
    }

    pub(super) fn baseline(e: c_int, b: &EntityState) -> EntityState2 {
        EntityState2 {
            index: e as i16, flags: 0, origin: b.origin, angles: b.angles,
            modelindex: b.modelindex, frame: b.frame, colormap: b.colormap,
            skin: b.skin, effects: b.effects, scale: b.scale, drawflags: b.drawflags,
            abslight: b.abslight, alpha: b.alpha,
        }
    }

    // `state` starts as the reference (possibly reset for ENT_CLEARED).
    pub(super) fn delta(v: &EntVars, state: &mut EntityState2) -> c_int {
        let mut bits = 0;
        let origin = &v.origin;
        for i in 0..3 {
            let miss = origin[i] - state.origin[i];
            if (miss as f64) < -0.1 || miss as f64 > 0.1 {
                bits |= U_ORIGIN1 << i;
                state.origin[i] = origin[i];
            }
        }

        let angles = &v.angles;
        if angles[0] != state.angles[0] {
            bits |= U_ANGLE1;
            state.angles[0] = angles[0];
        }
        if angles[1] != state.angles[1] {
            bits |= U_ANGLE2;
            state.angles[1] = angles[1];
        }
        if angles[2] != state.angles[2] {
            bits |= U_ANGLE3;
            state.angles[2] = angles[2];
        }

        if v.movetype == MOVETYPE_STEP as f32 {
            bits |= U_NOLERP; // don't mess up the step animation
        }

        let colormap = v.colormap;
        if state.colormap as f32 != colormap {
            bits |= U_COLORMAP;
            state.colormap = f2b(colormap);
        }

        let skin = v.skin;
        let drawflags = v.drawflags;
        if state.skin as f32 != skin || state.drawflags as f32 != drawflags {
            bits |= U_SKIN;
            state.skin = f2b(skin);
            state.drawflags = f2b(drawflags);
        }

        let frame = v.frame;
        if state.frame as f32 != frame {
            bits |= U_FRAME;
            state.frame = f2b(frame);
        }

        let effects = v.effects;
        if state.effects as f32 != effects {
            bits |= U_EFFECTS;
            state.effects = f2b(effects);
        }
        bits
    }

    pub(super) fn appearance(state: &mut EntityState2, temp_index: c_int, scale: c_int, abslight: c_int) -> c_int {
        let mut bits = 0;
        if state.modelindex as c_int != temp_index {
            bits |= U_MODEL;
            state.modelindex = temp_index as i16;
        }
        if state.scale as c_int != scale || state.abslight as c_int != abslight {
            bits |= U_SCALE;
            state.scale = scale as u8;
            state.abslight = abslight as u8;
        }
        bits
    }

    pub(super) fn header(mut bits: c_int, e: c_int) -> c_int {
        if e >= 256 {
            bits |= U_LONGENTITY;
        }
        if bits >= 256 {
            bits |= U_MOREBITS;
        }
        if bits >= 65536 {
            bits |= U_MOREBITS2;
        }
        bits
    }

    pub(super) fn cutoff(binbytes: &[c_int; NETSORT_BINS as usize], budget: c_int) -> c_int {
        let mut total = 0;
        let mut cutoff = 0;
        while cutoff < NETSORT_BINS {
            if total + binbytes[cutoff as usize] > budget {
                break;
            }
            total += binbytes[cutoff as usize];
            cutoff += 1;
        }
        // Admit the nearest bin even when it alone does not fit.
        cutoff.max(1)
    }
}

// --- the entity updates -----------------------------------------------------

// Form raw addresses only. Access is confined to the acknowledged or active
// frame and to its initialized prefix, without borrowing over engine calls.
#[inline(always)]
fn frame(state: *mut ClientState2, i: usize) -> *mut ClientFrames {
    state.wrapping_byte_add(core::mem::offset_of!(ClientState2, frames)).cast::<ClientFrames>().wrapping_add(i)
}

#[inline(always)]
fn st(frames: *mut ClientFrames, i: usize) -> *mut EntityState2 {
    frames.wrapping_byte_add(core::mem::offset_of!(ClientFrames, states)).cast::<EntityState2>().wrapping_add(i)
}

/// # Safety
/// `ack` and `reference` are distinct live frames with bounded counts. The
/// indexed edicts and the client's clear-count slots belong to this map.
unsafe fn promote(ack: *mut ClientFrames, reference: *mut ClientFrames, client_num: usize) {
    // SAFETY: Both frame headers are initialized and remain allocated.
    let (count, old_count) = unsafe { ((*ack).count, (*reference).count) };
    let n = frame_extent(count);
    let old = frame_extent(old_count);
    // SAFETY: Copy the non-overlapping occupied prefixes before frame reuse.
    unsafe { core::ptr::copy_nonoverlapping(st(ack, 0), st(reference, 0), n) };
    if old > n {
        // SAFETY: Only the old reference's now-unused suffix is cleared.
        unsafe { core::ptr::write_bytes(st(reference, n), 0, old - n) };
    }
    // SAFETY: Slot zero is reserved for this client's reference frame.
    unsafe { (*reference).count = count };
    for i in 0..count {
        let rs = st(reference, i as usize);
        // SAFETY: The copy initialized all count entries.
        if unsafe { (*rs).flags as c_int } & ENT_CLEARED == 0 {
            continue;
        }
        // SAFETY: Resolve this reference's edict before accessing its baseline.
        let ent = unsafe { EDICT_NUM((*rs).index as c_int).cast::<Edict>() };
        // SAFETY: client_num selects the active client in the baseline array.
        let cc = unsafe { (&raw mut (*ent).baseline.clear_count).cast::<u8>().add(client_num) };
        // SAFETY: This server owns the clear count and the copied flags.
        unsafe {
            if (*cc as c_int) < CLEAR_LIMIT {
                *cc = (*cc).wrapping_add(1);
            } else if *cc as c_int == CLEAR_LIMIT {
                *cc = 3;
                (*rs).flags &= !(ENT_CLEARED as u8);
            }
        }
    }
}

/// SV_PrepareClientEntities.
///
/// # Safety
/// Run on the server thread with a live `client` in svs.clients, its `clent`,
/// and a writable, disjoint message. Frame indices/counts, camera offsets,
/// clear counts and leaf lists must address the active map's storage. Host
/// lookups and message writes must preserve these allocations and must not
/// re-enter snapshot generation.
#[no_mangle]
pub unsafe extern "C" fn SV_PrepareClientEntities(client: *mut ServerClient, clent: *mut Edict, msg: *mut SizeBufC) {
    // SAFETY: The linked offsets and protocol selection belong to the live server.
    let (w, js) = unsafe { (facts(), js_protocol19()) };
    // SAFETY: The snapshot runs on the owner thread of this map.
    let now = if js { unsafe { sv.time } } else { 0.0 };
    // jsHexen2 has a smaller reference-frame array. Its updates can
    // also be nine bytes larger (three floats instead of three bytes).
    let state_limit = if js { 150 } else { MAX_CLIENT_STATES as c_int };
    let max_update = NETSORT_MAX_UPDATE + if js { 9 } else { 0 };

    let mut remove_list: [i16; MAX_CLIENT_STATES] = [0; MAX_CLIENT_STATES];
    let mut binbytes: [c_int; NETSORT_BINS as usize];
    let mut build_ent: EntityState2;
    let mut scratch_ref_store: EntityState2 = ZERO_STATE2;
    let mut scratch_set: EntityState2 = ZERO_STATE2;
    let scratch_ref: *mut EntityState2 = &raw mut scratch_ref_store;
    let mut new_name = [0u8; MAX_QPATH];
    let mut trailer_reserve = TRAILER_RESERVE;

    // SAFETY: The client is a member of svs.clients, parallel to map.states.
    let client_num = unsafe { client.offset_from(svs.clients) as usize };
    // SAFETY: The map has one state per client, with frame zero reserved.
    let state = unsafe { sv.map.states.add(client_num) };
    let reference = frame(state, 0);

    // SAFETY: Read only the live client's frame markers, before any lookup.
    let (current, ack, same_sequence) = unsafe {
        ((*client).current_frame, (*client).last_frame, (*client).last_sequence == (*client).current_sequence)
    };
    match update::advance(current, ack, same_sequence) {
        update::Advance::Next(next) => {
            // SAFETY: The server owns this client's frame cursor.
            unsafe { (*client).current_frame = next };
        }
        action => {
            if let update::Advance::Promote = action {
                // SAFETY: Only a positive frame at most `current` can be promoted.
                unsafe { promote(frame(state, ack as usize), reference, client_num) };
            }
            // SAFETY: Advance only after promotion and its edict lookups.
            unsafe {
                (*client).current_frame = 1;
                (*client).current_sequence = (*client).current_sequence.wrapping_add(1);
            }
        }
    }

    // SAFETY: Snapshot the server's update intervals for this sequence.
    let schedule = unsafe {
        update::Schedule::new((*client).current_sequence, [
            sv_update_player.integer, sv_update_monsters.integer,
            sv_update_missiles.integer, sv_update_misc.integer,
        ])
    };
    // SAFETY: The advanced cursor names a valid, reusable frame.
    let build = frame(state, unsafe { (*client).current_frame } as usize);
    // SAFETY: Clear only its bounded old prefix, then reset the markers.
    unsafe {
        core::ptr::write_bytes(st(build, 0), 0, frame_extent((*build).count));
        (*build).count = 0;
        (*client).last_frame = CLIENT_FRAME_RESET;
    }
    // SAFETY: Read each marker at its wire position; no client borrow spans a write.
    unsafe {
        MSG_WriteByte(msg, SVC_REFERENCE);
        MSG_WriteByte(msg, (*client).current_frame as c_int);
        MSG_WriteByte(msg, (*client).current_sequence as c_int);
    }

    // Snapshot generation does not run gamecode. Both the sizing and
    // writing passes walk the same edict allocation and active range.
    // SAFETY: Count and byte stride describe the active variable-sized arena.
    let (edicts, stride, count, cameramode) = unsafe {
        (sv.map.edicts, crate::server_client_h2::pr_edict_size as usize, sv.map.num_edicts, (*clent).v.cameramode)
    };
    let org = if cameramode != 0 {
        // SAFETY: Nonzero cameramode is an edict byte offset, not a slot number.
        unsafe { (*edicts.byte_offset(cameramode as isize)).v.origin }
    } else {
        // SAFETY: The client edict has two initialized view vectors.
        unsafe { visibility::eye((*clent).v.origin.as_ptr(), (*clent).v.view_ofs.as_ptr()) }
    };

    // SAFETY: The map and its PVS scratch storage belong to this snapshot.
    let pvs = unsafe { fat_pvs(&org) };

    // sv_netsort: see the C original.  Measuring is skipped when the frame
    // cannot overflow even if every edict sent its largest update.
    let mut netsort_cutoff: c_int = NETSORT_BINS;
    // SAFETY: Read the active server setting and message bounds together.
    let mut measuring = unsafe {
        sv_netsort.integer != 0 && (*msg).cursize + count * max_update + TRAILER_RESERVE > (*msg).maxsize
    };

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
        // SAFETY: The message remains live across both passes.
        let mut cursize = unsafe { (*msg).cursize };
        binbytes = [0; NETSORT_BINS as usize];

        // send over all entities (except the client) that touch the pvs
        for e in 1..count {
            if bcount >= state_limit {
                break;
            }
            // SAFETY: e is in the map's allocated range at the VM stride.
            let ent = unsafe { edicts.byte_add(e as usize * stride) };
            // SAFETY: Read the live edict's effects before potentially resolving a string.
            let mut do_remove = unsafe { (*ent).v.effects } == EF_NODRAW as f32;
            if !do_remove && ent != clent {
                // SAFETY: String resolution uses this edict's model only when indexed.
                if !unsafe { visibility::has_model((*ent).v.modelindex, || (*ent).v.model) } {
                    do_remove = true;
                } else {
                    // A full list may have overflowed: send without probing the PVS.
                    // SAFETY: Short lists index the active map's visibility row.
                    do_remove = unsafe {
                        (*ent).num_leafs < w.max_ent_leafs && !visibility::touches_pvs(ent.cast(), pvs)
                    };
                }
            }

            // SAFETY: These fields are in the engine-visible edict prefix.
            let flagtest = cvt_c_long(unsafe { (*ent).v.flags });
            // SAFETY: The edict remains live; only visible entries need scheduling.
            let mut ignore_ent = !do_remove && !schedule.due(flagtest, w.fl_monster, unsafe { (*ent).v.movetype });

            // SAFETY: The sorted reference is initialized up to count. Do not
            // retain a frame borrow across any engine calls below.
            let found_in_list = unsafe {
                while position < (*reference).count && e > (*st(reference, position as usize)).index as c_int {
                    position += 1;
                }
                position < (*reference).count && (*st(reference, position as usize)).index as c_int == e
            };
            let ref_ent: *mut EntityState2;
            if found_in_list {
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
                    // SAFETY: The matched reference is initialized and scratch is local.
                    unsafe { *scratch_ref = *r };
                    ref_ent = scratch_ref;
                } else {
                    ref_ent = r;
                }
            } else {
                if do_remove || ignore_ent {
                    continue;
                }

                // SAFETY: Only read the baseline for this new visible edict.
                build_ent = update::baseline(e, unsafe { &(*ent).baseline });
                ref_ent = &raw mut build_ent;
            }

            // the reference entry before the ENT_CLEARED reset rewrites it
            // SAFETY: The match, scratch copy or new baseline initialized this slot.
            let saved_ref = unsafe { *ref_ent };

            let set_ent: *mut EntityState2 = if measuring {
                &raw mut scratch_set
            } else {
                st(build, bcount as usize)
            };
            bcount += 1;
            // SAFETY: client_num addresses this edict's clear count.
            if unsafe { clear_count_now(ent, client_num) } < CLEAR_LIMIT {
                // SAFETY: Measuring resets only scratch; writing owns this reference.
                unsafe {
                    *ref_ent = ZERO_STATE2;
                    (*ref_ent).index = e as i16;
                }
            }
            // SAFETY: bcount was below the state limit, or the destination is scratch.
            unsafe { *set_ent = *ref_ent };

            if ignore_ent {
                continue;
            }

            // SAFETY: The edict and the build slot are disjoint; both borrows
            // end before any error or model callback.
            let mut bits = unsafe { update::delta(&(*ent).v, &mut *set_ent) };

            if (flagtest as u64) & (FLAGS_INVALID as u64) != 0 {
                // SAFETY: The VM returns a C string for this class or reports an error.
                unsafe {
                    Host_Error(
                        c"Invalid flags setting for class %s".as_ptr(),
                        PR_GetString((*ent).v.classname),
                    );
                }
            }

            // SAFETY: The VM layout fixes these three fields in the live edict.
            let (mut temp_index, model, flags) = unsafe {
                (cvt_c((*ent).v.modelindex), (*ent).v.model, cvt_c((*ent).v.flags))
            };
            if flags & FL_CLASS_DEPENDENT != 0 && model != 0 {
                // SAFETY: The VM supplies a terminated model name for this id.
                let name = unsafe { PR_GetString(model) };
                let cap = new_name.len() - 1;
                // SAFETY: The name is readable through its NUL terminator.
                let len = unsafe { strlen(name) }.min(cap);
                // SAFETY: len fits the disjoint stack buffer, leaving space for NUL.
                unsafe { core::ptr::copy_nonoverlapping(name.cast::<u8>(), new_name.as_mut_ptr(), len) };
                new_name[len] = 0;
                if len >= 5 {
                    // SAFETY: The client's class is a float in the H2 layout.
                    let pc = unsafe { (*client).playerclass };
                    new_name[len - 5] = cvt_c(pc + 48.0) as u8;
                }
                // SAFETY: new_name is terminated and live through model lookup.
                temp_index = unsafe { SV_ModelIndex(new_name.as_ptr().cast()) };
            }

            // SAFETY: Re-read the live edict after the possible model lookup.
            let (scale, abslight) = unsafe { (percent_byte((*ent).v.scale), light_byte((*ent).v.abslight)) };
            // SAFETY: This slot still contains the candidate for e.
            bits |= update::appearance(unsafe { &mut *set_ent }, temp_index, scale, abslight);

            // Bit 20 has two mutually exclusive layouts. The deadline is
            // per update, not part of the reference frame's alpha state.
            // SAFETY: Both the interval flag and protocol are server-owned.
            if js && unsafe { (*ent).sendinterval } != 0 {
                bits |= U_ALPHA;
            } else if unsafe { sv_protocol } >= crate::server_client_h2::PROTOCOL_HEXENWAIL_1 {
                // SAFETY: The VM resolves this static field name on the active edict.
                let val = unsafe { GetEdictFieldValue(ent.cast(), c"alpha".as_ptr()) };
                let newalpha = if val.is_null() {
                    ENTALPHA_DEFAULT as u8
                } else {
                    // SAFETY: A present alpha field is one readable float.
                    entalpha_encode(ENTALPHA_DEFAULT, unsafe { *val })
                };
                // SAFETY: The reference is still live after the lookup.
                if unsafe { (*ref_ent).alpha } != newalpha {
                    bits |= U_ALPHA;
                    // SAFETY: Only this candidate's alpha changes.
                    unsafe { (*set_ent).alpha = newalpha };
                }
            }

            // SAFETY: Re-read the same client's count after the VM callbacks.
            if unsafe { clear_count_now(ent, client_num) } < CLEAR_LIMIT {
                bits |= U_CLEAR_ENT;
                // SAFETY: The build slot is initialized and exclusively writable.
                unsafe { (*set_ent).flags |= ENT_CLEARED as u8 };
            }

            if bits == 0 && found_in_list {
                continue;
            }

            bits = update::header(bits, e);

            let bytes = entity_update_size(bits, js);

            // only worth the square roots when it can change the outcome
            let prio = if ent != clent && (measuring || netsort_cutoff < NETSORT_BINS) {
                // SAFETY: The edict supplies two complete bounds vectors; libc
                // sqrt accepts all doubles and never calls back into the server.
                unsafe { entity_priority(&(*ent).v.absmin, &(*ent).v.absmax, &org, |x| sqrt(x)) }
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
            // SAFETY: msg is still live and its size limit is initialized.
            if prio >= netsort_cutoff || cursize + bytes + trailer_reserve > unsafe { (*msg).maxsize } {
                // SAFETY: Undo the reset on the same reference or scratch slot.
                unsafe { *ref_ent = saved_ref };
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

                // SAFETY: Restore the initialized candidate; no U_CLEAR_ENT went out.
                unsafe {
                    *set_ent = saved_ref;
                    (*set_ent).flags &= !(ENT_CLEARED as u8);
                }

                continue;
            }

            // SAFETY: The checked update fits the live message; read each field at its wire position.
            unsafe {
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
            }
            // SAFETY: Read one component per write, without borrowing a vector across writes.
            unsafe {
                if bits & U_ORIGIN1 != 0 {
                    MSG_WriteCoord(msg, (*ent).v.origin[0]);
                }
                if bits & U_ANGLE1 != 0 {
                    write_angle(msg, (*ent).v.angles[0], js);
                }
                if bits & (U_ORIGIN1 << 1) != 0 {
                    MSG_WriteCoord(msg, (*ent).v.origin[1]);
                }
                if bits & U_ANGLE2 != 0 {
                    write_angle(msg, (*ent).v.angles[1], js);
                }
                if bits & (U_ORIGIN1 << 2) != 0 {
                    MSG_WriteCoord(msg, (*ent).v.origin[2]);
                }
                if bits & U_ANGLE3 != 0 {
                    write_angle(msg, (*ent).v.angles[2], js);
                }
            }
            // SAFETY: The checked tail uses the live edict or the initialized build slot.
            unsafe {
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
            }

            // resync rather than add
            // SAFETY: The buffer remains live after the update.
            cursize = unsafe { (*msg).cursize };
        }

        if measuring {
            // The measuring pass made the write pass's removal decisions,
            // so the trailer's size is known exactly.  GitHub #82.
            trailer_reserve = 2 + 2 * num_to_remove as c_int;
            // SAFETY: The measuring pass did not consume any message storage.
            let budget = unsafe { (*msg).maxsize - trailer_reserve - (*msg).cursize };
            netsort_cutoff = update::cutoff(&binbytes, budget);

            measuring = false;
            continue 'restart;
        }
        break;
    }

    // SAFETY: The build frame now holds bcount initialized entries.
    unsafe { (*build).count = bcount };

    // the count goes out as a byte
    if num_to_remove as c_int > MAX_CLEAR_EDICTS_PER_MSG {
        num_to_remove = MAX_CLEAR_EDICTS_PER_MSG as i16;
    }

    // SAFETY: Compare the final trailer against the current message bounds.
    if unsafe { (*msg).cursize + 2 + 2 * num_to_remove as c_int > (*msg).maxsize } {
        // SAFETY: The diagnostic takes one C string and two ints.
        unsafe {
            CON_Printf(
                PRINT_NORMAL,
                c"%s: removal trailer (%d) exceeds measured reserve (%d)\n".as_ptr(),
                c"SV_PrepareClientEntities".as_ptr(),
                2 + 2 * num_to_remove as c_int,
                trailer_reserve,
            );
        }
        // SAFETY: Re-read the live buffer after the diagnostic callback.
        num_to_remove = unsafe { (((*msg).maxsize - (*msg).cursize - 2) / 2) as i16 };
        if num_to_remove < 0 {
            num_to_remove = 0;
        }
    }

    if num_deferred != 0 {
        // SAFETY: The diagnostic takes one C string and an int.
        unsafe {
            CON_Printf(
                PRINT_DEVEL,
                c"%s: remove list full, %d edict(s) deferred\n".as_ptr(),
                c"SV_PrepareClientEntities".as_ptr(),
                num_deferred,
            );
        }
    }

    if num_shed != 0 {
        // SAFETY: The live buffer and counters supply six ints after the C string.
        unsafe {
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
    }

    // SAFETY: The trailer writes to the same live client message.
    unsafe {
        MSG_WriteByte(msg, SVC_CLEAR_EDICTS);
        MSG_WriteByte(msg, num_to_remove as c_int);
    }
    for i in 0..num_to_remove.max(0) as usize {
        // SAFETY: Each selected removal has one short in the trailer.
        unsafe { MSG_WriteShort(msg, remove_list[i] as c_int) };
    }
}

/// `ent->baseline.ClearCount[client_num]`, read where the C reads it.
///
/// # Safety
/// `ent` is a live edict and `client_num` selects an allocated client slot.
#[inline(always)]
unsafe fn clear_count_now(ent: *mut Edict, client_num: usize) -> c_int {
    // SAFETY: Index only the active client's byte in this baseline.
    unsafe { *(&raw const (*ent).baseline.clear_count).cast::<u8>().add(client_num) as c_int }
}

/// SV_CleanupEnts: the muzzle flash lasts one frame.
///
/// # Safety
/// The server thread owns the map's initialized edict arena, including free
/// slots, at the active VM byte stride.
#[no_mangle]
pub unsafe extern "C" fn SV_CleanupEnts() {
    // SAFETY: The active VM supplies the stride for every slot, including free ones.
    let (edicts, count, stride) = unsafe {
        (sv.map.edicts, sv.map.num_edicts, crate::server_client_h2::pr_edict_size as usize)
    };
    // SAFETY: Every H2 slot has this writable effects field and no weapon sound.
    unsafe {
        crate::sv_cleanup::clear_transients(edicts, count, stride, EF_MUZZLEFLASH, |ent| {
            (&raw mut (*ent).v.effects, None)
        })
    }
}
