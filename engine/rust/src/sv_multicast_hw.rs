// SPDX-License-Identifier: GPL-2.0-or-later
//
// HexenWorld multicast, sounds and particles, from engine/hexenworld/server/sv_send.c.
// Copyright (C) 1996-1997  Id Software, Inc.
// Copyright (C) 1997-1998  Raven Software Corp.
// Copyright (C) 2026 Hexenwail contributors.
//
// The server owns the map, edicts, precache and all buffers. Keep no references
// to mutable state across engine calls; the recipient mask is visible even to
// an overflow callback partway through a send.

#![deny(unsafe_op_in_unsafe_fn)]

use core::ffi::{c_char, c_int, c_uint};

use crate::msg_io::{MSG_WriteAngle, MSG_WriteByte, MSG_WriteShort};
use crate::sizebuf::{SizeBufC, SZ_Clear, SZ_Write};
use crate::sv_event_wire as wire;
use wire::SoundResult;

type Vec3 = [f32; 3];

#[repr(C)]
struct TargetFacts {
    multicast: *mut SizeBufC,
    clients: *mut u8,
    world: *const *mut u8,
    pvs: *const *const u8,
    phs: *const *const u8,
    sounds: *const *const c_char,
    overflow: *const c_int,
    use_phs: *const c_int,
    client_size: usize,
    state: usize,
    edict: usize,
    reliable: usize,
    datagram: usize,
    leaf_size: usize,
    leafs: usize,
    numleafs: usize,
    origin: usize,
    mins: usize,
    maxs: usize,
    solid: usize,
    spawned: c_int,
    bsp: c_int,
    max_sounds: c_int,
    volume: c_int,
    attenuation: c_int,
    default_volume: c_int,
    default_attenuation: f32,
    stop: c_int,
    update: c_int,
    sound: c_int,
    particle: c_int,
    particle2: c_int,
    particle3: c_int,
    particle4: c_int,
    rain: c_int,
    normal: c_uint,
    developer: c_uint,
    terminal: c_uint,
}

extern "C" {
    static SvMulticastHw_TargetFacts: TargetFacts;
    static mut clients_multicast: c_uint;
    fn Mod_PointInLeaf(point: *const f32, world: *mut u8) -> *const u8;
    fn NUM_FOR_EDICT(entity: *mut u8) -> c_int;
    fn strcmp(a: *const c_char, b: *const c_char) -> c_int;
    fn CON_Printf(flags: c_uint, fmt: *const c_char, ...);
    fn SV_Error(fmt: *const c_char, ...) -> !;
}

const ALL: c_int = 0;
const PHS: c_int = 1;
const PVS: c_int = 2;
const ALL_R: c_int = 3;
const PHS_R: c_int = 4;
const PVS_R: c_int = 5;
const PHS_OVERRIDE_R: c_int = 8;

#[forbid(unsafe_code)]
mod routing {
    use super::{c_int, wire, TargetFacts, ALL, ALL_R, PHS, PHS_OVERRIDE_R, PHS_R, PVS, PVS_R};

    // SV_CalcPHS stores rows 0..=count, each with count word-padded
    // bits for leaves 1..=count (#1131). Row zero is the fallback.
    pub(super) fn row(to: c_int, leaf: Option<usize>, count: usize) -> Option<(bool, usize)> {
        let leaf = leaf.filter(|&n| n <= count).unwrap_or(0);
        let (hearable, source) = match to {
            ALL | ALL_R => (false, 0),
            PHS | PHS_R => (true, leaf),
            PVS | PVS_R => (false, leaf),
            _ => return None,
        };
        Some((hearable, source * ((count + 31) >> 5) * 4))
    }

    // Missing leaves and solid space have no visibility bit; don't suppress.
    pub(super) fn listener_bit(leaf: Option<usize>, count: usize) -> Option<usize> {
        leaf.filter(|&n| n > 0 && n <= count).map(|n| n - 1)
    }

    pub(super) fn sound_to(channel: c_int, use_phs: impl FnOnce() -> bool) -> c_int {
        if channel & PHS_OVERRIDE_R != 0 {
            ALL_R
        } else if use_phs() {
            PHS
        } else {
            ALL
        }
    }

    pub(super) fn sound_field(
        f: &TargetFacts, ent: c_int, channel: c_int, volume: c_int, attenuation: f32,
    ) -> c_int {
        let mut field = wire::packed_channel(ent, channel & 7);
        if volume != f.default_volume {
            field |= f.volume;
        }
        if attenuation != f.default_attenuation {
            field |= f.attenuation;
        }
        field
    }
}

