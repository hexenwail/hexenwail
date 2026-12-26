// SPDX-License-Identifier: GPL-2.0-or-later
//
// HexenWorld client frame updates and the send loop, from
// engine/hexenworld/server/sv_send.c (SV_FindModelNumbers to the end).
// Copyright (C) 1996-1997  Id Software, Inc.
// Copyright (C) 1997-1998  Raven Software Corp.
// Copyright (C) 2026 Hexenwail contributors.
//
// The verbatim C is engine/rust/sv_send_hw/tests/original.c; the differential
// harness beside it runs both over the same client and edict states.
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
//     to G4 and world_trace.rs do.  run_diff_harness.sh builds a second,
//     -ffast-math copy of the oracle and counts it against the Rust: 2,704 of
//     the 3,336 cases whose fixture drew a NaN differ, and none of the 3,334
//     finite cases or the 3,330 cases with infinities and no NaN.
//   * Undefined in the C, and the port gives what GCC on x86 gives:
//     `1 << 31' for the last client's PIV bit (bit 31 of the unsigned mask),
//     `chokecount++' past INT_MAX and `playerclass << 5' overflowing (both
//     wrap), and the float conversions above.

use core::ffi::{c_char, c_int, c_uint};
use core::mem::MaybeUninit;

use crate::c_cast::cvt_c;
use crate::msg_io::{MSG_WriteAngle, MSG_WriteByte, MSG_WriteCoord, MSG_WriteFloat, MSG_WriteLong, MSG_WriteShort};
use crate::sizebuf::{SizeBufC, SZ_Clear, SZ_Init, SZ_Write};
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

#[inline(always)]
unsafe fn facts() -> &'static TargetFacts {
    &*(&raw const SvSendHw_TargetFacts)
}

#[inline(always)]
unsafe fn at<T>(base: *mut u8, offset: usize) -> *mut T {
    base.add(offset).cast()
}

#[inline(always)]
unsafe fn client(i: usize) -> *mut u8 {
    let f = facts();
    f.clients.wrapping_add(i * f.client_size)
}

#[inline(always)]
unsafe fn edict_of(cl: *mut u8) -> *mut u8 {
    *at::<*mut u8>(cl, facts().edict)
}

// client_state_t has no negative enumerator, so C compares it unsigned.
#[inline(always)]
unsafe fn state(cl: *mut u8) -> c_uint {
    *at::<c_uint>(cl, facts().state)
}

#[inline(always)]
unsafe fn message(cl: *mut u8) -> *mut SizeBufC {
    at(cl, facts().message)
}

#[no_mangle]
pub unsafe extern "C" fn SV_FindModelNumbers() {
    let f = facts();
    let slots = [
        f.players,
        f.players.add(1),
        f.players.add(2),
        f.players.add(3),
        f.players.add(4),
        f.missile,
        f.raven,
        f.raven2,
    ];
    for slot in slots {
        *slot = -1;
    }
    for i in 0..f.max_models {
        let name = *f.models.add(i as usize);
        if name.is_null() {
            break;
        }
        for (model, slot) in MODEL_NAMES.iter().zip(slots) {
            if strcmp(name, model.as_ptr()) == 0 {
                *slot = i;
            }
        }
    }
}

