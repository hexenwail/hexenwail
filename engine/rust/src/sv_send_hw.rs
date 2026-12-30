// SPDX-License-Identifier: GPL-2.0-or-later
//
// HexenWorld client frame updates and the send loop, from
// engine/hexenworld/server/sv_send.c (SV_FindModelNumbers to the end).
// Copyright (C) 1996-1997  Id Software, Inc.
// Copyright (C) 1997-1998  Raven Software Corp.
// Copyright (C) 2026 Hexenwail contributors.
//
// The C original in engine/rust/sv_send_hw/tests/original.c generates the
// client and edict state records for both callback modes.
//
// Every client, edict, cvar and buffer is the server's, reached through
// SvSendHw_TargetFacts (engine/rust/sv_send_hw_target.c). Nothing is cached
// across an engine call. host_client is the C global and is walked exactly as
// the C loops walk it, re-read after every call, because the callbacks run
// while it points at the client being updated and the loops advance from
// wherever it was left.
//
// THE FLOATS
//
//   * QuakeC floats the C converts to int (damage, target angles and distance,
//     frags as a short, level, effects, siege losses) go through `cvt_c`,
//     the x86 cvttss2si result: NaN and anything past the int range is
//     INT_MIN.  The harness feeds every one of them.
//   * The comparisons are the C source's in IEEE.  The engine compiles the C
//     with -O2 -ffast-math, under which GCC drops the unordered check from
//     float comparisons and truth tests, so a NaN compares equal to anything
//     and tests false.  The shipped C therefore never sends damage, setangle
//     or the target update for a NaN dmg_take, dmg_save, fixangle or
//     targDist, never zeroes them, and keeps a NaN-deadflag player's name in
//     view.  It also sends no frag update when the frags are NaN.  The IEEE
//     reading sends svc_updatedminfo (and the siege losses) every frame,
//     because `old_frags = (int)NaN' is INT_MIN and never equals NaN, and does
//     the same with svc_entgravity and svc_maxspeed for a NaN gravity or
//     maxspeed field.  This port takes the IEEE reading, as sv_ents_hw's G1
//     to G4 and world_trace.rs do. The generator checks fast-math C against
//     the IEEE oracle. Only cases containing NaN may differ.
//   * Undefined in the C, and the port gives what GCC on x86 gives:
//     `1 << 31' for the last client's PIV bit (bit 31 of the unsigned mask),
//     `chokecount++' past INT_MAX and `playerclass << 5' overflowing (both
//     wrap), and the float conversions above.

#![deny(unsafe_op_in_unsafe_fn)]

use core::ffi::{c_char, c_int, c_uint};
use core::mem::MaybeUninit;

use crate::c_cast::cvt_c;
use crate::msg_io::{MSG_WriteAngle, MSG_WriteByte, MSG_WriteFloat, MSG_WriteLong};
use crate::sizebuf::{SizeBufC, SZ_Clear, SZ_Init};
use crate::sv_clientdata;
use crate::vm_callback::VmResult;

type Vec3 = [f32; 3];

#[repr(C)]
struct TargetFacts {
    clients: *mut u8,
    host_client: *mut *mut u8,
    edicts: *const *mut u8,
    num_edicts: *const c_int,
    edict_size: *const c_int,
    models: *const *const c_char,
    players: *mut c_int,
    missile: *mut c_int,
    raven: *mut c_int,
    raven2: *mut c_int,
    time: *const f64,
    next_piv: *mut f64,
    def_losses: *const *const f32,
    att_losses: *const *const f32,
    datagram: *mut SizeBufC,
    reliable: *mut SizeBufC,
    dm_mode: *const c_int,
    name_distance: *const f32,
    client_size: usize,
    state: usize,
    spectator: usize,
    sendinfo: usize,
    maxspeed: usize,
    entgravity: usize,
    edict: usize,
    name: usize,
    playerclass: usize,
    client_datagram: usize,
    send_message: usize,
    old_frags: usize,
    stats: usize,
    spec_track: usize,
    chokecount: usize,
    netchan: usize,
    message: usize,
    cleartime: usize,
    piv: usize,
    last_piv: usize,
    origin: usize,
    angles: usize,
    effects: usize,
    mins: usize,
    maxs: usize,
    hull: usize,
    frags: usize,
    weaponmodel: usize,
    level: usize,
    deadflag: usize,
    fixangle: usize,
    wpn_sound: usize,
    targ_ang: usize,
    targ_pitch: usize,
    targ_dist: usize,
    dmg_take: usize,
    dmg_save: usize,
    dmg_inflictor: usize,
    max_models: c_int,
    stat_weapon: c_int,
    connected: c_int,
    spawned: c_int,
    nodraw: c_int,
    muzzleflash: c_int,
    siege: c_int,
    choke: c_int,
    damage: c_int,
    setangle: c_int,
    target: c_int,
    stat: c_int,
    stat_long: c_int,
    dminfo: c_int,
    siege_losses: c_int,
    update_piv: c_int,
    gravity: c_int,
    speed: c_int,
    high: c_int,
    normal: c_uint,
}

