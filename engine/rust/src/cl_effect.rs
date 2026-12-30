// SPDX-License-Identifier: GPL-2.0-or-later
// Copyright (C) 1996-1997  Id Software, Inc.
// Copyright (C) 1997-1998  Raven Software Corp.
// Copyright (C) 2026 Hexenwail contributors.
// Persistent renderer entities from hexen2/cl_effect.c. A single effect can
// own several slots, so this is independent of the client's active effects.
// Both clients replace a wire index by freeing its old children first.
// If the pool or visedict list is full, release any children acquired
// for the new effect and leave that index empty; never evict another
// effect. HW multi-effects try each of three indices independently.
// In contrast, HW temporary debris in cl_hw_tent_fx.inc can evict a live
// explosion per piece. Neither policy applies to keyed streams (cl_stream.rs).

// HW and H2 agree through CE_BONESHRAPNEL. The integrated client appends
// HW-only renderers after the H2 expansion effects. The two aliases reuse
// existing H2 renderers; the later expansion ranges skip H2's CE_CHUNK.
#[no_mangle]
pub extern "C" fn HWCL_TranslateEffectType(wire: i32) -> i32 {
    match wire {
        1..=41 => wire,
        42..=49 => wire + 21,
        50 => 15, // small explosion
        51 => 13, // split flash uses the small blue flash
        52..=56 => wire + 19,
        57..=66 => wire - 12,
        67..=73 => wire - 11,
        74 => 42, // flame stream
        _ => 0,
    }
}

// Preflight without advancing MSG. Zero means truncated, -1 means unknown.
// HW field widths are independent of the H2 protocol selected for playback.
/// # Safety
/// `packet` must remain readable for `packet_size` bytes during this call.
unsafe fn hw_effect_end(
    wire: i32, packet: *const u8, cursor: i32, packet_size: i32,
) -> i32 {
    if cursor < 0 || packet_size < cursor {
        return 0;
    }
    let remaining = packet_size - cursor;
    let width = match wire {
        1 => 32, // rain
        2 | 40 | 42 | 43 | 45 | 47 | 48 | 53 => 18,
        3 | 54 => 10, // quake, drill
        4 | 20..=23 | 26 | 27 | 35 | 37 | 39 | 56 | 58 | 70 | 71 | 73 | 74 => 22,
        5..=19 | 24 | 25 | 28..=34 | 36 | 38 | 50 | 51 | 55 | 57 | 59..=69 | 72 => 6,
        41 | 46 => 42, // shrapnel, bone ball
        49 => 9, // scarab chain
        44 | 52 => {
            // Eight-byte pose, optional crossbow count and seed, then
            // turned and active masks. Even a three-bolt shot can carry
            // all five optional poses; high mask bits add no poses.
            let header = if wire == 44 { 10 } else { 12 };
            if remaining < header {
                return 0;
            }
            // SAFETY: the complete header fits in the caller's packet.
            let turned = unsafe { *packet.add((cursor + header - 2) as usize) };
            header + 8 * (turned & 31).count_ones() as i32
        }
        _ => return -1,
    };
    if remaining < width {
        return 0;
    }
    cursor + width
}

#[repr(C)]
pub struct HWStartResult {
    wire: i32,
    known_layout: i32,
}

#[cfg(feature = "engine_storage")]
use crate::msg_io::{msg_badread, msg_readcount, MSG_ReadByte};
#[cfg(not(feature = "engine_storage"))]
extern "C" {
    static mut msg_badread: i32;
    static mut msg_readcount: i32;
    fn MSG_ReadByte() -> i32;
}

// The active MSG buffer must be the packet supplied here. Do not borrow
// its bytes across renderer callbacks or replace a slot on a short packet.
unsafe fn dispatch_start<E>(
    packet: *const u8,
    size: i32,
    translate: impl FnOnce(i32) -> i32,
    render: impl FnOnce(i32, i32) -> Result<(), E>,
) -> Result<HWStartResult, E> {
    let slot = MSG_ReadByte();
    let wire = MSG_ReadByte();
    let handled = HWStartResult { wire: -1, known_layout: 1 };
    if msg_badread != 0 {
        return Ok(handled);
    }
    let end = hw_effect_end(wire, packet, msg_readcount, size);
    if end < 0 {
        return Ok(HWStartResult { wire, known_layout: 0 });
    }
    if end == 0 {
        msg_badread = 1;
        return Ok(handled);
    }
    let kind = translate(wire);
    if kind != 0 {
        render(slot, kind)?;
    }
    // Unsupported renderers and partially allocated volleys still occupy
    // the complete wire record (#213).
    msg_readcount = end;
    Ok(if kind == 0 { HWStartResult { wire, known_layout: 1 } } else { handled })
}

// Standalone wire fixture: use its renderer and MSG cursor, not the live pool.
#[cfg(all(not(feature = "engine_storage"), not(test)))]
#[no_mangle]
pub unsafe extern "C" fn CL_ParseHWEffect(packet: *const u8, size: i32) -> HWStartResult {
    extern "C" {
        fn available_renderer(wire: i32) -> i32;
        fn observe_start(slot: i32, kind: i32);
    }
    let Ok(result) = dispatch_start(packet, size, |wire| available_renderer(wire), |slot, kind| {
        observe_start(slot, kind);
        Ok::<_, core::convert::Infallible>(())
    });
    result
}

type Slots = [u32; 8];

// Choose the lowest unused index, not the most recently released one. Only
// occupied bits need to travel with a rewind; the count was redundant.
fn reserve(used: &mut Slots) -> Option<usize> {
    for (i, word) in used.iter_mut().enumerate() {
        if *word != u32::MAX {
            let bit = word.trailing_ones();
            *word |= 1 << bit;
            return Some(i * 32 + bit as usize);
        }
    }
    None
}

fn release(used: &mut Slots, index: i32) {
    // Some effects have optional children or fail partway through creation.
    if let Some(word) = used.get_mut(index as usize / 32) {
        *word &= !(1 << (index & 31));
    }
}

#[cfg(all(feature = "engine_storage", feature = "cl_demo"))]
pub(crate) use live::REWIND;

#[cfg(feature = "engine_storage")]
pub(crate) use live::required_model;

#[cfg(feature = "engine_storage")]
mod live {
    use super::*;
    use crate::cl_storage::{cl, cl_numvisedicts, cl_visedicts, RenderEntity};
    use crate::msg_io::{MSG_ReadAngle as angle, MSG_ReadByte as byte, MSG_ReadCoord as coord};
    use crate::vm_callback::VmResult;
    use core::{mem::zeroed, ptr};

    static mut EFFECT_ENTITIES: [RenderEntity; 256] = unsafe { zeroed() };
    static mut USED: Slots = [0; 8];
    use crate::server_client_h2::map::effect_types::{Chunk, Effect, Xbow};
    type Vec3 = [f32; 3];

    struct Volley {
        origin: Vec3,
        right: Vec3,
        sheep: i32,
    }

    static mut HW_EFFECT_SEED: u32 = 0;
    #[cfg(feature = "cl_demo")]
    pub(crate) const REWIND: [crate::cl_demo::Region; 3] = {
        use crate::cl_demo::region;
        [
            region(&raw mut EFFECT_ENTITIES),
            region(&raw mut USED),
            region(&raw mut HW_EFFECT_SEED),
        ]
    };

    extern "C" {
        fn AngleVectors(a: *const Vec3, f: *mut Vec3, r: *mut Vec3, u: *mut Vec3);
    }

    unsafe fn bolt_pose() -> (Vec3, Vec3) {
        ([coord(), coord(), coord()], [angle(), angle(), 0.0])
    }

