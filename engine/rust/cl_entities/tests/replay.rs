// SPDX-License-Identifier: GPL-2.0-or-later
// Copyright (C) 1996-1997  Id Software, Inc.
// Copyright (C) 1997-1998  Raven Software Corp.
// Copyright (C) 2026 Hexenwail contributors.

// Exercise the production implementation directly, with private layouts. The
// gate separately compares every observation made by the actual C callers.
#[path = "../../src/brush_types.rs"]
pub mod brush_types;
#[path = "../../src/cl_clock.rs"]
mod cl_clock;
#[path = "../../src/texteff.rs"]
mod texteff;
#[path = "../../src/orientation.rs"]
mod orientation;
#[path = "../../src/stream_kind.rs"]
mod stream_kind;
#[path = "../../src/cl_stream.rs"]
mod cl_stream;
#[path = "../../src/cl_debris.rs"]
mod cl_debris;
#[path = "../../src/cl_visible.rs"]
mod cl_visible;
mod wire;
use wire::*;
include!("../../src/cl_entities.rs");

use std::mem::{offset_of, size_of, zeroed};

#[test]
fn server_clock_uses_float_ticks_and_allows_reversed_time() {
    // This gap is just under 100 ms, but rounds to a float above 0.1.
    let mut times = [1.0, 0.900000001];
    let mut now = 1.2;
    assert_eq!(cl_clock::h2_lerp(&mut now, &mut times, 0, 0), 2.0);
    assert_eq!(times[1], 0.9);
    assert_eq!(now, 1.0 + f64::from(0.1_f32));

    let mut times = [1.0, 1.125];
    let mut now = 1.0625;
    assert_eq!(cl_clock::h2_lerp(&mut now, &mut times, 0, 0), 0.5);
    assert_eq!(now, 1.0625);
}

#[test]
fn angle_blend_preserves_half_turn_ties_and_corrects_only_once() {
    let old = [0.0; 3];
    let new = [180.0, -180.0, 720.0];
    assert_eq!(blend(old, new, 0.5, true), [90.0, -90.0, 180.0]);
    assert_eq!(blend(new, old, 0.5, true), [90.0, -90.0, 540.0]);
    assert_eq!(blend(old, new, 0.5, false), [90.0, -90.0, 360.0]);
}

#[test]
fn chunk_scale_rounding_and_model_draw_order() {
    use cl_debris::ChunkScale;
    for count in 0..=255 {
        for jitter in 0..40 {
            let h2 = ChunkScale::Directed((30.0 + 2.5 * count as f32) as f64);
            let hw = ChunkScale::hw_directed(count);
            let expected = 30 + 5 * count / 2 + jitter;
            // Above the next power of two, jitter rounds away the HW deficit.
            let short = matches!(count, 164 | 174) || (count == 82 && expected <= 256)
                || (count == 184 && expected <= 512);
            for (sizing, size) in [(h2, expected), (hw, expected - i32::from(short))] {
                let mut rolls = [40 + jitter, 199].into_iter();
                let (scale, debris) = sizing.roll(2, || rolls.next().unwrap());
                assert_eq!((scale, debris.model), (size, 3), "count {count}, jitter {jitter}");
            }
        }
    }
    let mut rolls = [99].into_iter();
    let (scale, debris) = ChunkScale::Volume(45).roll(2, || rolls.next().unwrap());
    assert_eq!((scale, debris.model), (45, 3));
}

#[test]
fn debris_rotation_draws() {
    let mut rolls = [359, 360, 721, 0, 425, 849, 850, 849, 424].into_iter();
    let mut draw = || rolls.next().unwrap();
    assert_eq!(cl_debris::angles(&mut draw), [359.0, 0.0, 1.0]);
    assert_eq!(cl_debris::directed_spin(1, &mut draw), [-425.0, 0.0, 424.0]);
    assert_eq!(cl_debris::directed_spin(4, draw), [-1700.0, 1696.0, -4.0]);
}