#[no_mangle]
pub unsafe extern "C" fn SV_WriteClientdataToMessage(cl: *mut u8, msg: *mut SizeBufC) {
    let f = facts();
    let ent = edict_of(cl);

    let choke = at::<c_int>(cl, f.chokecount);
    if *choke != 0 {
        MSG_WriteByte(msg, f.choke);
        MSG_WriteByte(msg, *choke);
        *choke = 0;
    }

    let take = at::<f32>(ent, f.dmg_take);
    let save = at::<f32>(ent, f.dmg_save);
    if *take != 0.0 || *save != 0.0 {
        let other = (*f.edicts).offset(*at::<c_int>(ent, f.dmg_inflictor) as isize);
        MSG_WriteByte(msg, f.damage);
        MSG_WriteByte(msg, cvt_c(*save));
        MSG_WriteByte(msg, cvt_c(*take));
        for i in 0..3 {
            let origin = (*at::<Vec3>(other, f.origin))[i];
            let min = (*at::<Vec3>(other, f.mins))[i];
            let max = (*at::<Vec3>(other, f.maxs))[i];
            MSG_WriteCoord(msg, crate::sv_center::center_axis(origin, min, max));
        }
        *take = 0.0;
        *save = 0.0;
    }

    let fixangle = at::<f32>(ent, f.fixangle);
    if *fixangle != 0.0 {
        MSG_WriteByte(msg, f.setangle);
        for i in 0..3 {
            MSG_WriteAngle(msg, (*at::<Vec3>(ent, f.angles))[i]);
        }
        *fixangle = 0.0;
    }

    let dist = *at::<f32>(ent, f.targ_dist);
    if dist != 0.0 {
        MSG_WriteByte(msg, f.target);
        MSG_WriteByte(msg, cvt_c(*at::<f32>(ent, f.targ_ang)));
        MSG_WriteByte(msg, cvt_c(*at::<f32>(ent, f.targ_pitch)));
        MSG_WriteByte(msg, if dist < 255.0 { cvt_c(dist) } else { 255 });
    }
}

unsafe fn update_client_stats(cl: *mut u8) -> VmResult<()> {
    let f = facts();
    let mut ent = edict_of(cl);
    let mut stats = [0 as c_int; MAX_CL_STATS];

    // A spectator tracking a player gets that player's status bar.
    let track = *at::<c_int>(cl, f.spec_track);
    if *at::<c_int>(cl, f.spectator) != 0 && track > 0 {
        ent = edict_of(client((track - 1) as usize));
    }

    // Every other stat is a constant zero in HexenWorld.
    let name = PR_GetString(*at::<c_int>(ent, f.weaponmodel));
    stats[f.stat_weapon as usize] = model_index(name)?;

    let msg = message(cl);
    let current = at::<c_int>(cl, f.stats);
    for (i, &stat) in stats.iter().enumerate() {
        let known = current.add(i);
        if stat != *known {
            *known = stat;
            if (0..=255).contains(&stat) {
                MSG_WriteByte(msg, f.stat);
                MSG_WriteByte(msg, i as c_int);
                MSG_WriteByte(msg, stat);
            } else {
                MSG_WriteByte(msg, f.stat_long);
                MSG_WriteByte(msg, i as c_int);
                MSG_WriteLong(msg, stat);
            }
        }
    }
    Ok(())
}

unsafe fn send_client_datagram(cl: *mut u8) -> VmResult<()> {
    let f = facts();
    let mut buf = MaybeUninit::<[u8; MAX_DATAGRAM as usize]>::uninit();
    let mut msg = MaybeUninit::<SizeBufC>::uninit();
    let data = buf.as_mut_ptr().cast::<u8>();
    let msg = msg.as_mut_ptr();
    SZ_Init(msg, data, MAX_DATAGRAM);
    (*msg).allowoverflow = 1;

    SV_WriteClientdataToMessage(cl, msg);
    SV_WriteEntitiesToClient(cl, msg);

    let datagram = at::<SizeBufC>(cl, f.client_datagram);
    let name = at::<c_char>(cl, f.name);
    if (*datagram).overflowed != 0 {
        CON_Printf(f.normal, c"WARNING: datagram overflowed for %s\n".as_ptr(), name);
    } else {
        SZ_Write(msg, (*datagram).data.cast(), (*datagram).cursize);
    }
    SZ_Clear(datagram);

    let chan = at(cl, f.netchan);
    if Netchan_CanReliable(chan) != 0 {
        update_client_stats(cl)?;
    }

    if (*msg).overflowed != 0 {
        CON_Printf(f.normal, c"WARNING: msg overflowed for %s\n".as_ptr(), name);
        SZ_Clear(msg);
    }

    Netchan_Transmit(chan, (*msg).cursize, data);
    Ok(())
}

unsafe fn valid_to_show_name(ent: *mut u8) -> bool {
    let f = facts();
    *at::<f32>(ent, f.deadflag) == 0.0 && cvt_c(*at::<f32>(ent, f.effects)) & f.nodraw == 0
}

