// SPDX-License-Identifier: GPL-2.0-or-later
// Copyright (C) 1996-1997  Id Software, Inc.
// Copyright (C) 1997-1998  Raven Software Corp.
// Copyright (C) 2026 Hexenwail contributors.
// Temporary effects shared by the Hexen II and HexenWorld readers. Decode
// before handing off to the host: model loads and script effects can abort.

#![deny(unsafe_op_in_unsafe_fn)]

use crate::msg_io::{
    msg_badread, MSG_ReadByte as byte, MSG_ReadCoord as coord, MSG_ReadShort as short,
};
use core::{ffi::c_char, ptr};

type Text = *const c_char;
type Sound = *mut u8;
const SPIKE: i32 = 0;
const SUPER: i32 = 1;
const GUN: i32 = 2;
const EXPLODE: i32 = 3;
const TAR: i32 = 4;
const BLOOD: i32 = 12;
const LIGHTNING_BLOOD: i32 = 13;
const WIZ: i32 = 7;
const KNIGHT: i32 = 8;
const LIGHTNING1: i32 = 5;
const LIGHTNING2: i32 = 6;
const LIGHTNING3: i32 = 9;
const LAVA_SPLASH: i32 = 10;
const TELEPORT_SPLASH: i32 = 11;
use crate::stream_kind as stream;

// Payload bytes after the HW type. Shared H2 layouts and variable beams
// bypass this table. Coordinates and shorts occupy two bytes, longs four.
#[cfg(feature = "cl_hw_serverdata")]
static HW_FIXED_SIZE: [u8; 82] = {
    let mut sizes = [0; 82];
    sizes[2] = 1 + 6; // GUNSHOT: count, pos
    sizes[4] = 6; // TAREXPLOSION: pos
    sizes[12] = 1 + 6; // BLOOD: count, pos
    sizes[13] = 6; // LIGHTNINGBLOOD: pos
    sizes[33] = 6; // BIGGRENADE: pos
    sizes[34] = 6 + 6 + 1 + 1; // CHUNK: pos, vel, type, count
    sizes[35] = 1 + 6 + 6; // HWBONEPOWER: count, pos, movedir
    sizes[36] = 1 + 6; // HWBONEPOWER2: hit, pos
    sizes[37] = 6; // METEORHIT
    sizes[38] = 6; // HWRAVENDIE
    sizes[39] = 6; // HWRAVENEXPLODE
    sizes[40] = 6 + 6 + 1 + 1; // XBOWHIT: pos, vel, type, damage
    sizes[41] = 6 + 6 + 1; // CHUNK2: pos, volume, type
    sizes[42] = 6 + 1; // ICEHIT: pos, person-or-wall
    sizes[43] = 2; // ICESTORM: entity
    sizes[44] = 6 + 4; // HWMISSILEFLASH: pos, two angle coords
    sizes[46] = 2; // LIGHTNING_HAMMER: entity
    sizes[47] = 6; // DRILLA_EXPLODE
    sizes[49] = 6 + 2; // HWTELEPORT: pos, skin
    sizes[50] = 6 + 2; // SWORD_EXPLOSION: pos, entity
    sizes[51] = 6; // AXE_BOUNCE
    sizes[52] = 6; // AXE_EXPLODE
    sizes[53] = 6; // TIME_BOMB
    sizes[54] = 6; // FIREBALL
    sizes[55] = 2 + 6 + 6; // SUNSTAFF_POWER: entity, vel, pos
    sizes[56] = 6; // PURIFY2_EXPLODE
    sizes[57] = 6 + 4; // PLAYER_DEATH: pos, angle pitch force style
    sizes[58] = 6 + 1 + 1 + 2; // PURIFY1_EFFECT: pos, angle, pitch, dist
    sizes[59] = 6 + 2; // TELEPORT_LINGER: pos, duration coord
    sizes[60] = 6 + 6; // LINE_EXPLOSION: start, end
    sizes[61] = 6 + 4; // METEOR_CRUSH: pos, long max distance
    sizes[63] = 6; // ACIDBALL
    sizes[64] = 6; // ACIDBLOB
    sizes[65] = 6 + 3; // FIREWALL: pos, angle, pitch, count
    sizes[66] = 6; // FIREWALL_IMPACT
    sizes[67] = 6 + 1; // HWBONERIC: pos, count
    sizes[68] = 6 + 3 + 4; // POWERFLAME: pos, angle pitch count, long time
    sizes[69] = 6 + 4; // BLOODRAIN: pos, angle pitch length health
    sizes[70] = 6 + 3; // AXE: pos, angle, pitch, trail
    sizes[71] = 6 + 3; // PURIFY2_MISSILE
    sizes[72] = 6 + 3; // SWORD_SHOT
    sizes[73] = 6 + 3; // ICESHOT
    sizes[74] = 6 + 3; // METEOR
    sizes[75] = 6 + 1 + 1 + 2 + 1; // LIGHTNINGBALL: pos, ang, pitch, speed, trail
    sizes[76] = 6 + 3; // MEGAMETEOR
    sizes[77] = 2 + 2; // CUBEBEAM: two entities
    sizes[78] = 2 + 6; // LIGHTNINGEXPLODE: entity, pos
    sizes[79] = 6 + 3; // ACID_BALL_FLY
    sizes[80] = 6 + 3; // ACID_BLOB_FLY
    sizes
};

#[cfg(feature = "cl_hw_serverdata")]
#[repr(C)]
struct TentPlan {
    route: i32,
    size: i32,
}

#[cfg(feature = "cl_hw_serverdata")]
impl TentPlan {
    const TABLE: i32 = -1;
    const IMPACT: i32 = -2;
    const BEAM: i32 = -3;
    const UNKNOWN: i32 = -4;
    const SKIP: i32 = -5;
}

// Only identical payloads can enter the H2 decoder. In particular HW gunshot
// carries a count, tar uses the HW sound bank, and 33 is a grenade, not a pulse.
#[cfg(feature = "cl_hw_serverdata")]
#[cfg_attr(not(feature = "engine_storage"), export_name = "HWCL_TEntRoute")]
extern "C" fn tent_route(wire: i32, world_loaded: i32) -> TentPlan {
    let size = i32::from(HW_FIXED_SIZE.get(wire as usize).copied().unwrap_or(0));
    let route = match wire {
        SPIKE | SUPER | EXPLODE | WIZ | KNIGHT | LIGHTNING1 | LIGHTNING2 | LIGHTNING3
        | LAVA_SPLASH | TELEPORT_SPLASH | stream::CHAIN..=stream::FAMINE => wire,
        62 => stream::SMALL,
        GUN | TAR | BLOOD | LIGHTNING_BLOOD => TentPlan::IMPACT,
        45 | 81 => TentPlan::BEAM,
        _ if size == 0 => TentPlan::UNKNOWN,
        // Between serverdata and model loading there is no world to trace.
        // Consume the fixed payload without spawning effects in the next map.
        _ if world_loaded == 0 => TentPlan::SKIP,
        _ => TentPlan::TABLE,
    };
    TentPlan { route, size }
}

#[cfg(feature = "cl_hw_serverdata")]
use crate::cl_debris::{material::{ACID, FLESH, ICE, METEOR}, ChunkTrails};

#[cfg(feature = "cl_hw_serverdata")]
struct Flight {
    angles: Vec3,
    velocity: Vec3,
    duration: f64,
}

#[cfg(any(feature = "engine_storage", feature = "cl_hw_serverdata"))]
pub(crate) fn sunstaff_trail(source: &mut Vec3, dest: &Vec3) {
    extern "C" {
        fn R_SunStaffTrail(source: *mut Vec3, dest: *const Vec3);
    }
    // SAFETY: the renderer advances the first endpoint in place and only
    // reads the distinct second endpoint. Neither borrow escapes the call.
    unsafe { R_SunStaffTrail(source, dest) };
}

#[cfg(all(feature = "cl_hw_serverdata", feature = "cl_entities"))]
#[repr(C)]
struct TentInputs<'a> {
    world: *const *const core::ffi::c_void,
    dt: *const f64,
    developer: *const i32,
    unit: f64,
    skin_count: i32,
    draw: extern "C" fn() -> i32,
    normalize: extern "C" fn(&mut Vec3) -> f32,
    sincos: extern "C" fn(f32, &mut f32, &mut f32),
    vectors: extern "C" fn(&mut Vec3, &mut Vec3, &mut Vec3, &mut Vec3),
    light: extern "C" fn(i32) -> &'a mut crate::cl_entities::Light,
    empty: extern "C" fn(&mut Vec3) -> i32,
    muzzle: MuzzleShot,
}

