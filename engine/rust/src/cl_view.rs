// SPDX-License-Identifier: GPL-2.0-or-later
// Copyright (C) 1996-1997  Id Software, Inc.
// Copyright (C) 1997-1998  Raven Software Corp.
// Copyright (C) 2005-2012  O.Sezer <sezero@users.sourceforge.net>
// Copyright (C) 2026 Hexenwail contributors.
// View centering, movement roll and bob from hexen2/view.c and h2shared/mathlib.h.

use crate::{
    cl_init::lookspring, cl_motion::cl_forwardspeed, cl_storage::cl, client_static::cls,
    cvar::CvarC, host_frame::host_frametime,
};

#[no_mangle]
pub static mut v_centermove: CvarC = CvarC::new(c"v_centermove", c"0.15", 0);
#[no_mangle]
pub static mut v_centerspeed: CvarC = CvarC::new(c"v_centerspeed", c"500", 0);
#[no_mangle]
pub static mut v_centerrollspeed: CvarC = CvarC::new(c"v_centerrollspeed", c"125", 0);

#[no_mangle]
pub unsafe extern "C" fn V_ResetPitchDrift() {
    cl.no_drift = 0;
    cl.drift_move = 0.0;
}

#[no_mangle]
pub unsafe extern "C" fn V_StartPitchDrift() {
    // A manual look input wins over recentering in the same frame.
    if cl.last_stop != cl.time && (cl.no_drift != 0 || cl.pitch_velocity == 0.0) {
        cl.pitch_velocity = v_centerspeed.value;
        V_ResetPitchDrift();
    }
}

#[no_mangle]
pub unsafe extern "C" fn V_StopPitchDrift() {
    cl.last_stop = cl.time;
    cl.no_drift = 1;
    cl.pitch_velocity = 0.0;
}

fn center(angle: &mut f32, velocity: &mut f32, target: f32, speed: f32, dt: f64) {
    let delta = target - *angle;
    if delta == 0.0 {
        *velocity = 0.0;
        return;
    }
    // Travel uses the previous velocity. Equality stops on the next tick.
    let mut step = (dt * f64::from(*velocity)) as f32;
    *velocity = (f64::from(*velocity) + dt * f64::from(speed)) as f32;
    if step > delta.abs() {
        *velocity = 0.0;
        step = delta.abs();
    }
    if delta > 0.0 {
        *angle += step;
    } else if delta < 0.0 {
        *angle -= step;
    }
}

#[no_mangle]
pub unsafe extern "C" fn V_DriftView() {
    const FLY: f32 = 5.0;
    const NOCLIP: f32 = 8.0;
    if cl.vars.cameramode != 0 {
        return;
    }
    let dt = host_frametime;
    let frozen = cl.vars.movetype == NOCLIP || cls.demoplayback != 0;
    if frozen || cl.on_ground == 0 || cl.vars.movetype == FLY {
        cl.drift_move = 0.0;
        cl.pitch_velocity = 0.0;
    } else if cl.no_drift != 0 {
        if cl.cmd.forward.abs() < cl.vars.hasted * cl_forwardspeed.value - 10.0 {
            cl.drift_move = 0.0;
        } else {
            cl.drift_move = (f64::from(cl.drift_move) + dt) as f32;
        }
        if cl.drift_move > v_centermove.value && lookspring.integer != 0 {
            V_StartPitchDrift();
        }
    } else {
        center(
            &mut cl.view_angles[0],
            &mut *(&raw mut cl.pitch_velocity),
            cl.ideal_pitch,
            v_centerspeed.value,
            dt,
        );
    }
    if !frozen {
        center(
            &mut cl.view_angles[2],
            &mut *(&raw mut cl.roll_velocity),
            cl.ideal_roll,
            v_centerrollspeed.value,
            dt,
        );
    }
}

#[no_mangle]
pub unsafe extern "C" fn V_CalcRoll(angles: &[f32; 3], velocity: &[f32; 3]) -> f32 {
    use crate::player_h2::{cl_rollangle, cl_rollspeed};
    crate::movement::view_roll(*angles, *velocity, cl_rollangle.value, cl_rollspeed.value)
}

#[no_mangle]
pub unsafe extern "C" fn V_CalcBob(amount: f32, period: f32, up: f32) -> f32 {
    use core::f64::consts::PI;
    if cl.vars.movetype == 5.0 {
        return 1.0;
    }
    // Round the completed cycles and remainder to float as in view.c.
    let whole = (cl.time / f64::from(period)) as i32;
    let cycle = (cl.time - f64::from(whole as f32 * period)) as f32 / period;
    let angle = if cycle < up {
        PI * f64::from(cycle) / f64::from(up)
    } else {
        PI + PI * f64::from(cycle - up) / (1.0 - f64::from(up))
    } as f32;
    #[cfg(feature = "platform_web_soft")]
    let wave = {
        extern "C" {
            static sincos_tab: [f32; 4096];
        }
        let index = (f64::from(angle) * (0.5 / PI) * 2048.0) as i32;
        sincos_tab[(index as usize & 2047) * 2]
    };
    #[cfg(not(feature = "platform_web_soft"))]
    let wave = {
        extern "C" {
            fn sin(x: f64) -> f64;
        }
        sin(f64::from(angle)) as f32
    };
    // Jump velocity must not amplify the walking cycle.
    let [x, y, _] = cl.velocity;
    let bob = f64::from(crate::cl_stream::fast_sqrt(x * x + y * y) * amount);
    ((bob * 0.3 + bob * 0.7 * f64::from(wave)) as f32).clamp(-7.0, 4.0)
}