#[cfg(not(feature = "world_move"))]
/// `trace_t`, hexenworld/server/world.h; only `ent` is read.
#[repr(C)]
struct Trace {
    allsolid: c_int,
    startsolid: c_int,
    inopen: c_int,
    inwater: c_int,
    fraction: f32,
    endpos: Vec3,
    normal: Vec3,
    dist: f32,
    ent: *mut u8,
}

#[cfg(all(feature = "mathlib", not(target_family = "wasm")))]
use crate::vec3_origin;
#[cfg(not(all(feature = "mathlib", not(target_family = "wasm"))))]
extern "C" {
    static mut vec3_origin: Vec3;
}
#[cfg(all(feature = "net_chan", any(unix, windows)))]
use crate::net_chan::imp::{
    HWNetchan_Transmit as Netchan_Transmit,
    HWNetchan_CanPacket as Netchan_CanPacket,
    HWNetchan_CanReliable as Netchan_CanReliable,
};
#[cfg(not(all(feature = "net_chan", any(unix, windows))))]
extern "C" {
    fn Netchan_Transmit(chan: *mut u8, length: c_int, data: *mut u8) -> c_int;
    fn Netchan_CanPacket(chan: *const u8) -> c_int;
    fn Netchan_CanReliable(chan: *const u8) -> c_int;
}
#[cfg(feature = "sv_ents_hw")]
use crate::sv_ents_hw::{SV_WriteEntitiesToClient, SV_WriteInventory};
#[cfg(not(feature = "sv_ents_hw"))]
extern "C" {
    fn SV_WriteEntitiesToClient(client: *mut u8, msg: *mut SizeBufC);
    fn SV_WriteInventory(host_cl: *mut u8, ent: *mut u8, msg: *mut SizeBufC);
}
#[cfg(feature = "sv_main_hw")]
use crate::sv_main_hw::SV_FullClientUpdate;
#[cfg(not(feature = "sv_main_hw"))]
extern "C" {
    fn SV_FullClientUpdate(client: *mut u8, buf: *mut SizeBufC);
}
#[cfg(feature = "world_move")]
use crate::world_move::SV_Move;
#[cfg(not(feature = "world_move"))]
extern "C" {
    fn SV_Move(
        start: *const f32, mins: *const f32, maxs: *const f32, end: *const f32, kind: c_int, passedict: *mut u8,
    ) -> Trace;
}

crate::vm_import!(feature = "sv_main_hw", sv_main_hw::drop_client,
    SV_DropClient, SV_TryDropClient, (drop: *mut u8));
crate::vm_import!(feature = "sv_spawn_hw", sv_spawn_hw::model_index,
    SV_ModelIndex, SV_TryModelIndex, (name: *const c_char) -> c_int);

extern "C" {
    static SvSendHw_TargetFacts: TargetFacts;
    fn strcmp(a: *const c_char, b: *const c_char) -> c_int;
    fn sqrt(x: f64) -> f64;
    fn PR_GetString(num: c_int) -> *const c_char;
    fn GetEdictFieldValue(ed: *mut u8, field: *const c_char) -> *mut f32;
    fn SV_BroadcastPrintf(level: c_int, fmt: *const c_char, ...);
    fn CON_Printf(flags: c_uint, fmt: *const c_char, ...);
}

const MAX_CLIENTS: usize = 32;
const MAX_CL_STATS: usize = 32;
const MAX_DATAGRAM: c_int = 1400;
const MODEL_NAMES: [&core::ffi::CStr; 8] = [
    c"models/paladin.mdl",
    c"models/crusader.mdl",
    c"models/necro.mdl",
    c"models/assassin.mdl",
    c"models/succubus.mdl",
    c"models/ball.mdl",
    c"models/ravproj.mdl",
    c"models/vindsht1.mdl",
];