fn facts() -> &'static TargetFacts {
    // SAFETY: sv_multicast_hw_target.c defines this const table for the
    // process lifetime. Its pointer targets are not borrowed here.
    unsafe { &SvMulticastHw_TargetFacts }
}

/// # Safety
/// `origin` covers three floats. `world` and its leaf array must remain live;
/// Mod_PointInLeaf must return null or a pointer into that same array.
unsafe fn leaf_number(origin: *const f32, world: *mut u8) -> Option<usize> {
    let f = facts();
    // SAFETY: both inputs are valid for the synchronous BSP query.
    let leaf = unsafe { Mod_PointInLeaf(origin, world) };
    if leaf.is_null() {
        return None;
    }
    // SAFETY: the target offset locates the base of the queried leaf array.
    let bytes = unsafe { leaf.offset_from(*world.add(f.leafs).cast::<*const u8>()) };
    Some(bytes as usize / f.leaf_size)
}

/// # Safety
/// Server-thread access to 32 live client slots and the initialized multicast
/// buffer. Spawned destinations must stay writable and disjoint from the
/// staging bytes across `include` and overflow callbacks.
unsafe fn distribute(reliable: bool, mut include: impl FnMut(*mut u8, c_uint) -> bool) {
    let f = facts();
    let msg = f.multicast;
    let dest = if reliable { f.reliable } else { f.datagram };
    for i in 0..32 {
        let client = f.clients.wrapping_add(i * f.client_size);
        let bit = 1 << i;
        // SAFETY: the target supplies the state offset in each of the 32 slots.
        let state = unsafe { *client.add(f.state).cast::<c_int>() };
        if state == f.spawned && include(client, bit) {
            // SAFETY: only the server thread updates the mask. Publish the
            // bit before copying from the live, disjoint staging buffer.
            unsafe {
                clients_multicast |= bit;
                SZ_Write(client.add(dest).cast(), (*msg).data.cast(), (*msg).cursize);
            }
        }
    }
    // SAFETY: the stage remains live after the last recipient.
    unsafe { SZ_Clear(msg) };
}

/// # Safety
/// On the server thread, supply a readable three-float origin, a loaded
/// world with its leaf and visibility tables, live spawned edicts and the
/// buffers required by `distribute`. Keep these allocations live across calls.
#[no_mangle]
pub unsafe extern "C" fn SV_Multicast(origin: *const f32, to: c_int) {
    let f = facts();
    // SAFETY: exclusive server-thread access; reset before the first BSP query.
    let (world, count) = unsafe {
        clients_multicast = 0;
        let world = *f.world;
        (world, *world.add(f.numleafs).cast::<c_int>() as usize)
    };
    // SAFETY: the origin and loaded world meet the query contract.
    let leaf = unsafe { leaf_number(origin, world) };
    let Some((hearable, offset)) = routing::row(to, leaf, count) else {
        // SAFETY: the literal matches the static function name and integer.
        unsafe { SV_Error(c"%s: bad to: %i".as_ptr(), c"SV_Multicast".as_ptr(), to) }
    };
    // SAFETY: routing selected a word-aligned row in the loaded map's table.
    let row = unsafe { (if hearable { *f.phs } else { *f.pvs }).add(offset) };
    let include = |client: *mut u8, _| {
        // SAFETY: distribute only passes spawned clients with live edicts.
        let mut point = unsafe {
            let ent = *client.add(f.edict).cast::<*const u8>();
            *ent.add(f.origin).cast::<Vec3>()
        };
        point[2] += 16.0;
        // SAFETY: the stack copy and loaded world survive this BSP query.
        let leaf = unsafe { leaf_number(point.as_ptr(), world) };
        let Some(bit) = routing::listener_bit(leaf, count)
        else {
            return true;
        };
        // SAFETY: listener_bit bounds this byte to the selected row.
        if unsafe { *row.add(bit >> 3) } & (1 << (bit & 7)) != 0 {
            return true;
        }
        // SAFETY: the map's table pointer is live, but may have changed.
        if row == unsafe { *f.pvs } {
            // SAFETY: static format without arguments on the server thread.
            unsafe { CON_Printf(f.terminal, c"suppressed multicast to all!!!\n".as_ptr()) };
        }
        false
    };
    // SAFETY: the server retains all slots and buffers through delivery.
    unsafe { distribute(to >= ALL_R, include) };
}