    unsafe fn read_volley(x: &mut Xbow, sheep: i32) -> (Volley, &'static core::ffi::CStr) {
        let (origin, angles) = bolt_pose();
        x.angle = angles;
        if sheep == 0 {
            x.bolts = byte().min(5);
            x.seed = byte();
        } else {
            x.bolts = 5;
        }
        x.turned = byte() & 31;
        x.active = byte() & 31;
        let mut right = [0.0; 3];
        AngleVectors(&x.angle, &mut x.velocity, &mut right, ptr::null_mut());
        crate::cl_stream::direction(&mut x.velocity);
        HW_EFFECT_SEED = x.seed as u32;
        x.ent = [-1; 5];
        let v = Volley {
            origin,
            right,
            sheep,
        };
        let name = match (sheep, x.bolts) {
            (0, 5) => c"models/flaming.mdl",
            (0, _) => c"models/arrow.mdl",
            _ => c"models/polymrph.spr",
        };
        (v, name)
    }

    // Read one bolt at a time. A full pool or a failed model load must
    // stop *before* consuming the next turned bolt's optional coordinates.
    unsafe fn read_bolt(x: &mut Xbow, v: &Volley, index: i32, map: *mut u8) -> *mut RenderEntity {
        let i = index as usize;
        let random = |scale| crate::effect_seed::scaled(&mut *(&raw mut HW_EFFECT_SEED), scale);
        x.gone[i] = 1.0 + random(2.0);
        let turned = x.turned & (1 << i) != 0;
        let mut aim = x.velocity;
        if turned {
            let (origin, angles) = bolt_pose();
            x.origin[i] = origin;
            AngleVectors(&angles, &mut aim, ptr::null_mut(), ptr::null_mut());
        } else {
            x.origin[i] = v.origin;
        }
        // VectorScale evaluated its multiplier once per axis. A single
        // speed draw would change both the trajectory and all later bolts.
        x.vel[i] = aim.map(|axis| {
            axis * if v.sheep != 0 {
                700.0
            } else {
                800.0 + random(500.0)
            }
        });
        if !turned {
            let spread = if v.sheep != 0 {
                index * 75 - 150
            } else {
                index * 100 - (x.bolts - 1) * 50
            };
            for axis in 0..3 {
                let mut side = v.right[axis] * spread as f32;
                if v.sheep == 0 {
                    side = (side as f64 * 0.333) as f32;
                    x.origin[i][axis] = (v.origin[axis] as f64 + 0.05 * side as f64) as f32;
                }
                x.vel[i][axis] += side;
            }
        }
        let slot = new_entity(map);
        x.ent[i] = slot;
        if slot < 0 {
            return ptr::null_mut();
        }
        let entity = &mut EFFECT_ENTITIES[slot as usize];
        entity.origin = x.origin[i];
        entity
    }

    extern "C" {
        fn CL_Muzzle_HWEffectMoved(idx: i32, ent: *mut RenderEntity);
    }

    fn orientation(v: Vec3) -> Vec3 {
        crate::orientation::angles(v, crate::cl_stream::fast_sqrt, |a| a as f32)
    }

    extern "C" {
        fn R_ParticleExplosion(origin: *const Vec3);
        fn CL_Muzzle_NewEffect(idx: i32, ent: *mut RenderEntity);
        fn CL_Muzzle_NewHWEffect(idx: i32);
    }

    crate::vm_export!(CL_MultiHWEffect, CL_TryMultiHWEffect, multi_effect() -> i32);
    unsafe fn multi_effect() -> VmResult<i32> {
        // SV_ParseMultiEffect only writes raven power. Any other type has
        // no known extent: return its ID without guessing at a payload.
        let wire = byte();
        if wire != 53 {
            return Ok(wire);
        }
        // A short volley must not replace even the first live effect.
        let origin = [coord(), coord(), coord()];
        let velocity = [coord(), coord(), coord()];
        let slots = [byte(), byte(), byte()];
        if crate::msg_io::msg_badread != 0 {
            return Ok(-1);
        }
        let map = crate::cl_parse_h2::renderer_colormap();
        for idx in slots {
            start_effect(idx, 72);
            let m = &mut cl.effects[idx as usize].data.missile;
            m.origin = origin;
            m.velocity = velocity;
            if !init_effect(idx, 1, 0.0, map)? {
                free(idx as usize);
            }
        }
        R_ParticleExplosion(&origin);
        Ok(-1)
    }

    #[no_mangle]
    pub unsafe extern "C" fn CL_TurnHWEffect() -> i32 {
        let idx = byte();
        crate::msg_io::MSG_ReadFloat(); // obsolete interpolation timestamp
        let origin = [coord(), coord(), coord()];
        let velocity = [coord(), coord(), coord()];
        // Consume every field before publishing a move, even on a short read.
        if crate::msg_io::msg_badread != 0 {
            return 0;
        }
        let e = &mut (&mut *(&raw mut cl.effects))[idx as usize];
        match e.kind {
            40 | 41 | 67 | 68 | 72 => {
                let m = &mut e.data.missile;
                let ent = &mut EFFECT_ENTITIES[m.entity as usize];
                CL_Muzzle_HWEffectMoved(idx, ent);
                // HW snaps to the raw server position, leaving launch origin intact.
                ent.origin = origin;
                m.velocity = velocity;
                m.angle = orientation(velocity);
            }
            63 | 64 => {
                let star = &mut e.data.star;
                EFFECT_ENTITIES[star.entities[0] as usize].origin = origin;
                star.velocity = velocity;
            }
            _ => (),
        }
        1
    }

    unsafe fn redirect(ent: &mut RenderEntity, angles: &Vec3, origin: Vec3, vel: &mut Vec3) {
        let speed = crate::cl_stream::fast_sqrt(crate::cl_stream::squared(*vel));
        ent.angles = *angles;
        let mut forward = [0.0; 3];
        AngleVectors(angles, &mut forward, ptr::null_mut(), ptr::null_mut());
        *vel = forward.map(|v| v * speed);
        ent.origin = origin;
    }

    #[no_mangle]
    pub unsafe extern "C" fn CL_UpdateHWEffect() -> i32 {
        let idx = byte();
        let wire = byte();
        // The wire type determines the tail even for a stale slot or an
        // unavailable renderer. Do not borrow the pool until it is complete.
        let mut command = 0;
        let mut extra = 0;
        let mut value = 0.0;
        let mut angles = [0.0; 3];
        let mut origin = [0.0; 3];
        match wire {
            49 => extra = crate::msg_io::MSG_ReadShort(), // scarab chain
            44 | 52 | 54 => {
                command = byte();
                if wire == 54 && command == 0 {
                    origin = [coord(), coord(), coord()];
                    extra = byte();
                } else if wire != 54 && command & 1 != 0 {
                    value = coord();
                } else {
                    angles = [-angle(), angle(), 0.0];
                    if wire == 54 || command & 128 != 0 {
                        origin = [coord(), coord(), coord()];
                    }
                }
            }
            // PF_updateeffect sends just the header for all other types.
            // Return the ID for the client's once-per-type diagnostic.
            _ => return wire,
        }
        if crate::msg_io::msg_badread != 0 {
            return -1;
        }
        let kind = HWCL_TranslateEffectType(wire);
        apply_update(idx, kind, command, value, &angles, &origin, extra);
        -1
    }