const TARGETS: [(&str, bool); 3] = [
    (include_str!("fixtures/gl.txt"), true),
    (include_str!("fixtures/gles.txt"), true),
    (include_str!("fixtures/software.txt"), false),
];

// The host supplies offsets, not a fixed entity_t. Put the fields in a
// different order to expose assumptions about the host's layout or stride.
macro_rules! storage {
    ($host:ident, $layout:ident, $($name:ident: $ty:ty),+ $(,)?) => {
        #[repr(C)]
        struct $host { $($name: $ty),+ }
        impl $host {
            const LAYOUT: $layout = $layout {
                stride: size_of::<Self>(), $($name: offset_of!(Self, $name)),+
            };
        }
    };
}

storage!(Body, Entities,
    msgtime: f64, model: *mut u8, origins: [Vec3; 2], angles: [Vec3; 2],
    origin: Vec3, angle: Vec3, force: i32, flags: i32, start: f64, finish: f64,
    window: f32, previous: Vec3, current: Vec3, previous_angle: Vec3,
    current_angle: Vec3, effects: i32, draw: i32, alpha: u8, baseline: u8,
);

storage!(Asset, Models,
    kind: i32, load: i32, name: [u8; 64], data: *mut u8, placeholder: i32,
    flags: i32, extra: i32, glow: Glow, orig_flags: i32, orig_extra: i32,
    orig_glow: Glow, saved: i32, hunk: i32, pending: *mut u8,
);

fn values<'a>(text: &'a str, kind: &'a str) -> impl Iterator<Item = &'a str> {
    text.lines().filter_map(move |line| line.strip_prefix(kind))
}

fn state() -> State {
    // Integer counters, hints and float scratch storage; no references.
    State { presented: -1, ..unsafe { zeroed() } }
}

#[test]
fn relink_frames() {
    let speeds = [[-31., 0., 0.], [21., 0., 0.]];
    let views = [[0., -170., 350.], [0., 170., 15.]];
    for (text, gl) in TARGETS {
        let mut state = state();
        let mut angles = [0.; 3];
        let mut velocity = [0.; 3];
        let mut count = 0;
        // World followed by the step-mover in slot 6 of the full scene.
        let mut bodies: [Body; 2] = unsafe { zeroed() };
        let mut model = 0u8;
        let e = &mut bodies[1];
        e.model = &mut model;
        e.msgtime = 2.;
        e.origins = [[12., 0., 0.], [5., 0., 0.]];
        e.angles = [[0., 340., 0.], [0., -10., 0.]];
        e.origin[0] = 18.;
        e.angle[1] = 56.;
        e.flags = MOVESTEP;
        e.start = 1.94;
        e.current[1] = 4.;
        e.current_angle[0] = -321.;
        let mut frames = 0;
        for line in values(text, "frame ") {
            frames += 1;
            let (fields, _) = line.split_once(" trace ").unwrap();
            let mut nums = fields.split_whitespace().map(|v| v.parse::<f64>().unwrap());
            let mut next = || nums.next().unwrap();
            assert_eq!(next(), frames as f64);
            let mut time = next();
            let mut msg = [next(), next()];
            let disabled = next() as i32;
            let timedemo = next() as i32;
            let hw = next() != 0.;
            let intro = next() as i32;
            let fraction = if hw { 0.375 } else { cl_clock::h2_lerp(&mut time, &mut msg, disabled, timedemo) };
            assert_eq!([time, msg[1]], [next(), next()]);
            begin(&mut state, &mut count, fraction, &speeds, &mut velocity, &views, &mut angles, 1, intro);
            assert_eq!(count, 0);
            assert_eq!(velocity, [next() as f32, 0., 0.]);
            assert_eq!(angles, [0., next() as f32, next() as f32]);
            let visible = next() as i32;
            if frames <= 15 {
                let e = &mut bodies[1];
                if frames == 2 {
                    e.flags |= FINISH;
                    e.finish = 2.02;
                    e.origins[0][2] = 3.;
                }
                if frames == 3 { e.finish = 0.; }
                let old = e.origin;
                // No renderer or light callback runs in the motion phase.
                let frame = Frame {
                    pool: Pool { time, ..unsafe { zeroed() } }, latest: msg[0], fraction,
                    intensity: 1., view: 0, step: 1, chase: 0, profiles: 0, dynamic: 0,
                    extra: 0, torch: 0, missile: 0, colored: 0, renderer: (!gl) as i32,
                    layout: &Body::LAYOUT, model_type: 0, model_flags: 0, model_profile: 0,
                    visible: ptr::null_mut(), count: &mut count, capacity: 0,
                };
                let mut actor: Actor = unsafe { zeroed() };
                let base = bodies.as_mut_ptr().cast();
                assert_eq!(unsafe { next_actor(&frame, &mut actor, base, 2) }, 2);
                assert_eq!(actor.old, old);
                let e = &bodies[1];
                assert_eq!(e.origin, [next() as f32, next() as f32, next() as f32]);
                assert_eq!(e.angle, [next() as f32, next() as f32, 0.]);
                assert_eq!(e.flags, next() as i32);
                assert_eq!(unsafe { next_actor(&frame, &mut actor, base, 2) }, 0);
            } else if frames >= 72 {
                // Changes made by the four trail callbacks before publication.
                let alpha = i32::from(matches!(frames, 73 | 75));
                let drawn = frames != 72 && h2_cl_visible((!gl) as i32, ALIAS, alpha, &mut 0) != 0;
                assert_eq!(visible, drawn as i32);
            }
            assert!(nums.next().is_none());
            count = visible;
            present(&mut state, &mut count);
            for _ in 0..6 {
                count += 9;
                present(&mut state, &mut count);
                assert_eq!(count, visible);
            }
            count = 1;
            present(&mut state, &mut count);
            assert_eq!(count, visible.min(1));
        }
        assert_eq!(frames, 75);
        assert_eq!(values(text, "abort ").count(), 1);
        assert_eq!(values(text, "capacity ").count(), 1);
    }
}