/// # Safety
/// The caller must satisfy `distribute`'s server-thread and buffer contract.
#[no_mangle]
pub unsafe extern "C" fn SV_MulticastSpecific(clients: c_uint, reliable: c_int) {
    // SAFETY: the recipient mask belongs to this server thread.
    unsafe { clients_multicast = 0 };
    // SAFETY: the caller provides all slots and buffers; the filter is local.
    unsafe { distribute(reliable != 0, |_, bit| clients & bit != 0) };
}

/// # Safety
/// `entity` must point to an initialized server edict with readable bounds.
unsafe fn sound_origin(entity: *mut u8, position_update: bool) -> (Vec3, Vec3) {
    let f = facts();
    // SAFETY: the target describes the live edict's origin and solid fields.
    let (origin, solid) = unsafe {
        (*entity.add(f.origin).cast::<Vec3>(), *entity.add(f.solid).cast::<f32>())
    };
    let brush = solid == f.bsp as f32;
    if !brush && !position_update {
        return (origin, origin);
    }
    // SAFETY: both three-float bounds are in the same edict.
    let (mins, maxs) = unsafe {
        (*entity.add(f.mins).cast::<Vec3>(), *entity.add(f.maxs).cast::<Vec3>())
    };
    let center = wire::sound_center(origin, mins, maxs);
    (if brush { center } else { origin }, center)
}

/// # Safety
/// Supply a live server edict and the world and buffers required by `SV_Multicast`.
#[no_mangle]
pub unsafe extern "C" fn SV_StopSound(entity: *mut u8, channel: c_int) {
    let f = facts();
    // SAFETY: the caller's edict remains in the VM array across the lookup.
    let ent = unsafe { NUM_FOR_EDICT(entity) };
    let channel = wire::packed_channel(ent, channel);
    // SAFETY: the edict fields remain readable after NUM_FOR_EDICT.
    let (origin, _) = unsafe { sound_origin(entity, false) };
    // SAFETY: the stage and map are live and the stack origin spans delivery.
    unsafe {
        MSG_WriteByte(f.multicast, f.stop);
        MSG_WriteShort(f.multicast, channel);
        SV_Multicast(origin.as_ptr(), ALL_R);
    }
}

/// # Safety
/// Supply a live server edict and the world and buffers required by `SV_Multicast`.
#[no_mangle]
pub unsafe extern "C" fn SV_UpdateSoundPos(entity: *mut u8, channel: c_int) {
    let f = facts();
    // SAFETY: the caller's edict is in the server's VM array.
    let ent = unsafe { NUM_FOR_EDICT(entity) };
    let channel = wire::packed_channel(ent, channel);
    // Updates transmit the centre even for non-brush entities, but still
    // determine hearability from the ordinary sound origin.
    // SAFETY: the edict fields remain readable after NUM_FOR_EDICT.
    let (origin, center) = unsafe { sound_origin(entity, true) };
    // SAFETY: the stage and map are live; both stack vectors span delivery.
    unsafe {
        MSG_WriteByte(f.multicast, f.update);
        MSG_WriteShort(f.multicast, channel);
        wire::coords(f.multicast, center.as_ptr());
        SV_Multicast(origin.as_ptr(), PHS);
    }
}

/// # Safety
/// `sample` and all non-null entries of the live precache must be C strings.
unsafe fn precached(sample: *const c_char) -> Option<c_int> {
    let f = facts();
    for i in 0..f.max_sounds {
        // SAFETY: max_sounds is the target's precache capacity.
        let name = unsafe { *f.sounds.add(i as usize) };
        if name.is_null() {
            break;
        }
        // SAFETY: both strings are non-null and terminated.
        if unsafe { strcmp(sample, name) } == 0 {
            return Some(i);
        }
    }
    None
}