#[forbid(unsafe_code)]
mod frame {
    use super::{c_int, cvt_c, Vec3};

    pub(super) fn target_distance(dist: f32) -> c_int {
        if dist < 255.0 { cvt_c(dist) } else { 255 }
    }

    pub(super) fn tracked_slot(spectator: c_int, track: c_int) -> Option<usize> {
        (spectator != 0 && track > 0).then(|| (track - 1) as usize)
    }

    pub(super) fn class_level(class: c_int, level: f32) -> c_int {
        class.wrapping_shl(5) | (cvt_c(level) & 31)
    }

    pub(super) fn piv_due(time: f64, next: f64) -> bool {
        time - next >= 1.0
    }

    // VectorNormalize's return uses a float dot product promoted for sqrt.
    pub(super) fn distance_squared(to: Vec3, from: Vec3) -> f64 {
        let d = [to[0] - from[0], to[1] - from[1], to[2] - from[2]];
        (d[0] * d[0] + d[1] * d[1] + d[2] * d[2]) as f64
    }
}

#[inline(always)]
fn facts() -> &'static TargetFacts {
    // SAFETY: sv_send_hw_target.c defines a process-lifetime const table.
    // This reference does not borrow any of its mutable pointer targets.
    unsafe { &SvSendHw_TargetFacts }
}

#[inline(always)]
fn at<T>(base: *mut u8, offset: usize) -> *mut T {
    base.wrapping_add(offset).cast()
}

#[inline(always)]
fn client(i: usize) -> *mut u8 {
    let f = facts();
    f.clients.wrapping_add(i * f.client_size)
}

/// # Safety
/// `cl` must point at a live client with an initialized edict pointer.
#[inline(always)]
unsafe fn edict_of(cl: *mut u8) -> *mut u8 {
    // SAFETY: the target locates client_t::edict within this slot.
    unsafe { *at::<*mut u8>(cl, facts().edict) }
}

// client_state_t has no negative enumerator, so C compares it unsigned.
/// # Safety
/// `cl` must point at a live client slot with initialized state.
#[inline(always)]
unsafe fn state(cl: *mut u8) -> c_uint {
    // SAFETY: the target asserts the state has the width of a C int.
    unsafe { *at::<c_uint>(cl, facts().state) }
}

#[inline(always)]
fn message(cl: *mut u8) -> *mut SizeBufC {
    at(cl, facts().message)
}

/// # Safety
/// Run on the server thread with writable model slots and a map precache
/// initialized up to its first null entry or the target's model limit.
#[no_mangle]
pub unsafe extern "C" fn SV_FindModelNumbers() {
    let f = facts();
    let slots = [
        f.players,
        f.players.wrapping_add(1),
        f.players.wrapping_add(2),
        f.players.wrapping_add(3),
        f.players.wrapping_add(4),
        f.missile,
        f.raven,
        f.raven2,
    ];
    for slot in slots {
        // SAFETY: these are the first five of six player slots and three
        // projectile globals, all writable during map setup.
        unsafe { *slot = -1; }
    }
    for i in 0..f.max_models {
        // SAFETY: max_models is the precache's declared capacity.
        let name = unsafe { *f.models.add(i as usize) };
        if name.is_null() {
            break;
        }
        for (model, slot) in MODEL_NAMES.iter().zip(slots) {
            // SAFETY: both names are terminated and live during comparison.
            if unsafe { strcmp(name, model.as_ptr()) } == 0 {
                // SAFETY: the slot comes from the same writable table above.
                unsafe { *slot = i };
            }
        }
    }
}