    unsafe fn apply_update(
        idx: i32, kind: i32, command: i32, value: f32, angles: &Vec3, origin: &Vec3, extra: i32,
    ) {
        let Some(e) = (&mut *(&raw mut cl.effects)).get_mut(idx as usize) else {
            return;
        };
        if kind != e.kind {
            return;
        }
        match kind {
            70 => {
                let chain = &mut e.data.chain;
                chain.material = extra >> 12;
                chain.owner = extra & 0xfff;
                chain.state = if chain.owner == 0 { 2 } else { 1 };
            }
            73 => {
                if command == 0 {
                    projectile_impact(kind, extra, origin);
                    return;
                }
                let m = &mut e.data.missile;
                let ent = &mut EFFECT_ENTITIES[m.entity as usize];
                CL_Muzzle_HWEffectMoved(idx, ent);
                m.origin = *origin;
                redirect(ent, angles, *origin, &mut m.velocity);
            }
            65 | 71 => {
                let x = &mut e.data.xbow;
                let bolt = (command >> 4) & 7;
                if bolt >= 5 || bolt >= x.bolts {
                    return;
                }
                let b = bolt as usize;
                // A late correction can refer to a bolt already released.
                let Some(ent) = (&mut *(&raw mut EFFECT_ENTITIES)).get_mut(x.ent[b] as usize)
                else {
                    return;
                };
                CL_Muzzle_HWEffectMoved(idx, ent);
                if command & 1 != 0 {
                    x.active &= !(1 << b);
                    if x.bolts == 5 {
                        x.gone[b] = if command & 128 != 0 {
                            cl.time as f32
                        } else {
                            (x.gone[b] as f64 + cl.time) as f32
                        };
                    }
                    let mut forward = x.vel[b];
                    crate::cl_stream::direction(&mut forward);
                    ent.origin = core::array::from_fn(|i| x.origin[b][i] + value * forward[i]);
                    projectile_impact(kind, command, &ent.origin);
                } else {
                    if command & 128 != 0 {
                        x.origin[b] = *origin;
                    }
                    redirect(ent, angles, x.origin[b], &mut x.vel[b]);
                }
            }
            _ => (),
        }
    }

    // Read the fixed payload before renderer/model work. Volley messages are
    // interleaved with allocation, so their decoder remains per bolt.
    unsafe fn read_effect(index: i32, kind: i32, hw: i32) -> f32 {
        use crate::msg_io::{MSG_ReadFloat as float, MSG_ReadShort as short};
        let (protocol, js) = crate::cl_parse_h2::effect_protocol();
        let mut skin = 0.0;
        start_effect(index, kind);
        let d = &mut cl.effects[index as usize].data;
        let point = || [coord(), coord(), coord()];
        let vector = || [float(), float(), float()];
        match kind {
            1 | 43 => {
                let rain = &mut d.rain;
                rain.min = point();
                rain.max = point();
                if kind == 1 {
                    rain.size = point();
                    rain.dir = point();
                    rain.color = short();
                    rain.count = short();
                    rain.wait = float();
                } else {
                    rain.flags = byte();
                    rain.dir = point();
                    rain.count = byte();
                }
            }
            2 => {
                let f = &mut d.fountain;
                f.pos = point();
                f.angle =
                    core::array::from_fn(|_| crate::cl_parse_h2::wire_angle(hw == 0 && js != 0));
                f.movedir = point();
                f.color = short();
                f.count = byte();
                AngleVectors(&f.angle, &mut f.forward, &mut f.right, &mut f.up);
            }
            3 => {
                d.quake.origin = point();
                d.quake.radius = float();
            }
            4 | 20..=23 | 26 | 27 | 35 | 37 | 42 | 46 | 59 | 60 | 62 | 75 => {
                let smoke = &mut d.smoke;
                smoke.origin = point();
                smoke.velocity = vector();
                smoke.framelength = float();
                // Mission pack smoke carries an extra frame; HW ripple never does.
                if kind != 75 && hw == 0 && protocol > 18 {
                    smoke.frame = float();
                }
            }
            10 | 12..=14 => d.flash.origin = point(),
            18 | 44 => {
                d.rider.origin = point();
                if kind == 44 {
                    d.rider.color = short();
                    d.rider.lifetime = float();
                }
            }
            38 | 39 => {
                let t = &mut d.teleporter;
                t.origin = point();
                if kind == 39 {
                    t.velocity[0] = vector();
                    skin = float();
                }
                t.framelength = 0.05;
            }
            40 | 41 | 67 | 68 | 72 | 73 => {
                let m = &mut d.missile;
                m.origin = point();
                if kind == 73 {
                    m.angle = [angle(), angle(), 0.0];
                    m.speed = short() as f32;
                    let mut forward = [0.0; 3];
                    AngleVectors(&m.angle, &mut forward, ptr::null_mut(), ptr::null_mut());
                    m.velocity = forward.map(|a| a * m.speed);
                } else {
                    m.velocity = vector();
                    if matches!(kind, 41 | 67) || (kind == 40 && hw == 0) {
                        m.angle = vector();
                        m.angular = vector();
                    }
                }
            }
            55 => {
                d.chunk.origin = point();
                d.chunk.material = byte() as u8;
                d.chunk.source_velocity = point();
                d.chunk.count = byte() as u8;
            }
            63 | 64 => {
                d.star.origin = point();
                d.star.velocity = vector();
            }
            66 | 69 | 70 => {
                let chain = &mut d.chain;
                chain.origin = point();
                if kind == 70 {
                    let owner = short();
                    chain.tag = byte();
                    chain.material = owner >> 12;
                    chain.owner = owner & 0xfff;
                    chain.height = 16.0;
                } else {
                    chain.velocity = vector();
                }
            }
            74 => {
                d.bubble.owner = short();
                d.bubble.offset = core::array::from_fn(|_| byte() as f32);
                d.bubble.count = byte();
            }
            // All remaining base-game sprites carry only the impact point.
            5..=9 | 11 | 15..=17 | 19 | 24 | 25 | 28..=34 | 36 | 45 | 47..=54 | 56..=58 | 61 => {
                d.smoke.origin = point()
            }
            _ => (), // Volley continuation or unknown type reported by the host.
        }
        skin
    }

    #[cfg(not(feature = "platform_web_soft"))]
    mod decals {
        use super::Vec3;
        const IMPACT: i32 = 0;
        pub(super) const BLOOD: i32 = 1;
        const SCORCH: i32 = 2;
        extern "C" {
            pub(super) fn R_AddDecal(origin: &Vec3, kind: i32);
        }

        pub(super) unsafe fn sprite(kind: i32, mut origin: Vec3) {
            let decal = match kind {
                28 | 29 | 47 => IMPACT,
                // BecomeExplosion lifts the floor sprite above the actual blast.
                17 => {
                    origin[2] -= 64.0;
                    SCORCH
                }
                7 | 8 | 15 | 16 | 19 | 31..=34 | 36 | 51 | 53 | 54 | 56 | 61 => SCORCH,
                _ => return,
            };
            R_AddDecal(&origin, decal);
        }

        pub(super) unsafe fn projectile(kind: i32, command: i32, origin: &Vec3) {
            // HW GetImpactType packs material above the crossbow hit bit.
            // The drill sends the material alone, not a THINGTYPE value.
            const RED_FLESH: i32 = 4;
            match kind {
                73 if command == RED_FLESH => R_AddDecal(origin, BLOOD),
                71 if command & 14 == RED_FLESH => R_AddDecal(origin, BLOOD),
                71 if command & 128 == 0 => R_AddDecal(origin, IMPACT),
                _ => (),
            }
        }
    }

    unsafe fn projectile_impact(kind: i32, command: i32, origin: &Vec3) {
        extern "C" {
            fn rand() -> i32;
        }
        #[cfg(not(feature = "platform_web_soft"))]
        decals::projectile(kind, command, origin);
        #[cfg(feature = "platform_web_soft")]
        let _ = command;
        let radius = if kind == 73 { 24.0 } else { 20.0 };
        let color = if kind == 65 { 144 + rand() % 16 } else { 308 };
        R_RunParticleEffect4(origin, radius, color, 2, 20);
    }

