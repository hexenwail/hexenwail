// SPDX-License-Identifier: GPL-2.0-or-later
// Copyright (C) 1996-1997  Id Software, Inc.
// Copyright (C) 1997-1998  Raven Software Corp.
// Copyright (C) 2005-2012  O.Sezer <sezero@users.sourceforge.net>
// Copyright (C) 2026 Hexenwail contributors.
// Temporary beam slots from hexen2/cl_tent.c. Demo rewind snapshots the
// entire fixed array, including expired entries and their entity/tag keys.

use core::{mem::zeroed, ptr};

type Vec3 = [f32; 3];
type Models = [*mut u8; 4];
const ATTACHED: i32 = 16;
const SUNSTAFF1: i32 = 26;
const SUNSTAFF2: i32 = 27;

struct Stream {
    kind: i32,
    entity: i32,
    tag: i32,
    flags: i32,
    skin: i32,
    models: Models,
    source: Vec3,
    dest: Vec3,
    offset: Vec3,
    end: f32,
    last_trail: f32,
    fixed_dest: i32,
}

type Pool = [Stream; 32];
static mut STREAMS: Pool = unsafe { zeroed() };

#[no_mangle]
pub unsafe extern "C" fn CL_ClearTEnts() {
    ptr::write_bytes(&raw mut STREAMS, 0, 1);
}

// The first empty slot ends the dense prefix. Keep looking past expired
// entries for the original key, even 0/0 on the first unused slot.
fn reserve(pool: &mut Pool, entity: i32, tag: i32, now: f64) -> Option<&mut Stream> {
    let mut free = None;
    for i in 0..pool.len() {
        let slot = &pool[i];
        if slot.entity == entity && slot.tag == tag {
            return Some(&mut pool[i]);
        }
        let empty = slot.models[0].is_null();
        if free.is_none() && (empty || (slot.end as f64) < now) {
            free = Some(i);
        }
        if empty {
            break;
        }
    }
    free.map(|i| &mut pool[i])
}

unsafe fn reserve_effect(effect: i32, tag: i32, now: f64) -> *mut Stream {
    // Negative keys don't collide with network entities. Resolve the model
    // only after a slot exists.
    let entity = -effect - 1;
    let Some(slot) = reserve(&mut *(&raw mut STREAMS), entity, tag, now) else {
        return ptr::null_mut();
    };
    ptr::write_bytes(slot, 0, 1);
    slot.kind = 25; // TE_STREAM_CHAIN
    slot.entity = entity;
    slot.tag = tag;
    slot
}

#[cfg(feature = "engine_storage")]
pub(crate) unsafe fn effect_stream(
    effect: i32,
    tag: i32,
    now: f64,
    source: Vec3,
    dest: Vec3,
) -> crate::vm_callback::VmResult<()> {
    let slot = reserve_effect(effect, tag, now);
    if !slot.is_null() {
        let model = crate::cl_effect::required_model(c"models/stchain.mdl".as_ptr())?;
        (*slot).models[0] = model;
        (*slot).end = (now + 0.1) as f32;
        (*slot).source = source;
        (*slot).dest = dest;
    }
    Ok(())
}

// 0: missing required model, -1: full, 1: installed.
unsafe fn install_stream(
    kind: i32,
    entity: i32,
    flags: i32,
    tag: i32,
    duration: f32,
    skin: i32,
    models: *const Models,
    source: *const Vec3,
    dest: *const Vec3,
    origin: *const Vec3,
    now: f64,
    fixed: i32,
) -> i32 {
    let models = *models;
    if models[0].is_null()
        || (kind == SUNSTAFF1 && models[1].is_null())
        || (matches!(kind, SUNSTAFF1 | SUNSTAFF2) && (models[2].is_null() || models[3].is_null()))
    {
        return 0;
    }
    let source = *source;
    let dest = *dest;
    let Some(slot) = reserve(&mut *(&raw mut STREAMS), entity, tag, now) else {
        return -1;
    };
    let offset = if flags & ATTACHED != 0 {
        core::array::from_fn(|i| source[i] - (*origin)[i])
    } else if fixed != 0 {
        [0.0; 3]
    } else {
        slot.offset
    };
    *slot = Stream {
        kind,
        entity,
        tag,
        flags,
        skin,
        models,
        source,
        dest,
        offset,
        end: (now + duration as f64) as f32,
        last_trail: 0.0,
        fixed_dest: fixed,
    };
    1
}

