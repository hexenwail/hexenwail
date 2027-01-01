// SPDX-License-Identifier: GPL-2.0-or-later
// Shared movement state and arithmetic from sv_user.c, sv_phys.c, world.c and HexenWorld's
// pmove.c / pmovetst.c. Command timing and collision side effects stay with
// their callers: prediction is not a server running on a smaller world.
// Copyright (C) 1996-1997  Id Software, Inc.
// Copyright (C) 1997-1998  Raven Software Corp.
// Copyright (C) 2026 Hexenwail contributors.

#![deny(unsafe_op_in_unsafe_fn)]

// The isolated HW command host needs the snapshot but no movement math.
#[cfg(feature = "world_trace")]
use crate::mathlib::{AngleVectors, Vec3};

// pmove.h's movevars_t. Physics and command hosts supply the map snapshot
// without linking player prediction. The pmove layout replay checks every field.
#[cfg(any(feature = "pmove", feature = "sv_ucmd_hw", all(feature = "sv_phys", feature = "world_trace_hw")))]
pub(super) mod hw {
    #[repr(C)]
    pub(crate) struct MoveVars {
        pub gravity: f32,
        pub stopspeed: f32,
        pub maxspeed: f32,
        pub spectatormaxspeed: f32,
        pub accelerate: f32,
        pub airaccelerate: f32,
        pub wateraccelerate: f32,
        pub friction: f32,
        pub waterfriction: f32,
        pub entgravity: f32,
    }

    #[cfg(all(feature = "pmove", feature = "engine_storage"))]
    pub(crate) use crate::pmove::storage::movevars;
    #[cfg(not(all(feature = "pmove", feature = "engine_storage")))]
    extern "C" {
        pub(crate) static mut movevars: MoveVars;
    }
}

#[cfg(any(
    feature = "sv_user_h2",
    feature = "pmove",
    feature = "sv_phys",
    all(feature = "sv_move", not(feature = "world_trace_hw"))
))]
use crate::libm_math::sqrt as root;

#[cfg(feature = "world_trace")]
#[inline]
fn axes(angles: Vec3, up: Option<&mut Vec3>) -> (Vec3, Vec3) {
    let (mut forward, mut right) = ([0.0; 3], [0.0; 3]);
    let up = up.map_or(core::ptr::null_mut(), |v| v.as_mut_ptr());
    // SAFETY: all vectors are distinct live triples; AngleVectors allows null up.
    unsafe { AngleVectors(angles.as_ptr(), forward.as_mut_ptr(), right.as_mut_ptr(), up) };
    (forward, right)
}

#[cfg(feature = "world_trace")]
pub(super) use algorithm::*;

#[cfg(feature = "world_trace")]
#[forbid(unsafe_code)]
mod algorithm {
    use super::{axes, Vec3};

    #[cfg(any(feature = "sv_move", feature = "pmove", all(feature = "sv_phys_walk", not(feature = "world_trace_hw"))))]
    pub(crate) const STEP_SIZE: f32 = 18.0;

    // C promotes the normal to double. Server physics accepts > and prediction
    // rejects <; those tests are not complements for unordered values.
    #[cfg(any(feature = "sv_phys", feature = "pmove"))]
    pub(crate) const GROUND_NORMAL_Z: f64 = 0.7;

    #[cfg(any(feature = "pmove", all(feature = "sv_phys_walk", not(feature = "world_trace_hw"))))]
    pub(crate) mod water {
        use crate::world_trace::{CONTENTS_EMPTY, CONTENTS_WATER};
        use core::ffi::c_int;

        pub(crate) enum Probe {
            Feet,
            Waist,
            Eyes,
        }

        // Stop at the first dry height. Only the feet determine the liquid type.
        #[inline]
        pub(crate) fn depth(mut sample: impl FnMut(Probe) -> c_int) -> (c_int, c_int) {
            let kind = sample(Probe::Feet);
            if kind > CONTENTS_WATER {
                (0, CONTENTS_EMPTY)
            } else if sample(Probe::Waist) > CONTENTS_WATER {
                (1, kind)
            } else if sample(Probe::Eyes) > CONTENTS_WATER {
                (2, kind)
            } else {
                (3, kind)
            }
        }
    }

    #[inline]
    pub(crate) fn dot(a: Vec3, b: Vec3) -> f32 {
        a[0] * b[0] + a[1] * b[1] + a[2] * b[2]
    }