#[test]
fn light_pool() {
    for (text, _) in TARGETS {
        let mut state = state();
        let mut lights: [Light; MAX_DLIGHTS] = std::array::from_fn(|i| Light {
            key: 1024 + i as i32, origin: [12. * i as f32, 0., 0.], die: 10.,
            radius: if i % 2 == 0 { 10. } else { -5. }, decay: 20., ..Light::default()
        });
        let mut rows = values(text, "decay ");
        let (data, _) = rows.next().unwrap().split_once(" lights ").unwrap();
        assert!(rows.next().is_none());
        let mut fields = data.split_whitespace();
        let radii: [f32; 2] = std::array::from_fn(|_| fields.next().unwrap().parse().unwrap());
        while let Some(slot) = fields.next() {
            let light = &mut lights[slot.parse::<usize>().unwrap()];
            light.origin[1] = fields.next().unwrap().parse().unwrap();
            light.origin[2] = fields.next().unwrap().parse().unwrap();
        }
        decay(&mut lights, 2., 0.3);
        for (i, light) in lights.iter().enumerate() { assert_eq!(light.radius, radii[i % 2]); }
        let styles: [Style; H2_MAX_LIGHTSTYLES] = unsafe { zeroed() };
        let mut bodies: [Body; 36] = unsafe { zeroed() };
        bodies[5].origin[0] = 10.;
        bodies[6].origin = [12., 0., 3.];
        let mut calls = 0;
        for line in values(text, "alloc ") {
            let mut args = line.split_whitespace();
            let key = args.next().unwrap().parse().unwrap();
            let slot: i32 = args.next().unwrap().parse().unwrap();
            bodies[4].origin[0] = if calls == 0 { 900. } else { 32. };
            if calls == 2 { for light in &mut lights { light.origin[0] = 30.; } }
            if calls == 6 { lights[2].die = 0.; }
            let pool = Pool { state: &mut state, lights: &mut lights, styles: &styles, eye: &[0.; 3], time: 2. };
            let chosen = unsafe { alloc_light(&pool, key, &Body::LAYOUT, bodies.as_mut_ptr().cast(), 36) };
            let result = if slot < 0 { &mut state.discard } else { &mut lights[slot as usize] };
            assert!(ptr::eq(chosen, result));
            assert_eq!(result.key, key);
            assert_eq!(result.origin, [0.; 3]);
            assert_eq!(result.color, [1.; 4]);
            result.radius = 100.;
            result.die = 3.;
            calls += 1;
        }
        assert_eq!(calls, 7);
    }
}