/// # Safety
/// Own MSG and the live renderer through all checked callbacks.
#[cfg(all(feature = "cl_hw_serverdata", feature = "cl_entities_hw", feature = "cl_predict_hw"))]
pub(crate) unsafe fn hw_temp_entity(now: f64) -> i32 {
    #[cfg(feature = "cl_entities")]
    extern "C" { static hwcl_tent_inputs: TentInputs<'static>; }
    // SAFETY: the client owns the immutable bindings and selected packet.
    unsafe { try_parse_temp_entity(now, #[cfg(feature = "cl_entities")] &hwcl_tent_inputs) }
}

/// # Safety
/// Own the active MSG cursor and live client callbacks, including H2 effect
/// storage for shared types. Host exits must wait until this frame returns.
#[cfg(feature = "cl_hw_serverdata")]
#[cfg_attr(feature = "cl_entities", export_name = "HWCL_TryParseTempEntity")]
unsafe extern "C" fn try_parse_temp_entity(
    now: f64, #[cfg(feature = "cl_entities")] inputs: &TentInputs<'_>,
) -> i32 {
    use crate::msg_io::msg_readcount;
    // SAFETY: one reader at a time owns the packet. No cursor borrow spans
    // callbacks. A cancelled host call must not trigger further reads.
    unsafe {
        let wire = byte();
        #[cfg(feature = "cl_entities")]
        let world = i32::from(!(*inputs.world).is_null());
        #[cfg(not(feature = "cl_entities"))]
        let world = 0;
        let TentPlan { route, size } = tent_route(wire, world);
        if msg_badread != 0 { return -1; }
        match route {
            TentPlan::IMPACT => try_read_impact(wire),
            TentPlan::BEAM => try_read_beam(wire, world, now, #[cfg(feature = "cl_entities")] inputs.draw),
            TentPlan::TABLE | TentPlan::SKIP => {
                let start = msg_readcount;
                #[cfg(feature = "cl_entities")]
                let before = (route == TentPlan::TABLE && *inputs.developer >= 2)
                    .then(|| (TENT_ALLOCS, TENT_STREAMS));
                #[cfg(feature = "cl_entities")]
                if route == TentPlan::TABLE {
                    let status = try_read_fixed_effect(wire, now, *inputs.dt, inputs.unit, inputs.skin_count,
                        inputs.draw, inputs.normalize, inputs.sincos, inputs.vectors, inputs.light, inputs.empty, inputs.muzzle);
                    if status != 0 { return status; }
                }
                let consumed = msg_readcount - start;
                // Drain pre-world payloads and any unread fixed tail. Never
                // consume a partial field after a failed scalar read.
                for _ in consumed..size {
                    if msg_badread != 0 { break; }
                    byte();
                }
                #[cfg(feature = "cl_entities")]
                if route == TentPlan::TABLE && consumed != size && msg_badread == 0 {
                    let status = crate::cl_parse_h2::tent_size_warning(wire, consumed, size);
                    if status != 0 { return status; }
                }
                #[cfg(feature = "cl_entities")]
                if let Some((allocs, streams)) = before {
                    // Lifetime counters may wrap within a single record.
                    return crate::cl_parse_h2::tent_trace(wire, TENT_ALLOCS.wrapping_sub(allocs),
                        TENT_STREAMS.wrapping_sub(streams));
                }
                0
            }
            TentPlan::UNKNOWN => crate::cl_parse_h2::unknown_tent(wire),
            h2 => {
                // Only identical layouts reach here, already mapped to H2 ids.
                #[cfg(feature = "engine_storage")]
                {
                    i32::from(live::dispatch(h2).is_err())
                }
                // Replay owns the same MSG cursor but no live H2 renderer.
                #[cfg(not(feature = "engine_storage"))]
                {
                    decode(h2, &mut Effect::default());
                    0
                }
            }
        }
    }
}

/// # Safety
/// Dispatch a fixed-layout HW type with the client MSG cursor, world and
/// renderer live. Host callbacks must return normally through this frame.
#[cfg(all(feature = "cl_hw_serverdata", feature = "cl_entities"))]
unsafe fn try_read_fixed_effect<'a>(
    kind: i32, now: f64, dt: f64, unit: f64, skin_count: i32, draw: extern "C" fn() -> i32,
    normalize: extern "C" fn(&mut Vec3) -> f32,
    sincos: extern "C" fn(f32, &mut f32, &mut f32),
    vectors: extern "C" fn(&mut Vec3, &mut Vec3, &mut Vec3, &mut Vec3),
    light: extern "C" fn(i32) -> &'a mut crate::cl_entities::Light,
    empty: extern "C" fn(&mut Vec3) -> i32,
    muzzle: MuzzleShot,
) -> i32 {
    // SAFETY: exactly one decoder owns the cursor. Return its host status
    // to C before propagating any cancellation.
    unsafe {
        match kind {
            33 | 35..=40 | 42 | 47 | 51..=53 | 56 | 63 | 64 | 66 | 67 =>
                try_read_fixed_hit(kind, now, dt, draw),
            34 | 41 => try_read_chunks(kind, now, unit, draw),
            43 | 46 | 50 | 54 | 55 | 77 | 78 => try_read_fixed_beam(kind, now, dt, draw),
            44 => try_read_missile_flash(now, draw),
            49 => try_read_teleport(now, skin_count, draw, sincos),
            57 => try_read_gibs(now, dt, draw),
            58 => try_read_purify_impact(now),
            59 | 61 => try_read_emitter(kind, now),
            60 => try_read_explosion_line(normalize, now, draw, unit),
            65 | 68 => try_read_flames(kind, vectors, light, draw, now, empty),
            69..=76 | 79 | 80 => try_read_shot(kind, now, light, vectors, muzzle),
            _ => unreachable!(),
        }
    }
}

/// # Safety
/// The client owns the selected MSG packet and cursor until decoding ends.
#[cfg(feature = "cl_hw_serverdata")]
unsafe fn try_read_fixed_beam(
    kind: i32, now: f64, dt: f64, draw: extern "C" fn() -> i32,
) -> i32 {
    // SAFETY: all reads precede entity lookup, effects and host callbacks.
    // Preserve wire order even on truncation: sword sends its point first,
    // radial lightning last. A complete negative entity is not a bad read.
    let entity = || unsafe { short() };
    let point = || unsafe { message_point() };
    let failed = || unsafe { msg_badread != 0 };
    match kind {
        43 => try_storm(entity(), dt, draw),
        77 => {
            let (cube, target) = (entity(), entity());
            if failed() { return 0; }
            try_cube_beam(cube, target, draw)
        }
        46 | 50 | 78 => {
            let (owner, pos) = match kind {
                46 => (entity(), [0.0; 3]),
                50 => { let pos = point(); (entity(), pos) }
                _ => (entity(), point()),
            };
            if failed() { return 0; }
            try_lightning_impact(kind, owner, pos, draw, now)
        }
        54 | 55 => {
            let caster = if kind == 55 {
                let pair = (entity(), point());
                if failed() { return 0; }
                Some(pair)
            } else { None };
            let dest = point();
            if failed() { return 0; }
            try_spell_impact(kind, caster, dest, now, draw)
        }
        _ => unreachable!(),
    }
}

#[cfg(feature = "cl_hw_serverdata")]
fn try_cube_beam(cube_id: i32, target_id: i32, draw: extern "C" fn() -> i32) -> i32 {
    let (source, dest) = (&mut [0.0; 3], &mut [0.0; 3]);
    let cube = effect_origin(cube_id, source);
    let target = effect_origin(target_id, dest);
    // Only a visible endpoint supplies coordinates. With one endpoint
    // missing, Raven draws a short vertical beam at the other.
    if !cube && !target { return 0; }
    if !cube {
        *source = *dest;
        source[2] += 10.0;
    }
    if !target { *dest = *source; }
    dest[2] += if target { 30.0 } else { 10.0 };

    let status = hw_sound(0, 14, source);
    if status != 0 { return status; }
    let status = hw_sound(0, 15, dest);
    if status != 0 { return status; }
    // Cube particles walk backwards, advancing the destination installed below.
    sunstaff_trail(dest, source);
    // A visible target still gets sound and trail for an invalid source.
    // Let try_beam consume the skin draw even when lookup is forbidden.
    try_beam(Beam::Cube, cube_id, 0, source, dest, None, draw).err().unwrap_or(0)
}

#[cfg(feature = "cl_hw_serverdata")]
fn effect_origin(entity: i32, out: &mut Vec3) -> bool {
    extern "C" {
        fn HWCL_EntityStateOrigin(entity: i32, out: *mut Vec3) -> i32;
    }
    // World is a valid stream key, but never a packet entity.
    if !(1..crate::cl_parse_h2::HW_MAX_ENTITIES as i32).contains(&entity) { return false; }
    // SAFETY: the client thread copies a bounded packet or predicted origin
    // into the exclusive output without retaining it or invoking effects.
    unsafe { HWCL_EntityStateOrigin(entity, out) != 0 }
}

#[cfg(feature = "cl_hw_serverdata")]
fn try_lightning_impact(
    kind: i32, entity: i32, mut pos: Vec3, draw: extern "C" fn() -> i32, now: f64,
) -> i32 {
    if kind != 46 { mark_impact(&pos, kind, 0, 0); }

    // Sword needs a visible caster only for its bolts, never for the shock.
    let visible = match kind {
        46 => effect_origin(entity, &mut pos),
        50 => effect_origin(entity, &mut [0.0; 3]),
        78 => true,
        _ => unreachable!(),
    };
    if visible {
        let status = try_lightning_burst(kind, entity, &mut pos, draw);
        if status != 0 { return status; }
    }
    if kind != 50 { return 0; }
    let status = try_spell_layers(kind, &pos, now, draw);
    if status != 0 { return status; }
    hw_sound(0, 4, &mut pos)
}

#[cfg(feature = "cl_hw_serverdata")]
fn try_lightning_burst(
    kind: i32, entity: i32, origin: &mut Vec3, draw: extern "C" fn() -> i32,
) -> i32 {
    let status = hw_sound(0, effect_sound(kind, 0, || draw()), origin);
    if status != 0 { return status; }
    let radial = kind == 78;
    let count = if radial { 10 } else { 5 };
    for tag in 0..count {
        let mut source = *origin;
        let mut dest;
        if radial {
            let angle = || ((draw() % 628) as f64 / 100.0) as f32;
            dest = effect_direction(angle(), angle(), 75.0);
            for i in 0..3 { dest[i] += origin[i]; }
        } else {
            source[0] += (draw() % 30 - 15) as f32;
            source[1] += (draw() % 30 - 15) as f32;
            dest = source;
            dest[0] += (draw() % 80 - 40) as f32;
            dest[1] += (draw() % 80 - 40) as f32;
            dest[2] += (64 + draw() % 48) as f32;
        }
        // Refusal ends only this burst. Cancellation also stops the
        // sword's follow-up flash and explosion sound.
        match try_beam(Beam::Burst, entity, tag, &source, &dest, None, draw) {
            Ok(true) => (),
            Ok(false) => break,
            Err(status) => return status,
        }
    }
    0
}

#[cfg(feature = "cl_hw_serverdata")]
type ExplosionUpdate = unsafe extern "C" fn(*mut ExplosionRecord);

// C owns host error propagation. Rust selects the update for each effect.
#[cfg(feature = "cl_hw_serverdata")]
extern "C" {
    fn HWCL_ChunkThink(slot: *mut ExplosionRecord);
    fn HWCL_UpdateShot(slot: *mut ExplosionRecord);
    fn HWCL_UpdateSpriteShot(slot: *mut ExplosionRecord);
    fn HWCL_MultiGrenadeThink(slot: *mut ExplosionRecord);
    fn HWCL_MultiGrenadeExplodeSound(slot: *mut ExplosionRecord);
    fn HWCL_MultiGrenadePieceThink(slot: *mut ExplosionRecord);
    fn HWCL_MeteorCrushSpawnThink(slot: *mut ExplosionRecord);
    fn HWCL_MeteorBlastThink(slot: *mut ExplosionRecord);
    fn HWCL_TelEffectUpdate(slot: *mut ExplosionRecord);
    fn HWCL_TelPuffMove(slot: *mut ExplosionRecord);
}

// Compute once per packet, including for the two-model axe and ice shots.
#[cfg(all(feature = "cl_hw_serverdata", feature = "cl_entities"))]
type MuzzleShot = extern "C" fn(i32, i32, u32, *mut ExplosionRecord);

// Keep the float roundings before the degree conversion and duration scale.
/// # Safety
/// The client owns the selected MSG cursor and packet until decoding ends.
#[cfg(all(feature = "cl_hw_serverdata", feature = "cl_entities"))]
unsafe fn try_read_shot<'a>(
    kind: i32, now: f64,
    alloc_light: extern "C" fn(i32) -> &'a mut crate::cl_entities::Light,
    basis: extern "C" fn(&mut Vec3, &mut Vec3, &mut Vec3, &mut Vec3),
    muzzle: MuzzleShot,
) -> i32 {
    // SAFETY: decode the complete directional layout before host calls.
    let Some(packet) = (unsafe { checked_directional_effect(kind) }) else { return 0; };
    // The flash belongs to the packet, even if the model load is cancelled.
    if kind == 75 {
        crate::cl_entities::projectile_light(alloc_light(0), &packet.origin, now, None);
    }
    if kind == 69 {
        return with_model(74, |model| { // HWM_SUCWP1P
            let flight = launch(packet.yaw, packet.pitch, 800, packet.length as f64 * 0.3 / 240.0);
            let mut drop = flight.motion(packet.origin, now);
            drop.scale = packet.health;
            drop.effect_flags = 2; // HWEX_COLLIDE
            let rain = |motion: &ExplosionMotion| {
                alloc_explosion(model).publish_shot(motion, Some(HWCL_UpdateShot), 0.0, 2, kind, muzzle); // rt_blood
            };
            rain(&drop);
            if packet.health > 90 {
                // Spread uses a true turn, not the model's 6.28.
                let spread = |byte| ((flight_radians(byte) * 360.0) as f64 / core::f64::consts::TAU) as f32;
                let mut angles = [spread(packet.pitch), spread(packet.yaw), 0.0];
                let mut right = [0.0; 3];
                basis(&mut angles, &mut [0.0; 3], &mut right, &mut [0.0; 3]);
                drop.scale -= 90;
                for offset in [7.0, -7.0] {
                    drop.origin = core::array::from_fn(|i| packet.origin[i] + offset * right[i]);
                    rain(&drop);
                }
            }
        });
    }
    // Only lightning carries a signed speed. Zero is a stationary bolt,
    // not a request for the default speed.
    let (speed, seconds, models) = match kind {
        70 => (1100, 0.3, [75, 76]), // axe blade and tail
        71 => (1000, 0.3, [77, -1]), // Purify
        72 => (1200, 0.3, [79, -1]), // sword
        73 => (1200, 0.3, [80, 81]), // ice core and shell
        74 => (1000, 0.3, [41, -1]), // meteor
        75 => (packet.speed, 0.2, [82, -1]), // lightning
        76 => (1600, 0.3, [41, -1]), // mega meteor
        79 => (850, 0.3, [42, -1]),  // acid ball
        80 => (1000, 0.3, [42, -1]), // acid blob
        _ => unreachable!(),
    };
    let duration = (packet.length as f64 * 0.01) as f32 as f64 * seconds;
    let flight = launch(packet.yaw, packet.pitch, speed, duration);
    let mut core = core::ptr::null_mut();
    for (layer, id) in models.into_iter().enumerate() {
        if id < 0 { break; }
        let model = match hw_models::lookup(id) {
            Ok(Some(model)) => model.as_ptr(),
            // Only the axe tail can fly without its core.
            Ok(None) if kind == 73 => break,
            Ok(None) => continue,
            Err(status) => return status,
        };
        // Allocation can recycle the core for its shell. Compare identity
        // without borrowing a pool slot across the allocation.
        let slot = alloc_explosion(model);
        let mut shot = flight.motion(packet.origin, now);
        let mut data = 0.0;
        let trail = if matches!(kind, 70 | 73) {
            init_shot_layer(&mut shot, kind == 73, layer != 0, slot.0 == core);
            if kind == 73 && layer == 0 { 8 } else { 0 } // rt_ice
        } else {
            init_shot(&mut shot, kind, now, &mut data)
        };
        // Acid balls and blobs share a trail, but only blobs shed sprites.
        let think: Option<ExplosionUpdate> = match kind {
            71 | 80 => Some(HWCL_UpdateSpriteShot),
            _ if trail != 0 => Some(HWCL_UpdateShot),
            _ => None,
        };
        core = slot.publish_shot(&shot, think, data, trail, kind, muzzle);
    }
    0
}

#[cfg(feature = "cl_hw_serverdata")]
fn launch(
    yaw: i32, pitch: i32, speed: i32, duration: f64,
) -> Flight {
    let (yaw, pitch) = (flight_radians(yaw), flight_radians(pitch));
    let degrees = |rad: f32| ((rad * 360.0) as f64 / 6.28) as f32;
    let velocity = effect_direction(yaw, pitch, speed as f32);
    Flight {
        angles: [degrees(pitch), degrees(yaw), 0.0],
        velocity,
        duration,
    }
}

#[cfg(feature = "cl_hw_serverdata")]
fn flight_radians(byte: i32) -> f32 {
    (byte as f64 * 6.28 / 256.0) as f32
}

#[cfg(feature = "cl_hw_serverdata")]
fn effect_sincos(angle: f32) -> (f32, f32) {
    extern "C" {
        fn HWCL_SinCosRad(angle: f32, sine: *mut f32, cosine: *mut f32);
    }
    let (mut sine, mut cosine) = (0.0, 0.0);
    // SAFETY: the renderer's table or libm path fills both distinct locals synchronously.
    unsafe { HWCL_SinCosRad(angle, &mut sine, &mut cosine) };
    (sine, cosine)
}

#[cfg(feature = "cl_hw_serverdata")]
fn effect_direction(yaw: f32, pitch: f32, speed: f32) -> Vec3 {
    let (sy, cy) = effect_sincos(yaw);
    let (sp, cp) = effect_sincos(pitch);
    [cy * cp * speed, sy * cp * speed, sp * speed]
}

// Numeric prefix of hwcl_explosion_t. Motion steps borrow only this prefix,
// leaving the callback and renderer bookkeeping available to the caller.
#[cfg(feature = "cl_hw_serverdata")]
#[repr(C)]
#[derive(Clone, Copy, Default)]
struct ExplosionMotion {
    origin: Vec3,
    previous: Vec3,
    start: f64,
    end: f64,
    velocity: Vec3,
    acceleration: Vec3,
    angles: Vec3,
    angular_velocity: Vec3,
    flags: i32,
    light: i32,
    effect_flags: i32,
    skin: i32,
    scale: i32,
    animation: i32,
}

#[cfg(feature = "cl_hw_serverdata")]
const _: () = assert!(core::mem::size_of::<ExplosionMotion>() == 112);

#[cfg(feature = "cl_hw_serverdata")]
impl Flight {
    fn motion(&self, origin: Vec3, now: f64) -> ExplosionMotion {
        ExplosionMotion {
            origin, angles: self.angles, velocity: self.velocity,
            start: now, end: now + self.duration, ..Default::default()
        }
    }
}

#[cfg(feature = "cl_hw_serverdata")]
fn init_shot_layer(ex: &mut ExplosionMotion, ice: bool, outer: bool, reused: bool) {
    const ROTATE: i32 = 1;
    const COLLIDE: i32 = 2;
    const STILL_FRAME: i32 = 4;
    if ice {
        // Both ice layers fly through walls. The shell originally copied
        // the core's spin after allocation, zero if it recycled that slot.
        ex.effect_flags = ROTATE;
        ex.scale = if outer { 200 } else { 100 };
        if !reused { ex.angular_velocity = [425.0; 3]; }
    } else {
        ex.effect_flags = if outer { COLLIDE | STILL_FRAME } else { COLLIDE };
    }
    if outer {
        ex.flags |= 128 | 7; // DRF_TRANSLUCENT | MLS_ABSLIGHT
        ex.light = 128;
    }
}

#[cfg(any(feature = "engine_storage", feature = "cl_hw_serverdata"))]
pub(crate) fn particle_box(pos: &Vec3, min: &Vec3, max: &Vec3, color: i32, kind: i32, count: i32) {
    // SAFETY: the client renderer reads all three vectors synchronously.
    unsafe { R_RunParticleEffect2(pos, min, max, color, kind, count) };
}

#[cfg(any(feature = "engine_storage", feature = "cl_hw_serverdata"))]
pub(crate) fn particle_radius(pos: &Vec3, radius: f32, color: i32, kind: i32, count: i32) {
    // SAFETY: the client renderer reads the live position only for this call.
    unsafe { R_RunParticleEffect4(pos, radius, color, kind, count) };
}

#[cfg(feature = "cl_hw_serverdata")]
fn bone_particles(pos: &Vec3, kind: i32, count: i32, roll: i32) {
    let (radius, count) = match kind {
        35 => (50, 10), // power: wire count controls ghosts, not particles
        36 => (3, 7),
        _ => (3, count), // ricochet
    };
    particle_radius(pos, radius as f32, 368 + roll % 16, 1, count); // pt_grav
}

#[cfg(feature = "cl_hw_serverdata")]
const GHOST_MODEL: i32 = 46;

#[cfg(feature = "cl_hw_serverdata")]
fn bone_velocity(ghost: bool, draw: extern "C" fn() -> i32) -> Vec3 {
    core::array::from_fn(|_| {
        if ghost {
            (draw() % 40 - 20) as f32
        } else {
            let speed = (300 + draw() % 400) as f32;
            if draw() & 1 != 0 { -speed } else { speed }
        }
    })
}

#[cfg(feature = "cl_hw_serverdata")]
const BONE_SHARD: i32 = 8;

#[cfg(feature = "cl_hw_serverdata")]
fn try_bone_hit(
    kind: i32, mut pos: Vec3, direction: Vec3, count: i32, now: f64, draw: extern "C" fn() -> i32,
) -> i32 {
    mark_impact(&pos, kind, 0, 0);
    bone_particles(&pos, kind, count, draw());
    if kind == 67 {
        // The ricochet roll follows the particle palette draw.
        let id = effect_sound(kind, 0, || draw());
        return if id < 0 { 0 } else { hw_sound(0, id, &mut pos) };
    }

    // The flash is independent of both debris groups.
    let status = with_framed_model(1, |flash, frames| {
        let mut piece = ExplosionMotion::default();
        impact_sprite(&mut piece, &pos, Some(&direction), now, frames);
        alloc_explosion(flash).publish(&piece, None, 250.0);
    });
    if status != 0 { return status; }
    for (id, count) in [(GHOST_MODEL, count), (47, 20)] {
        let ghost = id == GHOST_MODEL;
        // A missing group consumes one velocity, an empty group none.
        if count <= 0 { continue; }
        let mut velocity = bone_velocity(ghost, draw);
        let status = with_framed_model(id, |model, frames| {
            let mut piece = ExplosionMotion::default();
            for index in 0..count {
                if index != 0 { velocity = bone_velocity(ghost, draw); }
                launch_bone_piece(&mut piece, &pos, &direction, now, frames, ghost, &velocity, draw);
                alloc_explosion(model).publish(&piece, None, 250.0);
            }
        });
        if status != 0 { return status; }
    }
    hw_sound(1, 7, &mut pos) // HWS_BONEPHIT
}

#[cfg(feature = "cl_hw_serverdata")]
fn launch_bone_piece(
    ex: &mut ExplosionMotion, pos: &Vec3, direction: &Vec3, now: f64, frames: i32,
    ghost: bool, velocity: &Vec3, draw: extern "C" fn() -> i32,
) {
    ex.start = now;
    ex.velocity = *velocity;
    if ghost {
        for i in 0..3 {
            ex.origin[i] = (pos[i] + ex.velocity[i]) - 8.0 * direction[i];
        }
        ex.velocity[2] += 30.0;
        ex.flags = 128 | 7; // DRF_TRANSLUCENT | MLS_ABSLIGHT
        ex.light = 128;
        ex.end = now + frames as f64 * 0.1;
    } else {
        // Raven's integer 1/700 was zero. ROTATE | COLLIDE went into
        // draw flags, not motion flags, so shards do not spin.
        ex.origin = *pos;
        ex.flags = 3;
        ex.animation = BONE_SHARD;
        ex.end = now + (draw() % 50) as f64 / 100.0;
        for axis in &mut ex.angles { *axis = (draw() % 700) as f32; }
        for axis in &mut ex.angular_velocity { *axis = (draw() % 700) as f32; }
    }
}

#[cfg(feature = "cl_hw_serverdata")]
const DEBRIS_MODEL_BASE: i32 = 7; // HWM_SPLNTER1

// Chunks and gibs draw their model last. A miss consumes the launch
// draws without evicting a slot; cancellation stops the packet.
#[cfg(feature = "cl_hw_serverdata")]
fn publish_debris(model: *mut u8, piece: &ExplosionMotion, material: i32) {
    alloc_explosion(model).publish(piece, Some(HWCL_ChunkThink), material as f32);
}

#[cfg(feature = "cl_hw_serverdata")]
fn try_place_debris(piece: &ExplosionMotion, offset: i32, material: i32) -> i32 {
    with_model(DEBRIS_MODEL_BASE + offset, |model| publish_debris(model, piece, material))
}

#[cfg(feature = "cl_hw_serverdata")]
fn try_impact_chunks(
    pos: &Vec3, material: i32, shatter: bool, count: i32,
    now: f64, draw: extern "C" fn() -> i32,
) -> i32 {
    // These three materials have fixed models. Unlike directed chunks,
    // no percentile is drawn, even if the group loads successfully.
    let debris = crate::cl_debris::select(material, 0);
    with_model(DEBRIS_MODEL_BASE + debris.model, |model| {
        let (spread, lift, spin, scale) = match material {
            ICE => (500, -50, 1, if shatter { 65 } else { 35 }),
            ACID => (250, 200, 4, 45),
            METEOR => (200, 150, 4, 45),
            _ => unreachable!(),
        };
        // Placement copies the motion; only the randomized fields change per piece.
        let mut piece = ExplosionMotion {
            origin: *pos,
            flags: debris.flags,
            light: if material == ICE { 128 } else { 0 },
            ..Default::default()
        };
        for _ in 0..count {
            piece.velocity[0] = (draw() % (2 * spread) - spread) as f32;
            piece.velocity[1] = (draw() % (2 * spread) - spread) as f32;
            piece.velocity[2] = (draw() % 200 + lift) as f32;
            debris_motion(&mut piece, now, false, spin, draw);
            piece.scale = scale + draw() % 10;
            if material == ICE {
                piece.end = now + 2.0;
                if shatter { piece.end += 3.0; }
            }
            publish_debris(model, &piece, material);
        }
    })
}

/// # Safety
/// The client owns the selected MSG cursor and packet until decoding ends.
#[cfg(all(feature = "cl_hw_serverdata", feature = "cl_entities"))]
unsafe fn try_read_chunks(
    kind: i32,
    now: f64, unit: f64, draw: extern "C" fn() -> i32,
) -> i32 {
    // SAFETY: both points and the material precede all debris callbacks.
    let Some(pos) = (unsafe { checked_point() }) else { return 0; };
    let Some(source) = (unsafe { checked_point() }) else { return 0; };
    let material = unsafe { byte() };
    if material < 0 { return 0; }
    use crate::cl_debris::ChunkScale;
    let volume = kind == 41; // HWTE_CHUNK2
    let (count, sizing) = if volume {
        let (count, scale) = chunk_volume(&source);
        (count, ChunkScale::Volume(scale))
    } else {
        // SAFETY: directed chunks append a count on the same cursor.
        let count = unsafe { byte() };
        (count, ChunkScale::hw_directed(count))
    };
    if count <= 0 { return 0; }
    #[cfg(not(feature = "platform_web_soft"))]
    if material == FLESH {
        // Volume packets give the box minimum and size, not a hit point.
        if volume {
            mark_impact(&core::array::from_fn(|i| pos[i] + 0.5 * source[i]), kind, 0, material);
        } else {
            mark_impact(&pos, kind, 0, material);
        }
    }
    for _ in 0..count {
        let mut piece = ExplosionMotion::default();
        let model = launch_chunk(&mut piece, &pos, &source, sizing, unit, material, now, draw);
        let status = try_place_debris(&piece, model, material);
        if status != 0 { return status; }
    }
    0
}

#[cfg(all(feature = "cl_hw_serverdata", feature = "cl_entities"))]
fn chunk_volume(size: &Vec3) -> (i32, i32) {
    let volume = size[0] * size[1] * size[2];
    let scale = if volume < 5000.0 { 20 } else if volume < 50000.0 { 45 }
        else if volume < 500000.0 { 50 } else if volume < 1000000.0 { 75 } else { 100 };
    // Truncate before tripling: a box smaller than 8192 emits nothing.
    let pieces = (volume / 8192.0) as i32;
    let count = if volume < 50000.0 { pieces.max(0) * 3 } else { pieces.min(30) };
    (count, scale)
}

#[cfg(all(feature = "cl_hw_serverdata", feature = "cl_entities"))]
fn launch_chunk(
    ex: &mut ExplosionMotion, pos: &Vec3, source: &Vec3, sizing: crate::cl_debris::ChunkScale, unit: f64,
    material: i32, now: f64, draw: extern "C" fn() -> i32,
) -> i32 {
    let volume = matches!(sizing, crate::cl_debris::ChunkScale::Volume(_));
    if volume {
        for i in 0..3 {
            ex.origin[i] = (pos[i] as f64 + draw() as f64 * unit * source[i] as f64) as f32;
        }
        for i in 0..3 {
            let spread = if i == 2 { 490.0 } else { 420.0 };
            ex.velocity[i] = (-210.0 + draw() as f64 * unit * spread) as f32;
        }
    } else {
        ex.origin = *pos;
        ex.velocity = crate::cl_debris::directed_velocity(*source, || draw());
    }
    debris_motion(ex, now, volume, if material == METEOR { 4 } else { 1 }, draw);
    let (scale, debris) = sizing.roll(crate::cl_debris::hw_material(material), || draw());
    ex.scale = scale;
    ex.skin = debris.skin;
    ex.flags |= debris.flags;
    debris.model
}

// Draw every angle before any spin. Volume chunks carry spin but never rotate.
#[cfg(feature = "cl_hw_serverdata")]
fn debris_motion(
    ex: &mut ExplosionMotion, now: f64, volume: bool, multiplier: i32, draw: extern "C" fn() -> i32,
) {
    ex.angles = crate::cl_debris::angles(|| draw());
    ex.angular_velocity = if volume {
        core::array::from_fn(|_| ((draw() % 1200) * multiplier) as f32)
    } else {
        crate::cl_debris::directed_spin(multiplier, || draw())
    };
    ex.effect_flags = if volume { 0 } else { 1 }; // HWEX_ROTATE
    ex.start = now;
    ex.end = now + 4.0;
}

#[cfg(feature = "cl_hw_serverdata")]
fn sword_frame(now: f64) -> f32 {
    (16 + (now * 20.0) as i32 % 13) as f32
}

// Single-model HW flyers return their H2 trail, or zero for lightning balls.
#[cfg(feature = "cl_hw_serverdata")]
fn init_shot(ex: &mut ExplosionMotion, kind: i32, now: f64, data: &mut f32) -> i32 {
    const ROTATE: i32 = 1;
    const COLLIDE: i32 = 2;
    const STILL_FRAME: i32 = 4;
    ex.effect_flags = COLLIDE;
    match kind {
        71 => {
            ex.scale = 150;
            return 19; // Purify
        }
        72 => {
            ex.scale = 100;
            ex.effect_flags |= STILL_FRAME;
            *data = sword_frame(now);
            return 11; // vorpal
        }
        74 | 76 => {
            // Raven replaced COLLIDE rather than adding rotation to it.
            ex.effect_flags = ROTATE;
            ex.angular_velocity = [200.0; 3];
            ex.scale = if kind == 76 { 230 } else { 100 };
            if kind == 76 { ex.flags |= 128; } // translucent mega meteor
            return 1; // smoke
        }
        79 | 80 => {
            if kind == 80 { ex.scale = 230; } // only the blob emits puffs
            return 16;
        }
        _ => {} // lightning ball
    }
    0
}

#[cfg(any(feature = "engine_storage", feature = "cl_hw_serverdata"))]
pub(crate) fn rocket_trail(start: &mut Vec3, end: &mut Vec3, kind: i32) {
    extern "C" {
        fn R_RocketTrail(start: *mut Vec3, end: *mut Vec3, kind: i32);
    }
    // SAFETY: the client renderer may advance the distinct writable
    // endpoints synchronously, but retains neither after drawing.
    unsafe { R_RocketTrail(start, end, kind) };
}

// The frame has already been selected; draw before changing the shot.
#[cfg(feature = "cl_hw_serverdata")]
#[export_name = "HWCL_StepShot"]
extern "C" fn step_shot(slot: &mut ExplosionRecord, now: f64, dt: f64) {
    let ex = &mut slot.motion;
    let trail = slot.trail;
    rocket_trail(&mut ex.previous, &mut ex.origin, trail);
    const BLOOD: i32 = 2;
    const VORPAL: i32 = 11;
    match trail {
        BLOOD => {
            ex.scale = (ex.scale as f64 - dt / 0.3 * 60.0) as i32;
            if ex.scale <= 0 { ex.end = now - 1.0; }
        }
        VORPAL => {
            slot.data = sword_frame(now);
            ex.flags |= 7; // MLS_ABSLIGHT
            ex.light = 128;
            ex.skin = 1 - ((now * 20.0) as i32 & 1);
        }
        _ => {}
    }
}

// Rewind before the mixer or renderer sees the hit.
#[cfg(feature = "cl_hw_serverdata")]
fn chunk_impact(
    ex: &mut ExplosionMotion, material: i32,
    normalize: extern "C" fn(&mut Vec3) -> f32, random: extern "C" fn() -> i32,
) -> i32 {
    ex.origin = ex.previous;
    if matches!(material, FLESH | ACID) && normalize(&mut ex.velocity) > 100.0 {
        let roll = random();
        if material == FLESH {
            particle_box(&ex.origin, &[-40.0, -40.0, 10.0], &[40.0; 3],
                         136 + roll % 5, 25, 20); // pt_darken
        } else if roll % 3 == 0 {
            return hw_sound(0, 28, &mut ex.origin); // HWS_DROPFIZZLE
        }
    }
    0
}

#[cfg(feature = "cl_hw_serverdata")]
#[export_name = "HWCL_TryStepChunk"]
extern "C" fn try_step_chunk(
    slot: &mut ExplosionRecord, moving: i32, now: f64, dt: f64, gravity: f64,
    normalize: extern "C" fn(&mut Vec3) -> f32, random: extern "C" fn() -> i32,
) -> i32 {
    let material = slot.data as i32;
    let ex = &mut slot.motion;
    if moving == 0 {
        let status = chunk_impact(ex, material, normalize, random);
        if status != 0 { return status; }
        ex.velocity = [0.0; 3];
        ex.angular_velocity = [0.0; 3];
    }
    if now + dt * 5.0 > ex.end {
        if material == METEOR {
            ex.light = if now + dt * 4.0 < ex.end { 200 } else { ex.light - 35 };
            ex.flags |= 128 | 7; // DRF_TRANSLUCENT | MLS_ABSLIGHT
            ex.scale = (ex.scale as f64 * 1.4) as i32;
            ex.angles[0] += 20.0;
        } else {
            ex.scale = (ex.scale as f64 * 0.8) as i32;
        }
    }
    let fall = dt * gravity;
    ex.velocity[2] = (ex.velocity[2] as f64 - fall) as f32;
    if material == ICE {
        // Preserve the intermediate float rounding of the two C assignments.
        ex.velocity[2] = (ex.velocity[2] as f64 + fall * 0.5) as f32;
    }
    let Some(kind) = ChunkTrails::HexenWorld.trail(material, moving != 0) else { return 0 };
    if material == METEOR {
        // The renderer can advance the trail start. Never let smoke move
        // the saved position used for collision rollback.
        let mut smoke = ex.previous;
        if moving == 0 {
            smoke[0] += (random() % 7 - 3) as f32;
            smoke[1] += (random() % 7 - 3) as f32;
            smoke[2] += 16.0;
        }
        rocket_trail(&mut smoke, &mut ex.origin, kind);
    } else {
        rocket_trail(&mut ex.previous, &mut ex.origin, kind);
    }
    0
}

/// # Safety
/// Called on the client thread. Neither the random draw nor sound playback
/// may recycle the current grenade.
#[cfg(feature = "cl_hw_serverdata")]
#[export_name = "HWCL_TryGrenadeSound"]
unsafe extern "C" fn try_grenade_sound(
    slot: &mut ExplosionRecord, channels: i32, draw: extern "C" fn() -> i32,
) -> i32 {
    use core::sync::atomic::{AtomicI32, Ordering::Relaxed};
    // Only the client thread advances this sequence. It survives map clears.
    static NEXT: AtomicI32 = AtomicI32::new(0);
    if draw() & 7 == 0 {
        // Consume the channel before the mixer can cancel playback.
        let next = NEXT.load(Relaxed);
        let channel = if next < channels { next } else { 0 };
        NEXT.store(channel + 1, Relaxed);
        let status = hw_sound(channel, 4, &mut slot.motion.origin);
        if status != 0 { return status; }
    }
    slot.update = None;
    0
}

#[cfg(feature = "cl_hw_serverdata")]
struct ExplosionSlot(*mut ExplosionRecord);

#[cfg(feature = "cl_hw_serverdata")]
fn alloc_explosion(model: *mut u8) -> ExplosionSlot {
    // Selection uses the live client clock, not the (possibly delayed) launch time.
    #[cfg(feature = "engine_storage")]
    // SAFETY: only the client thread allocates, with no pool borrows held.
    let slot = unsafe { alloc_explosion_slot(model, crate::cl_storage::cl.time) };

    // The standalone replay host supplies its own clock and observes slot reuse.
    #[cfg(not(feature = "engine_storage"))]
    let slot = {
        extern "C" {
            fn HWCL_AllocExplosion(model: *mut u8) -> *mut ExplosionRecord;
        }
        // SAFETY: the host forwards to the same allocator with its current time.
        unsafe { HWCL_AllocExplosion(model) }
    };
    ExplosionSlot(slot)
}

#[cfg(feature = "cl_hw_serverdata")]
fn publish_sprite(model: *mut u8, motion: &ExplosionMotion) {
    alloc_explosion(model).publish(motion, None, 0.0);
}
#[cfg(feature = "cl_hw_serverdata")]
impl ExplosionSlot {
    fn publish(self, motion: &ExplosionMotion, update: Option<ExplosionUpdate>, data: f32) {
        // SAFETY: consume a freshly allocated slot before another allocation
        // can recycle it. Preserve the installed model and link bookkeeping.
        let slot = unsafe { &mut *self.0 };
        slot.motion = *motion;
        slot.update = update;
        slot.data = data;
    }

    #[cfg(feature = "cl_entities")]
    fn publish_shot(
        self, motion: &ExplosionMotion, update: Option<ExplosionUpdate>, data: f32, trail: i32,
        kind: i32, muzzle: MuzzleShot,
    ) -> *mut ExplosionRecord {
        let slot = self.0;
        self.publish(motion, update, data);
        // SAFETY: both allocators return a slot in EXPLOSIONS. Publication
        // cannot recycle it. Copy the generation before entering the host.
        let (index, generation) = unsafe {
            (*slot).trail = trail;
            let index = slot.offset_from((&raw mut EXPLOSIONS).cast::<ExplosionRecord>()) as usize;
            (index, EXPLOSION_GEN[index])
        };
        muzzle(kind, index as i32, generation, slot);
        slot
    }
}

// A missing model skips this layer; cancellation stops the effect.
// Keep effect-specific draws that precede lookup outside the closure.
#[cfg(feature = "cl_hw_serverdata")]
fn with_model(id: i32, launch: impl FnOnce(*mut u8)) -> i32 {
    match hw_models::lookup(id) {
        Ok(Some(model)) => launch(model.as_ptr()),
        Ok(None) => (),
        Err(status) => return status,
    }
    0
}

#[cfg(feature = "cl_hw_serverdata")]
fn with_framed_model(id: i32, launch: impl FnOnce(*mut u8, i32)) -> i32 {
    with_model(id, |model| {
        // SAFETY: lookup returned a live model from this map. Read its
        // frame count before launch can allocate or call the host again.
        let frames = unsafe { crate::cl_parse_h2::model_frame_count(model) };
        launch(model, frames);
    })
}

#[cfg(feature = "cl_hw_serverdata")]
fn stop_grenade(parent: &mut ExplosionMotion) {
    parent.velocity = [0.0; 3];
    parent.acceleration = [0.0; 3];
}

// Recursive pieces start at rest, so velocity cannot identify their family.
#[cfg(feature = "cl_hw_serverdata")]
const GRENADE_RISING: i32 = 8;

// Plan one piece at a time: only successful allocations consume motion
// draws, and the allocator can recycle the original parent between rolls.
/// # Safety
/// Parent is a live slot. Allocation may replace its contents but not its address.
#[cfg(feature = "cl_hw_serverdata")]
#[export_name = "HWCL_TryGrenadePieces"]
unsafe extern "C" fn try_grenade_pieces(
    parent: *mut ExplosionRecord, now: f64, draw: extern "C" fn() -> i32, rand_max: i32,
) -> i32 {
    // SAFETY: arm the sound before lookup. Children can reuse the parent.
    unsafe {
        (*parent).update = Some(HWCL_MultiGrenadeExplodeSound);
        stop_grenade(&mut (*parent).motion);
    }
    let count = 6 + (draw() & 2);
    for index in 0..count {
        let id = if draw() & 1 != 0 { 0 } else { 2 };
        let status = with_framed_model(id, |model, frames| {
            let slot = alloc_explosion(model);
            // SAFETY: inherit both fields from the occupant after allocation.
            let (origin, power) = unsafe { ((*parent).motion.origin, (*parent).data) };
            let mut piece = ExplosionMotion { origin, ..Default::default() };
            let kind = (index + 1) % 3;
            let power = launch_grenade_piece(&mut piece, now, frames, kind, power, draw, rand_max);
            if kind == 1 { piece.effect_flags |= GRENADE_RISING; }
            slot.publish(&piece, (kind != 0).then_some(HWCL_MultiGrenadePieceThink), power);
        });
        if status != 0 { return status; }
    }
    0
}

// First-generation pieces cycle through rising, lateral and stationary.
// Raven used integer rand()/RAND_MAX: only the maximum draw yields one.
#[cfg(feature = "cl_hw_serverdata")]
fn launch_grenade_piece(
    ex: &mut ExplosionMotion, now: f64, frames: i32, kind: i32, power: f32,
    random: extern "C" fn() -> i32, rand_max: i32,
) -> f32 {
    let unit = || if random() == rand_max { 1.0_f64 } else { 0.0 };
    ex.start = now;
    let jitter = if kind == 0 {
        for coord in &mut ex.origin {
            *coord += (random() % 50 - 25) as f32;
        }
        ex.start += (unit() * 0.2) as f32 as f64;
        (unit() * 0.2 - 0.1) as f32
    } else {
        let range = if kind == 1 { 80 } else { 600 };
        let horizontal = || (random() % range - range / 2) as f32;
        ex.velocity = [horizontal(), horizontal(), if kind == 1 { (random() % 150 + 150) as f32 } else { 0.0 }];
        (unit() * 0.3 - 0.15) as f32
    };
    ex.end = ex.start + frames as f64 * 0.1 + jitter as f64;
    let boost = (unit() * 0.2) as f32;
    (power as f64 * (0.7 + boost as f64)) as f32
}

// The caller supplies the original integer rand()/RAND_MAX draws. Raven
// stored each jitter in a float before adding it to the double clock.
#[cfg(feature = "cl_hw_serverdata")]
fn schedule_grenade_piece(
    parent: &mut ExplosionMotion, power: &mut f32, now: f64, frames: i32,
    rising: bool, draw: extern "C" fn() -> i32, rand_max: i32,
) -> i32 {
    // Raven's integer division only yields one at RAND_MAX.
    let delay_roll = (!rising && draw() == rand_max) as i32;
    let duration_roll = (draw() == rand_max) as i32;
    if *power < 70.0 { *power = 70.0; }
    let strength = (*power - 69.0) as f64;
    let mut start;
    let jitter = if rising {
        start = now + (1.0 - strength / 200.0) * 1.5 - 0.2;
        (duration_roll as f64 * 0.4 - 0.2) as f32
    } else {
        let delay = (delay_roll as f64 * 0.2 - 0.1) as f32;
        start = now + (1.0 - strength / 180.0 + delay as f64 - 0.3) * 1.25;
        if start < now { start = now; }
        (duration_roll as f64 * 0.4 - 0.4) as f32
    };
    let mut end = start + frames as f64 * 0.1 + jitter as f64;
    if !rising && frames > 14 {
        start -= 0.4;
        end -= 0.4;
    }
    stop_grenade(parent);
    parent.start = start;
    parent.end = end;
    if *power <= 71.0 { return 0; }
    2 + if rising { draw() % 3 } else { draw() & 3 }
}

// The origin is captured before allocation, but power comes from the
// parent slot afterwards: a full pool can recycle that very slot.
#[cfg(feature = "cl_hw_serverdata")]
struct GrenadeChild {
    origin: Vec3,
    model: i32,
    boost: i32,
}

#[cfg(feature = "cl_hw_serverdata")]
fn plan_grenade_child(
    origin: &Vec3, rising: bool, draw: extern "C" fn() -> i32, rand_max: i32,
) -> GrenadeChild {
    let mut origin = *origin;
    let width = if rising { 30 } else { 100 };
    for axis in &mut origin[..2] { *axis += (draw() % width - width / 2) as f32; }
    if !rising { origin[2] += (draw() % 10 - 4) as f32; }
    let boost = (draw() == rand_max) as i32;
    let model = if rising {
        // Rising children share one draw for vertical offset and power loss.
        origin[2] += (boost * 7 + 30) as f32;
        if draw() & 1 != 0 { 0 } else { 2 }
    } else if draw() & 7 != 0 { 2 } else { 3 };
    GrenadeChild { origin, model, boost }
}

/// # Safety
/// Parent is a live slot. Draws cannot reenter the pool. Allocation can
/// replace its contents, but its address stays valid throughout the call.
/// The parent model is live in the installed renderer until scheduling ends.
#[cfg(feature = "cl_hw_serverdata")]
#[export_name = "HWCL_TryGrenadeFragment"]
unsafe extern "C" fn try_grenade_fragment(
    parent: *mut ExplosionRecord, now: f64, draw: extern "C" fn() -> i32, rand_max: i32,
) -> i32 {
    // SAFETY: read the live parent model and end both field borrows before allocation.
    let (count, rising, mut origin) = unsafe {
        let record = &mut *parent;
        record.update = Some(HWCL_MultiGrenadeExplodeSound);
        let frames = crate::cl_parse_h2::model_frame_count(record.model);
        let rising = record.motion.effect_flags & GRENADE_RISING != 0;
        let count = schedule_grenade_piece(
            &mut record.motion, &mut record.data, now, frames, rising, draw, rand_max,
        );
        (count, rising, record.motion.origin)
    };
    for _ in 0..count {
        let child = plan_grenade_child(&origin, rising, draw, rand_max);
        let status = with_framed_model(child.model, |model, frames| {
            let slot = alloc_explosion(model);
            // SAFETY: unlike the pre-allocation origin, power follows slot reuse.
            let power = unsafe { (*parent).data };
            let mut piece = ExplosionMotion::default();
            let power = init_grenade_child(&mut piece, &child, now, frames, power, rising);
            // Only a child replacing the parent moves the next sibling's origin.
            if slot.0 == parent { origin = piece.origin; }
            slot.publish(&piece, Some(HWCL_MultiGrenadePieceThink), power);
        });
        if status != 0 { return status; }
    }
    0
}

#[cfg(feature = "cl_hw_serverdata")]
fn init_grenade_child(
    ex: &mut ExplosionMotion, child: &GrenadeChild, now: f64, frames: i32, power: f32, rising: bool,
) -> f32 {
    ex.origin = child.origin;
    ex.start = now + 0.01;
    ex.end = ex.start + frames as f64 * 0.1;
    if rising {
        ex.effect_flags |= GRENADE_RISING;
        power - child.boost as f32 * 10.0 - 20.0
    } else {
        let boost = child.boost as f32 * 0.2;
        (power as f64 * (0.7 + boost as f64)) as f32
    }
}

#[cfg(feature = "cl_hw_serverdata")]
fn lit_sprite(ex: &mut ExplosionMotion, start: f64, lifetime: f64, scale: i32) {
    ex.flags |= 7; // MLS_ABSLIGHT
    ex.light = 128;
    ex.skin = 0;
    ex.scale = scale;
    ex.start = start;
    ex.end = start + lifetime;
}

#[cfg(feature = "cl_hw_serverdata")]
fn effect_endpoint(
    pos: &Vec3, yaw: i32, pitch: i32, distance: i32, out: &mut Vec3,
) -> (f32, f32) {
    let (yaw, pitch) = (flight_radians(yaw), flight_radians(pitch));
    *out = effect_direction(yaw, pitch, distance as f32);
    for i in 0..3 {
        out[i] += pos[i];
    }
    (yaw, pitch)
}

#[cfg(feature = "cl_hw_serverdata")]
struct DirectionalEffect {
    origin: Vec3,
    yaw: i32,
    pitch: i32,
    force: i32,
    style: i32,
    distance: i32,
    speed: i32,
    length: i32,
    health: i32,
}

// Check msg_badread after the complete layout. In particular,
// -1 is a valid signed distance or lightning speed, not a failure marker.
/// # Safety
/// The client owns the selected MSG cursor and packet until decoding ends.
#[cfg(feature = "cl_hw_serverdata")]
unsafe fn checked_directional_effect(kind: i32) -> Option<DirectionalEffect> {
    // SAFETY: no callbacks run while consuming the common prefix and suffix.
    let origin = unsafe { message_point() };
    let byte = || unsafe { crate::msg_io::MSG_ReadByte() };
    let short = || unsafe { crate::msg_io::MSG_ReadShort() };
    let mut effect = DirectionalEffect {
        origin, yaw: byte(), pitch: byte(), force: 0, style: 0,
        distance: 0, speed: 0, length: 0, health: 0,
    };
    match kind {
        57 => {
            effect.force = byte();
            effect.style = byte();
        }
        58 => effect.distance = short(),
        _ => {
            if kind == 75 { effect.speed = short(); }
            effect.length = byte();
            if kind == 69 { effect.health = byte(); }
        }
    }
    (unsafe { msg_badread } == 0).then_some(effect)
}

/// # Safety
/// The client owns the selected MSG cursor and packet until decoding ends.
#[cfg(feature = "cl_hw_serverdata")]
unsafe fn try_read_purify_impact(now: f64) -> i32 {
    // SAFETY: decode the complete directional layout before host calls.
    let Some(mut packet) = (unsafe { checked_directional_effect(58) }) else { return 0; };
    let mut end = [0.0; 3];
    effect_endpoint(&packet.origin, packet.yaw, packet.pitch, packet.distance, &mut end);
    mark_impact(&end, 58, 0, 0);
    rocket_trail(&mut packet.origin, &mut end, 19); // rt_purify
    let status = hw_sound(0, 25, &mut packet.origin);
    if status != 0 { return status; }
    let status = hw_sound(0, 26, &mut end);
    if status != 0 { return status; }
    try_lit_impact(62, &end, now)
}

#[cfg(feature = "cl_hw_serverdata")]
fn flame_step(
    pos: &Vec3, yaw: i32, pitch: i32, step: &mut Vec3, spiral: Option<&mut Vec3>,
) {
    let distance = if spiral.is_some() { 375 } else { 450 };
    let (yaw, pitch) = effect_endpoint(pos, yaw, pitch, distance, step);
    // Keep the rounded world endpoint: scaling the direction directly
    // changes the step when the origin is far from zero.
    for i in 0..3 {
        step[i] = (step[i] - pos[i]) * 0.125;
    }
    if let Some(angles) = spiral {
        let degrees = |rad: f32| ((rad * 360.0) as f64 / core::f64::consts::TAU) as f32;
        *angles = [degrees(pitch), degrees(yaw), 0.0];
    }
}

#[cfg(feature = "cl_hw_serverdata")]
fn try_lit_impact(
    id: i32, pos: &Vec3, now: f64,
) -> i32 {
    with_framed_model(id, |model, frames| {
        let mut sprite = ExplosionMotion { origin: *pos, ..Default::default() };
        lit_sprite(&mut sprite, now, frames as f64 * 0.05, 100);
        publish_sprite(model, &sprite);
    })
}

/// # Safety
/// The client owns the selected MSG cursor and packet until decoding ends.
#[cfg(feature = "cl_hw_serverdata")]
unsafe fn try_read_explosion_line(
    normalize: extern "C" fn(&mut Vec3) -> f32,
    now: f64, draw: extern "C" fn() -> i32, unit: f64,
) -> i32 {
    // SAFETY: finish both endpoints before normalization or model lookup.
    let Some(start) = (unsafe { checked_point() }) else { return 0; };
    let Some(end) = (unsafe { checked_point() }) else { return 0; };
    let midpoint: Vec3 = core::array::from_fn(|i| (start[i] + end[i]) * 0.5);
    let mut step = core::array::from_fn(|i| midpoint[i] - start[i]);
    // The engine uses separate fast reciprocal and length approximations.
    let count = (normalize(&mut step) as f64 * 0.025) as i32;
    let step = step.map(|v| v * 40.0);
    let mut sprite = ExplosionMotion::default();
    for delta in [step, step.map(|v| -v)] {
        let mut position = midpoint;
        for offset in 0..count {
            let model = [0, 2, 1][draw() as usize % 3]; // generic, big, small
            // Only loaded models consume a duration draw, before the next
            // model choice. Round the delay fraction to float on both passes.
            let status = with_framed_model(model, |loaded, frames| {
                let ratio = (offset as f32 / count as f32) as f64;
                let scale = 200 - (150.0 * ratio) as i32;
                let lifetime = frames as f64 * (0.025 + unit_draw(draw, unit) * 0.01);
                sprite.origin = position;
                lit_sprite(&mut sprite, now + ratio * 0.75, lifetime, scale);
                publish_sprite(loaded, &sprite);
            });
            if status != 0 { return status; }
            // Missing models still advance. Scaling by offset instead of
            // accumulating in float changes diagonal positions.
            for i in 0..3 { position[i] += delta[i]; }
        }
    }
    0
}

// Multiply by the host's rounded reciprocal, not a fresh division.
#[cfg(feature = "cl_hw_serverdata")]
fn unit_draw(draw: extern "C" fn() -> i32, unit: f64) -> f64 {
    draw() as f64 * unit
}

#[cfg(feature = "cl_hw_serverdata")]
const SMOKE_RING: i32 = 7;

/// # Safety
/// The client owns a live shot with an exclusive motion prefix. Trail
/// drawing must finish before child allocation can recycle that slot.
#[cfg(feature = "cl_hw_serverdata")]
#[export_name = "HWCL_TryTrailSprite"]
unsafe extern "C" fn try_trail_sprite(
    shot: *mut ExplosionRecord, now: f64, dt: f64, draw: extern "C" fn() -> i32,
) -> i32 {
    // SAFETY: borrow only for drawing, never across lookup or allocation.
    let (motion, trail) = unsafe { (&mut (*shot).motion, (*shot).trail) };
    rocket_trail(&mut motion.previous, &mut motion.origin, trail);
    let ring = trail == 19;
    let spawn = if ring {
        // Purify draws once even at a guaranteed spawn rate.
        let rate = if dt <= 0.05 { 20.0 } else { 8.0 };
        (draw() % 100) as f64 / 100.0 < rate * dt
    } else {
        puff_tick(now, dt, 2)
    };
    if !spawn { return 0; }
    with_model(if ring { 78 } else { 83 }, |model| {
        let slot = alloc_explosion(model);
        // SAFETY: trail drawing has ended and the slot address survives reuse.
        let (origin, angles) = unsafe { ((*shot).motion.origin, (*shot).motion.angles) };
        let mut sprite = ExplosionMotion {
            origin, angles,
            start: now,
            end: now + if ring { 1.2 } else { 0.4 },
            flags: 128, // DRF_TRANSLUCENT | SCALE_ORIGIN_CENTER
            ..Default::default()
        };
        if ring {
            sprite.scale = 150;
            sprite.effect_flags = 4; // HWEX_STILL_FRAME
            sprite.animation = SMOKE_RING;
            sprite.velocity[2] = 15.0;
        }
        sprite.angles[2] += 90.0;
        slot.publish(&sprite, None, 0.0);
    })
}

/// # Safety
/// Emitter points to a live slot whose address survives reuse between launches.
#[cfg(feature = "cl_hw_serverdata")]
#[export_name = "HWCL_TryMeteorWave"]
unsafe extern "C" fn try_meteor_wave(
    emitter: *const ExplosionRecord, now: f64, dt: f64,
    draw: extern "C" fn() -> i32,
) -> i32 {
    let rate = if dt <= 0.05 { 16.0 } else { 8.0 };
    let chance = (dt / 0.4 * rate) as f32;
    let whole = chance as i32;
    let fraction = chance - whole as f32;
    let extra = || fraction > 0.0 && draw() % 100 <= (fraction * 100.0) as i32;
    // A fractional-only wave must win its roll before touching the cache.
    if whole <= 0 && !extra() { return 0; }
    with_model(41, |model| { // HWM_TEMPMETR
        // Finish all six launch draws before rolling for an extra meteor.
        let mut meteor = ExplosionMotion {
            start: now,
            end: now + 2.0,
            angular_velocity: [800.0; 3],
            effect_flags: 1, // HWEX_ROTATE
            ..Default::default()
        };
        let mut launch = || {
            let x = (draw() % 160 - 80) as f32;
            let y = (draw() % 160 - 80) as f32;
            for axis in &mut meteor.velocity[..2] { *axis = (draw() % 180 - 90) as f32; }
            meteor.velocity[2] = (-1600 - draw() % 200) as f32;
            meteor.scale = 200 + draw() % 120;
            let slot = alloc_explosion(model);
            // SAFETY: snapshot this launch's current parent, not the original wave.
            let (origin, distance) = unsafe { ((*emitter).motion.origin, (*emitter).data) };
            meteor.origin = origin;
            meteor.origin[0] += x;
            meteor.origin[1] += y;
            slot.publish(&meteor, Some(HWCL_MeteorBlastThink), distance);
        };
        for _ in 0..whole { launch(); }
        if whole <= 0 || extra() { launch(); }
    })
}

#[cfg(feature = "cl_hw_serverdata")]
fn step_meteor_flight(
    ex: &mut ExplosionMotion, distance: &mut f32, dt: f64,
    empty: extern "C" fn(&mut Vec3) -> i32,
) -> bool {
    // The renderer may advance the starting point used by collision probes.
    rocket_trail(&mut ex.previous, &mut ex.origin, 7); // rt_fireball
    *distance = (*distance as f64 - 1600.0 * dt) as f32;
    if *distance <= 0.0 { return true; }

    let mut last = ex.previous;
    for step in 1..=10 {
        let t = 0.1 * step as f64;
        let mut point = core::array::from_fn(|i| {
            // VectorScale stored a float before VectorMA added the old origin.
            let scaled = (ex.origin[i] as f64 * t) as f32;
            (scaled as f64 + (1.0 - t) * ex.previous[i] as f64) as f32
        });
        if empty(&mut point) == 0 {
            ex.origin = last;
            return true;
        }
        last = point;
    }
    false
}

/// # Safety
/// The client owns a live explosion record. Trail and collision callbacks
/// must not retain references or recycle the slot. Burst allocations may
/// recycle it but the pool storage stays valid through retirement.
#[cfg(feature = "cl_hw_serverdata")]
#[export_name = "HWCL_TryStepMeteor"]
unsafe extern "C" fn try_step_meteor(
    slot: *mut ExplosionRecord, dt: f64,
    empty: extern "C" fn(&mut Vec3) -> i32,
    now: f64, draw: extern "C" fn() -> i32,
) -> i32 {
    // SAFETY: these disjoint borrows end before allocation can reuse the meteor.
    let hit = unsafe {
        let record = &mut *slot;
        step_meteor_flight(&mut record.motion, &mut record.data, dt, empty)
    };
    if !hit { return 0; }

    let count = if dt <= 0.05 { 12 } else { 5 };
    // SAFETY: pass the stable field address, not a borrow across allocation.
    let status = unsafe { try_burst_sprites(61, &raw const (*slot).motion.origin, count, 1, now, draw) };
    if status != 0 { return status; }
    let id = effect_sound(61, 0, || draw());
    if id >= 0 {
        // SAFETY: reacquire the live origin only after all burst allocations.
        let status = hw_sound(0, id, unsafe { &mut (*slot).motion.origin });
        if status != 0 { return status; }
    }
    // SAFETY: playback has returned. Retire the current occupant even if
    // the burst replaced the meteor, but never on a cancelled effect.
    unsafe {
        (*slot).model = ptr::null_mut();
        (*slot).motion.end = now;
    }
    0
}

// Jitter precedes model selection. Even a missing model consumes these
// draws, but never the lighting, scale or delay draws below.
/// # Safety
/// The centre must stay readable through all allocations. For a live
/// meteor pass its actual origin address, with no outstanding borrows.
#[cfg(feature = "cl_hw_serverdata")]
unsafe fn try_burst_sprites(
    kind: i32, centre: *const Vec3, count: i32, full: i32, now: f64,
    draw: extern "C" fn() -> i32,
) -> i32 {
    let (jitter, spread, models): (i32, f32, &[i32]) = match kind {
        37 | 61 => (5, 12.0, &[1, 1, 2, 0]), // meteor hit or falling meteor
        52 => (3, 15.0, &[54, 54, 54, 54, 55, 55]), // axe
        53 => (3, 40.0, &[1, 0, 2, 0]),      // time bomb
        56 => (10, 12.0, &[1, 1, 2, 0]),     // Purify
        63 => (3, 6.0, &[67]),                // acid ball
        64 => (3, 25.0, &[67, 66, 68, 68]),  // acid blob
        _ => unreachable!(),
    };
    let mut sprite = ExplosionMotion::default();
    for _ in 0..count {
        sprite.origin = core::array::from_fn(|axis| {
            let bias = if kind == 61 && axis == 2 { 0 } else { jitter };
            (draw() % (2 * jitter) - bias) as f32
        });
        let pick = if models.len() == 1 { 0 } else { draw() as usize % models.len() };
        let status = with_framed_model(models[pick], |model, frames| {
            // SAFETY: copy the current centre before allocation can clear it.
            let base = unsafe { *centre };
            let slot = alloc_explosion(model);
            let recycled = core::ptr::eq(centre, slot.0.cast::<Vec3>());
            // Derive spread from rounded world coordinates. A recycled meteor
            // becomes its own centre, so its first sprite has no displacement.
            for (axis, coordinate) in base.into_iter().enumerate() {
                sprite.origin[axis] += coordinate;
                sprite.velocity[axis] = if recycled { 0.0 }
                    else { (sprite.origin[axis] - coordinate) * spread };
            }
            sprite.flags = match kind {
                52 if pick < 2 => 7, // only the first two blue axe slots are opaque
                52 | 53 => TRANSLUCENT | 7,
                _ if full == 0 => 0,
                _ => TRANSLUCENT | 7,
            };
            init_blast_sprite(&mut sprite, kind, now, frames, draw);
            slot.publish(&sprite, None, 0.0);
        });
        if status != 0 { return status; }
    }
    0
}

// Single client thread. Store the rounded float without borrowing map
// state across a mixer callback. The first storm on each map is due.
#[cfg(feature = "cl_hw_serverdata")]
mod storm_clock {
    use core::sync::atomic::{AtomicU32, Ordering::Relaxed};

    const INTERVAL: f64 = 0.6;
    // f32::to_bits is not const on the minimum Rust version (1.82).
    static ELAPSED: AtomicU32 = AtomicU32::new(0x3f19_999a); // 0.6f32

    pub(super) fn reset() {
        ELAPSED.store((INTERVAL as f32).to_bits(), Relaxed);
    }

    pub(super) fn tick(dt: f64, play: impl FnOnce() -> i32) -> i32 {
        let elapsed = (f32::from_bits(ELAPSED.load(Relaxed)) as f64 + dt) as f32;
        // Consume at most one interval. A cancelled sound remains due;
        // a later beam failure must not replay a successful sound.
        ELAPSED.store(elapsed.to_bits(), Relaxed);
        if elapsed as f64 >= INTERVAL {
            let status = play();
            if status != 0 { return status; }
            ELAPSED.store(((elapsed as f64 - INTERVAL) as f32).to_bits(), Relaxed);
        }
        0
    }
}

#[cfg(feature = "cl_hw_serverdata")]
fn try_storm(entity: i32, dt: f64, draw: extern "C" fn() -> i32) -> i32 {
    let mut origin = [0.0; 3];
    if !effect_origin(entity, &mut origin) { return 0; }
    let status = storm_clock::tick(dt, || hw_sound(0, 13, &mut origin)); // HWS_ICESTORM
    if status != 0 { return status; }
    for tag in 0..5 {
        // Draw only the attempted offset pair, even when allocation fails.
        let x = origin[0] + (draw() % 100 - 50) as f32;
        let y = origin[1] + (draw() % 100 - 50) as f32;
        let source = [x, y, origin[2]];
        let dest = [x, y, origin[2] + 128.0];
        match try_beam(Beam::Storm, entity, tag, &source, &dest, Some(&origin), draw) {
            Ok(true) => (),
            Ok(false) => break,
            Err(status) => return status,
        }
    }
    0
}

// Only the tick we land on can emit. Do not replay skipped tenths.
#[cfg(feature = "cl_hw_serverdata")]
fn puff_tick(now: f64, dt: f64, period: i32) -> bool {
    let tick = (now * 10.0) as i32;
    tick != ((now - dt) * 10.0) as i32 && tick % period == 0
}

#[cfg(feature = "cl_hw_serverdata")]
fn try_raven_smoke(kind: i32, now: f64, mut origin: Vec3) -> i32 {
    let dying = kind == 38; // HWTE_HWRAVENDIE
    let white = match hw_models::lookup(5) {
        Ok(model) => model,
        Err(status) => return status,
    };
    let mut puff = ExplosionMotion {
        origin, start: now, end: now + 0.5, ..Default::default()
    };
    if dying {
        // Resolve red only after the first puff: cancellation keeps it.
        if let Some(white) = white {
            puff.velocity = [0.0, 8.0, -10.0];
            publish_sprite(white.as_ptr(), &puff);
        }
        let status = with_model(6, |red| {
            puff.velocity = [0.0, 0.0, -10.0];
            publish_sprite(red, &puff);
        });
        if status != 0 { return status; }
        if let Some(white) = white {
            puff.velocity = [0.0, -8.0, -10.0];
            publish_sprite(white.as_ptr(), &puff);
        }
    } else if let Some(white) = white {
        puff.velocity[2] = 8.0;
        for offset in [0.0, 5.0, 10.0] {
            puff.origin[2] = origin[2] - offset;
            publish_sprite(white.as_ptr(), &puff);
        }
    }
    hw_sound(1, if dying { 8 } else { 9 }, &mut origin)
}

/// # Safety
/// The client owns the selected MSG cursor and packet until decoding ends.
#[cfg(feature = "cl_hw_serverdata")]
unsafe fn try_read_emitter(kind: i32, now: f64) -> i32 {
    // SAFETY: the position and parameter are read from one live packet.
    let Some(mut pos) = (unsafe { checked_point() }) else { return 0; };
    let meteor = kind == 61;
    // Negative distances and durations are valid, including the read
    // sentinel. Only the protocol reader can distinguish a short packet.
    let parameter = unsafe { if meteor { crate::msg_io::MSG_ReadLong() as f32 } else { coord() } };
    if unsafe { msg_badread != 0 } { return 0; }
    let status = with_model(if meteor { 65 } else { 63 }, |model| {
        let mut emitter = ExplosionMotion { origin: pos, ..Default::default() };
        if meteor {
            // Each child inherits the full distance, not the emitter lifetime.
            emitter.start = now;
            emitter.end = now + 0.4;
            alloc_explosion(model).publish(&emitter, Some(HWCL_MeteorCrushSpawnThink), parameter);
        } else {
            lit_sprite(&mut emitter, now, parameter as f64, 0);
            alloc_explosion(model).publish(&emitter, Some(HWCL_TelEffectUpdate), 0.0);
        }
    });
    if status != 0 || !meteor { return status; }
    // A missing emitter still sounds; a cancelled load does not.
    hw_sound(0, 4, &mut pos) // HWS_EXPLODE
}

/// # Safety
/// Parent points to a live slot whose address survives child allocation.
#[cfg(feature = "cl_hw_serverdata")]
#[export_name = "HWCL_TryTeleportPuff"]
unsafe extern "C" fn try_teleport_puff(
    parent: *mut ExplosionRecord,
    now: f64, dt: f64, draw: extern "C" fn() -> i32, unit: f64,
) -> i32 {
    // SAFETY: retire the emitter before lookup can cancel or allocation
    // can install a new callback in this slot.
    unsafe {
        if (*parent).motion.end - now <= 1.2 { (*parent).update = None; }
    }
    if puff_tick(now, dt, 3) {
        let status = with_model(64, |model| {
            let slot = alloc_explosion(model);
            // SAFETY: sample the current occupant after allocation. Reusing
            // the parent clears its origin and cancels the launch tangent.
            let origin = unsafe { (*parent).motion.origin };
            let mut puff = ExplosionMotion { origin, ..Default::default() };
            launch_puff(&mut puff, now, draw, unit, slot.0 == parent);
            slot.publish(&puff, Some(HWCL_TelPuffMove), 0.0);
        });
        if status != 0 { return status; }
    }
    let next = now + 0.01;
    // SAFETY: publication is complete. The deadline belongs to whichever
    // effect now occupies this stable slot, including the puff itself.
    let current = unsafe { &mut (*parent).motion };
    if current.end > next { current.start = next; }
    0
}

// Native ten-Hz impact sprites. Only bone power backs the flash up
// along the incoming direction; its other effects keep the hit point.
#[cfg(feature = "cl_hw_serverdata")]
fn impact_sprite(
    ex: &mut ExplosionMotion, pos: &Vec3, direction: Option<&Vec3>, now: f64, frames: i32,
) {
    ex.origin = match direction {
        Some(dir) => core::array::from_fn(|i| pos[i] - 6.0 * dir[i]),
        None => *pos,
    };
    ex.start = now;
    ex.end = now + frames as f64 * 0.1;
}

#[cfg(feature = "cl_hw_serverdata")]
fn mark_impact(_pos: &Vec3, _kind: i32, _variant: i32, _material: i32) {
    // Bone and ice encode wall hits differently. Crossbow flesh takes
    // precedence over the no-damage mark without suppressing smoke.
    #[cfg(not(feature = "platform_web_soft"))]
    add_decal(_pos, match (_kind, _variant, _material) {
        (34 | 40 | 41 | 57, _, FLESH) => 1, // blood
        (36 | 40, 0, _) | (42, 1, _) | (51 | 63 | 67, _, _) => 0, // impact
        (36 | 40 | 42, _, _) => return,
        _ => 2, // scorch
    });
}

/// # Safety
/// The client owns the selected MSG cursor and packet until decoding ends.
#[cfg(feature = "cl_hw_serverdata")]
unsafe fn try_read_fixed_hit(
    kind: i32, now: f64, dt: f64, draw: extern "C" fn() -> i32,
) -> i32 {
    // SAFETY: read only the selected packet. Finish the entire layout before
    // any mark, random draw, model lookup or mixer callback.
    let point = || unsafe { message_point() };
    let field = || unsafe { byte() };
    let failed = || unsafe { msg_badread != 0 };

    // Bone power leads with a ghost count or hit variant. Ricochet and ice
    // put their byte after the position. Zero and 255 are both valid.
    let prefix = if matches!(kind, 35 | 36) { field() } else { 0 };
    if prefix < 0 { return 0; }
    let pos = point();
    if failed() { return 0; }
    match kind {
        35 => {
            let direction = point();
            if failed() { return 0; }
            try_bone_hit(kind, pos, direction, prefix, now, draw)
        }
        67 => {
            let count = field();
            if count < 0 { return 0; }
            try_bone_hit(kind, pos, [0.0; 3], count, now, draw)
        }
        36 | 42 => {
            let variant = if kind == 36 { prefix } else { field() };
            if variant < 0 { return 0; }
            try_hit_layers(kind, pos, variant, now, dt, draw)
        }
        40 => {
            let direction = point();
            if failed() { return 0; }
            let (material, damage) = (field(), field());
            if failed() { return 0; }
            try_crossbow_hit(pos, direction, material, damage, now, draw)
        }
        38 | 39 => try_raven_smoke(kind, now, pos),
        _ => {
            // One mark per complete impact, even if its model is missing.
            mark_impact(&pos, kind, 0, 0);
            match kind {
                33 | 47 | 51 => try_point_impact(kind, now, pos),
                37 | 52 | 53 | 56 | 63 | 64 => try_blast_impact(kind, now, dt, pos, draw),
                66 => try_flame_impact(now, dt, pos, draw),
                _ => unreachable!(),
            }
        }
    }
}

#[cfg(feature = "cl_hw_serverdata")]
fn try_point_impact(kind: i32, now: f64, mut pos: Vec3) -> i32 {
    if kind == 33 {
        // Raven uses the grenade origin as both position and direction.
        let origin = &raw mut pos;
        // SAFETY: both arguments read the same live local vector synchronously.
        unsafe { R_RunParticleEffect(origin, origin, 225, 1024) };
    }
    if kind == 51 {
        let status = try_lit_impact(53, &pos, now);
        if status != 0 { return status; }
        return hw_sound(0, 18, &mut pos);
    }
    let (id, sample) = match kind {
        33 => (1, None),
        47 => (0, Some(4)),
        _ => unreachable!(),
    };
    // A missing sprite still allows sound. Cancellation stops the packet.
    let status = with_framed_model(id, |model, frames| {
        let mut sprite = ExplosionMotion::default();
        impact_sprite(&mut sprite, &pos, None, now, frames);
        let (update, power): (Option<ExplosionUpdate>, f32) = if kind == 33 {
            (Some(HWCL_MultiGrenadeThink), 250.0)
        } else {
            (None, 0.0)
        };
        alloc_explosion(model).publish(&sprite, update, power);
    });
    if status != 0 { return status; }
    sample.map_or(0, |id| hw_sound(0, id, &mut pos))
}

#[cfg(feature = "cl_hw_serverdata")]
const TRANSLUCENT: i32 = 128;

#[cfg(feature = "cl_hw_serverdata")]
fn spinning_flash(ex: &mut ExplosionMotion, spin: f32) {
    ex.effect_flags = 1; // HWEX_ROTATE
    ex.flags = TRANSLUCENT | 7; // MLS_ABSLIGHT
    ex.angular_velocity[2] = spin;
    ex.light = 128;
}

#[cfg(feature = "cl_hw_serverdata")]
fn try_hit_layers(
    kind: i32, mut pos: Vec3, variant: i32, now: f64, dt: f64, draw: extern "C" fn() -> i32,
) -> i32 {
    mark_impact(&pos, kind, variant, 0);
    let id = match kind {
        36 => 5, // bone smoke
        42 => {
            if variant == 0 {
                // SAFETY: the renderer reads the decoded position synchronously.
                unsafe { R_ColoredParticleExplosion(&pos, 14, 10, 10) };
                particle_box(&pos, &[-10.0; 3], &[10.0; 3], 145, 5, 14); // pt_explode
            } else {
                let count = blast_budget(kind, dt).before;
                let status = try_impact_chunks(&pos, ICE, variant == 2, count, now, draw);
                if status != 0 { return status; }
            }
            48 // ice flash, even when the shard model is missing
        }
        _ => unreachable!(),
    };
    let status = with_framed_model(id, |model, frames| {
        let mut motion = ExplosionMotion::default();
        impact_sprite(&mut motion, &pos, None, now, frames);
        publish_sprite(model, &motion);
    });
    if status != 0 { return status; }
    // Secondary bone hits draw their palette only after channel 1 playback.
    let status = hw_sound((kind == 36) as i32, effect_sound(kind, variant, || draw()), &mut pos);
    if status == 0 && kind == 36 { bone_particles(&pos, kind, 0, draw()); }
    status
}

#[cfg(feature = "cl_hw_serverdata")]
fn try_crossbow_hit(
    pos: Vec3, direction: Vec3, material: i32, damage: i32, now: f64, draw: extern "C" fn() -> i32,
) -> i32 {
    mark_impact(&pos, 40, damage, material);
    // HW impacts use libm, not the fast square-root estimate used by H2 beams.
    use crate::orientation::{angles, horizontal_root, whole};
    let angles = angles(direction, horizontal_root, whole);
    // A missing bolt still permits smoke on an invulnerable hit.
    for (id, offset) in [(4, 1.0), (5, 2.0)] {
        if id == 5 && damage != 0 { break; }
        let status = with_model(id, |model| {
            let mut layer = ExplosionMotion {
                origin: core::array::from_fn(|i| pos[i] - direction[i] * offset),
                angles, start: now, ..Default::default()
            };
            if id == 4 {
                spinning_flash(&mut layer, (200 + draw() % 500) as f32);
                layer.scale = 10;
                layer.end = now + 0.3;
            } else {
                layer.flags = TRANSLUCENT;
                layer.velocity[2] = 80.0;
                layer.end = now + 0.35;
            }
            publish_sprite(model, &layer);
        });
        if status != 0 { return status; }
    }
    0
}

#[cfg(feature = "cl_hw_serverdata")]
const MISSILE: i32 = 1;
#[cfg(feature = "cl_hw_serverdata")]
const TELEPORT: i32 = 2;

#[cfg(feature = "cl_hw_serverdata")]
fn init_flash(ex: &mut ExplosionMotion, pos: &Vec3, now: f64, animation: i32) {
    ex.origin = *pos;
    ex.animation = animation;
    ex.start = now;
    ex.end = now + 2.0;
}

/// # Safety
/// The client owns the selected MSG cursor and packet until decoding ends.
#[cfg(feature = "cl_hw_serverdata")]
unsafe fn try_read_missile_flash(now: f64, draw: extern "C" fn() -> i32) -> i32 {
    // SAFETY: finish the packet before consuming any random draws.
    let Some(pos) = (unsafe { checked_point() }) else { return 0; };
    // Pitch and yaw use signed coordinates, not byte angles.
    let mut angles = [0.0; 3];
    for angle in &mut angles[..2] {
        *angle = unsafe { coord() };
        if unsafe { msg_badread != 0 } { return 0; }
    }
    // Even a failed load consumes roll, but only a live flash draws spin and scale.
    angles[2] = (draw() % 360) as f32;
    with_model(49, |model| {
        let mut flash = ExplosionMotion { angles, ..Default::default() };
        init_flash(&mut flash, &pos, now, MISSILE);
        // Preserve the original 15-bit spin range even on 31-bit rand() hosts.
        spinning_flash(&mut flash, (draw() & 0x7fff) as f32 * 360.0 + 360.0);
        flash.scale = 80 + draw() % 40;
        publish_sprite(model, &flash);
    })
}

/// # Safety
/// The client owns the selected MSG cursor and packet until decoding ends.
#[cfg(feature = "cl_hw_serverdata")]
unsafe fn try_read_teleport(
    now: f64, skin_count: i32, draw: extern "C" fn() -> i32,
    sincos_deg: extern "C" fn(f32, &mut f32, &mut f32),
) -> i32 {
    // SAFETY: both fields precede playback and model lookup.
    let Some(mut pos) = (unsafe { checked_point() }) else { return 0; };
    let skin = unsafe { short() };
    // A complete -1 skin falls back to skin zero; a short read emits nothing.
    if unsafe { msg_badread != 0 } { return 0; }
    let status = hw_sound(0, effect_sound(49, 0, || draw()), &mut pos);
    if status != 0 { return status; }

    // A missing flash does not suppress the rings. Cancellation stops
    // before the next lookup, leaving any completed flash in the pool.
    let status = with_model(50, |model| {
        let mut flash = ExplosionMotion::default();
        init_flash(&mut flash, &pos, now, TELEPORT);
        flash.flags = TRANSLUCENT | 8; // SCALE_TYPE_XYONLY
        // Keep external skin indices out of the renderer.
        flash.skin = if (0..skin_count).contains(&skin) { skin } else { 0 };
        flash.scale = 100;
        publish_sprite(model, &flash);
    });
    if status != 0 { return status; }
    with_model(51, |model| {
        let mut smoke = ExplosionMotion {
            origin: pos, start: now, end: now + 0.5, flags: TRANSLUCENT, ..Default::default()
        };
        let upper = pos[2] + 64.0;
        // Allocation order matters when the explosion pool recycles a slot.
        for spoke in 0..8 {
            let (mut s, mut c) = (0.0, 0.0);
            sincos_deg((spoke * 45) as f32, &mut s, &mut c);
            smoke.velocity = [c * 10.0, s * 10.0, 0.0];
            smoke.origin[2] = pos[2];
            publish_sprite(model, &smoke);
            smoke.origin[2] = upper;
            publish_sprite(model, &smoke);
        }
    })
}

#[cfg(feature = "cl_hw_serverdata")]
const SWORD: i32 = 3;
#[cfg(feature = "cl_hw_serverdata")]
const ZAP: i32 = 4;

#[cfg(feature = "cl_hw_serverdata")]
const FIREBALL: i32 = 5;
#[cfg(feature = "cl_hw_serverdata")]
const SUNBALL: i32 = 6;
#[cfg(feature = "cl_hw_serverdata")]
const SUNBALL_LIFE: f64 = 0.8;

#[cfg(feature = "cl_hw_serverdata")]
fn try_spell_layers(
    kind: i32, pos: &Vec3, now: f64, draw: extern "C" fn() -> i32,
) -> i32 {
    const SHOCK: i32 = 52;
    const BLAST: i32 = 56;
    let (model, animation) = match kind {
        50 => (SHOCK, SWORD),
        54 => (BLAST, FIREBALL),
        55 => (BLAST, SUNBALL),
        81 => (SHOCK, ZAP),
        _ => unreachable!(),
    };
    // A missing primary is not an error: the sunstaff overlay can still
    // load. A cancelled lookup must unwind to the host before any retry.
    let layer = |id, animation| with_model(id, |handle| {
        let mut motion = ExplosionMotion::default();
        init_spell_layer(&mut motion, pos, now, animation, draw);
        publish_sprite(handle, &motion);
    });
    let status = layer(model, animation);
    if status == 0 && animation == SUNBALL {
        return layer(59, 0);
    }
    status
}

#[cfg(feature = "cl_hw_serverdata")]
fn try_spell_impact(
    kind: i32, caster: Option<(i32, Vec3)>, mut position: Vec3, now: f64, draw: extern "C" fn() -> i32,
) -> i32 {
    let dest = &mut position;
    if caster.is_none() { mark_impact(dest, kind, 0, 0); }
    let status = try_spell_layers(kind, dest, now, draw);
    if status != 0 { return status; }
    let status = hw_sound(0, 19, dest);
    if status != 0 { return status; }
    // Only the second sound follows the caster. The beam starts at the
    // packet source and uses H2's straight SUNSTAFF2 renderer, not HW's spiral (#213).
    if let Some((ent, source)) = caster {
        let mut pos = [0.0; 3];
        if effect_origin(ent, &mut pos) {
            let status = hw_sound(0, 14, &mut pos);
            if status != 0 { return status; }
            return try_beam(Beam::Power, ent, 0, &source, dest, None, draw).err().unwrap_or(0);
        }
    }
    0
}

#[cfg(feature = "cl_hw_serverdata")]
fn init_spell_layer(
    ex: &mut ExplosionMotion, pos: &Vec3, now: f64, animation: i32, draw: extern "C" fn() -> i32,
) {
    ex.origin = *pos;
    ex.animation = animation;
    match animation {
        SWORD => lit_sprite(ex, now, 1.0, 100),
        ZAP => {
            lit_sprite(ex, now, 0.3, 150);
            ex.light = 224;
            ex.skin = draw() & 1;
        }
        FIREBALL | SUNBALL | 0 => {
            // The opaque sunstaff overlay rotates but never shrinks.
            let (life, scale) = if animation == FIREBALL { (1.0, 1) } else { (SUNBALL_LIFE, 200) };
            lit_sprite(ex, now, life, scale);
            if animation == SUNBALL { ex.flags |= TRANSLUCENT; }
            ex.effect_flags = 1; // HWEX_ROTATE
            ex.angular_velocity = [50.0; 3];
        }
        _ => unreachable!(),
    }
}

#[cfg(feature = "cl_hw_serverdata")]
struct BlastBudget {
    sprites: i32,
    before: i32,
    after: i32,
    full: i32,
    sound: i32,
}

// HWTE values checked against the C reader. Decide both passes together:
// meteors emit chunks first, acid blobs emit them after the sprites.
#[cfg(feature = "cl_hw_serverdata")]
fn blast_budget(kind: i32, dt: f64) -> BlastBudget {
    let full = dt < 0.07;
    let detail = |high, low| if full { high } else { low };
    // Chunk order affects both random draws and eviction from a full pool.
    let (sprites, before, after, sound) = match kind {
        37 => (detail(11, 3), detail(8, 4), 0, 4), // meteor
        42 => (0, detail(9, 4), 0, -1), // ice selects its own hit sound
        52 => (detail(5, 2), 0, 0, 4), // axe
        53 => (detail(20, 6), 0, 0, 4), // time bomb
        56 => (12, 0, 0, 20), // Purify adjusts lighting but always emits twelve
        63 => (detail(5, 3), 0, 0, 27), // acid ball
        64 => (detail(12, 5), 0, detail(8, 4), 27), // acid blob
        _ => unreachable!(),
    };
    BlastBudget { sprites, before, after, full: full as i32, sound }
}

#[cfg(feature = "cl_hw_serverdata")]
fn try_blast_impact(
    kind: i32, now: f64, dt: f64, mut pos: Vec3, draw: extern "C" fn() -> i32,
) -> i32 {
    let budget = blast_budget(kind, dt);
    if kind == 56 {
        let status = try_lit_impact(61, &pos, now);
        if status != 0 { return status; }
    }
    if budget.before != 0 {
        let status = try_impact_chunks(&pos, METEOR, false, budget.before, now, draw);
        if status != 0 { return status; }
    }
    // SAFETY: the packet centre is local and cannot alias a pool slot.
    let status = unsafe { try_burst_sprites(kind, &pos, budget.sprites, budget.full, now, draw) };
    if status != 0 { return status; }
    if budget.after != 0 {
        let status = try_impact_chunks(&pos, ACID, false, budget.after, now, draw);
        if status != 0 { return status; }
    }
    hw_sound(0, budget.sound, &mut pos)
}

#[cfg(feature = "cl_hw_serverdata")]
#[repr(C)]
struct ExplosionFrame {
    record: *mut ExplosionRecord,
    index: i32,
    generation: u32,
    frame: i32,
}

/// # Safety
/// The client owns the live pool and models. The collision probe cannot
/// recycle a slot. Resume at the next index after C finishes this frame.
#[cfg(feature = "cl_hw_serverdata")]
#[export_name = "HWCL_NextExplosion"]
unsafe extern "C" fn next_explosion(
    first: usize, now: f64, dt: f64, empty: extern "C" fn(&mut Vec3) -> i32,
) -> ExplosionFrame {
    // Scan lazily: think may populate later slots or replace earlier ones.
    for index in first..EXPLOSION_COUNT {
        // SAFETY: both arrays have this length. No slot borrow survives
        // the step or crosses the caller's think and renderer callbacks.
        unsafe {
            let record = &raw mut EXPLOSIONS[index];
            if (*record).model.is_null() { continue; }
            let frame = step_explosion(&mut *record, now, dt, empty);
            if frame >= 0 {
                return ExplosionFrame {
                    record, index: index as i32, generation: EXPLOSION_GEN[index], frame,
                };
            }
        }
    }
    ExplosionFrame { record: ptr::null_mut(), index: 0, generation: 0, frame: -1 }
}

/// # Safety
/// The occupied slot's model must remain live through the collision probe.
#[cfg(feature = "cl_hw_serverdata")]
unsafe fn step_explosion(
    slot: &mut ExplosionRecord, now: f64, dt: f64, empty: extern "C" fn(&mut Vec3) -> i32,
) -> i32 {
    const ROTATE: i32 = 1;
    const COLLIDE: i32 = 2;
    const STILL_FRAME: i32 = 4;
    const SKIP: i32 = -1;
    let ex = &mut slot.motion;

    // Probe the pre-motion position, even on the expiry tick. Delayed
    // effects still integrate, but retired slots must not move or think.
    if (ex.effect_flags & COLLIDE != 0 && empty(&mut ex.origin) == 0) || ex.end <= now {
        slot.model = ptr::null_mut();
        return SKIP;
    }
    ex.previous = ex.origin;
    for i in 0..3 {
        // VectorMA promotes to double through host_frametime and rounds
        // only on assignment. Position uses the pre-acceleration velocity.
        ex.origin[i] = (ex.origin[i] as f64 + dt * ex.velocity[i] as f64) as f32;
        ex.velocity[i] = (ex.velocity[i] as f64 + dt * ex.acceleration[i] as f64) as f32;
        if ex.effect_flags & ROTATE != 0 {
            ex.angles[i] = (ex.angles[i] as f64 + dt * ex.angular_velocity[i] as f64) as f32;
        }
    }
    if ex.start > now { return SKIP; }
    // SAFETY: this occupied slot survived the probe and no allocation ran.
    let frames = unsafe { crate::cl_parse_h2::model_frame_count(slot.model) };
    // Clamp still indices so a negative frame cannot suppress the draw.
    let frame = if frames <= 1 {
        0
    } else if ex.effect_flags & STILL_FRAME != 0 {
        (slot.data as i32).clamp(0, frames - 1)
    } else if ex.end > ex.start {
        ((frames - 1) as f64 * (now - ex.start) / (ex.end - ex.start)) as i32
    } else {
        0
    };
    // HWANIM_* in cl_hw_tent_fx.inc. Flash expiry affects the next
    // update, not the frame already selected for this draw.
    match ex.animation {
        MISSILE => {
            const FADE: f64 = 0.05 * 256.0;
            ex.light = (ex.light as f64 - FADE) as i32;
            ex.scale += 5;
            if (ex.light as f64) < FADE { ex.end = ex.start; }
        }
        TELEPORT => {
            ex.scale -= 15;
            if ex.scale < 10 { ex.end = ex.start; }
        }
        SWORD | ZAP => {
            let rate = if ex.animation == SWORD { 150.0 } else { 150.0 / 0.3 };
            ex.scale = ((ex.end - now) * rate + 1.0) as i32;
            ex.skin = 1 - ((now * 20.0) as i32 & 1);
        }
        FIREBALL => ex.scale = ((now - ex.start) * 250.0) as i32 + 1,
        SUNBALL => ex.scale = 121 - ((now - ex.start) / SUNBALL_LIFE * 120.0) as i32,
        SMOKE_RING => {
            let age = now - ex.start;
            ex.skin = [0.3, 0.6, 0.9].partition_point(|&threshold| age >= threshold) as i32;
        }
        // Unlike COLLIDE, shards probe after motion and draw once on contact.
        BONE_SHARD if empty(&mut ex.origin) == 0 => ex.end = ex.start,
        _ => {}
    }
    frame
}

#[cfg(feature = "cl_hw_serverdata")]
const FLAME_INTERVAL: f64 = 0.3 / 8.0;

#[cfg(feature = "cl_hw_serverdata")]
struct FlameLaunch {
    origin: Vec3,
    velocity: Vec3,
    model: i32,
}

#[cfg(feature = "cl_hw_serverdata")]
const FLAME_STREAK: i32 = 72;

#[cfg(feature = "cl_hw_serverdata")]
fn wall_pair(center: Vec3, draw: extern "C" fn() -> i32) -> [FlameLaunch; 2] {
    // Raven orders the floor models 1, 5, 4. Only this choice precedes
    // allocation; each surviving layer draws its own jitter afterwards.
    let floor = [69, 71, 70][draw() as usize % 3];
    [floor, FLAME_STREAK].map(|model| FlameLaunch { origin: center, velocity: [0.0; 3], model })
}

#[cfg(feature = "cl_hw_serverdata")]
struct FlameBasis {
    right: Vec3,
    up: Vec3,
    server_time: i32,
}

#[cfg(feature = "cl_hw_serverdata")]
fn flame_pair(
    center: &Vec3, right: &Vec3, up: &Vec3,
    server_time: i32, step: i32,
) -> [FlameLaunch; 2] {
    // Raven rounds the signed clock to float before adding the step in double.
    let phase = (server_time as f32 as f64 + step as f64 * FLAME_INTERVAL) * 8.0;
    let (s, c) = effect_sincos(phase as f32);
    [1.0, -1.0].map(|sign| {
        let (lateral, vertical) = (sign * (c * 10.0), sign * (s * 10.0));
        let mut origin = *center;
        let mut velocity = [0.0; 3];
        for i in 0..3 {
            // Keep both VectorMA roundings and the double velocity multiplier.
            origin[i] += lateral * right[i];
            origin[i] += vertical * up[i];
            velocity[i] = (lateral as f64 * 4.0 * right[i] as f64) as f32;
            velocity[i] = (velocity[i] as f64 + vertical as f64 * 4.0 * up[i] as f64) as f32;
        }
        FlameLaunch { origin, velocity, model: FLAME_STREAK }
    })
}

/// # Safety
/// The client owns the selected MSG cursor and packet until decoding ends.
#[cfg(all(feature = "cl_hw_serverdata", feature = "cl_entities"))]
unsafe fn try_read_flames<'a>(
    kind: i32,
    vectors: extern "C" fn(&mut Vec3, &mut Vec3, &mut Vec3, &mut Vec3),
    alloc_light: extern "C" fn(i32) -> &'a mut crate::cl_entities::Light, draw: extern "C" fn() -> i32,
    now: f64,
    empty: extern "C" fn(&mut Vec3) -> i32,
) -> i32 {
    // SAFETY: the complete flame layout precedes all renderer callbacks.
    let Some(origin) = (unsafe { checked_point() }) else { return 0; };
    let (yaw, pitch, count) = unsafe { (byte(), byte(), byte()) };
    if count < 0 { return 0; }
    let mut delta = [0.0; 3];
    let basis = if kind == 68 { // HWTE_POWERFLAME
        let server_time = unsafe { crate::msg_io::MSG_ReadLong() };
        // All signed phases are valid, including the reader's -1 sentinel.
        if unsafe { msg_badread != 0 } { return 0; }
        let mut angles = [0.0; 3];
        flame_step(&origin, yaw, pitch, &mut delta, Some(&mut angles));
        let mut basis = FlameBasis { right: [0.0; 3], up: [0.0; 3], server_time };
        vectors(&mut angles, &mut [0.0; 3], &mut basis.right, &mut basis.up);
        Some(basis)
    } else {
        flame_step(&origin, yaw, pitch, &mut delta, None);
        None
    };
    crate::cl_entities::projectile_light(alloc_light(0), &origin, now, Some(draw));
    let mut center = origin;
    for step in 0..count {
        let pair = match &basis {
            Some(b) => flame_pair(&center, &b.right, &b.up, b.server_time, step),
            None => wall_pair(center, draw),
        };
        // Draw jitter only for loaded layers, before the
        // next floor model draw. Accumulate each step at float precision.
        for launch in &pair {
            let status = with_framed_model(launch.model, |model, frames| {
                let mut motion = ExplosionMotion::default();
                place_flame(&mut motion, launch, now, frames, step, empty, draw);
                publish_sprite(model, &motion);
            });
            if status != 0 { return status; }
        }
        for i in 0..3 {
            center[i] += delta[i];
        }
    }
    0
}

// Player gibs and fire wall impacts share Raven's 70 ms cutoff.
#[cfg(feature = "cl_hw_serverdata")]
fn impact_budget(dt: f64) -> i32 {
    if dt < 0.07 { 12 } else { 4 }
}

#[cfg(feature = "cl_hw_serverdata")]
fn try_flame_impact(now: f64, dt: f64, mut pos: Vec3, draw: extern "C" fn() -> i32) -> i32 {
    // A missing model skips all sprite draws, but not the impact sound.
    let status = with_framed_model(73, |model, frames| {
        let mut sprite = ExplosionMotion {
            start: now, end: now + frames as f64 * 0.05, ..Default::default()
        };
        for _ in 0..impact_budget(dt) {
            sprite.origin = pos.map(|centre| centre + (draw() % 32 - 16) as f32);
            // Integer (rand() % 150) / 200 consumed a draw but never staggered sprites.
            draw();
            publish_sprite(model, &sprite);
        }
    });
    if status != 0 { return status; }
    hw_sound(0, 29, &mut pos)
}

#[cfg(feature = "cl_hw_serverdata")]
fn ground_flame(point: &mut Vec3, empty: extern "C" fn(&mut Vec3) -> i32) {
    // Limit the descent to 4096 units over a void. Raven backs up one
    // step even if the first probe was solid or the search hit its cap.
    for _ in 0..256 {
        if empty(point) == 0 { break; }
        point[2] -= 16.0;
    }
    point[2] += 16.0;
}

#[cfg(feature = "cl_hw_serverdata")]
fn place_flame(
    ex: &mut ExplosionMotion, launch: &FlameLaunch, now: f64, frames: i32, step: i32,
    empty: extern "C" fn(&mut Vec3) -> i32, draw: extern "C" fn() -> i32,
) {
    ex.origin = launch.origin;
    ex.velocity = launch.velocity;
    let ground = launch.model != FLAME_STREAK;
    if ground {
        ground_flame(&mut ex.origin, empty);
    } else {
        ex.flags |= TRANSLUCENT;
    }
    ex.origin[0] += (draw() % 8 - 4) as f32;
    ex.origin[1] += (draw() % 8 - 4) as f32;
    ex.origin[2] += (draw() % 6 + if ground { 21 } else { -3 }) as f32;
    ex.start = now + FLAME_INTERVAL * step as f64;
    ex.end = ex.start + frames as f64 * 0.05;
}

#[cfg(feature = "cl_hw_serverdata")]
const EXPLOSION_COUNT: usize = 128;

// C links separate renderer entities so an already linked entity survives
// when a child recycles its simulation slot during the same frame.
#[cfg(feature = "cl_hw_serverdata")]
#[repr(C)]
#[derive(Default)]
struct ExplosionRecord {
    motion: ExplosionMotion,
    model: *mut u8,
    update: Option<ExplosionUpdate>,
    data: f32,
    drawn: i32,
    trail: i32,
}

#[cfg(feature = "cl_hw_serverdata")]
#[cfg_attr(not(feature = "engine_storage"), export_name = "hwcl_explosions")]
// SAFETY: zero motion and bookkeeping, null model and absent update are a free slot.
static mut EXPLOSIONS: [ExplosionRecord; EXPLOSION_COUNT] = unsafe { core::mem::zeroed() };

// Generations and the developer trace total persist across map changes.
#[cfg(feature = "cl_hw_serverdata")]
#[cfg_attr(not(feature = "engine_storage"), export_name = "hwcl_explosion_gen")]
static mut EXPLOSION_GEN: [u32; EXPLOSION_COUNT] = [0; EXPLOSION_COUNT];

/// A muzzle slide belongs to one allocation, not to the slot's next occupant.
///
/// # Safety
/// Call on the client thread while the slot and its generation are stable.
#[cfg(feature = "cl_hw_serverdata")]
#[export_name = "HWCL_TEntLive"]
unsafe extern "C" fn tent_live(slot: i32, generation: u32) -> i32 {
    let index = slot as usize;
    if index >= EXPLOSION_COUNT { return 0; }
    // SAFETY: the checked index addresses both arrays. Read just this slot;
    // no reference to the pool escapes or spans a callback.
    unsafe {
        i32::from(EXPLOSION_GEN[index] == generation && !EXPLOSIONS[index].model.is_null())
    }
}

#[cfg(feature = "cl_hw_serverdata")]
#[repr(C)]
struct ExplosionList {
    entries: *mut *mut ExplosionEntity,
    count: *mut i32,
    capacity: usize,
    entity_bytes: usize,
}

#[cfg(all(feature = "cl_hw_serverdata", feature = "engine_storage"))]
use crate::cl_storage::RenderEntity as ExplosionEntity;

// Common prefix of the two standalone C replay renderers. Their private
// interpolation fields follow this prefix and survive repeat draws.
#[cfg(all(feature = "cl_hw_serverdata", not(feature = "engine_storage")))]
#[repr(C)]
struct ExplosionEntity {
    origin: Vec3,
    angles: Vec3,
    model: *mut u8,
    frame: i32,
    skin: i32,
    drawflags: i32,
    absolute_light: i32,
    scale: i32,
    colormap: *mut u8,
}

#[cfg(feature = "cl_hw_serverdata")]
#[repr(i32)]
enum ExplosionDraw { Skip = 0, First = 1, Repeat = 2 }

/// Finish a frame after the C think callback, which may have recycled its slot.
///
/// # Safety
/// The client owns the pool exclusively. For a slid shot, pass its saved
/// origin in a separate writable vector; receive the draw position in return.
/// The list owns capacity initialized pointers and a disjoint count. The
/// target is a separate writable renderer record of entity_bytes bytes.
#[cfg(feature = "cl_hw_serverdata")]
#[export_name = "HWCL_FinishExplosion"]
unsafe extern "C" fn finish_explosion(
    index: usize, generation: u32, now: f64, slide_origin: Option<&mut Vec3>,
    entity: *mut ExplosionEntity, list: &ExplosionList, frame: i32, colormap: *mut u8,
) -> ExplosionDraw {
    // SAFETY: the client frame loop supplies a pool index. Reacquire the
    // record only after checking ownership; no borrow spans the callback.
    unsafe {
        if EXPLOSION_GEN[index] != generation { return ExplosionDraw::Skip; }
        let slot = &mut EXPLOSIONS[index];
        // Even a delayed or retired shot must not retain its visual offset.
        let motion = &mut slot.motion;
        let drawn = motion.origin;
        if let Some(origin) = slide_origin {
            core::mem::swap(origin, &mut motion.origin);
        }
        // A full visible list defers the first draw, not the slide restore.
        if motion.start > now || slot.model.is_null() {
            return ExplosionDraw::Skip;
        }
        let entries = core::slice::from_raw_parts_mut(list.entries, list.capacity);
        let first = slot.drawn == 0;
        let published = crate::cl_visible::append(entries, &mut *list.count, || {
            if first {
                // Reset the previous tenant's interpolation state exactly once.
                ptr::write_bytes(entity.cast::<u8>(), 0, list.entity_bytes);
                slot.drawn = 1;
            }
            let ent = &mut *entity;
            ent.origin = drawn;
            ent.angles = motion.angles;
            ent.model = slot.model;
            ent.frame = frame;
            ent.skin = motion.skin;
            ent.drawflags = motion.flags;
            ent.absolute_light = if motion.flags & 7 != 0 { motion.light } else { 0 }; // MLS_ABSLIGHT
            ent.scale = motion.scale;
            ent.colormap = colormap;
            ptr::from_mut(ent)
        });
        match published {
            None => ExplosionDraw::Skip,
            Some(_) if first => ExplosionDraw::First,
            Some(_) => ExplosionDraw::Repeat,
        }
    }
}

#[cfg(feature = "cl_hw_serverdata")]
#[cfg_attr(not(feature = "engine_storage"), export_name = "hwcl_tent_allocs")]
static mut TENT_ALLOCS: i32 = 0;

/// # Safety
/// Allocate on the client thread with no outstanding pool borrows. The
/// caller must finish publishing before another allocation can reuse it.
#[cfg(feature = "cl_hw_serverdata")]
#[cfg_attr(not(feature = "engine_storage"), export_name = "HWCL_AllocExplosionSlot")]
unsafe extern "C" fn alloc_explosion_slot(model: *mut u8, now: f64) -> *mut ExplosionRecord {
    // SAFETY: the client owns these disjoint arrays and counter exclusively
    // through selection and reset. No callbacks run during this operation.
    let (pool, generations) = unsafe {
        TENT_ALLOCS = TENT_ALLOCS.wrapping_add(1);
        (&mut *(&raw mut EXPLOSIONS), &mut *(&raw mut EXPLOSION_GEN))
    };
    let mut chosen = 0;
    let mut oldest = now;
    for (i, slot) in pool.iter().enumerate() {
        if slot.model.is_null() {
            chosen = i;
            break;
        }
        // Strict comparison keeps the first tie and defaults to slot zero
        // when every occupied slot starts at or after the current time.
        let start = slot.motion.start;
        if start < oldest {
            oldest = start;
            chosen = i;
        }
    }
    let slot = &mut pool[chosen];
    *slot = ExplosionRecord { model, ..Default::default() };
    generations[chosen] = generations[chosen].wrapping_add(1);
    slot
}

// Meteor and Purify share the brighter, faster sprite animation. Draws
// arrive only after C has successfully loaded the selected model.
#[cfg(feature = "cl_hw_serverdata")]
fn init_blast_sprite(
    ex: &mut ExplosionMotion, kind: i32, now: f64, frames: i32,
    draw: extern "C" fn() -> i32,
) {
    let (light, interval, delays) = match kind {
        37 | 56 => (160 + draw() % 64, 0.04, 50),
        61 => (160 + draw() % 64, 0.03, 30),
        64 => (1, 0.05, 50), // acid blobs skip the brightness roll
        _ => (160 + draw() % 24, 0.05, 50),
    };
    ex.light = light;
    ex.skin = 0;
    ex.scale = 80 + draw() % 40;
    ex.start = now + (draw() % delays) as f64 / 200.0;
    ex.end = ex.start + frames as f64 * interval;
}

// Private Quake copies are cached first. The last two have no Hexen II
// fallback. Rebuild all slots after every clear of the engine sound table.
const NAMES: [&core::ffi::CStr; 7] = [
    c"weapons/tink1.wav",
    c"weapons/ric1.wav",
    c"weapons/ric2.wav",
    c"weapons/ric3.wav",
    c"weapons/r_exp3.wav",
    c"wizard/hit.wav",
    c"hknight/hit.wav",
];

const SUNSTAFF_MODELS: [&core::ffi::CStr; 5] = [
    c"models/stsunsf1.mdl", c"models/stsunsf2.mdl", c"models/stsunsf3.mdl",
    c"models/stsunsf4.mdl", c"models/stsunsf5.mdl",
];
const ICE_STREAM: &core::ffi::CStr = c"models/stice.mdl";
const LIGHTNING_STREAM: &core::ffi::CStr = c"models/stlghtng.mdl";
const COLOR_STREAM: &core::ffi::CStr = c"models/stclrbm.mdl";

// Each shared layer has a wire model path and a HW map-cache slot.
// The generated powered sunstaff swaps the first two layers; wire type
// 27 instead uses a fifth model and leaves its second layer empty.
fn stream_layers(kind: i32) -> &'static [(i32, &'static core::ffi::CStr)] {
    const SUN: [(i32, &core::ffi::CStr); 4] = [
        (57, SUNSTAFF_MODELS[0]), (58, SUNSTAFF_MODELS[1]),
        (59, SUNSTAFF_MODELS[2]), (60, SUNSTAFF_MODELS[3]),
    ];
    match kind {
        stream::SUNSTAFF1 | stream::SUNSTAFF2 => &SUN,
        stream::LIGHTNING => &[(85, LIGHTNING_STREAM)],
        stream::COLOR => &[(86, COLOR_STREAM)],
        stream::ICE => &[(84, ICE_STREAM)],
        _ => &[],
    }
}

