// SPDX-License-Identifier: GPL-2.0-or-later
// Copyright (C) 1996-1997  Id Software, Inc.
// Copyright (C) 1997-1998  Raven Software Corp.
// Copyright (C) 2005-2012  O.Sezer <sezero@users.sourceforge.net>
// Copyright (C) 2026 Hexenwail contributors.
// View centering, movement roll and bob from hexen2/view.c and h2shared/mathlib.h.

use crate::{
    cl_init::lookspring,
    cl_motion::cl_forwardspeed,
    cl_storage::cl,
    client_static::cls,
    cvar::{CvarC, CVAR_ARCHIVE},
    host_frame::host_frametime,
    texteff::Blood,
};
// Bob and roll are archived Game Options sliders (#1268).
#[no_mangle]
pub static mut cl_bob: CvarC = CvarC::new(c"cl_bob", c"0.02", CVAR_ARCHIVE);
#[no_mangle]
pub static mut cl_bobcycle: CvarC = CvarC::new(c"cl_bobcycle", c"0.6", 0);
#[no_mangle]
pub static mut cl_bobup: CvarC = CvarC::new(c"cl_bobup", c"0.5", 0);
#[no_mangle]
pub static mut cl_rollspeed: CvarC = CvarC::new(c"cl_rollspeed", c"200", 0);
#[no_mangle]
pub static mut cl_rollangle: CvarC = CvarC::new(c"cl_rollangle", c"2.0", CVAR_ARCHIVE);
#[no_mangle]
pub static mut v_gunkick: CvarC = CvarC::new(c"v_gunkick", c"2", CVAR_ARCHIVE);
#[no_mangle]
pub static mut r_viewmodel_quake: CvarC = CvarC::new(c"r_viewmodel_quake", c"1", CVAR_ARCHIVE);

// Native full-screen fade and jsHexen2 countdown share time and alpha.
#[no_mangle]
pub static mut v_bloodscreen: Blood = Blood::RESET;
#[no_mangle]
pub static mut crosshair: CvarC = CvarC::new(c"crosshair", c"0", CVAR_ARCHIVE);
#[no_mangle]
pub static mut cl_crossx: CvarC = CvarC::new(c"cl_crossx", c"0", CVAR_ARCHIVE);
#[no_mangle]
pub static mut cl_crossy: CvarC = CvarC::new(c"cl_crossy", c"0", CVAR_ARCHIVE);
#[no_mangle]
pub static mut crosshaircolor: CvarC = CvarC::new(c"crosshaircolor", c"75", CVAR_ARCHIVE);
#[no_mangle]
pub static mut r_bloodscreen: CvarC = CvarC::new(c"r_bloodscreen", c"0", CVAR_ARCHIVE);
#[no_mangle]
pub static mut r_bloodscreen_time: CvarC = CvarC::new(c"r_bloodscreen_time", c"1", CVAR_ARCHIVE);
#[no_mangle]
pub static mut r_bloodscreen_alpha: CvarC = CvarC::new(c"r_bloodscreen_alpha", c"1", CVAR_ARCHIVE);
#[allow(non_upper_case_globals)]
static mut alias_bloodscr: CvarC = CvarC::new(c"bloodscr", c"0", 0);
#[allow(non_upper_case_globals)]
static mut alias_bloodscrtime: CvarC = CvarC::new(c"bloodscrtime", c"1", 0);
#[allow(non_upper_case_globals)]
static mut alias_bloodscralpha: CvarC = CvarC::new(c"bloodscralpha", c"1", 0);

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