#[test]
fn model_registry() {
    for (text, gl) in TARGETS {
        let mut layout = Asset::LAYOUT;
        if !gl { layout.pending = 0; layout.hunk = 0; }
        let mut entries: [Asset; 4] = unsafe { zeroed() };
        let mut count = 0;
        let mut head = -1;
        let mut chain = [-1; 4];
        // Force all names into one bucket. Recycled sprite handles already
        // belong to this chain; inserting one twice would form a cycle.
        let mut find = |entries: &mut [Asset; 4], name: &CStr, create: bool| {
            let mut insert = 0;
            let index = unsafe { h2_mod_find(&layout, entries.as_mut_ptr().cast(), &mut count, 4,
                name.as_ptr(), 0, &head, chain.as_ptr(), create as i32, &mut insert) };
            if insert != 0 && !chain.contains(&index) && head != index {
                chain[index as usize] = head;
                head = index;
            }
            index
        };
        assert_eq!(find(&mut entries, c"", true), -1);
        assert_eq!(find(&mut entries, c"models/Torch.mdl", true), 0);
        assert_eq!(find(&mut entries, c"models/torch.mdl", false), -1);
        assert_eq!(find(&mut entries, c"s.spr", true), 1);
        assert_eq!(find(&mut entries, c"other", true), 2);
        assert_eq!(find(&mut entries, c"models/Torch.mdl", false), 0);
        let mut byte = 1;
        for (i, entry) in entries[..3].iter_mut().enumerate() {
            entry.kind = if i == 1 { SPRITE } else { ALIAS };
            entry.data = &mut byte;
            entry.placeholder = (i == 1) as i32;
            let p = ptr::from_mut(entry).cast();
            let action = unsafe { h2_mod_clear(&layout, p, 0, 0, 0, 0) };
            if gl && i == 1 {
                assert!(matches!(action, Clear::Remove));
                unsafe { h2_mod_retire(&layout, p, action, 0) };
            } else {
                assert!(matches!(action, Clear::Keep));
            }
        }
        let mut lengths = values(text, "truncate ").next().unwrap().split_whitespace();
        let name = std::ffi::CString::new(vec![b'a'; lengths.next().unwrap().parse().unwrap()]).unwrap();
        assert_eq!(find(&mut entries, &name, true), 3);
        let stored = CStr::from_bytes_until_nul(&entries[3].name).unwrap().to_bytes();
        assert_eq!(stored, &name.as_bytes()[..lengths.next().unwrap().parse::<usize>().unwrap()]);
        let mut recycled = values(text, "recycle ").next().unwrap().split_whitespace().map(|s| s.parse::<i32>().unwrap());
        let slot = find(&mut entries, c"recycled", true);
        assert_eq!(Some(slot), recycled.next());
        let asset = &entries[slot as usize];
        assert_eq!(Some(asset.load), recycled.next());
        assert_eq!(Some(asset.placeholder), recycled.next());
        assert!(asset.data.is_null());
        for entry in &mut entries { entry.load = PRESENT; }
        assert_eq!(find(&mut entries, c"overflow", true), -2);
        let p = ptr::from_mut(&mut entries[3]).cast();
        assert!(matches!(unsafe { h2_mod_cache(&layout, p, CachePhase::Loaded, 0) }, Cache::Failed));
        assert_eq!(values(text, "fatal ").count(), 3);
        assert_eq!(values(text, "purge ").count(), if gl { 4 } else { 0 });
        assert_eq!(values(text, "registry ").count(), 1);
    }
}