#[cfg(feature = "cl_hw_serverdata")]
#[cfg_attr(not(feature = "engine_storage"), export_name = "hwcl_tent_streams")]
static mut TENT_STREAMS: i32 = 0;

// Standalone packet replay records submissions instead of linking a renderer.
#[cfg(all(feature = "cl_hw_serverdata", not(feature = "engine_storage")))]
extern "C" {
    fn HWCL_ReplayBeam(
        kind: i32, entity: i32, flags: i32, tag: i32, duration: f32, skin: i32,
        models: &[*mut u8; 4], source: &Vec3, dest: &Vec3, attachment: Option<&Vec3>,
    ) -> i32;
}

// Generated beams use the same models as wire streams, but chain and
// burst lightning have different lifetimes despite sharing a stream type.
#[cfg(feature = "cl_hw_serverdata")]
#[derive(Clone, Copy)]
#[cfg_attr(not(feature = "engine_storage"), repr(i32))]
enum Beam { Sun, Power, Burst, Cube, Storm, Chain }

// Refusal ends this sequence; cancellation must also stop subsequent effects.
#[cfg(feature = "cl_hw_serverdata")]
fn try_beam(
    profile: Beam, entity: i32, tag: i32, source: &Vec3, dest: &Vec3, attachment: Option<&Vec3>,
    draw: extern "C" fn() -> i32,
) -> Result<bool, i32> {
    let (kind, duration, attached, skin) = match profile {
        Beam::Sun => (stream::SUNSTAFF1, 0.5, tag == 0, 0),
        Beam::Power => (stream::SUNSTAFF2, 0.8, false, 0),
        Beam::Burst => (stream::LIGHTNING, 0.5, false, 0),
        Beam::Cube => (stream::COLOR, 0.1, false, draw() % 5),
        Beam::Storm => (stream::ICE, 0.3, true, 0),
        Beam::Chain => (stream::LIGHTNING, 0.3, false, 0),
    };
    let flags = tag + if attached { stream::ATTACHED } else { 0 };
    // Rejected source keys still consume the cube skin draw, but must
    // not touch the model cache.
    if !(0..crate::cl_parse_h2::HW_MAX_ENTITIES as i32).contains(&entity) { return Ok(false); }
    let mut models = [core::ptr::null_mut(); 4];
    let layers = stream_layers(kind);
    for (index, model) in models.iter_mut().take(layers.len()).enumerate() {
        // Swap before lookup: a cancelled load must leave later slots untouched.
        let layer = if kind == stream::SUNSTAFF2 && index < 2 { 1 - index } else { index };
        if let Some(handle) = hw_models::lookup(layers[layer].0)? {
            *model = handle.as_ptr();
        }
    }
    // SAFETY: the client owns the stream pool. Map models remain live through
    // rendering; endpoints and attachment are copied before this call returns.
    unsafe {
        #[cfg(feature = "engine_storage")]
        let installed = crate::cl_stream::generated_stream(
            kind, entity, flags, tag, duration, skin, models, *source, *dest, attachment,
        );
        #[cfg(not(feature = "engine_storage"))]
        let installed = HWCL_ReplayBeam(
            kind, entity, flags, tag, duration, skin, &models, source, dest, attachment,
        );
        if installed != 0 { TENT_STREAMS = TENT_STREAMS.wrapping_add(1); }
        Ok(installed != 0)
    }
}