    unsafe fn clear_impact(kind: i32, origin: &mut Vec3) {
        use crate::world_trace::{
            SV_HullPointContents, SV_RecursiveHullCheck, Trace, CONTENTS_SOLID,
        };
        if !matches!(kind, 15 | 16 | 19 | 29 | 32 | 33) || cl.world.is_null() {
            return;
        }
        let hull = crate::sv_model_h2::first_hull(cl.world);
        // The wire carries a point, not a plane. Probe both sides of the
        // rounded contact to find the wall normal, independent of the camera.
        for axis in 0..3 {
            let (mut a, mut b) = (*origin, *origin);
            a[axis] -= 0.5;
            b[axis] += 0.5;
            if SV_HullPointContents(hull, 0, a.as_mut_ptr()) == CONTENTS_SOLID {
                core::mem::swap(&mut a, &mut b);
            } else if SV_HullPointContents(hull, 0, b.as_mut_ptr()) != CONTENTS_SOLID {
                continue;
            }
            let mut hit = Trace::sweep(b, ptr::null_mut());
            SV_RecursiveHullCheck(hull, 0, 0.0, 1.0, a.as_mut_ptr(), b.as_mut_ptr(), &mut hit);
            if hit.startsolid != 0 || hit.fraction == 1.0 {
                continue;
            }
            // Push half a blast radius out, stopping before any second wall.
            let mut end = hit.endpos;
            advance(&mut end, 12.0, hit.plane.normal);
            let mut moved = Trace::sweep(end, ptr::null_mut());
            SV_RecursiveHullCheck(
                hull,
                0,
                0.0,
                1.0,
                hit.endpos.as_mut_ptr(),
                end.as_mut_ptr(),
                &mut moved,
            );
            if moved.startsolid == 0 && moved.allsolid == 0 {
                *origin = moved.endpos;
            }
            break;
        }
    }

    // Model loading can abort the host. Keep the recovery point in C and
    // stop packet or frame work before issuing another draw or wire read.
    pub(crate) unsafe fn required_model(name: *const core::ffi::c_char) -> VmResult<*mut u8> {
        extern "C" {
            fn Host_TryRequiredModel(name: *const core::ffi::c_char, out: *mut *mut u8) -> i32;
        }
        let mut model = ptr::null_mut();
        crate::vm_callback::status(Host_TryRequiredModel(name, &mut model))?;
        Ok(model)
    }

    crate::vm_export!(CL_ParseEffect, CL_TryParseEffect, parse_effect());
    crate::vm_export!(
        CL_ParseHWEffect,
        CL_TryParseHWEffect,
        parse_hw_effect(packet: *const u8, size: i32) -> HWStartResult
    );

    unsafe fn parse_effect() -> VmResult<()> {
        let idx = byte();
        let kind = byte();
        if idx < 0 {
            return Ok(());
        }
        begin_effect(idx, kind, 0)
    }

    unsafe fn parse_hw_effect(packet: *const u8, size: i32) -> VmResult<HWStartResult> {
        dispatch_start(packet, size, |wire| HWCL_TranslateEffectType(wire), |slot, kind| {
            begin_effect(slot, kind, 1)
        })
    }

    unsafe fn begin_effect(idx: i32, kind: i32, hw: i32) -> VmResult<()> {
        let map = crate::cl_parse_h2::renderer_colormap();
        let skin = read_effect(idx, kind, hw);
        if !(1..=75).contains(&kind) {
            return crate::vm_callback::host_error(c"CL_ParseEffectInternal: bad type".as_ptr());
        }
        match init_effect(idx, hw, skin, map)? {
            false => free(idx as usize),
            _ if hw != 0 => CL_Muzzle_NewHWEffect(idx),
            _ if cl.effects[idx as usize].kind == 40 => {
                // Only a local bone shard starts at the hand; shrapnel starts at impact.
                let slot = cl.effects[idx as usize].data.missile.entity;
                CL_Muzzle_NewEffect(idx, &raw mut EFFECT_ENTITIES[slot as usize]);
            }
            _ => (),
        }
        Ok(())
    }

    unsafe fn init_effect(index: i32, hw: i32, skin: f32, map: *mut u8) -> VmResult<bool> {
        extern "C" {
            fn rand() -> i32;
        }
        let e = &mut cl.effects[index as usize];
        let kind = e.kind;
        let valid = crate::msg_io::msg_badread == 0;
        match kind {
            1..=3 | 18 | 43 | 44 | 74 => (),
            4..=17 | 19..=37 | 42 | 45..=54 | 56..=62 | 75 => {
                let (slot, origin) = if matches!(kind, 10 | 12..=14) {
                    (&mut e.data.flash.entity, e.data.flash.origin)
                } else {
                    (&mut e.data.smoke.entity, e.data.smoke.origin)
                };
                #[cfg(not(feature = "platform_web_soft"))]
                if valid {
                    decals::sprite(kind, origin);
                }
                *slot = new_entity(map);
                if *slot < 0 {
                    return Ok(false);
                }
                let ent = &mut EFFECT_ENTITIES[*slot as usize];
                ent.origin = origin;
                if valid {
                    clear_impact(kind, &mut ent.origin);
                }
                ent.model = required_model(sprite_model(e, ent))?;
            }
            38 | 39 => {
                let t = &mut e.data.teleporter;
                let count = if kind == 38 { 8 } else { 1 };
                t.entities[..count].fill(-1);
                for i in 0..count {
                    let slot = new_entity(map);
                    if slot < 0 {
                        return Ok(false);
                    }
                    t.entities[i] = slot;
                    let ent = &mut EFFECT_ENTITIES[slot as usize];
                    ent.origin = t.origin;
                    if kind == 38 {
                        let (sin, cos) = sin_cos(i as f32 * 0.125, true);
                        t.velocity[i] = [10.0 * cos, 10.0 * sin, 0.0];
                        ent.model = required_model(c"models/telesmk2.spr".as_ptr())?;
                        ent.drawflags = 128;
                    } else {
                        ent.model = required_model(c"models/teleport.mdl".as_ptr())?;
                        ent.drawflags = 8 | 128;
                        ent.scale = 100;
                        ent.skin = crate::c_cast::cvt_c(skin);
                    }
                }
            }
            40 | 41 | 67 | 68 | 72 | 73 => {
                let m = &mut e.data.missile;
                if kind == 40 && hw != 0 {
                    m.angle = orientation(m.velocity);
                    m.angular[0] = (rand() % 1554 - 777) as f32;
                } else if matches!(kind, 68 | 72) {
                    m.angle = orientation(m.velocity);
                }
                m.entity = new_entity(map);
                if m.entity < 0 {
                    return Ok(false);
                }
                let ent = &mut EFFECT_ENTITIES[m.entity as usize];
                ent.origin = m.origin;
                if kind != 40 && kind != 41 {
                    ent.angles = m.angle;
                }
                let name = match kind {
                    40 => c"models/boneshot.mdl",
                    41 => c"models/boneshrd.mdl",
                    67 => c"models/bonelump.mdl",
                    68 => {
                        m.angular[2] = 1000.0;
                        c"models/vindsht1.mdl"
                    }
                    72 => c"models/ravproj.mdl",
                    _ => c"models/scrbstp1.mdl",
                };
                ent.model = required_model(name.as_ptr())?;
            }
            55 => {
                let c = &mut e.data.chunk;
                #[cfg(not(feature = "platform_web_soft"))]
                if valid && c.material == 4 && c.count != 0 {
                    decals::R_AddDecal(&c.origin, decals::BLOOD);
                }
                return start_chunks(c, map);
            }
            63 | 64 => {
                let s = &mut e.data.star;
                s.angle = orientation(s.velocity);
                s.angular[2] = (300 + rand() % 300) as f32;
                s.entities = [-1; 3];
                let n = if kind == 63 { 3 } else { 2 };
                for slot in &mut s.entities[..n] {
                    *slot = new_entity(map);
                    if *slot < 0 {
                        return Ok(false);
                    }
                }
                for (i, &slot) in s.entities[..n].iter().enumerate() {
                    let ent = &mut EFFECT_ENTITIES[slot as usize];
                    ent.origin = s.origin;
                    if i == 0 {
                        ent.angles = s.angle;
                        ent.model = required_model(c"models/ball.mdl".as_ptr())?;
                    } else {
                        let name = if kind == 63 {
                            c"models/star.mdl"
                        } else {
                            c"models/glowball.mdl"
                        };
                        ent.model = required_model(name.as_ptr())?;
                        ent.drawflags = 7;
                        ent.absolute_light = 127;
                    }
                }
                s.scale = 0.3;
                s.scale_dir = 1;
            }
            65 | 71 => {
                let x = &mut e.data.xbow;
                let (v, name) = read_volley(x, (kind == 65) as i32);
                for i in 0..x.bolts {
                    let Some(ent) = read_bolt(x, &v, i, map).as_mut() else {
                        return Ok(false);
                    };
                    ent.angles = orientation(x.vel[i as usize]);
                    ent.model = required_model(name.as_ptr())?;
                }
            }
            66 | 69 | 70 => {
                let c = &mut e.data.chain;
                c.entity = new_entity(map);
                if c.entity < 0 {
                    return Ok(false);
                }
                let ent = &mut EFFECT_ENTITIES[c.entity as usize];
                // The stationary tripmine sends its endpoint as velocity.
                ent.origin = if kind == 69 { c.velocity } else { c.origin };
                let name = if kind == 70 {
                    c"models/scrbpbdy.mdl"
                } else {
                    c"models/twspike.mdl"
                };
                ent.model = required_model(name.as_ptr())?;
            }
            _ => unreachable!(),
        }
        Ok(true)
    }

