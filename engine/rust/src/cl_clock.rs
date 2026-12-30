// SPDX-License-Identifier: GPL-2.0-or-later
// Copyright (C) 1996-1997  Id Software, Inc.
// Copyright (C) 1997-1998  Raven Software Corp.
// Copyright (C) 2026 Hexenwail contributors.
// Client sample histories and the HexenWorld receipt clock (#308, #567).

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

#[cfg(feature = "cl_entities_hw")]
mod hw {
    use super::{push_pose, Clock};
    type Vec3 = [f32; 3];

    /// # Safety
    /// On the client thread, own the selected MSG reader as for `MSG_ReadChar`
    /// at the server-time payload. Supply one initialized, exclusive clock
    /// disjoint from the packet and reader state for the call.
    #[cfg(feature = "cl_parse_h2")]
    #[no_mangle]
    unsafe extern "C" fn HWCL_ReadServerTime(clock: &mut Clock, now: f64) {
        // SAFETY: The exclusive reader bounds the float without callbacks;
        // on truncation it returns zero and leaves the sticky error for C.
        let server_time = unsafe { crate::msg_io::MSG_ReadFloat() };
        // Siege resync changes only the offset, never the entity timebase.
        clock.server_time_offset = f64::from(server_time) - now;
    }

    #[no_mangle]
    extern "C" fn HWCL_LatchFrame(
        clock: &mut Clock, times: &mut [f64; 2], server_stats: &[i32; 32], stats: &mut [i32; 32],
    ) -> i32 {
        // Reliable stat changes need not coincide with an entity update.
        *stats = *server_stats;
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