#[cfg(all(feature = "cl_hw_serverdata", not(feature = "engine_storage")))]
#[export_name = "HWCL_TryBeam"]
extern "C" fn replay_beam(
    profile: Beam, entity: i32, tag: i32, source: &Vec3, dest: &Vec3, attachment: Option<&Vec3>,
    created: &mut i32, draw: extern "C" fn() -> i32,
) -> i32 {
    let result = try_beam(profile, entity, tag, source, dest, attachment, draw);
    *created = (result == Ok(true)) as i32;
    result.err().unwrap_or(0)
}

/// # Safety
/// The client owns the selected MSG cursor and packet until decoding ends.
#[cfg(feature = "cl_hw_serverdata")]
unsafe fn try_read_gibs(
    now: f64, dt: f64, draw: extern "C" fn() -> i32,
) -> i32 {
    // SAFETY: decode the complete directional layout before host calls.
    let Some(mut packet) = (unsafe { checked_directional_effect(57) }) else { return 0; };
    mark_impact(&packet.origin, 57, 0, FLESH);
    let mut piece = ExplosionMotion::default();
    for _ in 0..impact_budget(dt) {
        let model = launch_gib(&mut piece, &packet, now, draw);
        let status = try_place_debris(&piece, model, FLESH);
        if status != 0 { return status; }
    }
    // The random death variant consumes the draw after the final gib.
    let id = effect_sound(57, packet.style, || draw());
    if id < 0 { 0 } else { hw_sound(0, id, &mut packet.origin) }
}