#[test]
fn movement_windows() {
    // A partial finish window is not reached by the original schedule: the
    // first render after setting FINISH is already past the destination.
    for tick in -1..=9 {
        let mut body: Body = unsafe { zeroed() };
        body.flags = MOVESTEP | FINISH;
        body.start = 2.;
        body.finish = 3.;
        body.previous_angle[1] = 170.;
        body.current_angle[1] = -170.;
        body.current[0] = 8.;
        let now = 2. + f64::from(tick) / 8.;
        let mut entity = unsafe { Body::LAYOUT.slot(ptr::from_mut(&mut body).cast(), 0) };
        entity.step_move(now, [10., 0., 0.], [0.; 3]);
        let step = tick.clamp(0, 8) as f32;
        assert_eq!(body.origin, [step, 0., 0.]);
        assert_eq!(body.angle, [0., 170. + 2.5 * step, 0.]);
        assert_eq!(body.previous, body.origin);
        assert_eq!(body.previous_angle, body.angle);
        assert_eq!(body.start, now);
    }

    // A teleport cancels movement history, not a pending muzzle-flash
    // pose change or the latest update's explicit deadline.
    let retained = MOVESTEP | FINISH | RESETANIM | lerp_flags::RESETANIM2 | lerp_flags::MUZZLE | FLASH_HELD;
    let mut body: Body = unsafe { zeroed() };
    body.flags = retained | RESETMOVE;
    body.finish = 3.;
    let mut entity = unsafe { Body::LAYOUT.slot(ptr::from_mut(&mut body).cast(), 0) };
    entity.step_move(2., [128., 0., 0.], [0., 90., 0.]);
    assert_eq!(body.origin, [128., 0., 0.]);
    assert_eq!(body.angle, [0., 90., 0.]);
    assert_eq!(body.flags, retained);
}

#[test]
fn alpha_modes() {
    for renderer in 0..=2 {
        for kind in 0..=2 {
            for alpha in 0..=255 {
                let mut draw = 0x41;
                let visible = h2_cl_visible(renderer, kind, alpha, &mut draw);
                assert_eq!(visible != 0, renderer == 0 || kind == 0 || alpha != 1);
                let translucent = renderer == 2 && kind != 0 && (2..255).contains(&alpha);
                assert_eq!(draw, if translucent { 0xc1 } else { 0x41 });
            }
        }
    }
}

#[test]
fn reset_storage() {
    for offset in 1..=8 {
        let mut client = [0x1b; 64];
        let mut statics = [0x41; 128];
        unsafe { h2_cl_clear(client.as_mut_ptr().add(offset), 29, statics.as_mut_ptr().add(offset), 3, 17) };
        for (bytes, length, fill) in [(&client[..], 29, 0x1b), (&statics[..], 51, 0x41)] {
            for (i, &byte) in bytes.iter().enumerate() {
                assert_eq!(byte, if (offset..offset + length).contains(&i) { 0 } else { fill });
            }
        }
    }
    for (text, _) in TARGETS {
        let mut fields = values(text, "clear ").next().unwrap().split_whitespace();
        let mut pool: [Efrag; 17] = unsafe { zeroed() };
        let mut sentinels = [0; 6];
        let [a, b, c, d, e, f] = &mut sentinels;
        let mut link = unsafe { h2_cl_link_pool(pool.as_mut_ptr(), 17, a, b, c, d, e, f) };
        for slot in &pool {
            assert!(ptr::eq(link, slot));
            link = slot.next;
        }
        assert!(link.is_null());
        assert_eq!(sentinels, std::array::from_fn(|_| fields.next().unwrap().parse::<u8>().unwrap()));
    }
}