// A displacement, not an entity key, identifies an orientation. This cache
// survives keyframe restores and changes made to the source by particle trails.
#[derive(Clone, Copy, Default)]
struct Orientation {
    delta: [u32; 3],
    pitch: f32,
    yaw: f32,
}

pub(crate) fn fast_sqrt(d: f32) -> f32 {
    let bits = d.to_bits().wrapping_sub(1 << 23);
    f32::from_bits((bits >> 1) + (1 << 29))
}

pub(crate) fn squared(v: Vec3) -> f32 {
    v[0] * v[0] + v[1] * v[1] + v[2] * v[2]
}

pub(crate) fn direction(v: &mut Vec3) -> f32 {
    let d = squared(*v);
    let inv = f32::from_bits(0x5f3759df - (d.to_bits() >> 1));
    // The native fast-math build squares the estimate before the correction.
    // Reassociating this changes segment positions along long beams.
    let scale = inv * (1.5 - (d * 0.5) * (inv * inv));
    for a in v {
        *a *= scale;
    }
    fast_sqrt(d)
}

impl Orientation {
    fn angles(&mut self, v: Vec3) -> Vec3 {
        use crate::cl_orientation::{angles, Precision};
        // Vertical vectors need no trig and must not evict the cached beam.
        if v[0] == 0.0 && v[1] == 0.0 {
            return angles(v, fast_sqrt, Precision::Whole);
        }
        let delta = v.map(f32::to_bits);
        if self.delta != delta {
            self.delta = delta;
            [self.pitch, self.yaw, _] = angles(v, fast_sqrt, Precision::Whole);
        }
        [self.pitch, self.yaw, 0.0]
    }
}

const SMALL: i32 = 24;
const LIGHTNING: i32 = 28;

impl Stream {
    fn visible(&self, now: f64) -> bool {
        let end = self.end as f64;
        end >= now || (matches!(self.kind, LIGHTNING | SMALL) && end + 0.25 >= now)
    }
}

#[cfg(all(feature = "engine_storage", feature = "cl_demo"))]
pub(crate) use draw::REWIND;

#[cfg(feature = "engine_storage")]
pub(crate) use draw::{beam, wire_stream};

#[cfg(feature = "engine_storage")]
mod draw {
    use super::*;
    use crate::cl_storage::{cl, cl_entities, cl_numvisedicts, cl_visedicts, RenderEntity};

    fn valid(entity: i32) -> bool {
        (entity as usize) < crate::server_client_h2::map::MAX_EDICTS as usize
    }

    extern "C" {
        fn CON_Printf(flags: u32, fmt: *const core::ffi::c_char, ...);
    }

    unsafe fn installed(result: i32) -> i32 {
        if result < 0 {
            CON_Printf(0, c"stream list overflow\n".as_ptr());
        }
        (result > 0) as i32
    }

    // Caller-built beams keep their own endpoint even with truelightning.
    // A freshly decoded owner may not have been relinked this packet yet.
    #[no_mangle]
    pub unsafe extern "C" fn CL_CreateStream(
        kind: i32,
        entity: i32,
        flags: i32,
        tag: i32,
        duration: f32,
        skin: i32,
        models: *const Models,
        source: *const Vec3,
        dest: *const Vec3,
        attach: *const Vec3,
    ) -> i32 {
        if !valid(entity) {
            return 0;
        }
        let origin = if attach.is_null() {
            &raw const cl_entities[entity as usize].origin
        } else {
            attach
        };
        installed(install_stream(
            kind, entity, flags, tag, duration, skin, models, source, dest, origin, cl.time, 1,
        ))
    }