    // Selection happens after successful allocation: an exhausted pool must
    // not consume the random draw for an on-fire sprite.
    unsafe fn sprite_model(
        effect: &mut Effect,
        ent: &mut RenderEntity,
    ) -> *const core::ffi::c_char {
        const TRANSLUCENT: i32 = 128;
        const ABS_LIGHT: i32 = 7;
        const TORCH: i32 = 3;
        let kind = effect.kind;
        match kind {
            4 | 10..=14 | 20..=23 | 26 | 27 | 60 => ent.drawflags = TRANSLUCENT,
            35 | 46 => {
                ent.drawflags = TRANSLUCENT | ABS_LIGHT;
                ent.absolute_light = if kind == 35 { 127 } else { 51 };
            }
            42 | 62 => {
                ent.drawflags = TRANSLUCENT | if kind == 42 { ABS_LIGHT } else { 0 };
                ent.absolute_light = 255;
                ent.frame = crate::c_cast::cvt_c(effect.data.smoke.frame);
            }
            53 => {
                ent.drawflags = ABS_LIGHT;
                ent.absolute_light = 255;
            }
            58 => {
                ent.drawflags = TORCH;
                ent.angles[2] = 90.0;
                ent.scale = 255;
            }
            75 => {
                ent.drawflags = TRANSLUCENT;
                ent.angles[0] = 90.0;
                effect.data.smoke.framelength = 0.05;
            }
            _ => (),
        }
        let model = match kind {
            4 | 23 => c"models/whtsmk1.spr",
            5 => c"models/bspark.spr",
            6 | 57 => c"models/spark.spr",
            7 => c"models/fcircle.spr",
            8 => c"models/xplod29.spr",
            9 => c"models/sm_white.spr",
            10 => c"models/gryspt.spr",
            11 => c"models/yr_flsh.spr",
            12 => c"models/bluflash.spr",
            13 => c"models/sm_blue.spr",
            14 => c"models/redspt.spr",
            15 => c"models/sm_expld.spr",
            16 => c"models/bg_expld.spr",
            17 => c"models/fl_expld.spr",
            19 => c"models/xpspblue.spr",
            20 => c"models/grnsmk1.spr",
            21 => c"models/grysmk1.spr",
            22 => c"models/redsmk1.spr",
            24 => c"models/rspark.spr",
            25 => c"models/gspark.spr",
            26 => c"models/telesmk1.spr",
            27 => c"models/telesmk2.spr",
            28 => c"models/icehit.spr",
            29 => c"models/medhit.spr",
            30 => c"models/mezzoref.spr",
            31 => c"models/flrexpl2.spr",
            32 => c"models/xbowexpl.spr",
            33 => c"models/gen_expl.spr",
            34 => c"models/mm_expld.spr",
            35 => c"models/ghost.spr",
            36 => c"models/bonexpld.spr",
            37 => c"models/rcloud.spr",
            42 => c"models/flamestr.spr",
            45 => c"models/xplsn_1.spr",
            46 => c"models/muzzle1.spr",
            47 => c"models/axplsn_2.spr",
            48 | 59 => c"models/firewal1.spr",
            49 => c"models/firewal5.spr",
            50 => c"models/firewal4.spr",
            51 => c"models/Bluexp3.spr",
            52 => c"models/axplsn_1.spr",
            53 => c"models/axplsn_5.spr",
            54 => c"models/fboom.spr",
            56 => c"models/pow.spr",
            58 => c"models/vorpshok.mdl",
            60 => c"models/firewal2.spr",
            61 => c"models/biggy.spr",
            75 => c"models/ripple.spr",
            62 => {
                extern "C" {
                    fn rand() -> i32;
                }
                match rand() & 3 {
                    0 => c"models/firewal1.spr",
                    1 => c"models/firewal2.spr",
                    _ => c"models/firewal3.spr",
                }
            }
            _ => unreachable!(),
        };
        model.as_ptr()
    }

    // HX_FRAME_TIME is a C double literal, unlike the per-message smoke
    // interval. Round back to float on each subtraction, not once per tick.
    const FRAME: f64 = 0.05;

    unsafe fn advance_sprite(e: &mut Effect, dt: f32, glows: bool) -> bool {
        use crate::sv_model_h2::numframes;
        let kind = e.kind;
        if matches!(kind, 10 | 12..=14) {
            let f = &mut e.data.flash;
            let ent = &mut EFFECT_ENTITIES[f.entity as usize];
            f.time += dt;
            if !ent.model.is_null() {
                let last = numframes(ent.model) - 1;
                while f.time as f64 >= FRAME {
                    if ent.frame >= last {
                        f.reverse = 1;
                    }
                    ent.frame += if f.reverse == 0 { 1 } else { -1 };
                    f.time = (f.time as f64 - FRAME) as f32;
                }
            }
            if f.reverse != 0 && ent.frame <= 0 {
                return false;
            }
            link_entity(ent);
            return true;
        }
        let s = &mut e.data.smoke;
        let ent = &mut EFFECT_ENTITIES[s.entity as usize];
        if kind == 58 {
            // Lightning shock shrinks per update, not per animation tick.
            if matches!(ent.skin, 0 | 1) {
                ent.skin ^= 1;
            }
            ent.scale -= 10;
            if ent.scale <= 10 {
                return false;
            }
        } else {
            s.time += dt;
            let ripple = kind == 75;
            let limit = if ripple {
                10
            } else if ent.model.is_null() {
                0
            } else {
                numframes(ent.model)
            };
            if matches!(
                kind,
                4 | 20..=23 | 26 | 27 | 35 | 37 | 42 | 46 | 59 | 60 | 62 | 75
            ) {
                let step = if s.framelength == 0.0 {
                    FRAME as f32
                } else {
                    s.framelength
                };
                if step < 0.0 || (s.time >= step && s.time - step == s.time) {
                    return false;
                }
                if !ripple {
                    let scale = dt / step;
                    for (x, v) in ent.origin.iter_mut().zip(s.velocity) {
                        *x += scale * v;
                    }
                }
                while s.time >= step {
                    ent.frame = ent.frame.wrapping_add(1);
                    if ripple {
                        ent.angles[1] += 1.0;
                    }
                    s.time -= step;
                }
            } else {
                let step = if kind == 8 { FRAME * 2.0 } else { FRAME };
                while s.time as f64 >= step {
                    ent.frame += 1;
                    s.time = (s.time as f64 - step) as f32;
                }
            }
            if ent.model.is_null() && !ripple || ent.frame >= limit {
                return false;
            }
            if kind == 46 && !glows {
                return true;
            }
        }
        link_entity(ent);
        true
    }