unsafe fn update_piv() {
    let f = facts();
    let hc = f.host_client;

    *hc = client(0);
    for _ in 0..MAX_CLIENTS {
        *at::<c_uint>(*hc, f.piv) = 0;
        *hc = (*hc).wrapping_add(f.client_size);
    }

    *hc = client(0);
    for i in 0..MAX_CLIENTS {
        if state(*hc) == f.spawned as c_uint && *at::<c_int>(*hc, f.spectator) == 0 {
            let mut org1 = *at::<Vec3>(edict_of(*hc), f.origin);
            org1[2] += 24.0;

            let hull = at::<f32>(edict_of(*hc), f.hull);
            let save_hull = *hull;
            *hull = 0.0;

            // C starts the partner walk from host_client, not from svs.clients.
            let mut other = *hc;
            for j in i + 1..MAX_CLIENTS {
                other = other.wrapping_add(f.client_size);
                if state(other) != f.spawned as c_uint || *at::<c_int>(other, f.spectator) != 0 {
                    continue;
                }

                let to = *at::<Vec3>(edict_of(other), f.origin);
                let from = *at::<Vec3>(edict_of(*hc), f.origin);
                let d = [to[0] - from[0], to[1] - from[1], to[2] - from[2]];
                // VectorNormalize's return; the normalized vector is unused.
                let dist = sqrt((d[0] * d[0] + d[1] * d[1] + d[2] * d[2]) as f64) as f32;
                if dist > *f.name_distance {
                    continue;
                }

                let mut org2 = to;
                org2[2] += 24.0;

                let origin = (&raw mut vec3_origin).cast::<f32>();
                let trace = SV_Move(org1.as_mut_ptr(), origin, origin, org2.as_mut_ptr(), 0, edict_of(*hc));
                if trace.ent == edict_of(other).cast() {
                    if valid_to_show_name(edict_of(other)) {
                        *at::<c_uint>(*hc, f.piv) |= 1 << j;
                    }
                    if valid_to_show_name(edict_of(*hc)) {
                        *at::<c_uint>(other, f.piv) |= 1 << i;
                    }
                }
            }
            *at::<f32>(edict_of(*hc), f.hull) = save_hull;
        }
        *hc = (*hc).wrapping_add(f.client_size);
    }
}

unsafe fn update_to_reliable_messages() {
    let f = facts();
    let hc = f.host_client;

    let check_piv = *f.time - *f.next_piv >= 1.0;
    if check_piv {
        *f.next_piv = *f.time + 1.0;
        update_piv();
    }

    *hc = client(0);
    for i in 0..MAX_CLIENTS {
        if state(*hc) == f.spawned as c_uint {
            let sendinfo = at::<c_int>(*hc, f.sendinfo);
            if *sendinfo != 0 {
                *sendinfo = 0;
                SV_FullClientUpdate(*hc, f.reliable);
            }

            if *at::<c_int>(*hc, f.old_frags) as f32 != *at::<f32>(edict_of(*hc), f.frags) {
                for j in 0..MAX_CLIENTS {
                    let cl = client(j);
                    if state(cl) < f.connected as c_uint {
                        continue;
                    }
                    let msg = message(cl);
                    MSG_WriteByte(msg, f.dminfo);
                    MSG_WriteByte(msg, i as c_int);
                    MSG_WriteShort(msg, cvt_c(*at::<f32>(edict_of(*hc), f.frags)));
                    let class = (*at::<c_int>(*hc, f.playerclass)).wrapping_shl(5);
                    MSG_WriteByte(msg, class | (cvt_c(*at::<f32>(edict_of(*hc), f.level)) & 31));

                    if *f.dm_mode == f.siege && !(*f.def_losses).is_null() {
                        MSG_WriteByte(msg, f.siege_losses);
                        MSG_WriteByte(msg, cvt_c(**f.def_losses));
                        MSG_WriteByte(msg, cvt_c(**f.att_losses));
                    }
                }
                *at::<c_int>(*hc, f.old_frags) = cvt_c(*at::<f32>(edict_of(*hc), f.frags));
            }

            SV_WriteInventory(*hc, edict_of(*hc), message(*hc));

            if check_piv && *at::<c_uint>(*hc, f.piv) != *at::<c_uint>(*hc, f.last_piv) {
                MSG_WriteByte(message(*hc), f.update_piv);
                MSG_WriteLong(message(*hc), *at::<c_uint>(*hc, f.piv) as c_int);
                *at::<c_uint>(*hc, f.last_piv) = *at::<c_uint>(*hc, f.piv);
            }

            let ent = edict_of(*hc);
            for (field, offset, opcode) in [(c"gravity", f.entgravity, f.gravity), (c"maxspeed", f.maxspeed, f.speed)] {
                let val = GetEdictFieldValue(ent, field.as_ptr());
                if !val.is_null() && *at::<f32>(*hc, offset) != *val {
                    *at::<f32>(*hc, offset) = *val;
                    MSG_WriteByte(message(*hc), opcode);
                    MSG_WriteFloat(message(*hc), *at::<f32>(*hc, offset));
                }
            }
        }
        *hc = (*hc).wrapping_add(f.client_size);
    }

    if (*f.datagram).overflowed != 0 {
        SZ_Clear(f.datagram);
    }

    // Reliables go to all connected or spawned clients, datagrams only to spawned.
    for j in 0..MAX_CLIENTS {
        let cl = client(j);
        if state(cl) < f.connected as c_uint {
            continue;
        }
        SZ_Write(message(cl), (*f.reliable).data.cast(), (*f.reliable).cursize);
        if state(cl) != f.spawned as c_uint {
            continue;
        }
        SZ_Write(at(cl, f.client_datagram), (*f.datagram).data.cast(), (*f.datagram).cursize);
    }

    SZ_Clear(f.reliable);
    SZ_Clear(f.datagram);
}