#[cfg(feature = "cl_hw_serverdata")]
fn launch_gib(
    ex: &mut ExplosionMotion, packet: &DirectionalEffect, now: f64,
    draw: extern "C" fn() -> i32,
) -> i32 {
    let (pos, angle, pitch, force) = (&packet.origin, packet.yaw, packet.pitch, packet.force);
    for i in 0..3 {
        ex.origin[i] = pos[i] + (draw() % 40 - if i == 2 { 0 } else { 20 }) as f32;
    }
    // Raven rounds power before multiplying by force, and encodes a turn
    // as 6.28. Use the same engine trigonometry as the other projectiles.
    let power = (3.5 + (draw() % 100) as f64 / 100.0) as f32 * force as f32;
    let yaw = angle as f64 * 6.28 / 256.0 + (draw() % 100) as f64 / 50.0 - 1.0;
    let tilt = pitch as f64 * 6.28 / 256.0 + (draw() % 100) as f64 / 100.0 - 0.5;
    ex.velocity = effect_direction(yaw as f32, tilt as f32, power);
    debris_motion(ex, now, false, 1, draw);
    ex.scale = 80 + draw() % 40;
    crate::cl_debris::gib_model(draw())
}

#[cfg(feature = "cl_hw_serverdata")]
mod hw_models {
    use super::{ptr, Text, COLOR_STREAM, ICE_STREAM, LIGHTNING_STREAM, SUNSTAFF_MODELS};
    use crate::cl_debris::MODELS as DEBRIS;
    type Model = *mut u8;
    extern "C" {
        fn Host_TryLoadModel(name: Text, out: *mut Model) -> i32;
        fn CON_Printf(flags: u32, fmt: Text, ...);
    }