    extern "C" {
        static r_origin: Vec3;
        fn R_RainEffect(top: &Vec3, size: &Vec3, x: i32, y: i32, z: i32, color: i32, count: i32);
        fn R_SnowEffect(min: &Vec3, max: &Vec3, flags: i32, dir: &Vec3, count: i32);
        fn R_RunParticleEffect2(
            pos: &Vec3,
            min: &Vec3,
            max: &Vec3,
            color: i32,
            kind: i32,
            count: i32,
        );
        fn R_RunQuakeEffect(pos: &Vec3, radius: f32);
        fn RiderParticle(count: i32, pos: &Vec3);
        fn GravityWellParticle(count: i32, pos: &Vec3, color: i32);
    }

    unsafe fn weather(e: &mut Effect, dt: f32) {
        let r = &mut e.data.rain;
        r.next += dt;
        if e.kind == 1 {
            if r.next >= r.wait {
                let top = [r.min[0], r.min[1], r.max[2]];
                let [x, y, z] = r.dir.map(crate::c_cast::cvt_c);
                R_RainEffect(&top, &r.size, x, y, z, r.color, r.count);
                r.next = 0.0;
            }
        } else if r.next as f64 >= 0.10 {
            // Distance to the footprint, not the centre: large brushes must
            // snow everywhere inside, even when the volume is far overhead.
            let gap = |i: usize| {
                let eye = r_origin[i];
                if eye < r.min[i] {
                    r.min[i] - eye
                } else if eye > r.max[i] {
                    eye - r.max[i]
                } else {
                    0.0
                }
            };
            let (x, y) = (gap(0), gap(1));
            if x * x + y * y < 1024.0 * 1024.0 {
                R_SnowEffect(&r.min, &r.max, r.flags, &r.dir, r.count);
                r.next = 0.0;
            }
        }
    }

    unsafe fn fountain(e: &Effect) {
        const FAST_GRAVITY: i32 = 2;
        let f = &e.data.fountain;
        let spread = |side: f32, up: f32| -> Vec3 {
            core::array::from_fn(|i| {
                (side * f.right[i] * f.movedir[0]
                    + side * f.forward[i] * f.movedir[1]
                    + up * f.up[i] * f.movedir[2])
                    * 15.0
            })
        };
        R_RunParticleEffect2(
            &f.pos,
            &spread(-3.0, 2.0),
            &spread(3.0, 10.0),
            f.color,
            FAST_GRAVITY,
            f.count,
        );
    }

    // The software renderer samples its 2048-entry table, while GL
    // evaluates the rounded single-precision angle directly.
    unsafe fn sin_cos(turns: f32, puff: bool) -> (f32, f32) {
        let rad = (turns as f64 * core::f64::consts::TAU) as f32;
        #[cfg(feature = "platform_web_soft")]
        {
            extern "C" {
                static sincos_tab: [f32; 4096];
            }
            let phase = if puff {
                turns as f64
            } else {
                rad as f64 / core::f64::consts::TAU
            };
            let i = ((phase * 2048.0) as usize & 2047) * 2;
            (sincos_tab[i], sincos_tab[i + 1])
        }
        #[cfg(not(feature = "platform_web_soft"))]
        {
            extern "C" {
                fn sinf(x: f32) -> f32;
                fn cosf(x: f32) -> f32;
            }
            let _ = puff;
            (sinf(rad), cosf(rad))
        }
    }

    unsafe fn orbit(e: &mut Effect, dt: f32) -> bool {
        let rider = e.kind == 18;
        let r = &mut e.data.rider;
        r.time += if rider { dt } else { dt * 2.0 };
        // Advance at most one stage per frame, including after a long pause.
        if r.time >= 1.0 {
            r.time -= 1.0;
            if rider {
                r.stage += 1;
            }
        }
        if !rider && (r.lifetime as f64) < cl.time {
            return false;
        }
        let (sin, cos) = sin_cos(r.time, false);
        let mut pos = r.origin;
        pos[0] += sin * 30.0;
        pos[1] += cos * 30.0;
        if rider {
            RiderParticle(if r.stage <= 6 { r.stage + 1 } else { 0 }, &pos);
            if r.stage == 7 {
                cl.shifts[2] = [255, 255, 255, 256];
            }
            r.stage <= 13
        } else {
            extern "C" {
                fn rand() -> i32;
            }
            GravityWellParticle(rand() % 8, &pos, r.color);
            true
        }
    }

    unsafe fn teleporter(e: &mut Effect, dt: f32) -> bool {
        let t = &mut e.data.teleporter;
        t.time += dt;
        let first = &mut EFFECT_ENTITIES[t.entities[0] as usize];
        let body = e.kind == 39;
        while t.time as f64 >= FRAME {
            if body {
                first.scale -= 15;
            } else {
                first.frame += 1;
            }
            t.time = (t.time as f64 - FRAME) as f32;
        }
        if body {
            first.angles[1] += 45.0;
            if first.scale <= 10 {
                return false;
            }
            link_entity(first);
        } else {
            let frame = first.frame;
            if first.model.is_null() || frame >= crate::sv_model_h2::numframes(first.model) {
                return false;
            }
            let scale = dt / t.framelength;
            for i in 0..8 {
                let ent = &mut EFFECT_ENTITIES[t.entities[i] as usize];
                for axis in 0..3 {
                    ent.origin[axis] += scale * t.velocity[i][axis];
                }
                ent.frame = frame;
                link_entity(ent);
            }
        }
        true
    }

    extern "C" {
        fn CL_Muzzle_EffectTrail(ent: *const RenderEntity, start: *mut Vec3, end: *mut Vec3)
            -> i32;
        fn Mod_PointInLeaf(point: *const Vec3, world: *mut u8) -> *const crate::brush_types::Leaf;
        fn R_RocketTrail(start: *mut Vec3, end: *mut Vec3, kind: i32);
        fn R_RunParticleEffect4(pos: *const Vec3, radius: f32, color: i32, kind: i32, count: i32);
    }

    fn advance(pos: &mut Vec3, dt: f32, velocity: Vec3) {
        for i in 0..3 {
            pos[i] += dt * velocity[i];
        }
    }

    unsafe fn missile(e: &mut Effect, dt: f32) {
        let m = &mut e.data.missile;
        let ent = &mut EFFECT_ENTITIES[m.entity as usize];
        let mut old = ent.origin;
        advance(&mut ent.origin, dt, m.velocity);
        advance(&mut ent.angles, dt, m.angular);
        match e.kind {
            40 | 41 => m.time += dt,
            67 | 73 => {
                extern "C" {
                    fn rand() -> i32;
                }
                // The trail follows the muzzle slide, not the raw server path.
                let mut end = ent.origin;
                if CL_Muzzle_EffectTrail(ent, &mut old, &mut end) >= 0 {
                    if e.kind == 73 {
                        R_RocketTrail(&mut old, &mut end, 12);
                    } else {
                        R_RunParticleEffect4(&end, 10.0, 368 + rand() % 16, 3, 3);
                    }
                }
            }
            72 => {
                m.time += dt;
                while m.time as f64 >= FRAME {
                    ent.frame = (ent.frame + 1) & 7;
                    m.time = (m.time as f64 - FRAME) as f32;
                }
            }
            _ => (),
        }
        link_entity(ent);
    }