/// # Safety
/// `cl`, its edict and any damage inflictor must be live server records;
/// `msg` must stay writable across individual writes and overflow callbacks.
#[no_mangle]
pub unsafe extern "C" fn SV_WriteClientdataToMessage(cl: *mut u8, msg: *mut SizeBufC) {
    let f = facts();
    // SAFETY: the caller supplies a client with an initialized edict.
    let ent = unsafe { edict_of(cl) };

    let choke = at::<c_int>(cl, f.chokecount);
    // SAFETY: the target locates the counter in the live client.
    if unsafe { *choke } != 0 {
        // SAFETY: reload after the opcode write, then consume the counter.
        unsafe {
            MSG_WriteByte(msg, f.choke);
            MSG_WriteByte(msg, *choke);
            *choke = 0;
        }
    }

    let take = at::<f32>(ent, f.dmg_take);
    let save = at::<f32>(ent, f.dmg_save);
    let inflictor = || -> (*const Vec3, *const Vec3, *const Vec3) {
        // SAFETY: only called for pending damage, when the VM byte offset
        // addresses a live inflictor in the edict allocation.
        let other = unsafe { (*f.edicts).offset(*at::<c_int>(ent, f.dmg_inflictor) as isize) };
        (at(other, f.origin), at(other, f.mins), at(other, f.maxs))
    };
    // SAFETY: save/take and the inflictor vectors survive each msg write.
    unsafe { sv_clientdata::write_damage(msg, f.damage, save, take, inflictor) };

    let fixangle = at::<f32>(ent, f.fixangle);
    // SAFETY: fixangle belongs to the same live edict.
    if unsafe { *fixangle } != 0.0 {
        // SAFETY: the edict holds all three angles and the writable flag;
        // each synchronous angle write uses the caller's live sizebuf.
        unsafe {
            sv_clientdata::write_setangle(
                msg,
                f.setangle,
                fixangle,
                at::<Vec3>(ent, f.angles),
                |angle| MSG_WriteAngle(msg, angle),
            );
        }
    }

    // SAFETY: the target distance is an initialized VM float.
    let dist = unsafe { *at::<f32>(ent, f.targ_dist) };
    if dist != 0.0 {
        // SAFETY: msg and ent remain live; only distance is sampled before
        // writing the opcode, the two angles are loaded at their wire slots.
        unsafe {
            MSG_WriteByte(msg, f.target);
            MSG_WriteByte(msg, cvt_c(*at::<f32>(ent, f.targ_ang)));
            MSG_WriteByte(msg, cvt_c(*at::<f32>(ent, f.targ_pitch)));
            MSG_WriteByte(msg, frame::target_distance(dist));
        }
    }
}

/// # Safety
/// `cl` must be spawned, with live stats, reliable buffer and VM state.
/// Positive spectator tracks must name live slots with initialized edicts.
unsafe fn update_client_stats(cl: *mut u8) -> VmResult<()> {
    let f = facts();
    // SAFETY: the spawned slot has a live edict.
    let mut ent = unsafe { edict_of(cl) };

    // A spectator tracking a player gets that player's status bar.
    // SAFETY: both fields are target ints in this client.
    let (track, spectator) = unsafe {
        (*at::<c_int>(cl, f.spec_track), *at::<c_int>(cl, f.spectator))
    };
    if let Some(slot) = frame::tracked_slot(spectator, track) {
        // SAFETY: the caller guarantees the one-based track is valid.
        ent = unsafe { edict_of(client(slot)) };
    }

    // Every other stat is a constant zero in HexenWorld.
    // SAFETY: the live edict supplies a VM string handle. Its resolved C
    // string is consumed immediately, before any other engine call.
    let weapon = unsafe {
        let name = PR_GetString(*at::<c_int>(ent, f.weaponmodel));
        model_index(name)?
    };

    let msg = message(cl);
    let current = at::<c_int>(cl, f.stats);
    for i in 0..MAX_CL_STATS {
        let stat = if i == f.stat_weapon as usize { weapon } else { 0 };
        // SAFETY: the target asserts MAX_CL_STATS slots. The short exclusive
        // borrow ends before any message write can reenter the engine.
        let changed = unsafe { crate::sv_stats::update(&mut *current.add(i), stat, false) };
        if changed {
            if (0..=255).contains(&stat) {
                // SAFETY: the reliable sizebuf stays live through these writes.
                unsafe {
                    MSG_WriteByte(msg, f.stat);
                    MSG_WriteByte(msg, i as c_int);
                    MSG_WriteByte(msg, stat);
                }
            } else {
                // SAFETY: the same buffer remains writable for a long stat.
                unsafe { crate::sv_stats::write_long(|| msg, f.stat_long, i as c_int, || stat) };
            }
        }
    }
    Ok(())
}