/// # Safety
/// Supply a live edict, a NUL-terminated sample, initialized sound precache
/// and cvars, and the world and buffers required by `SV_Multicast`.
#[cfg_attr(not(feature = "engine_storage"), no_mangle)]
pub unsafe extern "C" fn SvMulticastHw_TryStartSound(
    entity: *mut u8, channel: c_int, sample: *const c_char, volume: c_int, attenuation: f32,
) -> SoundResult {
    let f = facts();
    let name = c"SV_StartSound".as_ptr();
    if let Err(status) = wire::validate_sound(channel, volume, attenuation, 15) {
        return status;
    }
    // SAFETY: sample and any populated precache entry remain readable.
    let Some(sound) = (unsafe { precached(sample) }) else {
        // Campaign maps that exhausted the precache warned at map load.
        // SAFETY: live overflow flag and two terminated strings for the format.
        let flags = if unsafe { *f.overflow } != 0 { f.developer } else { f.normal };
        unsafe { CON_Printf(flags, c"%s: %s not precached\n".as_ptr(), name, sample) };
        return SoundResult::Ok;
    };
    // SAFETY: the edict is in the server's VM array.
    let ent = unsafe { NUM_FOR_EDICT(entity) };
    // SAFETY: the server owns the initialized sv_phs integer.
    let to = routing::sound_to(channel, || unsafe { *f.use_phs != 0 });
    let field = routing::sound_field(f, ent, channel, volume, attenuation);
    // SAFETY: the edict fields remain readable after NUM_FOR_EDICT.
    let (origin, _) = unsafe { sound_origin(entity, false) };
    // SAFETY: the stage and map remain live across each individual write;
    // origin is a stack copy valid until multicast returns.
    unsafe {
        MSG_WriteByte(f.multicast, f.sound);
        MSG_WriteShort(f.multicast, field);
        wire::sound_options(f.multicast, field, f.volume, f.attenuation, volume, attenuation, 32.0);
        MSG_WriteByte(f.multicast, sound);
        wire::coords(f.multicast, origin.as_ptr());
        SV_Multicast(origin.as_ptr(), to);
    }
    SoundResult::Ok
}

/// # Safety
/// Meet `SV_Multicast`'s contract and keep both three-float vectors readable.
#[no_mangle]
pub unsafe extern "C" fn SV_StartParticle(org: *const f32, dir: *const f32, color: c_int, count: c_int) {
    let f = facts();
    // SAFETY: both vectors and the live stage survive overflow and delivery.
    unsafe {
        wire::particle(f.multicast, f.particle, org, dir, color, count);
        SV_Multicast(org, PVS);
    }
}

/// # Safety
/// Meet `SV_Multicast`'s contract and keep all three-float vectors readable.
#[no_mangle]
pub unsafe extern "C" fn SV_StartParticle2(
    org: *const f32, dmin: *const f32, dmax: *const f32, color: c_int, effect: c_int, count: c_int,
) {
    let f = facts();
    // SAFETY: the origin, bounds and stage survive overflow and delivery.
    unsafe {
        wire::particle2(f.multicast, f.particle2, org, [dmin, dmax], color, effect, count);
        SV_Multicast(org, PVS);
    }
}

/// # Safety
/// Meet `SV_Multicast`'s contract and keep both three-float vectors readable.
#[no_mangle]
pub unsafe extern "C" fn SV_StartParticle3(
    org: *const f32, size: *const f32, color: c_int, effect: c_int, count: c_int,
) {
    let f = facts();
    // SAFETY: both vectors and the live stage survive overflow and delivery.
    unsafe {
        wire::particle3(f.multicast, f.particle3, org, size, color, effect, count);
        SV_Multicast(org, PVS);
    }
}

/// # Safety
/// Meet `SV_Multicast`'s contract and keep the three-float origin readable.
#[no_mangle]
pub unsafe extern "C" fn SV_StartParticle4(
    org: *const f32, radius: f32, color: c_int, effect: c_int, count: c_int,
) {
    let f = facts();
    // SAFETY: the origin and live stage survive overflow and delivery.
    unsafe {
        wire::particle4(f.multicast, f.particle4, org, radius, color, effect, count);
        SV_Multicast(org, PVS);
    }
}

/// # Safety
/// Meet `SV_Multicast`'s contract and keep both three-float vectors readable.
#[no_mangle]
pub unsafe extern "C" fn SV_StartRainEffect(
    org: *const f32, size: *const f32, x_dir: c_int, y_dir: c_int, color: c_int, count: c_int,
) {
    let f = facts();
    let msg = f.multicast;
    // SAFETY: both input vectors remain readable across the staged writes.
    unsafe {
        wire::effect_begin(msg, f.rain, org);
        wire::coords(msg, size);
    }
    // SAFETY: the caller keeps the stage and map live through delivery.
    unsafe {
        MSG_WriteAngle(msg, x_dir as f32);
        MSG_WriteAngle(msg, y_dir as f32);
        MSG_WriteShort(msg, color);
        MSG_WriteShort(msg, count);
        SV_Multicast(org, PVS);
    }
}