    unsafe fn star(e: &mut Effect, dt: f32) {
        let s = &mut e.data.star;
        let growing = s.scale_dir != 0;
        s.scale = (s.scale as f64 + if growing { 0.05 } else { -0.05 }) as f32;
        if growing && s.scale >= 1.0 {
            s.scale_dir = 0;
        }
        if !growing && s.scale as f64 <= 0.01 {
            s.scale_dir = 1;
        }
        let base = &mut EFFECT_ENTITIES[s.entities[0] as usize];
        advance(&mut base.origin, dt, s.velocity);
        advance(&mut base.angles, dt, s.angular);
        let pos = base.origin;
        link_entity(base);
        for &slot in &s.entities[1..] {
            if slot < 0 {
                continue;
            }
            let ent = &mut EFFECT_ENTITIES[slot as usize];
            ent.origin = pos;
            ent.scale = (s.scale * 100.0) as i32;
            link_entity(ent);
        }
    }

    unsafe fn bolts(e: &mut Effect, dt: f32) -> VmResult<()> {
        let x = &mut e.data.xbow;
        for i in 0..x.bolts.max(0) as usize {
            if x.ent[i] < 0 {
                continue;
            }
            let ent = &mut EFFECT_ENTITIES[x.ent[i] as usize];
            if x.active & (1 << i) != 0 {
                advance(&mut ent.origin, dt, x.vel[i]);
                if e.kind == 65 {
                    extern "C" {
                        fn rand() -> i32;
                    }
                    // The original used two rand() arguments. Shipped Clang
                    // targets evaluated color first and GCC evaluated count first.
                    let (first, second) = (rand(), rand());
                    let (color, count) =
                        if cfg!(any(target_arch = "wasm32", target_vendor = "apple")) {
                            (first, second)
                        } else {
                            (second, first)
                        };
                    R_RunParticleEffect4(&ent.origin, 7.0, 144 + color % 15, 6, 1 + count % 5);
                }
            } else {
                // Only five-bolt crossbows keep a stuck bolt and then explode it.
                if e.kind != 71 || x.bolts != 5 || x.state[i] >= 2 {
                    continue;
                }
                if x.state[i] == 0 && x.gone[i] as f64 <= cl.time {
                    x.state[i] = 1;
                    ent.model = required_model(c"models/xbowexpl.spr".as_ptr())?;
                    ent.frame = 0;
                    x.gone[i] = (cl.time + FRAME * 2.0) as f32;
                }
                if x.state[i] == 1 {
                    while x.gone[i] as f64 <= cl.time {
                        ent.frame += 1;
                        x.gone[i] = (x.gone[i] as f64 + FRAME * 0.75) as f32;
                    }
                    if ent.model.is_null() || ent.frame >= crate::sv_model_h2::numframes(ent.model)
                    {
                        x.state[i] = 2;
                        continue;
                    }
                }
            }
            link_entity(ent);
        }
        Ok(())
    }

    unsafe fn owner_origin(owner: i32) -> Option<Vec3> {
        if owner <= 0 || owner >= cl.num_entities {
            return None;
        }
        let ent = &crate::cl_storage::cl_entities[owner as usize];
        (ent.baseline.flags & 1 != 0).then_some(ent.origin)
    }

    unsafe fn bubbles(e: &mut Effect, dt: f32) -> bool {
        extern "C" {
            fn rand() -> i32;
        }
        let b = &mut e.data.bubble;
        b.time += dt;
        if b.time as f64 > 0.1 {
            b.time = 0.0;
            b.count -= 1;
            if let Some(mut pos) = owner_origin(b.owner) {
                advance(&mut pos, 1.0, b.offset);
                if (*Mod_PointInLeaf(&pos, cl.world)).contents != -3 {
                    return false;
                }
                R_RunParticleEffect4(&pos, 2.0, 406 + rand() % 8, 3, 1);
            }
        }
        b.count > 0
    }

    unsafe fn chain(index: usize, e: &mut Effect, dt: f32) -> VmResult<()> {
        let c = &mut e.data.chain;
        let ent = &mut EFFECT_ENTITIES[c.entity as usize];
        let mut tag = 1;
        if e.kind == 66 {
            advance(&mut ent.origin, dt, c.velocity);
        }
        if e.kind == 70 {
            tag = c.tag;
            let returning = c.state == 2;
            let target = if returning {
                Some(c.origin)
            } else {
                owner_origin(c.owner).map(|mut p| {
                    p[2] += c.height;
                    p
                })
            };
            if let Some(pos) = target {
                let step = if returning { 350.0 } else { 500.0 } * dt;
                let mut dir = core::array::from_fn(|i| pos[i] - ent.origin[i]);
                if c.state == 1 || crate::cl_stream::direction(&mut dir) <= step {
                    if returning {
                        // Reuse the chain's slot. Save its index before switching union arms.
                        let slot = c.entity;
                        e.kind = 14;
                        e.data.flash.entity = slot;
                        e.data.flash.origin = ent.origin;
                        e.data.flash.reverse = 0;
                        e.data.flash.time = 0.0;
                        ent.model = required_model(c"models/redspt.spr".as_ptr())?;
                        ent.frame = 0;
                        ent.drawflags = 128;
                        return Ok(());
                    }
                    c.state = 1;
                    ent.origin = pos;
                } else {
                    advance(&mut ent.origin, step, dir);
                }
            }
        }
        link_entity(ent);
        crate::cl_stream::effect_stream(index as i32, tag, cl.time, c.origin, ent.origin)
    }

    unsafe fn start_chunks(c: &mut Chunk, map: *mut u8) -> VmResult<bool> {
        extern "C" {
            fn rand() -> i32;
        }
        // H2 keeps the group through exactly 12 seconds of simulation;
        // HWTE_CHUNK pieces expire individually at their absolute deadline.
        c.time = 12.0;
        c.scale = 30.0 + 2.5 * c.count as f32;
        let requested = c.count.min(16);
        // Count only acquired slots. A partial allocation must not release
        // entity zero through the untouched tail of the array.
        c.count = 0;
        for i in 0..requested as usize {
            let slot = new_entity(map);
            if slot < 0 {
                return Ok(false);
            }
            c.entities[i] = slot;
            c.count += 1;
            let ent = &mut EFFECT_ENTITIES[slot as usize];
            ent.origin = c.origin;
            // VectorScale drew three multipliers before the three jitters.
            c.velocity[i] = c
                .source_velocity
                .map(|v| (v as f64 * (0.8 + (rand() % 4) as f64 / 10.0)) as f32);
            for v in &mut c.velocity[i] {
                *v += ((rand() % 140) - 70) as f32;
            }
            ent.angles = core::array::from_fn(|_| (rand() % 360) as f32);
            ent.scale = (c.scale + (rand() % 40) as f32) as i32;
            let debris = crate::cl_debris::select(c.material as i32, rand() % 100);
            ent.model = required_model(debris.name().as_ptr())?;
            ent.skin = debris.skin;
            ent.drawflags = debris.flags;
            if c.material == 18 {
                ent.frame = rand() % 2;
                ent.absolute_light = 127;
            }
        }
        for spin in &mut c.angular {
            *spin = core::array::from_fn(|_| (rand() % 850 - 425) as f32);
        }
        Ok(true)
    }