    // HWM_GEN_EXPL through HWM_STCLRBM, in the effect reader's enum order.
    const BEFORE: [&core::ffi::CStr; 7] = [
        c"models/gen_expl.spr", c"models/sm_expld.spr", c"models/bg_expld.spr",
        c"models/fl_expld.spr",
        c"models/arrowhit.mdl", c"models/whtsmk1.spr", c"models/redsmk1.spr",
    ];
    const AFTER: [&core::ffi::CStr; 41] = [
        c"models/ghost.spr", c"models/boneshrd.mdl", c"models/icehit.spr",
        c"models/handfx.mdl",
        c"models/teleport.mdl", c"models/telesmk2.spr", c"models/vorpshok.mdl",
        c"models/spark.spr", c"models/xpspblue.spr",
        c"models/spark0.spr", c"models/blast.mdl",
        SUNSTAFF_MODELS[0], SUNSTAFF_MODELS[1], SUNSTAFF_MODELS[2], SUNSTAFF_MODELS[3],
        c"models/xplod29.spr", c"models/fcircle.spr",
        c"models/bspark.spr", c"models/sm_blue.spr",
        c"models/null.spr", c"models/axplsn_1.spr", c"models/axplsn_2.spr",
        c"models/axplsn_5.spr",
        c"models/firewal1.spr", c"models/firewal4.spr", c"models/firewal5.spr",
        c"models/flamestr.spr", c"models/fboom.spr",
        c"models/sucwp1p.mdl", c"models/axblade.mdl", c"models/axtail.mdl",
        c"models/drgnball.mdl", c"models/ring.mdl",
        c"models/vorpshot.mdl", c"models/iceshot1.mdl", c"models/iceshot2.mdl",
        c"models/lball.mdl", c"models/muzzle1.spr",
        ICE_STREAM, LIGHTNING_STREAM, COLOR_STREAM,
    ];
    // Assemble once at compile time, keeping lookup a single indexed load.
    const PATHS: [&core::ffi::CStr; 87] = {
        assert!(BEFORE.len() + DEBRIS.len() + AFTER.len() == 87);
        let mut paths = [BEFORE[0]; 87];
        let mut i = 0;
        while i < paths.len() {
            paths[i] = if i < BEFORE.len() {
                BEFORE[i]
            } else if i < BEFORE.len() + DEBRIS.len() {
                DEBRIS[i - BEFORE.len()]
            } else {
                AFTER[i - BEFORE.len() - DEBRIS.len()]
            };
            i += 1;
        }
        paths
    };