/// # Safety
/// `cl` must be a spawned client satisfying both clientdata and stats
/// contracts, with a live channel, terminated name and initialized datagram.
/// Engine calls must consume stack buffers synchronously.
unsafe fn send_client_datagram(cl: *mut u8) -> VmResult<()> {
    let f = facts();
    let mut buf = MaybeUninit::<[u8; MAX_DATAGRAM as usize]>::uninit();
    let mut msg = MaybeUninit::<SizeBufC>::uninit();
    let data = buf.as_mut_ptr().cast::<u8>();
    let msg = msg.as_mut_ptr();
    // SAFETY: the two disjoint stack allocations cover the descriptor and
    // exactly MAX_DATAGRAM bytes; only the initialized prefix is transmitted.
    unsafe {
        SZ_Init(msg, data, MAX_DATAGRAM);
        (*msg).allowoverflow = 1;
    }

    // SAFETY: the spawned client and its entity frame are live. Neither
    // encoder retains the initialized message beyond the call.
    unsafe {
        SV_WriteClientdataToMessage(cl, msg);
        SV_WriteEntitiesToClient(cl, msg);
    }

    let datagram = at::<SizeBufC>(cl, f.client_datagram);
    let name = at::<c_char>(cl, f.name);
    // SAFETY: the client owns this initialized sizebuf.
    if unsafe { (*datagram).overflowed } != 0 {
        // SAFETY: the client's name is a live C string for %s.
        unsafe { CON_Printf(f.normal, c"WARNING: datagram overflowed for %s\n".as_ptr(), name) };
    } else {
        // SAFETY: the staged bytes are disjoint from the stack buffer.
        unsafe { sv_clientdata::append(msg, datagram) };
    }
    // SAFETY: the client's datagram remains writable after callbacks.
    unsafe { SZ_Clear(datagram) };

    let chan = at(cl, f.netchan);
    // SAFETY: chan is the live client's embedded channel.
    if unsafe { Netchan_CanReliable(chan) } != 0 {
        // SAFETY: the caller supplies the spawned client and tracking state.
        unsafe { update_client_stats(cl) }?;
    }

    // SAFETY: SZ_Init initialized msg above.
    if unsafe { (*msg).overflowed } != 0 {
        // SAFETY: name is terminated and msg still refers to stack storage.
        unsafe {
            CON_Printf(f.normal, c"WARNING: msg overflowed for %s\n".as_ptr(), name);
            SZ_Clear(msg);
        }
    }

    // SAFETY: cursize describes the written prefix, consumed synchronously.
    unsafe { Netchan_Transmit(chan, (*msg).cursize, data) };
    Ok(())
}

/// # Safety
/// `ent` must be a readable player edict.
unsafe fn valid_to_show_name(ent: *mut u8) -> bool {
    let f = facts();
    // SAFETY: both float fields are in the supplied player edict.
    let dead = unsafe { *at::<f32>(ent, f.deadflag) };
    dead == 0.0 && cvt_c(unsafe { *at::<f32>(ent, f.effects) }) & f.nodraw == 0
}

/// # Safety
/// `cl` must be a live client slot.
unsafe fn player(cl: *mut u8) -> bool {
    let f = facts();
    // SAFETY: state is initialized for all slots, spectator for spawned ones.
    unsafe { state(cl) == f.spawned as c_uint && *at::<c_int>(cl, f.spectator) == 0 }
}

