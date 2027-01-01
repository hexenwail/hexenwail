// SPDX-License-Identifier: GPL-2.0-or-later
// Copyright (C) 1996-1997  Id Software, Inc.
// Copyright (C) 1997-1998  Raven Software Corp.
// Copyright (C) 2026 Hexenwail contributors.
// Client sample histories, server and receipt clocks (#308, #567).

#[forbid(unsafe_code)]
pub(crate) fn push_time(times: &mut [f64; 2], latest: f64) {
    *times = [latest, times[0]];
}

// Catch up within 100 ms after a stall. Only H2 shortens the stored
// server-time window; HW keeps both receipt timestamps intact.
#[forbid(unsafe_code)]
fn lerp_tick(tick: f64, server_times: Option<&mut [f64; 2]>) -> f64 {
    const MAX_TICK: f64 = 0.1;
    if tick > MAX_TICK {
        if let Some(times) = server_times {
            times[1] = times[0] - MAX_TICK;
        }
        MAX_TICK
    } else {
        tick
    }
}

#[forbid(unsafe_code)]
pub(crate) fn h2_lerp(time: &mut f64, times: &mut [f64; 2], disabled: i32, timedemo: i32) -> f32 {
    // CL_LerpPoint stores both the measured and capped tick as float,
    // but compares against double constants and updates double clocks.
    let tick = (times[0] - times[1]) as f32;
    if tick == 0.0 || disabled != 0 || timedemo != 0 {
        *time = times[0];
        return 1.0;
    }
    let tick = lerp_tick(f64::from(tick), Some(times)) as f32;
    let frac = ((*time - times[1]) / f64::from(tick)) as f32;
    if f64::from(frac) < -0.01 { *time = times[1]; }
    if frac > 2.0 { *time = times[0] + f64::from(tick); }
    frac.clamp(0.0, 2.0)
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

// H2 clientdata, HW kick messages and recoil decay feed the same blend.
// Repeated samples must not restart its interpolation interval.
#[forbid(unsafe_code)]
pub(crate) fn record_punch(
    history: &mut [[f32; 3]; 2], changed: &mut f64, now: f64, next: [f32; 3],
) -> bool {
    if history[0] == next {
        return false;
    }
    *history = [next, history[0]];
    *changed = now;
    true
}

// HW kick messages and local decay both supply pitch only.
#[forbid(unsafe_code)]
pub(crate) fn set_pitch(
    history: &mut [[f32; 3]; 2], punch: &mut [f32; 3], changed_at: &mut f64, now: f64, pitch: f32,
) {
    let next = [pitch, 0.0, 0.0];
    if record_punch(history, changed_at, now, next) {
        *punch = next;
    }
}

#[repr(C)]
#[derive(Default)]
pub struct Clock {
    pub pending: i32,
    pub update_time: f64,
    pub server_time_offset: f64,
}

/// # Safety
/// Own the active MSG reader at the time sample and a disjoint client clock.
#[cfg(all(feature = "cl_parse_h2", any(feature = "cl_entities_hw", feature = "cl_hw_serverdata")))]
#[export_name = "HWCL_ReadServerTime"]
pub(crate) unsafe extern "C" fn read_server_time(clock: &mut Clock, now: f64) {
    // SAFETY: a short float yields zero and sets the reader's sticky error.
    let server_time = unsafe { crate::msg_io::MSG_ReadFloat() };
    // Siege resync changes only the offset, never the entity timebase.
    clock.server_time_offset = f64::from(server_time) - now;
}

#[cfg(feature = "cl_entities_hw")]
mod hw {
    use super::{lerp_tick, push_pose, push_time, Clock};
    use crate::{ClientStats, Vec3};

    #[no_mangle]
    extern "C" fn HWCL_LatchFrame(
        clock: &mut Clock, times: &mut [f64; 2], server_stats: &ClientStats, stats: &mut ClientStats,
    ) -> i32 {
        // Reliable stat changes need not coincide with an entity update.
        *stats = *server_stats;
        if clock.pending == 0 {
            return 0;
        }
        clock.pending = 0;
        push_time(times, clock.update_time);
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
        let interval = times[0] - times[1];
        if disabled != 0 || interval <= 0.0 {
            return 1.0;
        }
        ((now - times[0]) / lerp_tick(interval, None)).clamp(0.0, 1.0) as f32
    }
}