    // None is untried; Some(null) suppresses repeated searches and warnings.
    static mut CACHE: [Option<Model>; PATHS.len()] = [None; PATHS.len()];

    /// # Safety
    /// Clear on the client thread before the next map reuses model handles.
    #[export_name = "HWCL_ClearTEntMapState"]
    unsafe extern "C" fn clear() {
        // SAFETY: no effect update or load is active. Reset simulation records
        // in place to the same free representation used at startup.
        unsafe {
            ptr::write_bytes(&raw mut super::EXPLOSIONS, 0, 1);
            CACHE = [None; PATHS.len()];
            super::HW_SOUNDS = [ptr::null_mut(); super::HW_SOUND_COUNT];
        }
        super::storm_clock::reset();
    }

    // A missing model is a cacheable miss, not a host cancellation.
    pub(super) fn lookup(id: i32) -> Result<Option<ptr::NonNull<u8>>, i32> {
        let i = id as usize;
        let Some(path) = PATHS.get(i) else { return Ok(None) };
        // SAFETY: PATHS and CACHE have identical bounds. Copy the entry
        // before calling the host, which can itself run loading callbacks.
        if let Some(model) = unsafe { CACHE[i] } {
            return Ok(ptr::NonNull::new(model));
        }
        let mut model = ptr::null_mut();
        // SAFETY: mark attempted before dispatch to prevent recursive loads.
        // The static path and local output survive the checked callback.
        unsafe { CACHE[i] = Some(ptr::null_mut()) };
        let status = unsafe { Host_TryLoadModel(path.as_ptr(), &mut model) };
        if status != 0 { return Err(status); }
        // SAFETY: Publish only after a normal return. Report a miss once.
        unsafe {
            CACHE[i] = Some(model);
            if model.is_null() {
                CON_Printf(2, c"HexenWorld temp entity model %s not found; its effects will not draw\n".as_ptr(), path.as_ptr());
            }
        }
        Ok(ptr::NonNull::new(model))
    }

    #[cfg(not(feature = "engine_storage"))]
    #[export_name = "HWCL_TryEffectModel"]
    extern "C" fn replay_lookup(id: i32, out: &mut Model) -> i32 {
        match lookup(id) {
            Ok(model) => *out = model.map_or(ptr::null_mut(), ptr::NonNull::as_ptr),
            Err(status) => return status,
        }
        0
    }
}

extern "C" {
    fn Host_TryPrecacheSound(name: Text, out: *mut Sound) -> i32;
    fn Host_TrySound(ent: i32, channel: i32, sound: Sound, org: *mut f32,
                     volume: f32, attenuation: f32) -> i32;
}

/// # Safety
/// The client mixer accepts a live or null sample and synchronously consumes
/// the three position coordinates. No host exit may unwind through Rust.
#[cfg(any(feature = "engine_storage", feature = "cl_hw_serverdata"))]
unsafe fn play_effect(ent: i32, channel: i32, sample: Sound, pos: *mut f32) -> i32 {
    // SAFETY: Both protocols use full volume and normal attenuation.
    unsafe { Host_TrySound(ent, channel, sample, pos, 1.0, 1.0) }
}

#[cfg(feature = "cl_hw_serverdata")]
const HW_SOUND_COUNT: usize = 4 + HW_EFFECTS.len();

// Only the isolated replay host inspects individual slots directly.
#[cfg(feature = "cl_hw_serverdata")]
#[cfg_attr(not(feature = "engine_storage"), export_name = "hwcl_tent_sfx")]
static mut HW_SOUNDS: [Sound; HW_SOUND_COUNT] = [ptr::null_mut(); HW_SOUND_COUNT];

// Only the isolated replay calls this over FFI. Production readers pass
// their live positions directly, without a C callback through the bank.
#[cfg(feature = "cl_hw_serverdata")]
#[cfg_attr(not(feature = "engine_storage"), export_name = "HWCL_TrySoundChan")]
extern "C" fn hw_sound(channel: i32, id: i32, pos: &mut Vec3) -> i32 {
    // Raven decrements before use, including misses. The sequence survives
    // map changes and advances even if playback cancels the current frame.
    static mut LAST: i32 = -1;
    // SAFETY: The client thread owns the cursor. Finish updating it before
    // entering the mixer, without holding a reference across the callback.
    unsafe {
        LAST = if LAST == -20 { -1 } else { LAST - 1 };
        play_effect(LAST, channel, HW_SOUNDS[id as usize], pos.as_mut_ptr())
    }
}

// HW slots after the four native impacts, in HWS_EXPLODE..HWS_COUNT order.
// The sword and axe explosions share weapons/explode.wav.
#[cfg(feature = "cl_hw_serverdata")]
const HW_EFFECTS: [&core::ffi::CStr; 31] = [
    c"weapons/explode.wav",
    c"necro/bonenhit.wav", c"necro/bonenwal.wav", c"necro/bonephit.wav",
    c"raven/death.wav", c"raven/ravengo.wav",
    c"crusader/icehit.wav", c"crusader/icewall.wav", c"misc/icestatx.wav",
    c"crusader/blizzard.wav",
    c"crusader/sunhum.wav", c"crusader/sunhit.wav", c"crusader/lghtn1.wav",
    c"crusader/lghtn2.wav",
    c"paladin/axric1.wav", c"weapons/fbfire.wav", c"weapons/exphuge.wav",
    c"player/telefrag.wav",
    c"player/megagib.wav", c"player/gib1.wav", c"player/gib2.wav",
    c"paladin/purfire.wav", c"weapons/expsmall.wav",
    c"succubus/acidhit.wav", c"succubus/dropfizz.wav", c"succubus/flamend.wav",
    c"misc/teleprt1.wav", c"misc/teleprt2.wav", c"misc/teleprt3.wav",
    c"misc/teleprt4.wav", c"misc/teleprt5.wav",
];

