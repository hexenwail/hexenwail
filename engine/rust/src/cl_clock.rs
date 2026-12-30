// SPDX-License-Identifier: GPL-2.0-or-later
// Copyright (C) 1996-1997  Id Software, Inc.
// Copyright (C) 1997-1998  Raven Software Corp.
// Copyright (C) 2026 Hexenwail contributors.
// Client sample histories and the HexenWorld receipt clock (#308, #567).

// Repeated H2 clientdata or HW kicks must not restart interpolation.
#[forbid(unsafe_code)]
pub(crate) fn push_punch(
    history: &mut [[f32; 3]; 2], next: [f32; 3], changed_at: &mut f64, now: f64,
) -> bool {
    if history[0] == next {
        return false;
    }
    *history = [next, history[0]];
    *changed_at = now;
    true
}

// HW kick messages and local decay both supply pitch only.
#[forbid(unsafe_code)]
pub(crate) fn set_pitch(
    history: &mut [[f32; 3]; 2], punch: &mut [f32; 3], changed_at: &mut f64, now: f64, pitch: f32,
) {
    let next = [pitch, 0.0, 0.0];
    if push_punch(history, next, changed_at, now) {
        *punch = next;
    }
}

#[forbid(unsafe_code)]
pub(crate) fn push_pose<T: Copy>(
    origins: &mut [T; 2], angles: &mut [T; 2], origin: T, angle: T, advance: bool, reset: bool,
) {
    // Both channels must interpolate from the same packet. A new slot
    // never interpolates from its previous occupant, even on a refresh.
    if reset {
        origins[1] = origin;
        angles[1] = angle;
    } else if advance {
        origins[1] = origins[0];
        angles[1] = angles[0];
    }
    origins[0] = origin;
    angles[0] = angle;
}

#[cfg(feature = "cl_entities_hw")]
mod hw {
    use super::push_pose;
    type Vec3 = [f32; 3];

    #[repr(C)]
    struct Clock {
        pending: i32,
        update_time: f64,
        server_time_offset: f64,
    }

    // C supplies disjoint initialized client fields for each call. No
    // pointer is retained and no engine callback runs during these borrows.
    #[no_mangle]
    extern "C" fn HWCL_ClockEntityUpdate(clock: &mut Clock, now: f64) {
        clock.pending = 1;
        clock.update_time = now;
    }

    #[no_mangle]
    extern "C" fn HWCL_ClockServerTime(clock: &mut Clock, server_time: f64, now: f64) {
        // Siege time is an offset, never a correction to the client clock.
        clock.server_time_offset = server_time - now;
    }

    #[no_mangle]
    extern "C" fn HWCL_ClockLatch(clock: &mut Clock, times: &mut [f64; 2]) -> i32 {
        if clock.pending == 0 {
            return 0;
        }
        clock.pending = 0;
        *times = [clock.update_time, times[0]];
        1
    }

    #[no_mangle]
    extern "C" fn HWCL_ClockPushPose(
        origins: &mut [Vec3; 2], angles: &mut [Vec3; 2],
        origin: &Vec3, angle: &Vec3, advance: i32, reset: i32,
    ) {
        push_pose(origins, angles, *origin, *angle, advance != 0, reset != 0);
    }

    #[no_mangle]
    extern "C" fn HWCL_ClockLerpFrac(now: f64, times: &[f64; 2], disabled: i32) -> f32 {
        // Draw one update behind. Unlike H2, never extrapolate or write
        // either clock back, even when the next packet arrives late.
        let mut interval = times[0] - times[1];
        if disabled != 0 || interval <= 0.0 {
            return 1.0;
        }
        if interval > 0.1 {
            interval = 0.1;
        }
        ((now - times[0]) / interval).clamp(0.0, 1.0) as f32
    }
}