unsafe fn cleanup_ents() {
    let f = facts();
    let size = *f.edict_size as usize;
    let mut ent = (*f.edicts).wrapping_add(size);
    let mut e = 1;
    while e < *f.num_edicts {
        let effects = at::<f32>(ent, f.effects);
        *effects = (cvt_c(*effects) & !f.muzzleflash) as f32;
        *at::<f32>(ent, f.wpn_sound) = 0.0;
        e += 1;
        ent = ent.wrapping_add(size);
    }
}

crate::vm_export!(SV_SendClientMessages, SV_TrySendClientMessages, send_client_messages());

pub(crate) unsafe fn send_client_messages() -> VmResult<()> {
    let f = facts();
    update_to_reliable_messages();

    for i in 0..MAX_CLIENTS {
        let c = client(i);
        if state(c) == 0 {
            continue;
        }
        if (*message(c)).overflowed != 0 {
            SZ_Clear(message(c));
            SZ_Clear(at(c, f.client_datagram));
            let name = at::<c_char>(c, f.name);
            SV_BroadcastPrintf(f.high, c"%s overflowed\n".as_ptr(), name);
            CON_Printf(f.normal, c"WARNING: reliable overflow for %s\n".as_ptr(), name);
            drop_client(c)?;
            *at::<c_int>(c, f.send_message) = 1;
            // Do not choke the disconnect.
            *at::<f64>(c, f.cleartime) = 0.0;
        }

        let send = at::<c_int>(c, f.send_message);
        if *send == 0 {
            continue;
        }
        *send = 0;
        if Netchan_CanPacket(at(c, f.netchan)) == 0 {
            let choke = at::<c_int>(c, f.chokecount);
            *choke = (*choke).wrapping_add(1);
            continue;
        }

        if state(c) == f.spawned as c_uint {
            send_client_datagram(c)?;
        } else {
            Netchan_Transmit(at(c, f.netchan), 0, core::ptr::null_mut());
        }
    }

    cleanup_ents();
    Ok(())
}

crate::vm_export!(SV_SendMessagesToAll, SV_TrySendMessagesToAll, send_messages_to_all());

pub(crate) unsafe fn send_messages_to_all() -> VmResult<()> {
    let f = facts();
    for i in 0..MAX_CLIENTS {
        let c = client(i);
        if state(c) != 0 {
            *at::<c_int>(c, f.send_message) = 1;
        }
    }
    send_client_messages()?;
    Ok(())
}