/// # Safety
/// Run on the server thread with a loaded world, 32 live slots and valid
/// player edicts. Trace callbacks must leave host_client pointing at a live
/// player with enough subsequent slots for the remainder of the walk.
unsafe fn update_piv() {
    let f = facts();
    let hc = f.host_client;

    // SAFETY: this thread owns the host cursor and client array.
    unsafe { *hc = client(0) };
    for _ in 0..MAX_CLIENTS {
        // SAFETY: one slot per iteration; the one-past cursor is never read.
        unsafe {
            *at::<c_uint>(*hc, f.piv) = 0;
            *hc = (*hc).wrapping_add(f.client_size);
        }
    }

    // SAFETY: reset the server-owned cursor before the second walk.
    unsafe { *hc = client(0) };
    for i in 0..MAX_CLIENTS {
        // SAFETY: the cursor points to a live slot on each iteration.
        if unsafe { player(*hc) } {
            // SAFETY: the spawned player's edict has a three-float origin.
            let mut org1 = unsafe { *at::<Vec3>(edict_of(*hc), f.origin) };
            org1[2] += 24.0;

            // SAFETY: temporarily select the point hull in the live edict.
            let save_hull = unsafe {
                let hull = at::<f32>(edict_of(*hc), f.hull);
                let saved = *hull;
                *hull = 0.0;
                saved
            };

            // C starts the partner walk from host_client, not from svs.clients.
            // SAFETY: the current cursor starts a valid remaining slot range.
            let mut other = unsafe { *hc };
            for j in i + 1..MAX_CLIENTS {
                other = other.wrapping_add(f.client_size);
                // SAFETY: j advances within that range, independent of callbacks.
                if !unsafe { player(other) } {
                    continue;
                }

                // SAFETY: both players have live edicts. Reload host_client
                // after any preceding trace rather than retaining its origin.
                let (to, from) = unsafe {
                    (*at::<Vec3>(edict_of(other), f.origin), *at::<Vec3>(edict_of(*hc), f.origin))
                };
                let squared = frame::distance_squared(to, from);
                // SAFETY: libm accepts every double, and the name cvar is live.
                let (dist, limit) = unsafe { (sqrt(squared) as f32, *f.name_distance) };
                if dist > limit {
                    continue;
                }

                let mut org2 = to;
                org2[2] += 24.0;

                let origin = (&raw mut vec3_origin).cast::<f32>();
                // SAFETY: both stack points and the shared zero bounds are
                // valid for a synchronous trace through the loaded world.
                let trace = unsafe {
                    SV_Move(org1.as_mut_ptr(), origin, origin, org2.as_mut_ptr(), 0, edict_of(*hc))
                };
                // SAFETY: the partner slot and its edict survive SV_Move.
                let partner = unsafe { edict_of(other) };
                if trace.ent == partner.cast() {
                    // SAFETY: test the live partner before updating the
                    // post-callback host slot, not the original trace source.
                    if unsafe { valid_to_show_name(partner) } {
                        // SAFETY: the cursor again names a writable slot.
                        unsafe { *at::<c_uint>(*hc, f.piv) |= 1 << j };
                    }
                    // SAFETY: the current host edict remains readable.
                    if unsafe { valid_to_show_name(edict_of(*hc)) } {
                        // SAFETY: other retains the writable partner slot.
                        unsafe { *at::<c_uint>(other, f.piv) |= 1 << i };
                    }
                }
            }
            // SAFETY: restore through the current host's live edict.
            unsafe { *at::<f32>(edict_of(*hc), f.hull) = save_hull };
        }
        // SAFETY: only this thread advances the cursor between callbacks.
        unsafe { *hc = (*hc).wrapping_add(f.client_size) };
    }
}

/// # Safety
/// `msg` must remain writable. The current host must have a live edict
/// across writes; siege loss globals are either absent or both readable.
unsafe fn write_score_extra(msg: *mut SizeBufC) {
    let f = facts();
    let hc = f.host_client;
    // SAFETY: resolve the current player after the preceding score writes.
    let (class, level) = unsafe {
        (*at::<c_int>(*hc, f.playerclass), *at::<f32>(edict_of(*hc), f.level))
    };
    // SAFETY: msg is the live recipient's reliable buffer.
    unsafe { MSG_WriteByte(msg, frame::class_level(class, level)) };
    // SAFETY: the mode and loss pointer slots are server globals.
    if unsafe { *f.dm_mode == f.siege && !(*f.def_losses).is_null() } {
        // SAFETY: siege supplies the pair. Load each after the previous write.
        unsafe {
            MSG_WriteByte(msg, f.siege_losses);
            MSG_WriteByte(msg, cvt_c(**f.def_losses));
            MSG_WriteByte(msg, cvt_c(**f.att_losses));
        }
    }
}