/// # Safety
/// The mixer thread owns one writable slot per static name. The host
/// returns cancellation without unwinding or retaining the output pointer.
unsafe fn load_bank(out: *mut Sound, names: &[&'static core::ffi::CStr]) -> i32 {
    for (i, name) in names.iter().enumerate() {
        // SAFETY: No bank borrow spans a callback. Publish in slot order.
        let status = unsafe { Host_TryPrecacheSound(name.as_ptr(), out.add(i)) };
        if status != 0 {
            return status;
        }
    }
    0
}

/// # Safety
/// The client thread owns the HW bank and the checked mixer is available.
#[cfg(feature = "cl_hw_serverdata")]
#[cfg_attr(not(feature = "engine_storage"), export_name = "HWCL_TryPrecacheTEntSounds")]
pub(crate) unsafe extern "C" fn hw_precache() -> i32 {
    let out = (&raw mut HW_SOUNDS).cast::<Sound>();
    // HW skips tink and never inherits the private Quake overrides.
    // SAFETY: The first four slots hold the shared native impacts.
    let status = unsafe { load_bank(out, &NAMES[1..5]) };
    if status != 0 { return status; }
    // SAFETY: The remaining 31 slots follow the C effect enum.
    unsafe { load_bank(out.add(4), &HW_EFFECTS) }
}

#[cfg(feature = "engine_storage")]
static mut SOUNDS: [Sound; 12] = [ptr::null_mut(); 12];

#[cfg(feature = "engine_storage")]
crate::vm_export!(CL_PrecacheTEntSounds, CL_TryPrecacheTEntSounds, precache());

#[cfg(feature = "engine_storage")]
/// # Safety
/// Run on the client thread with the filesystem and mixer initialized.
/// No playback or cache reset may race the sound bank rebuild.
unsafe fn precache() -> crate::vm_callback::VmResult<()> {
    use crate::quakefs::{FS_FileExists, FS_QuakeMode};
    // SAFETY: the client's mount table is live for the whole precache.
    let mounted = unsafe { FS_QuakeMode() != 0 };
    for (i, name) in NAMES.iter().enumerate() {
        // SAFETY: NAMES covers only the seven private slots; no borrow of
        // the bank survives a filesystem or mixer callback.
        unsafe { SOUNDS[i] = ptr::null_mut() };
        if !mounted {
            continue;
        }
        // Probe the real path, then cache under its private mixer key.
        // Both prefixes are six bytes; the suffix includes its terminator.
        let mut path = [0u8; 64];
        let suffix = name.to_bytes_with_nul();
        path[..6].copy_from_slice(b"sound/");
        path[6..6 + suffix.len()].copy_from_slice(suffix);
        // SAFETY: suffix includes the NUL and the path id output is optional.
        if unsafe { FS_FileExists(path.as_ptr().cast(), ptr::null_mut()) } != 0 {
            path[..6].copy_from_slice(b"quake:");
            // SAFETY: the mixer consumes this terminated stack path during
            // the call and writes only the selected private bank entry.
            crate::vm_callback::status(unsafe {
                Host_TryPrecacheSound(path.as_ptr().cast(), &raw mut SOUNDS[i])
            })?;
        }
    }
    // SAFETY: Slots 7..12 hold tink followed by the four native impacts.
    crate::vm_callback::status(unsafe { load_bank(&raw mut SOUNDS[7], &NAMES[..5]) })
}

// Return a HW bank slot, or -1 for silence. A missing sample still
// reserves a sound entity. Only randomized variants advance the host RNG.
#[cfg(any(test, feature = "cl_hw_serverdata"))]
fn effect_sound(kind: i32, variant: i32, draw: impl FnOnce() -> i32) -> i32 {
    match kind {
        36 => if variant != 0 { 5 } else { 6 }, // bone hit or wall
        42 => match variant { 1 => 11, 2 => 12, _ => 10 }, // wall, shatter, flesh
        46 | 50 | 78 => if draw() & 1 != 0 { 16 } else { 17 }, // lightning before bolts
        49 => 30 + draw() % 5, // teleport
        57 => match variant {
            0 => 22, // mega gib
            1 => if draw() & 1 != 0 { 23 } else { 24 },
            2 => 21, // telefrag
            _ => -1,
        },
        61 => if draw() & 1 != 0 { 4 } else { -1 }, // falling meteor after sprites
        // HW starts with the three ricochets, without H2's tink.
        67 => match draw() % 100 {
            96..=99 => 0,
            92..=95 => 1,
            88..=91 => 2,
            _ => -1,
        },
        _ => -1,
    }
}

#[test]
fn hw_sound_slots_and_random_cursor() {
    // Slot numbers are checked against the C sound bank in cl_hw_tent_fx.inc.
    let check = |kind, variant, roll: Option<i32>, slot| {
        let mut consumed = false;
        let actual = effect_sound(kind, variant, || {
            consumed = true;
            roll.expect("fixed sound advanced the random cursor")
        });
        assert_eq!((actual, consumed), (slot, roll.is_some()), "{kind}/{variant} {roll:?}");
    };
    for (roll, lightning, meteor) in [(42, 17, -1), (43, 16, 4)] {
        for kind in [46, 50, 78] {
            check(kind, 0, Some(roll), lightning);
        }
        check(61, 0, Some(roll), meteor);
    }
    for roll in 0..100 {
        let slot = if roll < 88 { -1 } else { (99 - roll) / 4 };
        check(67, 0, Some(roll + 100), slot);
    }
    for variant in 0..=255 {
        check(36, variant, None, if variant == 0 { 6 } else { 5 });
        check(42, variant, None, match variant { 1 => 11, 2 => 12, _ => 10 });
        match variant {
            0 => check(57, variant, None, 22),
            1 => {
                check(57, variant, Some(0), 24);
                check(57, variant, Some(1), 23);
            }
            2 => check(57, variant, None, 21),
            _ => check(57, variant, None, -1),
        }
    }
    for roll in 5..10 {
        check(49, 0, Some(roll), 30 + roll - 5);
    }
}

#[forbid(unsafe_code)]
pub(crate) fn sound(
    bank: &[Sound; 12],
    kind: i32,
    quake: bool,
    mut random: impl FnMut() -> i32,
) -> Sound {
    let i = match kind {
        SPIKE | SUPER if random() % 5 != 0 => 0,
        SPIKE | SUPER => match random() & 3 {
            1 => 1,
            2 => 2,
            _ => 3,
        },
        EXPLODE | TAR => 4,
        WIZ if quake => 5,
        KNIGHT if quake => 6,
        _ => return ptr::null_mut(),
    };
    if i >= 5 || (quake && !bank[i].is_null()) {
        bank[i]
    } else {
        bank[i + 7]
    }
}

type Vec3 = [f32; 3];

// HW teleport puffs start ten units from their centre. Derive the tangent
// from the rounded world coordinates, not the original sine and cosine.
#[cfg(feature = "cl_hw_serverdata")]
fn launch_puff(
    ex: &mut ExplosionMotion, now: f64, draw: extern "C" fn() -> i32, unit: f64, reused: bool,
) {
    // Raven samples a half-turn and rounds only the final angle to float.
    let (sine, cosine) = effect_sincos((unit_draw(draw, unit) * 3.14159) as f32);
    lit_sprite(ex, now, 3.2, 100);
    ex.angles = ex.origin; // orbit centre before applying the launch offset
    let origin = &mut ex.origin;
    let [x, y, _] = *origin;
    origin[0] += cosine * 10.0;
    origin[1] += sine * 10.0;
    // A full pool can replace the emitter itself. Its origin then moves
    // with the puff, leaving zero displacement for the initial tangent.
    ex.velocity = if reused {
        [0.0, -0.0, 20.0]
    } else {
        [(y - origin[1]) * 20.0, -(x - origin[0]) * 20.0, 20.0]
    };
}

#[cfg(feature = "cl_hw_serverdata")]
#[export_name = "HWCL_StepPuff"]
extern "C" fn step_puff(
    ex: &mut ExplosionMotion, draw: extern "C" fn() -> i32, unit: f64,
    normalize: extern "C" fn(&mut Vec3) -> f32,
) {
    let rise = unit_draw(draw, unit);
    let delta: Vec3 = core::array::from_fn(|i| ex.angles[i] - ex.origin[i]);
    let mut direction = delta;
    normalize(&mut direction);
    let velocity = &mut ex.velocity;
    // Add inward drift to the tangent so the orbit does not spread out.
    velocity[0] = direction[1] * 320.0 + delta[0];
    velocity[1] = -(direction[0] * 320.0) + delta[1];
    velocity[2] = (velocity[2] as f64 + rise) as f32;
    if velocity[2] > 40.0 { velocity[2] = 30.0; }
    rocket_trail(&mut ex.previous, &mut ex.origin, 13); // rt_magicmissile
}

extern "C" {
    static mut vec3_origin: Vec3;
    static mut r_partscript_live: i32;
    fn R_BlobExplosion(org: *mut Vec3);
    fn R_RunParticleEffect(org: *mut Vec3, dir: *mut Vec3, color: i32, count: i32);
    fn R_RunParticleEffect2(pos: &Vec3, min: &Vec3, max: &Vec3, color: i32, kind: i32, count: i32);
    fn R_RunParticleEffect4(pos: &Vec3, radius: f32, color: i32, kind: i32, count: i32);
    #[cfg(feature = "cl_hw_serverdata")]
    fn R_ColoredParticleExplosion(pos: &Vec3, color: i32, radius: i32, count: i32);
    fn R_PartScript_Effect(name: Text, pos: *const Vec3, dir: *const Vec3, count: f32, color: i32) -> i32;
    #[cfg(not(feature = "platform_web_soft"))]
    fn R_AddDecal(origin: &Vec3, kind: i32);
}

#[cfg(not(feature = "platform_web_soft"))]
fn add_decal(pos: &Vec3, kind: i32) {
    // SAFETY: the renderer reads the position synchronously on the client thread.
    unsafe { R_AddDecal(pos, kind) }; // impact = 0, blood = 1, scorch = 2
}

// A script gets the number of impacts, not the fallback particle count.
// A zero-count HW impact still reaches the script, but leaves no decal.
/// # Safety
/// Run on the renderer thread with a writable position valid through all
/// synchronous particle calls. The script name comes from static storage.
unsafe fn emit_impact(pos: &mut Vec3, kind: i32, impacts: u8) {
    if kind == TAR {
        // SAFETY: both readers supply a complete writable local position.
        // Only HW adds a scorch, before dispatch; each host owns its sound.
        unsafe { R_BlobExplosion(pos) };
        return;
    }
    let (script, color, per_hit) = match kind {
        SPIKE => (c"te_spike", 0, 10),
        SUPER => (c"te_superspike", 0, 20),
        GUN => (c"te_gunshot", 0, 20),
        WIZ => (c"te_wizspike", 20, 30),
        KNIGHT => (c"te_knightspike", 226, 20),
        BLOOD => (c"te_blood", 73, 20),
        LIGHTNING_BLOOD => (c"te_lightningblood", 225, 50),
        _ => return,
    };
    #[cfg(not(feature = "platform_web_soft"))]
    if impacts != 0 {
        // SAFETY: both readers supply a complete local position.
        add_decal(unsafe { &*pos }, matches!(kind, BLOOD | LIGHTNING_BLOOD) as i32);
    }
    // SAFETY: the live renderer accepts a null direction. Script failure
    // leaves the position available for the legacy particle call.
    if unsafe { r_partscript_live } == 0
        || unsafe { R_PartScript_Effect(script.as_ptr(), pos, ptr::null(), impacts as f32, -1) } == 0
    {
        let particles = per_hit * i32::from(impacts);
        // SAFETY: both vectors remain valid until the particle call returns.
        unsafe { R_RunParticleEffect(pos, &raw mut vec3_origin, color, particles) };
    }
}

#[cfg(feature = "engine_storage")]
mod live {
    use super::*;
    use crate::{
        cl_storage::cl_entities,
        vm_callback::{status, VmResult},
    };
    extern "C" {
        fn CON_Printf(flags: u32, fmt: Text, ...);
        fn R_ParticleExplosion(org: *const Vec3);
        fn R_LavaSplash(org: *mut Vec3);
        fn R_TeleportSplash(org: *mut Vec3);
        fn R_GetPimpFlags(ent: *mut u8, glow: *mut *const [f32; 10]) -> i32;
        fn rand() -> i32;
    }
    crate::vm_export!(CL_ParseTEnt, CL_TryParseTEnt, parse());

    /// # Safety
    /// As for `dispatch`, with the type byte still on the message cursor.
    unsafe fn parse() -> VmResult<()> {
        // SAFETY: the checked MSG primitive reads the type from this packet.
        let wire = unsafe { byte() };
        // SAFETY: the remaining cursor and live host are inherited from parse.
        unsafe { dispatch(wire) }
    }

    /// # Safety
    /// Own the active MSG cursor and client thread. Entity models, renderer,
    /// cached sounds and checked host callbacks must be live for this packet.
    pub(super) unsafe fn dispatch(wire: i32) -> VmResult<()> {
        use Action::*;
        let mut e = Effect::default();
        // SAFETY: no callback can touch the packet until decode returns.
        match unsafe { decode(wire, &mut e) } {
            Skip => return Ok(()),
            // SAFETY: the decoded position is complete; H2 has one impact per packet.
            Impact => unsafe { emit_impact(&mut e.pos, e.kind, 1) },
            Blast => {
                #[cfg(not(feature = "platform_web_soft"))]
                add_decal(&e.pos, 2);
                // SAFETY: client particle and light pools are live; neither
                // call retains the packet or a reference to the local effect.
                unsafe {
                    R_ParticleExplosion(&e.pos);
                    crate::cl_entities::temporary_light(e.pos, 350.0, Some([0.8, 0.2, 0.2, 0.7]));
                }
            }
            Beam => {
                // SAFETY: Beam selects a static model name; precaches are live.
                unsafe { crate::cl_stream::beam(&e) };
                return Ok(());
            }
            // SAFETY: all names come from decode; the host handles load errors.
            Stream => return unsafe { crate::cl_stream::wire_stream(&e) },
            Lava => {
                // SAFETY: the renderer receives a writable local vector.
                unsafe { R_LavaSplash(&mut e.pos) };
                return Ok(());
            }
            Teleport => {
                // SAFETY: the renderer receives a writable local vector.
                unsafe { R_TeleportSplash(&mut e.pos) };
                return Ok(());
            }
            Pulse => {
                // SAFETY: the entity table is stable on the client thread;
                // the wire index is checked before passing a slot to C.
                let entities = unsafe { &mut *(&raw mut cl_entities) };
                let Some(ent) = entities.get_mut(e.entity as usize) else {
                    return Ok(());
                };
                let origin = ent.origin;
                let color = if ent.model.is_null() {
                    None
                } else {
                    let mut glow = ptr::null();
                    // SAFETY: both renderers return the model or override's
                    // ten-float settings. Copy RGBA before allocating a light.
                    unsafe { R_GetPimpFlags(ptr::from_mut(ent).cast(), &mut glow) };
                    Some(core::array::from_fn(|i| unsafe { (*glow)[i] }))
                };
                // SAFETY: light storage is live, and all inputs are owned.
                unsafe { crate::cl_entities::temporary_light(origin, 250.0, color) };
                return Ok(());
            }
            Unknown => {
                // SAFETY: the sole %d consumes a promoted integer.
                unsafe {
                    CON_Printf(
                        2,
                        c"CL_ParseTEntType: Unknown effect type %d, skipping\n".as_ptr(),
                        wire,
                    );
                }
                return Ok(());
            }
        }
        // Particles and ricochets share the random sequence, in this order.
        // SAFETY: the bank is stable during selection; libc rand cannot
        // reenter the sound table. The borrow ends before mixer playback.
        let sample = unsafe { sound(&*(&raw const SOUNDS), e.kind, e.quake != 0, || rand()) };
        if !sample.is_null() {
            // SAFETY: a nonnull cache entry and the local position remain
            // live through this checked mixer call.
            status(unsafe { play_effect(-1, 0, sample, e.pos.as_mut_ptr()) })?;
        }
        Ok(())
    }
}

#[derive(Default)]
pub struct Effect {
    pub(crate) models: [Option<&'static core::ffi::CStr>; 4],
    pub pos: [f32; 3],
    pub dest: [f32; 3],
    pub kind: i32,
    pub quake: i32,
    pub entity: i32,
    pub flags: i32,
    pub skin: i32,
    pub duration: f32,
}

#[derive(PartialEq, Debug)]
pub enum Action {
    Skip,
    Impact,
    Blast,
    Beam,
    Stream,
    Lava,
    Teleport,
    Pulse,
    Unknown,
}

/// # Safety
/// Same exclusive packet and reader contract as message_point.
#[cfg(feature = "cl_hw_serverdata")]
unsafe fn checked_point() -> Option<Vec3> {
    // SAFETY: inspect the cursor immediately after all three coordinates.
    let point = unsafe { message_point() };
    (unsafe { msg_badread } == 0).then_some(point)
}

/// # Safety
/// Own the active MSG reader and its packet until all three fields are read.
unsafe fn message_point() -> Vec3 {
    // SAFETY: each coordinate checks the selected packet before advancing.
    unsafe { [coord(), coord(), coord()] }
}

// Choose the endpoint format and its renderer together. Consume the full
// list before publishing anything, including points past the display cap.
/// # Safety
/// The client parser owns the active MSG cursor and packet until decoding ends.
#[cfg(feature = "cl_hw_serverdata")]
unsafe fn try_read_beam(
    kind: i32, has_world: i32, now: f64, #[cfg(feature = "cl_entities")] draw: extern "C" fn() -> i32,
) -> i32 {
    // SAFETY: no host callbacks run until the endpoint list is complete.
    let entity = unsafe { short() };
    // A complete -1 still has endpoints to drain; a short read does not.
    if unsafe { msg_badread != 0 } { return 0; }
    let mut points = [[0.0; 3]; 9];
    let (counted, limit, profile) = match kind {
        45 => {
            // SAFETY: same exclusive MSG cursor as the entity read.
            let reflections = unsafe { byte() };
            if reflections < 0 { return 0; }
            (Some(reflections + 2), 4, Beam::Sun)
        }
        81 => (None, points.len(), Beam::Chain),
        _ => unreachable!(),
    };
    let mut kept = 0;
    for index in 0.. {
        if counted == Some(index) { break; }
        // SAFETY: the selected message remains live throughout the loop.
        let point = unsafe { message_point() };
        if unsafe { msg_badread != 0 } { return 0; }
        if counted.is_none() && point == [0.0; 3] { break; }
        if kept < limit {
            // Raven stored sunstaff points in whole units, unlike chains.
            points[kept] = if counted.is_some() { point.map(|v| v as i16 as f32) } else { point };
            kept += 1;
        }
    }
    // Before signon the entity range is empty, even for world beams.
    if kept < 2 || has_world == 0 { return 0; }
    #[cfg(feature = "cl_entities")]
    return render_beam(kind, entity, profile, &points[..kept], draw, now);
    #[cfg(not(feature = "cl_entities"))]
    unreachable!("a renderer-free reader has no world")
}

#[cfg(all(feature = "cl_hw_serverdata", feature = "cl_entities"))]
fn render_beam(kind: i32, entity: i32, profile: Beam, points: &[Vec3], draw: extern "C" fn() -> i32, now: f64) -> i32 {
    let mut caster = [0.0; 3];
    let attachment = if matches!(profile, Beam::Sun) {
        if !effect_origin(entity, &mut caster) { return 0; }
        Some(&caster)
    } else {
        None
    };
    for (tag, pair) in points.windows(2).enumerate() {
        let tag = tag as i32;
        match try_beam(profile, entity, tag, &pair[0], &pair[1], attachment, draw) {
            Ok(true) => (),
            Ok(false) => break,
            Err(status) => return status,
        }
        if matches!(profile, Beam::Chain) {
            let status = try_spell_layers(kind, &pair[1], now, draw);
            if status != 0 { return status; }
        }
    }
    0
}

/// # Safety
/// Own the live MSG cursor and its backing packet until the bounded reads
/// return. Truncation is reported by the MSG primitives, not a precondition.
pub(crate) unsafe fn decode(wire: i32, e: &mut Effect) -> Action {
    // SAFETY: each primitive checks its field against the current packet.
    // No host callback runs while the cursor is being advanced.
    decode_fields(
        wire,
        e,
        || unsafe { byte() },
        || unsafe { short() },
        || unsafe { message_point() },
        || unsafe { msg_badread != 0 },
    )
}

// Both protocols require a complete point before any renderer or mixer
// call. Only HW gunshot and blood carry a count, and zero is valid.
#[forbid(unsafe_code)]
fn read_impact(
    kind: i32, pos: &mut Vec3, hw_byte: Option<fn() -> i32>,
    point: impl FnOnce(&mut Vec3) -> bool,
) -> Option<u8> {
    let count = match (kind, hw_byte) {
        (GUN | BLOOD, Some(byte)) => u8::try_from(byte()).ok()?,
        _ => 1,
    };
    point(pos).then_some(count)
}

/// # Safety
/// Own the MSG cursor and packet on the renderer thread with live particle
/// and decal pools. The mixer must not retain the local position.
#[cfg(feature = "cl_hw_serverdata")]
unsafe fn try_read_impact(kind: i32) -> i32 {
    let mut pos = [0.0; 3];
    // SAFETY: decode synchronously on the same cursor as the type byte.
    let count = read_impact(kind, &mut pos, Some(|| unsafe { byte() }), |out| unsafe {
        *out = message_point();
        msg_badread == 0
    });
    let Some(count) = count else {
        return 0;
    };
    #[cfg(feature = "cl_entities")]
    return render_impact(kind, pos, count);
    #[cfg(not(feature = "cl_entities"))]
    0
}

#[cfg(all(feature = "cl_hw_serverdata", feature = "cl_entities"))]
fn render_impact(kind: i32, mut pos: Vec3, count: u8) -> i32 {
    // SAFETY: the client parser runs on the renderer thread. Both calls
    // finish with the decoded local position before playback can cancel.
    unsafe {
        #[cfg(not(feature = "platform_web_soft"))]
        if kind == TAR { R_AddDecal(&pos, 2); }
        emit_impact(&mut pos, kind, count);
    }
    if kind == TAR { hw_sound(0, 3, &mut pos) } else { 0 } // HWS_R_EXP3
}

#[forbid(unsafe_code)]
fn decode_fields(
    wire: i32,
    e: &mut Effect,
    byte: impl Fn() -> i32,
    short: impl Fn() -> i32,
    point: impl Fn() -> Vec3,
    bad_read: impl Fn() -> bool,
) -> Action {
    use Action::*;
    *e = Effect::default();
    // Only Quake's sounding types have alternate ids (quake_tent.h).
    let quake = matches!(wire, 128 | 129 | 131 | 132 | 135 | 136);
    e.kind = if quake { wire - 128 } else { wire };
    e.quake = quake as i32;
    match e.kind {
        SPIKE | SUPER | GUN | WIZ | KNIGHT | EXPLODE | TAR => {
            let count = read_impact(e.kind, &mut e.pos, None, |out| {
                *out = point();
                !bad_read()
            });
            if count.is_none() { return Skip; }
            if e.kind == EXPLODE { Blast } else { Impact }
        }
        LIGHTNING1 | LIGHTNING2 | LIGHTNING3 => {
            e.entity = short();
            e.pos = point();
            e.dest = point();
            e.models[0] = Some(match e.kind {
                LIGHTNING1 => c"progs/bolt.mdl",
                LIGHTNING2 => c"progs/bolt2.mdl",
                _ => c"progs/bolt3.mdl",
            });
            Beam
        }
        LAVA_SPLASH | TELEPORT_SPLASH => {
            e.pos = point();
            if e.kind == LAVA_SPLASH {
                Lava
            } else {
                Teleport
            }
        }
        stream::SMALL..=stream::FAMINE => {
            e.entity = short();
            e.flags = byte();
            e.duration = (byte() as f64 * 0.05) as f32;
            if e.kind == stream::COLOR {
                e.skin = byte();
            }
            e.pos = point();
            e.dest = point();
            match e.kind {
                stream::SMALL => e.models[0] = Some(c"models/stltng2.mdl"),
                stream::CHAIN => e.models[0] = Some(stream::CHAIN_MODEL),
                stream::GAZE => e.models[0] = Some(c"models/stmedgaz.mdl"),
                stream::FAMINE => e.models[0] = Some(c"models/fambeam.mdl"),
                stream::SUNSTAFF2 => e.models = [
                    Some(SUNSTAFF_MODELS[4]), None, Some(SUNSTAFF_MODELS[2]), Some(SUNSTAFF_MODELS[3]),
                ],
                kind => {
                    for (model, &(_, path)) in e.models.iter_mut().zip(stream_layers(kind)) {
                        *model = Some(path);
                    }
                }
            }
            Stream
        }
        33 => {
            e.entity = short();
            Pulse
        }
        _ => Unknown,
    }
}