unsafe fn drift_view() {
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
pub static mut v_kicktime: CvarC = CvarC::new(c"v_kicktime", c"0.5", 0);
#[no_mangle]
pub static mut v_kickroll: CvarC = CvarC::new(c"v_kickroll", c"0.6", 0);
#[no_mangle]
pub static mut v_kickpitch: CvarC = CvarC::new(c"v_kickpitch", c"0.6", 0);

static mut KICK_TIME: f32 = 0.0;
static mut KICK_ROLL: f32 = 0.0;
static mut KICK_PITCH: f32 = 0.0;
static mut STAIR_Z: f32 = 0.0;
static mut BLOOD_RNG: u32 = 0x2545_f491;

unsafe extern "C" fn color_shift() {
    extern "C" {
        fn atoi(value: *const core::ffi::c_char) -> i32;
    }
    crate::cl_palette::cshift_empty =
        core::array::from_fn(|i| atoi(crate::cmd::Cmd_Argv(i as i32 + 1)));
}

unsafe extern "C" fn bonus_flash() {
    cl.shifts[crate::cl_palette::BONUS] = [215, 186, 69, 50];
}

unsafe extern "C" fn dark_flash() {
    cl.shifts[crate::cl_palette::BONUS] = [0, 0, 0, 255];
}

unsafe extern "C" fn white_flash() {
    cl.shifts[crate::cl_palette::BONUS] = [255; 4];
}

#[no_mangle]
pub unsafe extern "C" fn V_Init() {
    use crate::cl_gun::{cl_gun_fovscale, cl_gun_x, cl_gun_y, cl_gun_z};
    use crate::cl_palette::{
        gl_cshiftpercent_bonus, gl_cshiftpercent_contents, gl_cshiftpercent_damage,
        gl_cshiftpercent_powerup, r_watercolor, v_contrast, v_gamma, V_InitGamma,
    };
    use crate::cmd::Cmd_AddCommand;
    use crate::cvar::{Cvar_RegisterAlias, Cvar_RegisterVariable};
    Cmd_AddCommand(c"v_cshift".as_ptr(), Some(color_shift));
    Cmd_AddCommand(c"bf".as_ptr(), Some(bonus_flash));
    Cmd_AddCommand(c"df".as_ptr(), Some(dark_flash));
    Cmd_AddCommand(c"wf".as_ptr(), Some(white_flash));
    Cmd_AddCommand(c"centerview".as_ptr(), Some(V_StartPitchDrift));

    // GL registers these with the renderer. Software blends in the palette.
    #[cfg(feature = "platform_web_soft")]
    {
        extern "C" {
            static mut gl_polyblend: CvarC;
            static mut gl_cshiftpercent: CvarC;
        }
        Cvar_RegisterVariable(&raw mut gl_polyblend);
        Cvar_RegisterVariable(&raw mut gl_cshiftpercent);
    }
    Cvar_RegisterVariable(&raw mut gl_cshiftpercent_contents);
    Cvar_RegisterVariable(&raw mut gl_cshiftpercent_damage);
    Cvar_RegisterVariable(&raw mut gl_cshiftpercent_bonus);
    Cvar_RegisterVariable(&raw mut gl_cshiftpercent_powerup);
    Cvar_RegisterVariable(&raw mut v_centermove);
    Cvar_RegisterVariable(&raw mut v_centerspeed);
    Cvar_RegisterVariable(&raw mut v_centerrollspeed);
    Cvar_RegisterVariable(&raw mut v_iyaw_cycle);
    Cvar_RegisterVariable(&raw mut v_iroll_cycle);
    Cvar_RegisterVariable(&raw mut v_ipitch_cycle);
    Cvar_RegisterVariable(&raw mut v_iyaw_level);
    Cvar_RegisterVariable(&raw mut v_iroll_level);
    Cvar_RegisterVariable(&raw mut v_ipitch_level);
    Cvar_RegisterVariable(&raw mut v_idlescale);
    Cvar_RegisterVariable(&raw mut v_gunkick);
    Cvar_RegisterVariable(&raw mut r_viewmodel_quake);
    Cvar_RegisterVariable(&raw mut cl_gun_fovscale);
    Cvar_RegisterVariable(&raw mut cl_gun_x);
    Cvar_RegisterVariable(&raw mut cl_gun_y);
    Cvar_RegisterVariable(&raw mut cl_gun_z);
    Cvar_RegisterVariable(&raw mut crosshair);
    Cvar_RegisterVariable(&raw mut cl_crossx);
    Cvar_RegisterVariable(&raw mut cl_crossy);
    Cvar_RegisterVariable(&raw mut crosshaircolor);
    Cvar_RegisterVariable(&raw mut r_bloodscreen);
    Cvar_RegisterVariable(&raw mut r_bloodscreen_time);
    Cvar_RegisterVariable(&raw mut r_bloodscreen_alpha);
    Cvar_RegisterAlias(&raw mut alias_bloodscr, &raw mut r_bloodscreen);
    Cvar_RegisterAlias(&raw mut alias_bloodscrtime, &raw mut r_bloodscreen_time);
    Cvar_RegisterAlias(&raw mut alias_bloodscralpha, &raw mut r_bloodscreen_alpha);
    v_bloodscreen = Blood::RESET;
    Cvar_RegisterVariable(&raw mut scr_ofsx);
    Cvar_RegisterVariable(&raw mut scr_ofsy);
    Cvar_RegisterVariable(&raw mut scr_ofsz);
    Cvar_RegisterVariable(&raw mut cl_rollspeed);
    Cvar_RegisterVariable(&raw mut cl_rollangle);
    Cvar_RegisterVariable(&raw mut cl_bob);
    Cvar_RegisterVariable(&raw mut cl_bobcycle);
    Cvar_RegisterVariable(&raw mut cl_bobup);
    Cvar_RegisterVariable(&raw mut v_kicktime);
    Cvar_RegisterVariable(&raw mut v_kickroll);
    Cvar_RegisterVariable(&raw mut v_kickpitch);
    Cvar_RegisterVariable(&raw mut v_gamma);
    Cvar_RegisterVariable(&raw mut v_contrast);
    Cvar_RegisterVariable(&raw mut r_watercolor);
    V_InitGamma(i32::from(!cfg!(feature = "platform_web_soft")));
}

#[cfg(feature = "cl_demo")]
pub(crate) const REWIND: [crate::cl_demo::Region; 6] = {
    use crate::cl_demo::region;
    [
        region(&raw mut KICK_TIME),
        region(&raw mut KICK_ROLL),
        region(&raw mut KICK_PITCH),
        region(&raw mut crate::cl_punch::v_punchangles),
        region(&raw mut crate::cl_palette::cshift_empty),
        region(&raw mut STAIR_Z),
    ]
};

#[no_mangle]
pub unsafe extern "C" fn V_ParseDamage() {
    use crate::{
        movement::{basis, dot},
        msg_io::{MSG_ReadByte, MSG_ReadCoord},
        texteff::{TextEff_BloodHit, TextEff_Rand},
    };
    extern "C" {
        fn IN_GPRumble(low: f32, high: f32, duration: u32);
    }
    let armor = MSG_ReadByte();
    let blood = MSG_ReadByte();
    let mut from: [f32; 3] = core::array::from_fn(|_| MSG_ReadCoord());
    let count = ((blood + armor) as f32 * 0.5).max(10.0);
    cl.face_anim_time = (cl.time + 0.2) as f32;
    // Always draw once, even with the overlay disabled. Never advance game RNG.
    let pick = TextEff_Rand(&mut *(&raw mut BLOOD_RNG)) >> 1;
    TextEff_BloodHit(
        &mut *(&raw mut v_bloodscreen),
        r_bloodscreen.integer,
        cl.time,
        armor,
        blood,
        r_bloodscreen_time.value,
        pick as i32,
    );
    let percent = ((cl.shifts[1][3] as f32 + 3.0 * count) as i32).clamp(0, 150);
    cl.shifts[1] = if armor > blood {
        [200, 100, 100, percent]
    } else if armor != 0 {
        [220, 50, 50, percent]
    } else {
        [255, 0, 0, percent]
    };
    let ent = &crate::cl_storage::cl_entities[cl.view_entity as usize];
    for (coord, origin) in from.iter_mut().zip(ent.origin) {
        *coord -= origin;
    }
    crate::cl_stream::direction(&mut from);
    let (forward, right, _) = basis(ent.angles);
    KICK_ROLL = count * dot(from, right) * v_kickroll.value;
    KICK_PITCH = count * dot(from, forward) * v_kickpitch.value;
    KICK_TIME = v_kicktime.value;
    let intensity = (count / 80.0).min(1.0);
    IN_GPRumble(intensity, intensity * 0.6, (100.0 + count * 2.0) as u32);
}

unsafe fn view_roll(angles: &mut [f32; 3], facing: [f32; 3]) {
    angles[2] +=
        crate::movement::view_roll(facing, cl.velocity, cl_rollangle.value, cl_rollspeed.value);
    if KICK_TIME > 0.0 {
        let weight = KICK_TIME / v_kicktime.value;
        angles[2] += weight * KICK_ROLL;
        angles[0] += weight * KICK_PITCH;
        KICK_TIME = (f64::from(KICK_TIME) - host_frametime) as f32;
    }
    if cl.vars.health <= 0.0 {
        angles[2] = 80.0;
    }
}

unsafe fn calc_bob(amount: f32, period: f32, up: f32) -> f32 {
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
    let wave = sine(angle);
    // Jump velocity must not amplify the walking cycle.
    let [x, y, _] = cl.velocity;
    let bob = f64::from(crate::cl_stream::fast_sqrt(x * x + y * y) * amount);
    ((bob * 0.3 + bob * 0.7 * f64::from(wave)) as f32).clamp(-7.0, 4.0)
}

#[no_mangle]
pub static mut scr_ofsx: CvarC = CvarC::new(c"scr_ofsx", c"0", 0);
#[no_mangle]
pub static mut scr_ofsy: CvarC = CvarC::new(c"scr_ofsy", c"0", 0);
#[no_mangle]
pub static mut scr_ofsz: CvarC = CvarC::new(c"scr_ofsz", c"0", 0);
#[no_mangle]
pub static mut v_iyaw_cycle: CvarC = CvarC::new(c"v_iyaw_cycle", c"2", 0);
#[no_mangle]
pub static mut v_iroll_cycle: CvarC = CvarC::new(c"v_iroll_cycle", c"0.5", 0);
#[no_mangle]
pub static mut v_ipitch_cycle: CvarC = CvarC::new(c"v_ipitch_cycle", c"1", 0);
#[no_mangle]
pub static mut v_iyaw_level: CvarC = CvarC::new(c"v_iyaw_level", c"0.3", 0);
#[no_mangle]
pub static mut v_iroll_level: CvarC = CvarC::new(c"v_iroll_level", c"0.1", 0);
#[no_mangle]
pub static mut v_ipitch_level: CvarC = CvarC::new(c"v_ipitch_level", c"0.3", 0);
#[no_mangle]
pub static mut v_idlescale: CvarC = CvarC::new(c"v_idlescale", c"0", 0);

unsafe fn sine(angle: f32) -> f32 {
    #[cfg(feature = "platform_web_soft")]
    let wave = {
        extern "C" {
            static sincos_tab: [f32; 4096];
        }
        let index = (f64::from(angle) * (0.5 / core::f64::consts::PI) * 2048.0) as i32;
        sincos_tab[(index as usize & 2047) * 2]
    };
    #[cfg(not(feature = "platform_web_soft"))]
    let wave = {
        extern "C" {
            fn sin(x: f64) -> f64;
        }
        sin(f64::from(angle)) as f32
    };
    wave
}

unsafe fn idle(scale: f32) -> [f32; 3] {
    if scale == 0.0 {
        return [0.0; 3];
    }
    let sway = |cycle: f32, level: f32| scale * sine((cl.time * f64::from(cycle)) as f32) * level;
    [
        sway(v_ipitch_cycle.value, v_ipitch_level.value),
        sway(v_iyaw_cycle.value, v_iyaw_level.value),
        sway(v_iroll_cycle.value, v_iroll_level.value),
    ]
}

#[no_mangle]
pub unsafe extern "C" fn V_RenderView() {
    use crate::cvar::Cvar_SetQuick;
    extern "C" {
        static con_forcedup: i32;
        static V_ViewOrigin: *mut [f32; 3];
        static V_ViewAngles: *mut [f32; 3];
        fn CL_Muzzle_ViewReady();
        fn R_PushDlights();
        fn R_RenderView();
    }
    // The loading plaque can leave the console down after disconnect. Never
    // submit the previous world to the driver in that interval (#204).
    if con_forcedup != 0 || cls.state != 2 {
        return;
    }
    if cl.max_clients > 1 {
        for offset in [&raw mut scr_ofsx, &raw mut scr_ofsy, &raw mut scr_ofsz] {
            Cvar_SetQuick(offset, c"0".as_ptr());
        }
    }
    if cl.intermission != 0 {
        intermission_view(&mut *V_ViewOrigin, &mut *V_ViewAngles);
    } else if cl.paused == 0 {
        calc_refdef(&mut *V_ViewOrigin, &mut *V_ViewAngles);
        CL_Muzzle_ViewReady();
    }
    // Pausing retains the current camera but must still draw the world.
    R_PushDlights();
    R_RenderView();
}

unsafe fn intermission_view(eye: &mut [f32; 3], angles: &mut [f32; 3]) {
    let ent = &crate::cl_storage::cl_entities[cl.view_entity as usize];
    *eye = ent.origin;
    eye[2] += cl.crouch;
    let sway = idle(1.0);
    *angles = core::array::from_fn(|i| ent.angles[i] + sway[i]);
    cl.view_model.model = core::ptr::null_mut();
}

// Raven's original weapon height is the default; zero selects Ironwail's
// fixed height. Fractional nonzero settings also enable the adjustment.
fn weapon_height(enabled: f32, size: i32) -> f32 {
    if enabled == 0.0 {
        return 0.0;
    }
    match size {
        80 => 0.5,
        90 | 110.. => 1.0,
        100 => 2.0,
        _ => 0.0,
    }
}

unsafe fn calc_refdef(eye: &mut [f32; 3], angles: &mut [f32; 3]) {
    extern "C" {
        static scr_viewsize: CvarC;
        static V_Colormap: *const *mut u8;
        #[cfg(feature = "platform_web_soft")]
        static mut globalcolormap: u8;
        #[cfg(feature = "cl_entities_hw")]
        fn HWCL_Active() -> i32;
        #[cfg(feature = "cl_entities_hw")]
        fn HWCL_ViewModelVisible() -> i32;
    }
    position_view(eye, angles);
    cl.view_model.origin[2] += weapon_height(r_viewmodel_quake.value, scr_viewsize.integer);
    // HW communicates death via PF_DEAD, not a zero weapon stat.
    #[cfg(feature = "cl_entities_hw")]
    let visible = HWCL_Active() == 0 || HWCL_ViewModelVisible() != 0;
    #[cfg(not(feature = "cl_entities_hw"))]
    let visible = true;
    let normal = *V_Colormap;
    #[cfg(feature = "platform_web_soft")]
    let shaded = &raw mut globalcolormap;
    #[cfg(not(feature = "platform_web_soft"))]
    let shaded = normal;
    finish_weapon(eye, visible, normal, shaded);
    crate::cl_punch::V_ApplyPunchAngle(angles, v_gunkick.value);
    if crate::chase::chase_active.integer != 0 {
        angles[0] = crate::chase::Chase_Update(
            crate::sv_model_h2::first_hull(cl.world),
            &*(&raw const cl.view_angles),
            eye,
        );
    }
}

unsafe fn position_view(eye: &mut [f32; 3], angles: &mut [f32; 3]) {
    drift_view();
    let ent = &mut crate::cl_storage::cl_entities[cl.view_entity as usize];
    ent.angles[0] = -cl.view_angles[0];
    ent.angles[1] = cl.view_angles[1];
    let origin = ent.origin;
    let facing = ent.angles;
    let bob = calc_bob(cl_bob.value, cl_bobcycle.value, cl_bobup.value);
    let step = (host_frametime * 150.0) as f32;
    if cl.crouch > cl.view_height {
        cl.crouch = (cl.crouch - step).max(cl.view_height);
    } else if cl.crouch < cl.view_height {
        cl.crouch = (cl.crouch + step).min(cl.view_height);
    }
    *eye = origin;
    eye[2] += cl.crouch + bob;
    *angles = cl.view_angles;
    view_roll(angles, facing);
    let sway = idle(v_idlescale.value);
    let (forward, right, vertical) = crate::movement::basis([-facing[0], facing[1], facing[2]]);
    let mut gun = origin;
    gun[2] += cl.crouch;
    for i in 0..3 {
        angles[i] += sway[i];
        // Bias off BSP planes before bounding the eye to the clipping hull.
        eye[i] += 1.0 / 32.0;
        eye[i] +=
            scr_ofsx.value * forward[i] + scr_ofsy.value * right[i] + scr_ofsz.value * vertical[i];
        let (min, max) = if i == 2 {
            (origin[i], origin[i] + 86.0)
        } else {
            (origin[i] - 14.0, origin[i] + 14.0)
        };
        if eye[i] < min {
            eye[i] = min;
        } else if eye[i] > max {
            eye[i] = max;
        }
        gun[i] = (f64::from(gun[i]) + f64::from(forward[i] * bob) * 0.4) as f32;
    }
    gun[2] += bob;
    cl.view_model.origin = gun;
    // Alias pitch is reversed; weapon roll starts at the input roll, not
    // the camera's movement or damage roll. Reuse the same idle sample.
    cl.view_model.angles = [
        -angles[0] - sway[0],
        angles[1] - sway[1],
        cl.view_angles[2] - sway[2],
    ];
}

unsafe fn finish_weapon(eye: &mut [f32; 3], visible: bool, normal: *mut u8, shaded: *mut u8) {
    const RESET_ANIM: i32 = 1 << 2;
    const POWER_MODE: i32 = 2;
    let player = &crate::cl_storage::cl_entities[cl.view_entity as usize];
    let model = if visible {
        let models = &*(&raw const cl.models);
        models
            .get(cl.stats[2] as usize)
            .copied()
            .unwrap_or(core::ptr::null_mut())
    } else {
        core::ptr::null_mut()
    };
    let view = &mut *(&raw mut cl.view_model);
    // The previous pose is local to its model. Never interpolate across a swap.
    if view.model != model {
        view.lerp_flags |= RESET_ANIM;
    }
    view.model = model;
    view.frame = cl.stats[5];
    view.colormap = if view.color_shade == 0 {
        normal
    } else {
        shaded
    };
    view.drawflags = (view.drawflags & 248)
        | if player.drawflags & 7 == POWER_MODE {
            POWER_MODE
        } else {
            0
        };

    // The camera and weapon must climb together. Limit the lag to 12 units
    // even on a teleport, and snap on descent or when leaving the ground.
    let z = player.origin[2];
    if cl.on_ground != 0 && z > STAIR_Z {
        STAIR_Z = (STAIR_Z + (host_frametime as f32).max(0.0) * 80.0).min(z);
        if z - STAIR_Z > 12.0 {
            STAIR_Z = z - 12.0;
        }
        eye[2] += STAIR_Z - z;
        view.origin[2] += STAIR_Z - z;
    } else {
        STAIR_Z = z;
    }
}