    pub(crate) unsafe fn beam(e: &crate::cl_tent::Effect) {
        // The model name is the first field of both GL and software models.
        // Quake bolts must be precached; never load a missing one on demand.
        let name = core::ffi::CStr::from_ptr(e.models[0]);
        let models = &*(&raw const cl.models);
        let Some(&model) = models[1..]
            .iter()
            .find(|&&m| !m.is_null() && core::ffi::CStr::from_ptr(m.cast()) == name)
        else {
            return;
        };
        let flags = if e.entity == cl.view_entity {
            ATTACHED
        } else {
            0
        };
        CL_CreateStream(
            e.kind,
            e.entity,
            flags,
            0,
            0.2,
            0,
            &[model, ptr::null_mut(), ptr::null_mut(), ptr::null_mut()],
            &e.pos,
            &e.dest,
            ptr::null(),
        );
    }

    pub(crate) unsafe fn wire_stream(
        e: &crate::cl_tent::Effect,
    ) -> crate::vm_callback::VmResult<()> {
        extern "C" {
            fn Sys_Error(fmt: *const core::ffi::c_char, ...) -> !;
        }
        // Both endpoints have already been consumed, even on rejection.
        if !valid(e.entity) {
            CON_Printf(
                2,
                c"ParseStream: entity %d out of range\n".as_ptr(),
                e.entity,
            );
            return Ok(());
        }
        let mut models = [ptr::null_mut(); 4];
        for (slot, name) in models.iter_mut().zip(e.models) {
            if !name.is_null() {
                *slot = crate::cl_effect::required_model(name)?;
            }
        }
        if models[0].is_null() {
            Sys_Error(c"ParseStream: bad type".as_ptr());
        }
        installed(install_stream(
            e.kind,
            e.entity,
            e.flags,
            e.flags & 15,
            e.duration,
            e.skin,
            &models,
            &e.pos,
            &e.dest,
            &raw const cl_entities[e.entity as usize].origin,
            cl.time,
            0,
        ));
        Ok(())
    }

    const ABSOLUTE: i32 = 7;
    const TRANSLUCENT: i32 = 128;
    const ICE: i32 = 30;
    const CHAIN: i32 = 25;
    const COLOR: i32 = 29;
    const GAZE: i32 = 31;
    const FAMINE: i32 = 32;

    extern "C" {
        fn rand() -> i32;
        fn sqrt(v: f64) -> f64;
        fn AngleVectors(a: *const Vec3, f: *mut Vec3, r: *mut Vec3, u: *mut Vec3);
        fn R_SunStaffTrail(source: *mut Vec3, dest: *mut Vec3);
    }

    static mut STREAM_ENTITIES: [RenderEntity; 128] = unsafe { zeroed() };
    static mut STREAM_ENTITY_COUNT: i32 = 0;
    static mut ORIENTATION: [Orientation; 32] = unsafe { zeroed() };
    #[cfg(feature = "cl_demo")]
    pub(crate) const REWIND: [crate::cl_demo::Region; 3] = {
        use crate::cl_demo::region;
        [
            region(&raw mut STREAMS),
            region(&raw mut STREAM_ENTITIES),
            region(&raw mut STREAM_ENTITY_COUNT),
        ]
    };

    // Neither renderer may observe an uninitialized entity. As in the C
    // renderer, exhaustion stops the whole pass, even between staff layers.
    unsafe fn emit(
        colormap: *mut u8,
        model: *mut u8,
        origin: Vec3,
        angles: Vec3,
    ) -> Option<*mut RenderEntity> {
        let visible = (&mut *(&raw mut cl_visedicts)).get_mut(cl_numvisedicts as usize)?;
        let e = (&mut *(&raw mut STREAM_ENTITIES)).get_mut(STREAM_ENTITY_COUNT as usize)?;
        ptr::write_bytes(e, 0, 1);
        e.model = model;
        e.colormap = colormap;
        e.origin = origin;
        e.angles = angles;
        e.drawflags = ABSOLUTE;
        e.absolute_light = 128;
        *visible = e;
        cl_numvisedicts += 1;
        STREAM_ENTITY_COUNT += 1;
        Some(e)
    }

