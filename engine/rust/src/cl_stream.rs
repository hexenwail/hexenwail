// SPDX-License-Identifier: GPL-2.0-or-later
// Copyright (C) 1996-1997  Id Software, Inc.
// Copyright (C) 1997-1998  Raven Software Corp.
// Copyright (C) 2005-2012  O.Sezer <sezero@users.sourceforge.net>
// Copyright (C) 2026 Hexenwail contributors.
// Temporary beam slots from hexen2/cl_tent.c. Demo rewind snapshots the
// entire fixed array, including expired entries and their entity/tag keys.

#![deny(unsafe_op_in_unsafe_fn)]

use crate::stream_kind::*;
use core::{mem::zeroed, ptr};

use crate::Vec3;

// Each keyed beam has one cached orientation, but can consume any number
// of the frame's render slots (segments, extra layers and end caps).
const STREAM_SLOTS: usize = 32;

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

type Pool = [Stream; STREAM_SLOTS];
// SAFETY: Stream contains only numbers, arrays and nullable raw pointers.
static mut STREAMS: Pool = unsafe { zeroed() };

/// # Safety
/// The client thread must exclusively own the pool, outside a draw or rewind.
pub(crate) unsafe fn clear() {
    // SAFETY: zeroes restore the initial empty pool in its stable storage.
    unsafe { ptr::write_bytes(&raw mut STREAMS, 0, 1) };
}

// The first empty slot ends the dense prefix. Keep looking past expired
// entries for the original key, even 0/0 on the first unused slot.
#[forbid(unsafe_code)]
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

/// # Safety
/// Own the stream pool on the client thread. `effect` is a byte-sized
/// effect index. Do not borrow the returned slot across a model load.
unsafe fn reserve_effect(effect: i32, tag: i32, now: f64) -> *mut Stream {
    // Negative keys don't collide with network entities. Resolve the model
    // only after a slot exists.
    let entity = -effect - 1;
    // SAFETY: reservation is exclusive and runs no host callbacks.
    let pool = unsafe { &mut *(&raw mut STREAMS) };
    let Some(slot) = reserve(pool, entity, tag, now) else {
        return ptr::null_mut();
    };
    // SAFETY: a cleared slot is valid and reservation selected it uniquely.
    unsafe { ptr::write_bytes(slot, 0, 1) };
    slot.kind = CHAIN;
    slot.entity = entity;
    slot.tag = tag;
    slot
}

#[cfg(feature = "engine_storage")]
/// # Safety
/// Run with a live model loader and exclusive client stream state. The
/// loader must not recycle this effect's reserved slot during the call.
pub(crate) unsafe fn effect_stream(
    effect: i32,
    tag: i32,
    now: f64,
    source: Vec3,
    dest: Vec3,
) -> crate::vm_callback::VmResult<()> {
    // SAFETY: the caller supplies a live effect index and owns the pool.
    let slot = unsafe { reserve_effect(effect, tag, now) };
    if !slot.is_null() {
        // SAFETY: the static name survives the checked host call. Only a
        // raw slot address, not a pool borrow, crosses the callback.
        let model = unsafe { crate::cl_effect::required_model(CHAIN_MODEL) }?;
        // SAFETY: successful loading leaves the reservation intact.
        let slot = unsafe { &mut *slot };
        slot.models[0] = model;
        slot.end = (now + 0.1) as f32;
        slot.source = source;
        slot.dest = dest;
    }
    Ok(())
}