/// # Safety
/// `send_client_messages`'s server state must be live, including both
/// staging buffers, connected channels and the cursor contract of `update_piv`.
unsafe fn update_to_reliable_messages() {
    let f = facts();
    let hc = f.host_client;
    let recipients = || {
        (0..MAX_CLIENTS).filter_map(|j| {
            let cl = client(j);
            // SAFETY: j indexes the fixed client array; read state lazily
            // since a previous recipient's write can change it.
            (unsafe { state(cl) } >= f.connected as c_uint).then(|| (cl, message(cl)))
        })
    };

    // SAFETY: both clock fields are doubles in this server's live state.
    let time = unsafe { *f.time };
    let check_piv = frame::piv_due(time, unsafe { *f.next_piv });
    if check_piv {
        // SAFETY: publish the new deadline before any trace callback.
        unsafe {
            *f.next_piv = time + 1.0;
            update_piv();
        }
    }

    // SAFETY: the server thread owns the host cursor.
    unsafe { *hc = client(0) };
    for i in 0..MAX_CLIENTS {
        // SAFETY: each cursor value at loop entry denotes a live slot.
        if unsafe { state(*hc) } == f.spawned as c_uint {
            // SAFETY: this spawned slot has an initialized sendinfo flag.
            let sendinfo = unsafe { at::<c_int>(*hc, f.sendinfo) };
            if unsafe { *sendinfo } != 0 {
                // SAFETY: consume the request before the callback writes
                // to the live server staging buffer.
                unsafe {
                    *sendinfo = 0;
                    SV_FullClientUpdate(*hc, f.reliable);
                }
            }

            // SAFETY: each closure resolves the cursor afresh. The server
            // guarantees a live player and edict after each recipient write.
            let cached = || unsafe { at::<c_int>(*hc, f.old_frags) };
            let frags = || unsafe { *at::<f32>(edict_of(*hc), f.frags) };
            // SAFETY: connected recipients supply live reliable buffers;
            // the callbacks access current host fields, not borrowed state.
            unsafe {
                sv_clientdata::update_frags(
                    f.dminfo,
                    i as c_int,
                    cached,
                    frags,
                    recipients().map(|(_, msg)| msg),
                    |msg| write_score_extra(msg),
                );
            }

            // SAFETY: all three arguments belong to the current spawned slot.
            unsafe { SV_WriteInventory(*hc, edict_of(*hc), message(*hc)) };

            // SAFETY: the post-inventory host has initialized PIV fields.
            if check_piv && unsafe { *at::<c_uint>(*hc, f.piv) != *at::<c_uint>(*hc, f.last_piv) } {
                // SAFETY: reload the host, message and masks after each write.
                unsafe {
                    MSG_WriteByte(message(*hc), f.update_piv);
                    MSG_WriteLong(message(*hc), *at::<c_uint>(*hc, f.piv) as c_int);
                    *at::<c_uint>(*hc, f.last_piv) = *at::<c_uint>(*hc, f.piv);
                }
            }

            // SAFETY: this edict stays live for both field lookups.
            let ent = unsafe { edict_of(*hc) };
            for (field, offset, opcode) in [(c"gravity", f.entgravity, f.gravity), (c"maxspeed", f.maxspeed, f.speed)] {
                // SAFETY: the VM gets a live edict and a static field name.
                let val = unsafe { GetEdictFieldValue(ent, field.as_ptr()) };
                // SAFETY: a found field is readable until the next engine
                // call, and the callback leaves a valid host slot.
                if !val.is_null() && unsafe { *at::<f32>(*hc, offset) != *val } {
                    // SAFETY: commit before writing, then reload the current
                    // host cache, never the transient VM pointer.
                    unsafe {
                        *at::<f32>(*hc, offset) = *val;
                        MSG_WriteByte(message(*hc), opcode);
                        MSG_WriteFloat(message(*hc), *at::<f32>(*hc, offset));
                    }
                }
            }
        }
        // SAFETY: advance the server-owned cursor from its post-callback value.
        unsafe { *hc = (*hc).wrapping_add(f.client_size) };
    }

    // SAFETY: datagram is the initialized server staging buffer.
    if unsafe { (*f.datagram).overflowed } != 0 {
        // SAFETY: discard its failed contents before copying to clients.
        unsafe { SZ_Clear(f.datagram) };
    }

    let stage_datagram = |cl| {
        // SAFETY: recipients yields live slots; recheck after reliable delivery.
        if unsafe { state(cl) } == f.spawned as c_uint {
            // SAFETY: the spawned client's datagram and server stage are disjoint.
            unsafe { sv_clientdata::append(at(cl, f.client_datagram), f.datagram) };
        }
    };
    // SAFETY: both server stages remain live and distinct from client buffers
    // until the last recipient has received its reliable and datagram writes.
    unsafe {
        sv_clientdata::distribute(f.reliable, recipients(), stage_datagram);
        SZ_Clear(f.datagram);
    }
}