    unsafe fn draw(s: &mut Stream, slot: usize, aim: bool, map: *mut u8, now: f64) -> Option<()> {
        let active = s.end as f64 >= now;
        if active && s.flags & ATTACHED != 0 {
            let owner = cl_entities[s.entity as usize].origin;
            s.source = core::array::from_fn(|i| owner[i] + s.offset[i]);
        }
        let mut delta: Vec3 = core::array::from_fn(|i| s.dest[i] - s.source[i]);
        if aim
            && active
            && s.fixed_dest == 0
            && s.entity == cl.view_entity
            && matches!(s.kind, LIGHTNING | SMALL)
        {
            let mut forward = [0.0; 3];
            let length = sqrt(squared(delta) as f64) as f32;
            let length = if length < 1.0 { 600.0 } else { length };
            AngleVectors(
                &raw const cl.view_angles,
                &mut forward,
                ptr::null_mut(),
                ptr::null_mut(),
            );
            for i in 0..3 {
                s.dest[i] = s.source[i] + length * forward[i];
                delta[i] = s.dest[i] - s.source[i];
            }
        }
        let angles = ORIENTATION[slot].angles(delta);
        let mut pos = s.source;
        let mut distance = direction(&mut delta);
        if s.kind == ICE {
            let offset = ((now * 40.0) as i32 % 30) as f32;
            for i in 0..3 {
                pos[i] += delta[i] * offset;
            }
        }
        while distance > 0.0 {
            let e = &mut *emit(map, s.models[0], pos, angles)?;
            match s.kind {
                CHAIN => (),
                SUNSTAFF1 | SUNSTAFF2 => {
                    let tick = (now * 10.0) as i32;
                    e.angles[2] = (tick % 360) as f32;
                    if s.kind == SUNSTAFF1 {
                        let layer = &mut *emit(map, s.models[1], pos, angles)?;
                        layer.angles[2] = ((now * 50.0) as i32 % 360) as f32;
                        layer.drawflags |= TRANSLUCENT;
                    } else {
                        e.frame = tick % 8;
                    }
                }
                LIGHTNING | SMALL if !active => {
                    e.drawflags |= TRANSLUCENT;
                    e.absolute_light = (128.0 + (s.end as f64 - now) * 192.0) as i32;
                }
                LIGHTNING | SMALL | ICE => {
                    e.angles[2] = (rand() % 360) as f32;
                    e.frame = rand() % if s.kind == ICE { 5 } else { 6 };
                }
                FAMINE | 5 | 6 | 9 => e.angles[2] = (rand() % 360) as f32,
                COLOR => e.skin = s.skin,
                GAZE => e.frame = (now * 40.0) as i32 % 36,
                _ => {
                    e.drawflags = 0;
                    e.absolute_light = 0;
                }
            }
            for i in 0..3 {
                pos[i] += delta[i] * 30.0;
            }
            distance -= 30.0;
        }
        if matches!(s.kind, SUNSTAFF1 | SUNSTAFF2) {
            if s.last_trail as f64 + 0.2 < now {
                s.last_trail = now as f32;
                // The particle walk advances the actual source, not a copy.
                R_SunStaffTrail(&mut s.source, &mut s.dest);
            }
            for (index, scale) in [(2, 80), (3, 150)] {
                let cap = &mut *emit(map, s.models[index], s.dest, [0.0; 3])?;
                if index == 3 {
                    cap.drawflags |= TRANSLUCENT;
                }
                cap.scale = scale + (rand() & 15);
            }
        }
        Some(())
    }

    #[no_mangle]
    pub unsafe extern "C" fn CL_UpdateTEnts() {
        // Report the previous pass, even if the entity list filled up.
        crate::host_stats::dev_stats[5] = STREAM_ENTITY_COUNT;
        let map = crate::cl_parse_h2::renderer_colormap();
        let aim = crate::cl_init::cl_truelightning.value;
        let now = cl.time;
        STREAM_ENTITY_COUNT = 0;
        for (i, s) in (&mut *(&raw mut STREAMS)).iter_mut().enumerate() {
            if s.models[0].is_null() {
                break;
            }
            if s.visible(now) && draw(s, i, aim != 0.0, map, now).is_none() {
                break;
            }
        }
    }
}