    #[cfg(any(
        feature = "sv_user_h2",
        feature = "pmove",
        feature = "sv_phys",
        all(feature = "sv_move", not(feature = "world_trace_hw"))
    ))]
    #[inline]
    pub(crate) fn length(v: Vec3) -> f64 {
        // VectorLength rounds the dot to float but returns the double sqrt.
        super::root(dot(v, v) as f64)
    }

    #[cfg(any(
        feature = "sv_user_h2",
        feature = "pmove",
        feature = "sv_phys",
        all(feature = "sv_move", not(feature = "world_trace_hw"))
    ))]
    #[inline]
    pub(crate) fn length_f32(v: Vec3) -> f32 {
        length(v) as f32
    }

    #[cfg(any(feature = "sv_user_h2", feature = "pmove"))]
    pub(crate) fn normalize(v: &mut Vec3) -> f32 {
        let speed = length_f32(*v);
        if speed != 0.0 {
            let inverse = (1.0 / speed as f64) as f32;
            *v = v.map(|x| x * inverse);
        }
        speed
    }

    #[inline]
    pub(crate) fn basis(angles: Vec3) -> (Vec3, Vec3, Vec3) {
        let mut up = [0.0; 3];
        let (forward, right) = axes(angles, Some(&mut up));
        (forward, right, up)
    }

    #[cfg(any(feature = "sv_user_h2", feature = "pmove"))]
    #[inline]
    pub(crate) fn wish_velocity(forward: Vec3, right: Vec3, front: f32, side: f32) -> Vec3 {
        core::array::from_fn(|i| forward[i] * front + right[i] * side)
    }

    // An idle swimmer sinks. HW crouch adds a second sink while idle
    // and overrides vertical input even while moving.
    #[cfg(any(feature = "sv_user_h2", feature = "pmove"))]
    #[inline]
    pub(crate) fn swim_lift(idle: bool, crouched: bool, up: f32) -> f32 {
        match (idle, crouched) {
            (true, true) => -120.0,
            (false, false) => up,
            _ => -60.0,
        }
    }

    #[cfg(any(feature = "sv_user_h2", feature = "pmove"))]
    #[inline]
    pub(crate) fn friction_speed(speed: f32, stop: f32) -> f32 {
        // Unlike f32::max, preserve the incoming speed for unordered inputs.
        if speed < stop { stop } else { speed }
    }

    // The hosts calculate speed loss at different precisions. Both scale by
    // the remaining float speed, preserving a NaN rather than clamping it to zero.
    #[cfg(any(feature = "sv_user_h2", feature = "pmove"))]
    #[inline]
    pub(crate) fn apply_friction(v: &mut Vec3, speed: f32, remaining: f32) -> f32 {
        let next = if remaining < 0.0 { 0.0 } else { remaining };
        let scale = next / speed;
        *v = v.map(|x| x * scale);
        next
    }

    #[cfg(any(feature = "sv_user_h2", feature = "pmove"))]
    #[inline]
    pub(crate) fn accelerate_along(v: &mut Vec3, dir: Vec3, speed: f32, air: bool, amount: f32) -> bool {
        // The air cap limits the projected speed, never the acceleration budget.
        let target = if air && speed > 30.0 { 30.0 } else { speed };
        accelerate(v, dir, target - dot(*v, dir), amount)
    }

    #[cfg(any(feature = "sv_user_h2", feature = "sv_user_hw"))]
    pub(crate) fn set_model_facing(angles: &mut Vec3, pitch: f32, yaw: f32) {
        angles[0] = -pitch / 3.0;
        angles[1] = yaw;
    }

    // The player model banks four times as far as the view. H2 uses the previous
    // facing for the side vector; HW uses the facing from the current command.
    #[cfg(any(feature = "sv_user_h2", feature = "sv_user_hw"))]
    pub(crate) fn model_roll(angles: Vec3, velocity: Vec3, angle: f32, speed: f32) -> f32 {
        view_roll(angles, velocity, angle, speed) * 4.0
    }

    #[cfg(any(feature = "sv_user_h2", feature = "sv_user_hw"))]
    pub(crate) fn view_roll(angles: Vec3, velocity: Vec3, angle: f32, speed: f32) -> f32 {
        let (_, right) = axes(angles, None);
        let side = dot(velocity, right);
        let amount = if side.abs() < speed { side.abs() * angle / speed } else { angle };
        if side < 0.0 { -amount } else { amount }
    }

    #[cfg(any(feature = "sv_user_h2", feature = "pmove", feature = "sv_phys", feature = "chase"))]
    #[inline]
    pub(crate) fn advance(start: Vec3, scale: f32, delta: Vec3) -> Vec3 {
        core::array::from_fn(|i| start[i] + scale * delta[i])
    }

    // The caller supplies both the speed deficit and the acceleration budget:
    // H2 promotes its frame time to double; HW uses a float command duration.
    #[cfg(any(feature = "sv_user_h2", feature = "pmove"))]
    #[inline]
    pub(crate) fn accelerate(v: &mut Vec3, dir: Vec3, add: f32, amount: f32) -> bool {
        if add <= 0.0 {
            return false;
        }
        *v = advance(*v, if amount > add { add } else { amount }, dir);
        true
    }

    #[cfg(any(feature = "world_move", feature = "pmovetst"))]
    #[inline]
    pub(crate) fn rotation(angles: Vec3) -> impl Fn(Vec3) -> Vec3 {
        let (forward, right, up) = basis(angles);
        move |v| [dot(v, forward), -dot(v, right), dot(v, up)]
    }

    #[cfg(any(feature = "world_move", feature = "pmovetst"))]
    #[inline]
    pub(crate) fn local_segment(start: Vec3, end: Vec3, offset: Vec3, angles: Option<Vec3>) -> (Vec3, Vec3) {
        let from = core::array::from_fn(|i| start[i] - offset[i]);
        let to = core::array::from_fn(|i| end[i] - offset[i]);
        if let Some(angles) = angles {
            let rotate = rotation(angles);
            (rotate(from), rotate(to))
        } else {
            (from, to)
        }
    }

    #[cfg(any(feature = "world_move", feature = "pmovetst"))]
    #[inline]
    pub(crate) fn trace_angles(angles: Vec3) -> Option<Vec3> {
        angles.iter().any(|a| a.abs() > 1.0).then_some(angles)
    }

    #[cfg(any(feature = "sv_phys", feature = "pmove"))]
    #[inline]
    pub(crate) fn clip_component(input: f32, normal: f32, backoff: f32) -> f32 {
        let v = input - normal * backoff;
        // STOP_EPSILON is a double literal.
        if (v as f64).abs() < 0.1 { 0.0 } else { v }
    }

    // Both fly moves add at most one plane per bump. Four bumps cannot reach
    // the server C implementation's five-plane overflow guard.
    #[cfg(any(feature = "sv_phys", feature = "pmove"))]
    pub(crate) struct Slide {
        time_left: f32,
        planes: [Vec3; Self::BUMPS],
        count: usize,
    }

    #[cfg(any(feature = "sv_phys", feature = "pmove"))]
    impl Slide {
        pub(crate) const BUMPS: usize = 4;

        pub(crate) fn new(time: f32) -> Self {
            Self { time_left: time, planes: [[0.0; 3]; Self::BUMPS], count: 0 }
        }

        #[inline]
        pub(crate) fn endpoint(&self, origin: Vec3, velocity: Vec3) -> Vec3 {
            advance(origin, self.time_left, velocity)
        }

        #[inline]
        pub(crate) fn clip(&mut self, fraction: f32, normal: Vec3, original: Vec3, live: Option<&Vec3>) -> Option<Vec3> {
            // Only contacts at the same position constrain the next slide.
            if fraction > 0.0 {
                self.count = 0;
            }
            self.time_left -= self.time_left * fraction;
            self.planes[self.count] = normal;
            self.count += 1;
            slide_velocity(original, &self.planes[..self.count], live)
        }
    }

    // Try each plane without entering any other plane. At a two-plane crease,
    // SV_FlyMove projects the live velocity (possibly changed by an impact);
    // PM_FlyMove projects the last candidate. None means a dead stop (SV flag 7).
    #[cfg(any(feature = "sv_phys", feature = "pmove"))]
    fn slide_velocity(original: Vec3, planes: &[Vec3], live: Option<&Vec3>) -> Option<Vec3> {
        let mut velocity = [0.0; 3];
        for (i, &normal) in planes.iter().enumerate() {
            let backoff = dot(original, normal);
            velocity = core::array::from_fn(|j| clip_component(original[j], normal[j], backoff));
            if !planes.iter().enumerate().any(|(j, &n)| i != j && dot(velocity, n) < 0.0) {
                return Some(velocity);
            }
        }
        let [a, b] = planes else { return None };
        let dir = [
            a[1] * b[2] - a[2] * b[1],
            a[2] * b[0] - a[0] * b[2],
            a[0] * b[1] - a[1] * b[0],
        ];
        let d = dot(dir, *live.unwrap_or(&velocity));
        Some(dir.map(|x| x * d))
    }
}
