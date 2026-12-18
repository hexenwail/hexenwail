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

use core::ffi::{c_char, c_int, c_uint};

use crate::msg_io::{
    MSG_WriteAngle, MSG_WriteByte, MSG_WriteChar, MSG_WriteCoord, MSG_WriteFloat, MSG_WriteShort,
};
use crate::sizebuf::{SizeBufC, SZ_Clear, SZ_Write};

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

unsafe fn leaf_number(origin: *const f32, world: *mut u8) -> Option<usize> {
    let f = &SvMulticastHw_TargetFacts;
    let leaf = Mod_PointInLeaf(origin, world);
    if leaf.is_null() {
        return None;
    }
    let base = *world.add(f.leafs).cast::<*const u8>();
    Some(leaf.offset_from(base) as usize / f.leaf_size)
}

unsafe fn distribute(reliable: bool, mut include: impl FnMut(*mut u8, c_uint) -> bool) {
    let f = &SvMulticastHw_TargetFacts;
    let msg = f.multicast;
    let dest = if reliable { f.reliable } else { f.datagram };
    for i in 0..32 {
        let client = f.clients.add(i * f.client_size);
        let bit = 1 << i;
        if *client.add(f.state).cast::<c_int>() == f.spawned && include(client, bit) {
            clients_multicast |= bit;
            SZ_Write(client.add(dest).cast(), (*msg).data.cast(), (*msg).cursize);
        }
    }
    SZ_Clear(msg);
}

// SV_CalcPHS allocates numleafs word-padded rows, including row zero, but
// client bits are one-based. For leaf zero C tested the preceding row's last
// bit. Preserve that when it exists, never read before the first row. A
// terminal source leaf can itself be one past the last row (numleafs excludes
// the solid leaf); use row zero as for a null source when its bit is missing.
fn visibility_bit(source: usize, client: usize, rows: usize, stride: usize) -> Option<usize> {
    if client == 0 && source <= rows {
        return (source * stride).checked_sub(1);
    }
    let row = if source < rows { source } else { 0 };
    (row * stride + client).checked_sub(1).filter(|&bit| bit < rows * stride)
}

#[no_mangle]
pub unsafe extern "C" fn SV_Multicast(origin: *const f32, to: c_int) {
    let f = &SvMulticastHw_TargetFacts;
    clients_multicast = 0;
    let world = *f.world;
    let leaf = leaf_number(origin, world).unwrap_or(0);
    let (mask, source) = match to {
        ALL | ALL_R => (*f.pvs, 0),
        PHS | PHS_R => (*f.phs, leaf),
        PVS | PVS_R => (*f.pvs, leaf),
        _ => SV_Error(c"%s: bad to: %i".as_ptr(), c"SV_Multicast".as_ptr(), to),
    };
    let rows = *world.add(f.numleafs).cast::<c_int>() as usize;
    let stride = (rows + 31) & !31;
    distribute(to >= ALL_R, |client, _| {
        let ent = *client.add(f.edict).cast::<*const u8>();
        let mut point = *ent.add(f.origin).cast::<Vec3>();
        point[2] += 16.0;
        let Some(leaf) = leaf_number(point.as_ptr(), world) else { return true };
        let Some(bit) = visibility_bit(source, leaf, rows, stride) else { return true };
        if *mask.add(bit >> 3) & (1 << (bit & 7)) != 0 {
            return true;
        }
        if (source == 0 || (source >= rows && leaf != 0)) && mask == *f.pvs {
            CON_Printf(f.terminal, c"suppressed multicast to all!!!\n".as_ptr());
        }
        false
    });
}

#[no_mangle]
pub unsafe extern "C" fn SV_MulticastSpecific(clients: c_uint, reliable: c_int) {
    clients_multicast = 0;
    distribute(reliable != 0, |_, bit| clients & bit != 0);
}

unsafe fn coords(v: Vec3) {
    for value in v {
        MSG_WriteCoord(SvMulticastHw_TargetFacts.multicast, value);
    }
}

unsafe fn sound_origin(entity: *mut u8, position_update: bool) -> (Vec3, Vec3) {
    let f = &SvMulticastHw_TargetFacts;
    let origin = *entity.add(f.origin).cast::<Vec3>();
    let brush = *entity.add(f.solid).cast::<f32>() == f.bsp as f32;
    if !brush && !position_update {
        return (origin, origin);
    }
    // Only the sum in parentheses is float in the original expression.
    let mins = *entity.add(f.mins).cast::<Vec3>();
    let maxs = *entity.add(f.maxs).cast::<Vec3>();
    let center = core::array::from_fn(|i| {
        (origin[i] as f64 + 0.5 * (mins[i] + maxs[i]) as f64) as f32
    });
    (if brush { center } else { origin }, center)
}

#[no_mangle]
pub unsafe extern "C" fn SV_StopSound(entity: *mut u8, channel: c_int) {
    let f = &SvMulticastHw_TargetFacts;
    let channel = (NUM_FOR_EDICT(entity) << 3) | channel;
    let (origin, _) = sound_origin(entity, false);
    MSG_WriteByte(f.multicast, f.stop);
    MSG_WriteShort(f.multicast, channel);
    SV_Multicast(origin.as_ptr(), ALL_R);
}

#[no_mangle]
pub unsafe extern "C" fn SV_UpdateSoundPos(entity: *mut u8, channel: c_int) {
    let f = &SvMulticastHw_TargetFacts;
    let channel = (NUM_FOR_EDICT(entity) << 3) | channel;
    // Updates transmit the centre even for non-brush entities, but still
    // determine hearability from the ordinary sound origin.
    let (origin, center) = sound_origin(entity, true);
    MSG_WriteByte(f.multicast, f.update);
    MSG_WriteShort(f.multicast, channel);
    coords(center);
    SV_Multicast(origin.as_ptr(), PHS);
}