/// # Safety
/// The VM edict array must be writable for num_edicts slots at edict_size
/// stride, including each slot's effects and weapon sound fields.
unsafe fn cleanup_ents() {
    let f = facts();
    // SAFETY: all three globals describe the same live VM allocation.
    let (edicts, count, stride) = unsafe { (*f.edicts, *f.num_edicts, *f.edict_size as usize) };
    // SAFETY: the target exposes aligned float fields inside each slot.
    unsafe {
        crate::sv_cleanup::clear_transients(edicts, count, stride, f.muzzleflash,
            |ent| (at(ent, f.effects), Some(at(ent, f.wpn_sound))));
    }
}

crate::vm_export!(SV_SendClientMessages, SV_TrySendClientMessages, send_client_messages());

/// # Safety
/// Run on the server thread with 32 live slots, initialized channels and
/// buffers, and a loaded world and VM. Spawned clients and positive tracks
/// require live player edicts. Callbacks must preserve these allocations and
/// leave host_client valid for the remaining walk, even when changing slots.
pub(crate) unsafe fn send_client_messages() -> VmResult<()> {
    let f = facts();
    // SAFETY: the live frame supplies the clients, VM and staging buffers.
    unsafe { update_to_reliable_messages() };

    for i in 0..MAX_CLIENTS {
        let c = client(i);
        // SAFETY: i is bounded by the target's fixed client capacity.
        if unsafe { state(c) } == 0 {
            continue;
        }
        // SAFETY: every non-free slot has an initialized reliable buffer.
        if unsafe { (*message(c)).overflowed } != 0 {
            // SAFETY: both buffers belong to the live client and may be reset.
            unsafe {
                SZ_Clear(message(c));
                SZ_Clear(at(c, f.client_datagram));
            }
            let name = at::<c_char>(c, f.name);
            // SAFETY: name stays terminated across both diagnostics. The
            // drop callback receives a live slot and may cancel the frame.
            unsafe {
                SV_BroadcastPrintf(f.high, c"%s overflowed\n".as_ptr(), name);
                CON_Printf(f.normal, c"WARNING: reliable overflow for %s\n".as_ptr(), name);
                drop_client(c)?;
            }
            // SAFETY: dropping does not deallocate the slot or its channel.
            unsafe {
                *at::<c_int>(c, f.send_message) = 1;
                // Do not choke the disconnect.
                *at::<f64>(c, f.cleartime) = 0.0;
            }
        }

        let send = at::<c_int>(c, f.send_message);
        // SAFETY: the send flag is initialized even for zombie slots.
        if unsafe { *send } == 0 {
            continue;
        }
        // SAFETY: consume the request before asking the embedded channel.
        let can_packet = unsafe {
            *send = 0;
            Netchan_CanPacket(at(c, f.netchan))
        };
        if can_packet == 0 {
            let choke = at::<c_int>(c, f.chokecount);
            // SAFETY: the live client's choke counter is an initialized int.
            unsafe { *choke = (*choke).wrapping_add(1) };
            continue;
        }

        // SAFETY: the channel query leaves this slot initialized.
        if unsafe { state(c) } == f.spawned as c_uint {
            // SAFETY: the spawned client satisfies the frame contract.
            unsafe { send_client_datagram(c) }?;
        } else {
            // SAFETY: zero payload permits null data; the channel stays live.
            unsafe { Netchan_Transmit(at(c, f.netchan), 0, core::ptr::null_mut()) };
        }
    }

    // SAFETY: the VM edict allocation survives a completed send pass.
    unsafe { cleanup_ents() };
    Ok(())
}

crate::vm_export!(SV_SendMessagesToAll, SV_TrySendMessagesToAll, send_messages_to_all());

/// # Safety
/// Same live server state and callback requirements as `send_client_messages`.
pub(crate) unsafe fn send_messages_to_all() -> VmResult<()> {
    let f = facts();
    for i in 0..MAX_CLIENTS {
        let c = client(i);
        // SAFETY: i indexes the server's fixed client array.
        if unsafe { state(c) } != 0 {
            // SAFETY: every non-free slot has a writable send flag.
            unsafe { *at::<c_int>(c, f.send_message) = 1 };
        }
    }
    // SAFETY: setting send flags preserves the caller's frame invariants.
    unsafe { send_client_messages() }
}