    unsafe fn chunks(e: &mut Effect, dt: f32) -> bool {
        let c = &mut e.data.chunk;
        c.time -= dt;
        if c.time < 0.0 {
            return false;
        }
        for i in 0..c.count as usize {
            let ent = &mut EFFECT_ENTITIES[c.entities[i] as usize];
            let mut old = ent.origin;
            advance(&mut ent.origin, dt, c.velocity[i]);
            let moving = (*Mod_PointInLeaf(&ent.origin, cl.world)).contents == -1;
            if moving {
                advance(&mut ent.angles, dt, c.angular[i % 3]);
            } else {
                ent.origin = old;
                c.velocity[i] = [0.0; 3];
            }
            if c.time < dt * 3.0 {
                ent.scale = (ent.scale as f64 * 0.7) as i32;
            }
            link_entity(ent);
            c.velocity[i][2] -= dt * 500.0;
            let trail = match c.material {
                4 if moving => 17,       // flesh: bloodshot
                18 if moving => 8,       // ice
                21 | 23 if moving => 16, // acid or green flesh
                22 => 1,                 // meteors smoke even on contact
                _ => continue,
            };
            R_RocketTrail(&mut old, &mut ent.origin, trail);
        }
        true
    }

    crate::vm_export!(CL_UpdateEffects, CL_TryUpdateEffects, update_effects());
    unsafe fn update_effects() -> VmResult<()> {
        extern "C" {
            static mut gl_missile_glows: crate::cvar::CvarC;
            static host_frametime: f64;
        }
        let dt = host_frametime as f32;
        if crate::client_static::cls.state == 1 || dt <= 0.0 {
            return Ok(());
        }
        let glows = gl_missile_glows.integer;
        // Snapshot one word at a time. Updates can release slots, and both
        // RNG consumption and visible-list insertion follow ascending slots.
        for word in 0..8 {
            let mut pending = cl.active_effects[word];
            while pending != 0 {
                let index = word * 32 + pending.trailing_zeros() as usize;
                pending &= pending - 1;
                let effect = &mut cl.effects[index];
                match effect.kind {
                    1 | 43 => weather(effect, dt),
                    2 => fountain(effect),
                    3 => R_RunQuakeEffect(&effect.data.quake.origin, effect.data.quake.radius),
                    18 | 44 => {
                        if !orbit(effect, dt) {
                            free(index);
                        }
                    }
                    38 | 39 => {
                        if !teleporter(effect, dt) {
                            free(index);
                        }
                    }
                    40 | 41 | 67 | 68 | 72 | 73 => missile(effect, dt),
                    55 => {
                        if !chunks(effect, dt) {
                            free(index);
                        }
                    }
                    63 | 64 => star(effect, dt),
                    65 | 71 => bolts(effect, dt)?,
                    66 | 69 | 70 => chain(index, effect, dt)?,
                    74 => {
                        if !bubbles(effect, dt) {
                            free(index);
                        }
                    }
                    4..=17 | 19..=37 | 42 | 45..=54 | 56..=62 | 75 => {
                        if !advance_sprite(effect, dt, glows != 0) {
                            free(index);
                        }
                    }
                    _ => (),
                }
            }
        }
        Ok(())
    }

    unsafe fn missiles(effect: &Effect) -> &[i32] {
        match effect.kind {
            40 | 41 | 67 | 68 | 72 | 73 => core::slice::from_ref(&effect.data.missile.entity),
            65 | 71 => {
                // MSG_ReadByte returns -1 for a truncated bolt count.
                let x = &effect.data.xbow;
                &x.ent[..x.bolts.max(0) as usize]
            }
            _ => &[],
        }
    }

    #[no_mangle]
    pub unsafe extern "C" fn CL_EffectMissileEntity(index: i32, part: i32) -> *mut RenderEntity {
        let Some(effect) = (&*(&raw const cl.effects)).get(index as usize) else {
            return ptr::null_mut();
        };
        let Some(&i) = missiles(effect).get(part as usize) else {
            return ptr::null_mut();
        };
        (&mut *(&raw mut EFFECT_ENTITIES))
            .get_mut(i as usize)
            .map_or(ptr::null_mut(), ptr::from_mut)
    }

    unsafe fn free(index: usize) {
        let e = &mut cl.effects[index];
        let used = &mut *(&raw mut USED);
        // Ownership differs from rendering: a teleporter body has only
        // one entity, for example, while a puff effect has eight.
        match e.kind {
            4..=9 | 11 | 15..=17 | 19..=37 | 42 | 45..=54 | 56..=62 | 75 => {
                release(used, e.data.smoke.entity)
            }
            10 | 12..=14 => release(used, e.data.flash.entity),
            38 | 39 => {
                let count = if e.kind == 38 { 8 } else { 1 };
                for &i in &e.data.teleporter.entities[..count] {
                    release(used, i);
                }
            }
            55 => {
                let count = e.data.chunk.count as usize;
                for &i in &e.data.chunk.entities[..count] {
                    release(used, i);
                }
            }
            63 | 64 => {
                for i in e.data.star.entities {
                    release(used, i);
                }
            }
            66 | 69 | 70 => release(used, e.data.chain.entity),
            _ => {
                for &i in missiles(e) {
                    release(used, i);
                }
            }
        }
        ptr::write_bytes(e, 0, 1);
        cl.active_effects[index / 32] &= !(1 << (index % 32));
    }

    unsafe fn start_effect(index: i32, kind: i32) {
        let index = index as usize;
        if cl.effects[index].kind != 0 {
            free(index);
        }
        cl.effects[index].kind = kind;
        cl.active_effects[index / 32] |= 1 << (index % 32);
    }

    unsafe fn end_effect(hw: bool) -> bool {
        let index = byte();
        if index < 0 || (hw && crate::msg_io::msg_badread != 0) {
            return false;
        }
        // Both protocols address the 256-slot pool with one byte. Only
        // HW ravens spark at the current missile position before release.
        let index = index as usize;
        if hw && matches!(cl.effects[index].kind, 68 | 72) {
            let entity = cl.effects[index].data.missile.entity as usize;
            R_ParticleExplosion(&EFFECT_ENTITIES[entity].origin);
        }
        free(index);
        true
    }

    #[no_mangle]
    pub unsafe extern "C" fn CL_EndHWEffect() -> i32 {
        end_effect(true) as i32
    }

    #[no_mangle]
    pub unsafe extern "C" fn CL_EndEffect() {
        end_effect(false);
    }

    #[no_mangle]
    pub unsafe extern "C" fn CL_ClearEffects() {
        ptr::write_bytes(&raw mut cl.effects, 0, 1);
        cl.active_effects = [0; 8];
        USED = [0; 8];
    }

    unsafe fn new_entity(colormap: *mut u8) -> i32 {
        if cl_numvisedicts as usize == (&*(&raw const cl_visedicts)).len() {
            return -1;
        }
        let Some(i) = reserve(&mut *(&raw mut USED)) else {
            return -1;
        };
        let e = &raw mut EFFECT_ENTITIES[i];
        ptr::write_bytes(e, 0, 1);
        (*e).colormap = colormap;
        i as i32
    }

    unsafe fn link_entity(entity: *mut RenderEntity) {
        if let Some(slot) = (&mut *(&raw mut cl_visedicts)).get_mut(cl_numvisedicts as usize) {
            *slot = entity;
            cl_numvisedicts += 1;
        }
    }
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn effect_slot_reuse_and_rewind() {
        let mut used = [0; 8];
        for i in 0..256 {
            assert_eq!(reserve(&mut used), Some(i));
        }
        release(&mut used, -1);
        release(&mut used, 256);
        assert_eq!(reserve(&mut used), None);
        for i in [32, 31, 255, 31] {
            release(&mut used, i);
        }
        let saved = used;
        for i in [31, 32, 255] {
            assert_eq!(reserve(&mut used), Some(i));
        }
        assert_eq!(reserve(&mut used), None);
        used = saved;
        assert_eq!(reserve(&mut used), Some(31));
        assert_eq!(reserve(&mut used), Some(32));
    }
}