unsafe fn precached(sample: *const c_char) -> Option<c_int> {
    let f = &SvMulticastHw_TargetFacts;
    for i in 0..f.max_sounds {
        let name = *f.sounds.add(i as usize);
        if name.is_null() {
            break;
        }
        if strcmp(sample, name) == 0 {
            return Some(i);
        }
    }
    None
}

#[no_mangle]
pub unsafe extern "C" fn SV_StartSound(
    entity: *mut u8, channel: c_int, sample: *const c_char, volume: c_int, attenuation: f32,
) {
    let f = &SvMulticastHw_TargetFacts;
    let name = c"SV_StartSound".as_ptr();
    if !(0..=255).contains(&volume) {
        SV_Error(c"%s: volume = %i".as_ptr(), name, volume);
    }
    if attenuation < 0.0 || attenuation > 4.0 {
        SV_Error(c"%s: attenuation = %f".as_ptr(), name, attenuation as f64);
    }
    if !(0..=15).contains(&channel) {
        SV_Error(c"%s: channel = %i".as_ptr(), name, channel);
    }
    let Some(sound) = precached(sample) else {
        // Campaign maps that exhausted the precache warned at map load.
        let flags = if *f.overflow != 0 { f.developer } else { f.normal };
        CON_Printf(flags, c"%s: %s not precached\n".as_ptr(), name, sample);
        return;
    };
    let ent = NUM_FOR_EDICT(entity);
    let to = if channel & PHS_OVERRIDE_R != 0 {
        ALL_R
    } else if *f.use_phs == 0 {
        ALL
    } else {
        PHS
    };
    let mut field = (ent << 3) | (channel & 7);
    if volume != f.default_volume {
        field |= f.volume;
    }
    if attenuation != f.default_attenuation {
        field |= f.attenuation;
    }
    let (origin, _) = sound_origin(entity, false);
    MSG_WriteByte(f.multicast, f.sound);
    MSG_WriteShort(f.multicast, field);
    if field & f.volume != 0 {
        MSG_WriteByte(f.multicast, volume);
    }
    if field & f.attenuation != 0 {
        MSG_WriteByte(f.multicast, (attenuation * 32.0) as c_int);
    }
    MSG_WriteByte(f.multicast, sound);
    coords(origin);
    SV_Multicast(origin.as_ptr(), to);
}

// Match the host C conversion for out-of-range QuakeC inputs, as in sv_user_hw.
fn integer(value: f32) -> c_int {
    #[cfg(any(target_arch = "x86", target_arch = "x86_64"))]
    if value.is_nan() || value >= 2147483648.0 {
        return c_int::MIN;
    }
    value as c_int
}

unsafe fn effect_begin(opcode: c_int, org: *const f32) -> *mut SizeBufC {
    let msg = SvMulticastHw_TargetFacts.multicast;
    MSG_WriteByte(msg, opcode);
    coords(*org.cast::<Vec3>());
    msg
}

unsafe fn particle_end(org: *const f32, color: c_int, effect: c_int, count: c_int) {
    let msg = SvMulticastHw_TargetFacts.multicast;
    MSG_WriteShort(msg, color);
    MSG_WriteByte(msg, count);
    MSG_WriteByte(msg, effect);
    SV_Multicast(org, PVS);
}

#[no_mangle]
pub unsafe extern "C" fn SV_StartParticle(org: *const f32, dir: *const f32, color: c_int, count: c_int) {
    let msg = effect_begin(SvMulticastHw_TargetFacts.particle, org);
    for value in *dir.cast::<Vec3>() {
        MSG_WriteChar(msg, integer(value * 16.0).clamp(-128, 127));
    }
    MSG_WriteByte(msg, count);
    MSG_WriteByte(msg, color);
    SV_Multicast(org, PVS);
}

#[no_mangle]
pub unsafe extern "C" fn SV_StartParticle2(
    org: *const f32, dmin: *const f32, dmax: *const f32, color: c_int, effect: c_int, count: c_int,
) {
    let msg = effect_begin(SvMulticastHw_TargetFacts.particle2, org);
    for bound in [dmin, dmax] {
        for value in *bound.cast::<Vec3>() {
            MSG_WriteFloat(msg, value);
        }
    }
    particle_end(org, color, effect, count);
}

#[no_mangle]
pub unsafe extern "C" fn SV_StartParticle3(
    org: *const f32, size: *const f32, color: c_int, effect: c_int, count: c_int,
) {
    let msg = effect_begin(SvMulticastHw_TargetFacts.particle3, org);
    for value in *size.cast::<Vec3>() {
        MSG_WriteByte(msg, integer(value));
    }
    particle_end(org, color, effect, count);
}

#[no_mangle]
pub unsafe extern "C" fn SV_StartParticle4(
    org: *const f32, radius: f32, color: c_int, effect: c_int, count: c_int,
) {
    let msg = effect_begin(SvMulticastHw_TargetFacts.particle4, org);
    MSG_WriteByte(msg, integer(radius));
    particle_end(org, color, effect, count);
}

#[no_mangle]
pub unsafe extern "C" fn SV_StartRainEffect(
    org: *const f32, size: *const f32, x_dir: c_int, y_dir: c_int, color: c_int, count: c_int,
) {
    let msg = effect_begin(SvMulticastHw_TargetFacts.rain, org);
    coords(*size.cast::<Vec3>());
    MSG_WriteAngle(msg, x_dir as f32);
    MSG_WriteAngle(msg, y_dir as f32);
    MSG_WriteShort(msg, color);
    MSG_WriteShort(msg, count);
    SV_Multicast(org, PVS);
}