// 0: missing required model, -1: full, 1: installed.
#[forbid(unsafe_code)]
fn install_stream(
    pool: &mut Pool,
    kind: i32,
    entity: i32,
    flags: i32,
    tag: i32,
    duration: f32,
    skin: i32,
    models: Models,
    source: Vec3,
    dest: Vec3,
    origin: Vec3,
    now: f64,
    fixed: i32,
) -> i32 {
    if models[0].is_null()
        || (kind == SUNSTAFF1 && models[1].is_null())
        || (matches!(kind, SUNSTAFF1 | SUNSTAFF2) && (models[2].is_null() || models[3].is_null()))
    {
        return 0;
    }
    let Some(slot) = reserve(pool, entity, tag, now) else {
        return -1;
    };
    let offset = if flags & ATTACHED != 0 {
        core::array::from_fn(|i| source[i] - origin[i])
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

#[forbid(unsafe_code)]
pub(crate) fn fast_sqrt(d: f32) -> f32 {
    let bits = d.to_bits().wrapping_sub(1 << 23);
    f32::from_bits((bits >> 1) + (1 << 29))
}

#[forbid(unsafe_code)]
pub(crate) fn direction(v: &mut Vec3) -> f32 {
    let d = crate::vector::squared(*v);
    let inv = f32::from_bits(0x5f3759df - (d.to_bits() >> 1));
    // The native fast-math build squares the estimate before the correction.
    // Reassociating this changes segment positions along long beams.
    let scale = inv * (1.5 - (d * 0.5) * (inv * inv));
    for a in v {
        *a *= scale;
    }
    fast_sqrt(d)
}

#[forbid(unsafe_code)]
impl Orientation {
    fn angles(&mut self, v: Vec3) -> Vec3 {
        use crate::orientation::{angles, whole};
        // Vertical vectors need no trig and must not evict the cached beam.
        if v[0] == 0.0 && v[1] == 0.0 {
            return angles(v, fast_sqrt, whole);
        }
        let delta = v.map(f32::to_bits);
        if self.delta != delta {
            self.delta = delta;
            [self.pitch, self.yaw, _] = angles(v, fast_sqrt, whole);
        }
        [self.pitch, self.yaw, 0.0]
    }
}

#[forbid(unsafe_code)]
impl Stream {
    fn visible(&self, now: f64) -> bool {
        let end = self.end as f64;
        end >= now || (matches!(self.kind, LIGHTNING | SMALL) && end + 0.25 >= now)
    }
}

#[cfg(all(feature = "engine_storage", feature = "cl_demo"))]
pub(crate) use draw::REWIND;

#[cfg(feature = "engine_storage")]
pub(crate) use draw::{beam, generated_stream, update, wire_stream};

#[cfg(feature = "engine_storage")]
mod draw {
    use super::*;
    use crate::cl_storage::{cl, cl_entities, publish_temp_entity, RenderEntity};
    use crate::host_stats;
    use crate::shared_consts::{DRF_TRANSLUCENT, MLS_ABSLIGHT};
    use crate::vector::{add, advance, sub};

    fn valid(entity: i32) -> bool {
        (entity as usize) < crate::server_client_h2::map::MAX_EDICTS as usize
    }

    use crate::libc_ffi::CON_Printf;
    use crate::print_flags::{PRINT_DEVEL, PRINT_NORMAL};

    /// # Safety
    /// The client thread owns the pool, entity table and console. The
    /// entity has been range checked and all model loads are complete.
    unsafe fn install_live(
        kind: i32, entity: i32, flags: i32, tag: i32, duration: f32, skin: i32,
        models: Models, source: Vec3, dest: Vec3, attachment: Option<&Vec3>, fixed: bool,
    ) -> i32 {
        // HW can supply a packet origin before the owner has been relinked.
        let origin = if flags & ATTACHED == 0 {
            [0.0; 3]
        } else if let Some(origin) = attachment {
            *origin
        } else {
            // SAFETY: the caller validated the owner before installation.
            unsafe { cl_entities[entity as usize].origin }
        };
        // SAFETY: no host callback runs with a live pool borrow. Sample
        // the clock after model loading, before reserving the keyed slot.
        let now = unsafe { cl.time };
        let pool = unsafe { &mut *(&raw mut STREAMS) };
        let result = install_stream(
            pool, kind, entity, flags, tag, duration, skin, models, source, dest,
            origin, now, i32::from(fixed),
        );
        if result < 0 {
            // SAFETY: the static format takes no variadic arguments.
            unsafe { CON_Printf(PRINT_NORMAL, c"stream list overflow\n".as_ptr()) };
        }
        (result > 0) as i32
    }

    // Caller-built beams keep their own endpoint even with truelightning.
    // A freshly decoded owner may not have been relinked this packet yet.
    /// # Safety
    /// Call on the client thread with live renderer models or null slots.
    /// Models must remain live through rendering. No input aliases STREAMS.
    pub(crate) unsafe fn generated_stream(
        kind: i32,
        entity: i32,
        flags: i32,
        tag: i32,
        duration: f32,
        skin: i32,
        models: Models,
        source: Vec3,
        dest: Vec3,
        attach: Option<&Vec3>,
    ) -> i32 {
        if !valid(entity) {
            return 0;
        }
        // SAFETY: the owner is in range and the caller supplies loaded models.
        unsafe {
            install_live(
                kind, entity, flags, tag, duration, skin, models, source, dest, attach, true,
            )
        }
    }

    /// # Safety
    /// The client owns the stream pool and the model precache contains only
    /// null or live renderer models, stable until the current level ends.
    pub(crate) unsafe fn beam(e: &crate::cl_tent::Effect) {
        // The model name is the first field of both GL and software models.
        // Quake bolts must be precached; never load a missing one on demand.
        let Some(name) = e.models[0] else { return };
        let name = name.to_bytes_with_nul();
        if name.len() > crate::server_client_h2::map::MAX_QPATH {
            return;
        }
        // SAFETY: the precache is stable while searching it, with no host
        // calls. Compare at most MAX_QPATH bytes, including the desired NUL.
        let models = unsafe { &*(&raw const cl.models) };
        let Some(&model) = models[1..]
            .iter()
            .find(|&&m| {
                !m.is_null() && name.iter().enumerate().all(|(i, &byte)| {
                    // SAFETY: the model starts with a MAX_QPATH-byte name.
                    // Stop at the first mismatch, never reading past a
                    // shorter name's terminator into unused bytes.
                    unsafe { *m.add(i) == byte }
                })
            })
        else {
            return;
        };
        // SAFETY: view state belongs to this client thread.
        let flags = if e.entity == unsafe { cl.view_entity } {
            ATTACHED
        } else {
            0
        };
        let mut models = Models::default();
        models[0] = model;
        // SAFETY: model comes from the active precache.
        unsafe {
            generated_stream(
                e.kind,
                e.entity,
                flags,
                0,
                0.2,
                0,
                models,
                e.pos,
                e.dest,
                None,
            );
        }
    }

    /// # Safety
    /// Run on the client thread with the model cache, entity table,
    /// stream pool and checked host boundary live.
    pub(crate) unsafe fn wire_stream(
        e: &crate::cl_tent::Effect,
    ) -> crate::vm_callback::VmResult<()> {
        use crate::libc_ffi::Sys_Error;
        // Both endpoints have already been consumed, even on rejection.
        if !valid(e.entity) {
            // SAFETY: the format's single %d consumes the entity integer.
            unsafe {
                CON_Printf(
                    PRINT_DEVEL,
                    c"ParseStream: entity %d out of range\n".as_ptr(),
                    e.entity,
                );
            }
            return Ok(());
        }
        let mut models = Models::default();
        for (slot, name) in models.iter_mut().zip(e.models) {
            if let Some(name) = name {
                // SAFETY: the static name survives the checked model load.
                *slot = unsafe { crate::cl_effect::required_model(name) }?;
            }
        }
        if models[0].is_null() {
            // SAFETY: the fatal error format is static with no arguments.
            unsafe { Sys_Error(c"ParseStream: bad type".as_ptr()) };
        }
        // SAFETY: the owner was checked above and all model loads finished.
        unsafe {
            install_live(
                e.kind, e.entity, e.flags, e.flags & 15, e.duration, e.skin,
                models, e.pos, e.dest, None, false,
            );
        }
        Ok(())
    }

    use crate::c_rand as rand;
    use crate::libc_ffi::AngleVectors;

    const RENDER_SLOTS: usize = 128;
    // SAFETY: the entity record contains only numbers and nullable pointers.
    static mut STREAM_ENTITIES: [RenderEntity; RENDER_SLOTS] = unsafe { zeroed() };
    static mut STREAM_ENTITY_COUNT: i32 = 0;
    // SAFETY: all-zero integer and float cache fields are valid.
    static mut ORIENTATION: [Orientation; STREAM_SLOTS] = unsafe { zeroed() };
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
    /// # Safety
    /// Own this frame's stream and visible lists. Model and colormap stay
    /// live for rendering. Finish initializing the slot before drawing it.
    unsafe fn emit(
        colormap: *mut u8,
        model: *mut u8,
        origin: Vec3,
        angles: Vec3,
    ) -> Option<*mut RenderEntity> {
        // SAFETY: both pools and counters belong to this render pass. Only
        // borrow the next unused stream entity, never a published slot.
        unsafe {
            let index = STREAM_ENTITY_COUNT as usize;
            if index >= RENDER_SLOTS { return None; }
            publish_temp_entity(|| {
                let e = &mut STREAM_ENTITIES[index];
                ptr::write_bytes(e, 0, 1);
                e.model = model;
                e.colormap = colormap;
                e.origin = origin;
                e.angles = angles;
                e.drawflags = MLS_ABSLIGHT;
                e.absolute_light = 128;
                STREAM_ENTITY_COUNT += 1;
                ptr::from_mut(e)
            })
        }
    }

    /// # Safety
    /// Draw a reserved stream with its own cache entry on the client thread.
    /// Attached owners were checked at installation; all models and the
    /// colormap remain live. Particle callbacks may advance the endpoints
    /// but must not reenter this stream or the visible-list builder.
    unsafe fn draw(s: &mut Stream, orientation: &mut Orientation, aim: bool, map: *mut u8, now: f64) -> Option<()> {
        let active = s.end as f64 >= now;
        if active && s.flags & ATTACHED != 0 {
            // SAFETY: only validated entity streams can be attached.
            let owner = unsafe { cl_entities[s.entity as usize].origin };
            s.source = add(owner, s.offset);
        }
        let mut delta = sub(s.dest, s.source);
        if aim
            && active
            && s.fixed_dest == 0
            && s.entity == unsafe { cl.view_entity } // SAFETY: current client view
            && matches!(s.kind, LIGHTNING | SMALL)
        {
            let mut forward = [0.0; 3];
            // SAFETY: scalar libm call with no pointer arguments.
            let length = crate::vector::length_f32(delta);
            let length = if length < 1.0 { 600.0 } else { length };
            // SAFETY: view angles are stable, forward is writable and the
            // two unused outputs are optional.
            unsafe {
                AngleVectors(
                    &raw const cl.view_angles,
                    &mut forward,
                    ptr::null_mut(),
                    ptr::null_mut(),
                );
            }
            s.dest = advance(s.source, length, forward);
            delta = sub(s.dest, s.source);
        }
        let angles = orientation.angles(delta);
        let mut pos = s.source;
        let mut distance = direction(&mut delta);
        if s.kind == ICE {
            let offset = ((now * 40.0) as i32 % 30) as f32;
            pos = advance(pos, offset, delta);
        }
        // Every iteration consumes at least one render slot. Even if
        // a large distance rounds back to itself, emit stops at exhaustion.
        while distance > 0.0 {
            // SAFETY: model zero is present for every active stream; emit
            // returns a fresh slot not yet consumed by the renderer.
            let e = unsafe { &mut *emit(map, s.models[0], pos, angles)? };
            match s.kind {
                CHAIN => (),
                SUNSTAFF1 | SUNSTAFF2 => {
                    let tick = (now * 10.0) as i32;
                    e.angles[2] = (tick % 360) as f32;
                    if s.kind == SUNSTAFF1 {
                        // SAFETY: SUNSTAFF1 requires layer one at install.
                        let layer = unsafe { &mut *emit(map, s.models[1], pos, angles)? };
                        layer.angles[2] = ((now * 50.0) as i32 % 360) as f32;
                        layer.drawflags |= DRF_TRANSLUCENT;
                    } else {
                        e.frame = tick % 8;
                    }
                }
                LIGHTNING | SMALL if !active => {
                    e.drawflags |= DRF_TRANSLUCENT;
                    e.absolute_light = (128.0 + (s.end as f64 - now) * 192.0) as i32;
                }
                LIGHTNING | SMALL | ICE => {
                    // SAFETY: libc rand takes no pointers and cannot reenter draw.
                    let (roll, frame) = unsafe { (rand(), rand()) };
                    e.angles[2] = (roll % 360) as f32;
                    e.frame = frame % if s.kind == ICE { 5 } else { 6 };
                }
                // SAFETY: scalar RNG call on the client thread.
                FAMINE | 5 | 6 | 9 => e.angles[2] = (unsafe { rand() } % 360) as f32,
                COLOR => e.skin = s.skin,
                GAZE => e.frame = (now * 40.0) as i32 % 36,
                _ => {
                    e.drawflags = 0;
                    e.absolute_light = 0;
                }
            }
            pos = advance(pos, 30.0, delta);
            distance -= 30.0;
        }
        if matches!(s.kind, SUNSTAFF1 | SUNSTAFF2) {
            if s.last_trail as f64 + 0.2 < now {
                s.last_trail = now as f32;
                crate::cl_tent::sunstaff_trail(&mut s.source, &s.dest);
            }
            for (index, scale) in [(2, 80), (3, 150)] {
                // SAFETY: both staff cap models were checked at install;
                // each emission consumes a different slot.
                let cap = unsafe { &mut *emit(map, s.models[index], s.dest, [0.0; 3])? };
                if index == 3 {
                    cap.drawflags |= DRF_TRANSLUCENT;
                }
                // SAFETY: scalar RNG call on the client thread.
                cap.scale = scale + (unsafe { rand() } & 15);
            }
        }
        Some(())
    }

    /// # Safety
    /// Run once per visible-list rebuild on the client thread, after
    /// previous stream entities are no longer in use. Models and view
    /// state must be live and trail callbacks must not rebuild the pool.
    pub(crate) unsafe extern "C" fn update() {
        // Report the previous pass, even if the entity list filled up.
        // SAFETY: frame stats, renderer state and scratch counters belong
        // to this pass. Read the old count before resetting it.
        let (map, aim, now) = unsafe {
            host_stats::dev_stats[host_stats::STREAM_ENTITIES] = STREAM_ENTITY_COUNT;
            STREAM_ENTITY_COUNT = 0;
            (crate::cl_parse_h2::renderer_colormap(), crate::cl_init::cl_truelightning.value, cl.time)
        };
        // SAFETY: no pool mutation, recursive draw or rewind competes with
        // this walk. The cache is separate from the rewindable stream data.
        let (pool, cache) = unsafe { (&mut *(&raw mut STREAMS), &mut *(&raw mut ORIENTATION)) };
        for (s, orientation) in pool.iter_mut().zip(cache) {
            if s.models[0].is_null() {
                break;
            }
            // SAFETY: the stream and its cache entry are exclusive to this
            // iteration. Only the separate render pool is published.
            if s.visible(now) && unsafe { draw(s, orientation, aim != 0.0, map, now) }.is_none() {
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
        use crate::orientation::{angles, horizontal_root, whole};
        let mut stream = Orientation::default();
        assert_eq!(stream.angles([0.0; 3]), [270.0, 0.0, 0.0]);
        // H2's fast root of 25 is 5.125, not the 5 used by HW impacts.
        assert_eq!(stream.angles([3.0, 4.0, 5.0]), [44.0, 53.0, 0.0]);
        assert_eq!(angles([3.0, 4.0, 5.0], horizontal_root, whole), [45.0, 53.0, 0.0]);
        // Widening the products before the sum would round this pitch up to 45.
        assert_eq!(angles([4.5, 10.8, 11.7], horizontal_root, whole), [44.0, 67.0, 0.0]);
        let v = [100.0, -1.0, 0.0];
        assert_eq!(stream.angles(v), [0.0; 3]);
        let projectile = angles(v, fast_sqrt, |a| a as f32);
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
        // SAFETY: Stream's initial empty state is all zeroes.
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
        // SAFETY: this is the only test using the global stream pool.
        // The model is an opaque identity; no rendering occurs.
        unsafe {
            clear();
            let model = &raw mut MODEL;
            static mut MODEL: u8 = 0;
            let mut models: Models = core::array::from_fn(|_| model);
            let start = [10.0, 3.0, 6.0];
            let target = [1.0, 2.0, 9.0];
            let install = |ent, kind, now, models: &Models| {
                install_stream(
                    &mut *(&raw mut STREAMS), kind, ent, ATTACHED, 0, 1.0, 0, *models,
                    start, target, target, now, 1,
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
            // A detached wire refresh preserves the old offset; a generated
            // beam with the same key resets it and fixes its destination.
            for fixed in [0, 1] {
                assert_eq!(install_stream(
                    &mut *(&raw mut STREAMS), SUNSTAFF2, 2, 0, 0, 1.0, 0, models,
                    start, target, [0.0; 3], 2.0, fixed,
                ), 1);
                assert_eq!({ STREAMS[1].fixed_dest }, fixed);
                assert_eq!({ STREAMS[1].offset }, if fixed == 0 { [9.0, 1.0, -3.0] } else { [0.0; 3] });
            }
            // 0/0 selects the fresh slot before reusing expired slot zero.
            assert_eq!(install(0, SUNSTAFF2, 2.0, &models), 1);
            assert_eq!({ STREAMS[2].models[0] }, model);
            let last = STREAM_SLOTS as i32;
            for ent in 3..=last {
                assert_eq!(install(ent, SUNSTAFF2, 2.0, &models), 1);
            }
            assert_eq!(install(last + 1, SUNSTAFF2, 3.0, &models), -1);
            // A full pool must still refresh a matching key in its last slot.
            assert_eq!(install(last, SUNSTAFF2, 3.0, &models), 1);
            assert_eq!({ STREAMS[STREAM_SLOTS - 1].end }, 4.0);
            assert!(reserve_effect(0, 0, 3.0).is_null());
            let effect = reserve_effect(0, 0, 3.01);
            assert_eq!(effect, &raw mut STREAMS[0]);
            assert_eq!((*effect).entity, -1);
            assert_eq!((*effect).flags, 0);
            assert!((*effect).models[0].is_null());
            clear();
            assert!(STREAMS[STREAM_SLOTS - 1].models[0].is_null());
        }
    }
}