#[cfg(test)]
mod tests {
    use super::*;
    #[test]
    fn effect_angle_precision() {
        use crate::cl_orientation::{angles, Precision};
        let mut stream = Orientation::default();
        assert_eq!(stream.angles([0.0; 3]), [270.0, 0.0, 0.0]);
        // H2's fast root of 25 is 5.125, not the 5 used by HW impacts.
        assert_eq!(stream.angles([3.0, 4.0, 5.0]), [44.0, 53.0, 0.0]);
        let v = [100.0, -1.0, 0.0];
        assert_eq!(stream.angles(v), [0.0; 3]);
        let projectile = angles(v, fast_sqrt, Precision::Fractional);
        assert!((projectile[1] - 359.42706).abs() < 0.0001);
    }

    #[test]
    fn stream_direction_and_fade() {
        let mut orientation = Orientation::default();
        let mut v = [0.0, -30.0, 0.0];
        assert_eq!(orientation.angles(v), [0.0, 270.0, 0.0]);
        assert_eq!(orientation.angles([0.0, 0.0, 1.0]), [90.0, 0.0, 0.0]);
        assert_eq!(orientation.angles(v), [0.0, 270.0, 0.0]);
        assert!(direction(&mut v) > 30.0); // fast approximation emits a second segment
        assert!(v[1] < -0.99 && v[1] >= -1.0);
        let mut s: Stream = unsafe { zeroed() };
        s.end = 1.0;
        assert!(s.visible(1.0));
        assert!(!s.visible(1.001));
        for kind in [LIGHTNING, SMALL] {
            s.kind = kind;
            assert!(s.visible(1.25));
            assert!(!s.visible(1.251));
        }
    }

    #[test]
    fn stream_replacement_and_attachment() {
        unsafe {
            CL_ClearTEnts();
            let model = &raw mut MODEL;
            static mut MODEL: u8 = 0;
            let mut models = [model; 4];
            let start = [10.0, 3.0, 6.0];
            let target = [1.0, 2.0, 9.0];
            let install = |ent, kind, now, models: &Models| {
                install_stream(
                    kind, ent, ATTACHED, 0, 1.0, 0, models, &start, &target, &target, now, 1,
                )
            };
            models[1] = ptr::null_mut();
            assert_eq!(install(1, SUNSTAFF1, 0.0, &models), 0);
            assert_eq!(install(1, SUNSTAFF2, 0.0, &models), 1);
            assert_eq!(install(2, SUNSTAFF2, 0.0, &models), 1);
            // Refresh the second slot even though the first one expired.
            assert_eq!(install(2, SUNSTAFF2, 2.0, &models), 1);
            assert_eq!(STREAMS[1].end as f64, 3.0);
            assert_eq!({ STREAMS[1].offset }, [9.0, 1.0, -3.0]);
            // 0/0 selects the fresh slot before reusing expired slot zero.
            assert_eq!(install(0, SUNSTAFF2, 2.0, &models), 1);
            assert_eq!({ STREAMS[2].models[0] }, model);
            for ent in 3..33 {
                assert_eq!(install(ent, SUNSTAFF2, 2.0, &models), 1);
            }
            assert_eq!(install(33, SUNSTAFF2, 3.0, &models), -1);
            assert!(reserve_effect(0, 0, 3.0).is_null());
            let effect = reserve_effect(0, 0, 3.01);
            assert_eq!(effect, &raw mut STREAMS[0]);
            assert_eq!((*effect).entity, -1);
            assert_eq!((*effect).flags, 0);
            assert!((*effect).models[0].is_null());
            CL_ClearTEnts();
            assert!(STREAMS[1].models[0].is_null());
        }
    }
}
