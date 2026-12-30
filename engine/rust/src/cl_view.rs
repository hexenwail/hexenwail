// SPDX-License-Identifier: GPL-2.0-or-later
// Copyright (C) 1996-1997  Id Software, Inc.
// Copyright (C) 1997-1998  Raven Software Corp.
// Copyright (C) 2005-2012  O.Sezer <sezero@users.sourceforge.net>
// Copyright (C) 2026 Hexenwail contributors.
// View centering, movement roll and bob from hexen2/view.c and h2shared/mathlib.h.

#![deny(unsafe_op_in_unsafe_fn)]

use crate::{
    cl_init::lookspring,
    cl_motion::cl_forwardspeed,
    cl_storage::{cl, cl_entities, ClientState, RenderEntity},
    client_static::cls,
    cvar::{CvarC, CVAR_ARCHIVE},
    host_frame::host_frametime,
    texteff::Blood,
};

type Vec3 = [f32; 3];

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

/// # Safety
/// The client thread must exclusively own the pitch drift fields.
#[no_mangle]
pub unsafe extern "C" fn V_ResetPitchDrift() {
    // SAFETY: Both fields are distinct and owned by this client update.
    let (stopped, moved) = unsafe { (&mut *(&raw mut cl.no_drift), &mut *(&raw mut cl.drift_move)) };
    *stopped = 0;
    *moved = 0.0;
}

/// # Safety
/// Run on the client thread with exclusive client state and live view cvars.
#[no_mangle]
pub unsafe extern "C" fn V_StartPitchDrift() {
    // SAFETY: The drift calculation is synchronous and makes no callbacks.
    let (state, speed) = unsafe { (&mut *(&raw mut cl), v_centerspeed.value) };
    start_pitch(state, speed);
}

#[forbid(unsafe_code)]
fn start_pitch(state: &mut ClientState, speed: f32) {
    // A manual look input wins over recentering in the same frame.
    if state.last_stop != state.time && (state.no_drift != 0 || state.pitch_velocity == 0.0) {
        state.pitch_velocity = speed;
        state.no_drift = 0;
        state.drift_move = 0.0;
    }
}

/// # Safety
/// The client thread must own the clock and have exclusive drift fields.
#[no_mangle]
pub unsafe extern "C" fn V_StopPitchDrift() {
    // SAFETY: No other client update can change the clock or pitch drift.
    let (last, stopped, velocity, time) = unsafe {
        (&mut *(&raw mut cl.last_stop), &mut *(&raw mut cl.no_drift),
         &mut *(&raw mut cl.pitch_velocity), cl.time)
    };
    *last = time;
    *stopped = 1;
    *velocity = 0.0;
}

#[forbid(unsafe_code)]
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

struct Drift {
    demo: bool,
    spring: bool,
    forward_speed: f32,
    delay: f32,
    pitch_speed: f32,
    roll_speed: f32,
}

#[forbid(unsafe_code)]
fn drift_view(state: &mut ClientState, controls: Drift, dt: f64) {
    const FLY: f32 = 5.0;
    const NOCLIP: f32 = 8.0;
    if state.vars.cameramode != 0 {
        return;
    }
    let frozen = state.vars.movetype == NOCLIP || controls.demo;
    if frozen || state.on_ground == 0 || state.vars.movetype == FLY {
        state.drift_move = 0.0;
        state.pitch_velocity = 0.0;
    } else if state.no_drift != 0 {
        if state.cmd.forward.abs() < state.vars.hasted * controls.forward_speed - 10.0 {
            state.drift_move = 0.0;
        } else {
            state.drift_move = (f64::from(state.drift_move) + dt) as f32;
        }
        if state.drift_move > controls.delay && controls.spring {
            start_pitch(state, controls.pitch_speed);
        }
    } else {
        center(
            &mut state.view_angles[0],
            &mut state.pitch_velocity,
            state.ideal_pitch,
            controls.pitch_speed,
            dt,
        );
    }
    if !frozen {
        center(
            &mut state.view_angles[2],
            &mut state.roll_velocity,
            state.ideal_roll,
            controls.roll_speed,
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

/// # Safety
/// Called by the client command dispatcher with live argument strings and
/// exclusive ownership of the palette's empty shift.
unsafe extern "C" fn color_shift() {
    extern "C" {
        fn atoi(value: *const core::ffi::c_char) -> i32;
    }
    let shift = core::array::from_fn(|i| {
        // SAFETY: Cmd_Argv returns a live C string (empty for missing args);
        // consume it immediately before looking up the next component.
        unsafe { atoi(crate::cmd::Cmd_Argv(i as i32 + 1)) }
    });
    // SAFETY: Command dispatch owns the palette, with no argument borrows left.
    unsafe { crate::cl_palette::cshift_empty = shift };
}

/// # Safety
/// The client command thread must own the bonus palette slot.
unsafe extern "C" fn bonus_flash() {
    // SAFETY: This callback exclusively updates the fixed bonus slot.
    let slot = unsafe { &mut cl.shifts[crate::cl_palette::BONUS] };
    *slot = [215, 186, 69, 50];
}

/// # Safety
/// The client command thread must own the bonus palette slot.
unsafe extern "C" fn dark_flash() {
    // SAFETY: This callback exclusively updates the fixed bonus slot.
    let slot = unsafe { &mut cl.shifts[crate::cl_palette::BONUS] };
    *slot = [0, 0, 0, 255];
}

/// # Safety
/// The client command thread must own the bonus palette slot.
unsafe extern "C" fn white_flash() {
    // SAFETY: This callback exclusively updates the fixed bonus slot.
    let slot = unsafe { &mut cl.shifts[crate::cl_palette::BONUS] };
    *slot = [255; 4];
}

/// # Safety
/// Run once on the client thread with command, cvar and palette storage
/// initialized and exclusive access to the view registrations.
#[no_mangle]
pub unsafe extern "C" fn V_Init() {
    use crate::cl_gun::{cl_gun_fovscale, cl_gun_x, cl_gun_y, cl_gun_z};
    use crate::cl_palette::{
        gl_cshiftpercent_bonus, gl_cshiftpercent_contents, gl_cshiftpercent_damage,
        gl_cshiftpercent_powerup, r_watercolor, v_contrast, v_gamma, V_InitGamma,
    };
    use crate::cmd::Cmd_AddCommand;
    use crate::cvar::{Cvar_RegisterAlias, Cvar_RegisterVariable};
    // SAFETY: Names and handlers are permanent. The command dispatcher
    // invokes them on this same client thread.
    unsafe {
        Cmd_AddCommand(c"v_cshift".as_ptr(), Some(color_shift));
        Cmd_AddCommand(c"bf".as_ptr(), Some(bonus_flash));
        Cmd_AddCommand(c"df".as_ptr(), Some(dark_flash));
        Cmd_AddCommand(c"wf".as_ptr(), Some(white_flash));
        Cmd_AddCommand(c"centerview".as_ptr(), Some(V_StartPitchDrift));
    }

    // GL registers these with the renderer. Software blends in the palette.
    #[cfg(feature = "platform_web_soft")]
    // SAFETY: The software client owns these two permanent cvar records.
    unsafe {
        Cvar_RegisterVariable(&raw mut crate::cl_palette::V_SoftBlend);
        Cvar_RegisterVariable(&raw mut crate::cl_palette::V_SoftPercent);
    }
    // SAFETY: These palette and centering cvars are distinct, permanent
    // records registered once during client startup.
    unsafe {
        Cvar_RegisterVariable(&raw mut gl_cshiftpercent_contents);
        Cvar_RegisterVariable(&raw mut gl_cshiftpercent_damage);
        Cvar_RegisterVariable(&raw mut gl_cshiftpercent_bonus);
        Cvar_RegisterVariable(&raw mut gl_cshiftpercent_powerup);
        Cvar_RegisterVariable(&raw mut v_centermove);
        Cvar_RegisterVariable(&raw mut v_centerspeed);
        Cvar_RegisterVariable(&raw mut v_centerrollspeed);
    }
    // SAFETY: The idle and recoil controls likewise have permanent storage.
    unsafe {
        Cvar_RegisterVariable(&raw mut v_iyaw_cycle);
        Cvar_RegisterVariable(&raw mut v_iroll_cycle);
        Cvar_RegisterVariable(&raw mut v_ipitch_cycle);
        Cvar_RegisterVariable(&raw mut v_iyaw_level);
        Cvar_RegisterVariable(&raw mut v_iroll_level);
        Cvar_RegisterVariable(&raw mut v_ipitch_level);
        Cvar_RegisterVariable(&raw mut v_idlescale);
        Cvar_RegisterVariable(&raw mut v_gunkick);
    }
    // SAFETY: Gun and crosshair controls have permanent storage, as do the
    // overlay targets that must be registered before publishing their aliases.
    unsafe {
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
    }
    // SAFETY: Each permanent alias is distinct from its registered target.
    unsafe {
        Cvar_RegisterAlias(&raw mut alias_bloodscr, &raw mut r_bloodscreen);
        Cvar_RegisterAlias(&raw mut alias_bloodscrtime, &raw mut r_bloodscreen_time);
        Cvar_RegisterAlias(&raw mut alias_bloodscralpha, &raw mut r_bloodscreen_alpha);
    }
    // SAFETY: No render or damage update runs during startup.
    unsafe { v_bloodscreen = Blood::RESET };
    // SAFETY: The registry retains the addresses of these static view controls.
    unsafe {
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
    }
    // SAFETY: These permanent palette records precede gamma setup.
    unsafe {
        Cvar_RegisterVariable(&raw mut v_gamma);
        Cvar_RegisterVariable(&raw mut v_contrast);
        Cvar_RegisterVariable(&raw mut r_watercolor);
    }
    // SAFETY: Gamma controls are now registered for the selected renderer.
    unsafe { V_InitGamma(i32::from(!cfg!(feature = "platform_web_soft"))) };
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

/// # Safety
/// The client thread must exclusively own the selected message reader,
/// its stable, initialized buffer (through cursize), and the client and
/// view state. The input backend must be ready to accept rumble events.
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
    // SAFETY: Only these two byte and three checked coordinate reads use
    // the selected message. Leave truncation reporting to the shared reader.
    let (armor, blood, mut from): (_, _, Vec3) = unsafe {
        (MSG_ReadByte(), MSG_ReadByte(), core::array::from_fn(|_| MSG_ReadCoord()))
    };
    let count = ((blood + armor) as f32 * 0.5).max(10.0);
    // SAFETY: Damage processing owns the local clock, overlay and private
    // random state. Neither text effect retains the supplied references.
    let (time, rng, overlay, enabled, duration) = unsafe {
        (cl.time, &mut *(&raw mut BLOOD_RNG), &mut *(&raw mut v_bloodscreen),
         r_bloodscreen.integer, r_bloodscreen_time.value)
    };
    // SAFETY: The face timer is separate from the overlay and random state.
    unsafe { cl.face_anim_time = (time + 0.2) as f32 };
    // Always draw once, even with the overlay disabled. Never advance game RNG.
    let pick = TextEff_Rand(rng) >> 1;
    TextEff_BloodHit(overlay, enabled, time, armor, blood, duration, pick as i32);
    // SAFETY: The damage slot is exclusive until its new tint is installed.
    let shift = unsafe { &mut cl.shifts[1] };
    *shift = damage_shift(shift[3], armor, blood, count);

    // SAFETY: Only sample a checked entity slot. No borrow of the entity
    // pool or client survives the input backend callback.
    let player = unsafe {
        (&*(&raw const cl_entities)).get(cl.view_entity as usize).map(|ent| (ent.origin, ent.angles))
    };
    if let Some((origin, angles)) = player {
        for (coord, start) in from.iter_mut().zip(origin) {
            *coord -= start;
        }
        crate::cl_stream::direction(&mut from);
        let (forward, right, _) = basis(angles);
        let roll = count * dot(from, right);
        let pitch = count * dot(from, forward);
        // SAFETY: Client damage and the rewind snapshot never overlap.
        unsafe {
            KICK_ROLL = roll * v_kickroll.value;
            KICK_PITCH = pitch * v_kickpitch.value;
            KICK_TIME = v_kicktime.value;
        }
    }
    let intensity = (count / 80.0).min(1.0);
    // SAFETY: Only scalar arguments enter the initialized input backend.
    unsafe { IN_GPRumble(intensity, intensity * 0.6, (100.0 + count * 2.0) as u32) };
}

#[forbid(unsafe_code)]
fn damage_shift(previous: i32, armor: i32, blood: i32, count: f32) -> [i32; 4] {
    let percent = ((previous as f32 + 3.0 * count) as i32).clamp(0, 150);
    if armor > blood {
        [200, 100, 100, percent]
    } else if armor != 0 {
        [220, 50, 50, percent]
    } else {
        [255, 0, 0, percent]
    }
}

struct Roll {
    angle: f32,
    speed: f32,
    duration: f32,
    roll: f32,
    pitch: f32,
}

#[forbid(unsafe_code)]
fn view_roll(
    state: &ClientState, angles: &mut Vec3, facing: Vec3, controls: Roll, remaining: &mut f32, dt: f64,
) {
    angles[2] += crate::movement::view_roll(facing, state.velocity, controls.angle, controls.speed);
    if *remaining > 0.0 {
        let weight = *remaining / controls.duration;
        angles[2] += weight * controls.roll;
        angles[0] += weight * controls.pitch;
        *remaining = (f64::from(*remaining) - dt) as f32;
    }
    if state.vars.health <= 0.0 {
        angles[2] = 80.0;
    }
}

#[forbid(unsafe_code)]
fn calc_bob(state: &ClientState, amount: f32, period: f32, up: f32) -> f32 {
    use core::f64::consts::PI;
    if state.vars.movetype == 5.0 {
        return 1.0;
    }
    // Round the completed cycles and remainder to float as in view.c.
    let whole = (state.time / f64::from(period)) as i32;
    let cycle = (state.time - f64::from(whole as f32 * period)) as f32 / period;
    let angle = if cycle < up {
        PI * f64::from(cycle) / f64::from(up)
    } else {
        PI + PI * f64::from(cycle - up) / (1.0 - f64::from(up))
    } as f32;
    let wave = sine(angle);
    // Jump velocity must not amplify the walking cycle.
    let [x, y, _] = state.velocity;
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

fn sine(angle: f32) -> f32 {
    #[cfg(feature = "platform_web_soft")]
    let wave = {
        extern "C" {
            static sincos_tab: [f32; 4096];
        }
        let index = (f64::from(angle) * (0.5 / core::f64::consts::PI) * 2048.0) as i32;
        // SAFETY: The software renderer links mathlib's immutable 4096-entry
        // table. Masking before doubling bounds the sine index to 0..=4094.
        unsafe { sincos_tab[(index as usize & 2047) * 2] }
    };
    #[cfg(not(feature = "platform_web_soft"))]
    let wave = {
        extern "C" {
            fn sin(x: f64) -> f64;
        }
        // SAFETY: libm accepts every double, including non-finite angles.
        unsafe { sin(f64::from(angle)) as f32 }
    };
    wave
}

/// # Safety
/// Read on the client thread with initialized idle controls.
unsafe fn idle(time: f64, scale: f32) -> Vec3 {
    if scale == 0.0 {
        return [0.0; 3];
    }
    // SAFETY: No cvar is retained across the trigonometric calculation.
    let controls = unsafe {
        [
            (v_ipitch_cycle.value, v_ipitch_level.value),
            (v_iyaw_cycle.value, v_iyaw_level.value),
            (v_iroll_cycle.value, v_iroll_level.value),
        ]
    };
    controls.map(|(cycle, level)| scale * sine((time * f64::from(cycle)) as f32) * level)
}

/// # Safety
/// Run on the client/render thread with exclusive client, renderer and
/// entity state. When drawing, the world, its BSP hull, colormap slot and
/// distinct writable refdef triples must be live for the frame.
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
    // SAFETY: The console and connection flags are live even before signon.
    if unsafe { con_forcedup != 0 || cls.state != 2 } {
        return;
    }
    // SAFETY: Connection state is owned by the client thread.
    if unsafe { cl.max_clients > 1 } {
        for offset in [&raw mut scr_ofsx, &raw mut scr_ofsy, &raw mut scr_ofsz] {
            // SAFETY: Each registered control is permanent. Cvar callbacks
            // run before acquiring any client or refdef references.
            unsafe { Cvar_SetQuick(offset, c"0".as_ptr()) };
        }
    }
    // SAFETY: Read the current presentation mode after the cvar callbacks.
    let (intermission, paused) = unsafe { (cl.intermission != 0, cl.paused != 0) };
    if intermission || !paused {
        // SAFETY: The live world and client fields belong to this render pass.
        let Some((eye, angles)) = (unsafe { calc_refdef(intermission) }) else { return };
        // SAFETY: Publish both local triples to the distinct renderer slots
        // before allowing the muzzle system or renderer to inspect them.
        unsafe {
            *V_ViewOrigin = eye;
            *V_ViewAngles = angles;
        }
        if !intermission {
            // SAFETY: The live view and view model have both been published.
            unsafe { CL_Muzzle_ViewReady() };
        }
    }
    // Pausing retains the current camera but must still draw the world.
    // SAFETY: No client or refdef reference crosses renderer callbacks.
    unsafe {
        R_PushDlights();
        R_RenderView();
    }
}

#[forbid(unsafe_code)]
fn intermission_view(state: &mut ClientState, ent: &RenderEntity, sway: Vec3) -> (Vec3, Vec3) {
    let mut eye = ent.origin;
    eye[2] += state.crouch;
    let angles = core::array::from_fn(|i| ent.angles[i] + sway[i]);
    state.view_model.model = core::ptr::null_mut();
    (eye, angles)
}

// Raven's original weapon height is the default; zero selects Ironwail's
// fixed height. Fractional nonzero settings also enable the adjustment.
#[forbid(unsafe_code)]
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

/// # Safety
/// The client thread must own the client and entity pools exclusively.
/// All view controls, the colormap slot and the current world's point hull
/// must be initialized and stable throughout the calculation.
unsafe fn calc_refdef(intermission: bool) -> Option<(Vec3, Vec3)> {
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
    // SAFETY: Client state and the entity pool are distinct static objects.
    // Bound the server-selected view slot before consuming it in either mode.
    let (state, entities) = unsafe { (&mut *(&raw mut cl), &mut *(&raw mut cl_entities)) };
    let ent = entities.get_mut(state.view_entity as usize)?;
    if intermission {
        // SAFETY: Idle reads only the independent view controls.
        let sway = unsafe { idle(state.time, 1.0) };
        return Some(intermission_view(state, ent, sway));
    }
    // SAFETY: These scalar controls are disjoint from client and entity state.
    let (dt, drift) = unsafe {
        (host_frametime, Drift {
            demo: cls.demoplayback != 0,
            spring: lookspring.integer != 0,
            forward_speed: cl_forwardspeed.value,
            delay: v_centermove.value,
            pitch_speed: v_centerspeed.value,
            roll_speed: v_centerrollspeed.value,
        })
    };
    drift_view(state, drift, dt);
    // SAFETY: The client thread owns the roll controls and private kick timer.
    let (roll, remaining) = unsafe {
        (Roll {
            angle: cl_rollangle.value,
            speed: cl_rollspeed.value,
            duration: v_kicktime.value,
            roll: KICK_ROLL,
            pitch: KICK_PITCH,
        }, &mut *(&raw mut KICK_TIME))
    };
    // SAFETY: Bob, offsets and idle controls have no client-state aliases.
    let (amount, period, up, offsets, sway) = unsafe {
        (cl_bob.value, cl_bobcycle.value, cl_bobup.value,
         [scr_ofsx.value, scr_ofsy.value, scr_ofsz.value], idle(state.time, v_idlescale.value))
    };
    let bob = calc_bob(state, amount, period, up);
    let (mut eye, mut angles) = position_view(state, ent, dt, bob, roll, remaining, sway, offsets);
    let (z, drawflags) = (ent.origin[2], ent.drawflags);
    // SAFETY: Positioning has released the client and entity pool. Apply
    // the registered control once before the HexenWorld visibility query.
    unsafe {
        cl.view_model.origin[2] += weapon_height(r_viewmodel_quake.value, scr_viewsize.integer);
    }
    // HW communicates death via PF_DEAD, not a zero weapon stat.
    #[cfg(feature = "cl_entities_hw")]
    // SAFETY: The client thread owns HW state and has released all view borrows.
    let visible = unsafe { HWCL_Active() == 0 || HWCL_ViewModelVisible() != 0 };
    #[cfg(not(feature = "cl_entities_hw"))]
    let visible = true;
    // SAFETY: V_Colormap points to the renderer's live vid.colormap slot.
    let normal = unsafe { *V_Colormap };
    #[cfg(feature = "platform_web_soft")]
    let shaded = &raw mut globalcolormap;
    #[cfg(not(feature = "platform_web_soft"))]
    let shaded = normal;
    // SAFETY: Reacquire client state only for the callback-free weapon update.
    // Stair history is a disjoint static owned by the same frame.
    let (state, stair) = unsafe { (&mut *(&raw mut cl), &mut *(&raw mut STAIR_Z)) };
    finish_weapon(state, visible, normal, shaded, drawflags);
    climb(&mut eye, &mut state.view_model.origin, stair, z, state.on_ground != 0, dt);
    // SAFETY: Angles are local; no client borrow crosses the punch calculation.
    unsafe { crate::cl_punch::V_ApplyPunchAngle(&mut angles, v_gunkick.value) };
    // SAFETY: The client thread owns chase mode and the live world model.
    if unsafe { crate::chase::chase_active.integer != 0 } {
        // SAFETY: The installed model has the renderer's expected layout
        // and a stable first hull. Only local triples enter the hull walk.
        let (world, aim) = unsafe { (crate::sv_model_h2::first_hull(cl.world), cl.view_angles) };
        // SAFETY: The loaded hull and its planes remain live through both traces.
        angles[0] = unsafe { crate::chase::Chase_Update(world, &aim, &mut eye) };
    }
    Some((eye, angles))
}

#[forbid(unsafe_code)]
fn position_view(
    state: &mut ClientState, ent: &mut RenderEntity, dt: f64, bob: f32, roll: Roll,
    remaining: &mut f32, sway: Vec3, [x, y, z]: Vec3,
) -> (Vec3, Vec3) {
    ent.angles[0] = -state.view_angles[0];
    ent.angles[1] = state.view_angles[1];
    let origin = ent.origin;
    let facing = ent.angles;
    let step = (dt * 150.0) as f32;
    if state.crouch > state.view_height {
        state.crouch = (state.crouch - step).max(state.view_height);
    } else if state.crouch < state.view_height {
        state.crouch = (state.crouch + step).min(state.view_height);
    }
    let mut eye = origin;
    eye[2] += state.crouch + bob;
    let mut angles = state.view_angles;
    view_roll(state, &mut angles, facing, roll, remaining, dt);
    let (forward, right, vertical) = crate::movement::basis([-facing[0], facing[1], facing[2]]);
    let mut gun = origin;
    gun[2] += state.crouch;
    for i in 0..3 {
        angles[i] += sway[i];
        // Bias off BSP planes before bounding the eye to the clipping hull.
        eye[i] += 1.0 / 32.0;
        eye[i] += x * forward[i] + y * right[i] + z * vertical[i];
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
    state.view_model.origin = gun;
    // Alias pitch is reversed; weapon roll starts at the input roll, not
    // the camera's movement or damage roll. Reuse the same idle sample.
    state.view_model.angles = [
        -angles[0] - sway[0],
        angles[1] - sway[1],
        state.view_angles[2] - sway[2],
    ];
    (eye, angles)
}

#[forbid(unsafe_code)]
fn finish_weapon(
    state: &mut ClientState, visible: bool, normal: *mut u8, shaded: *mut u8, drawflags: i32,
) {
    const RESET_ANIM: i32 = 1 << 2;
    const POWER_MODE: i32 = 2;
    let model = if visible {
        state.models
            .get(state.stats[2] as usize)
            .copied()
            .unwrap_or(core::ptr::null_mut())
    } else {
        core::ptr::null_mut()
    };
    let view = &mut state.view_model;
    // The previous pose is local to its model. Never interpolate across a swap.
    if view.model != model {
        view.lerp_flags |= RESET_ANIM;
    }
    view.model = model;
    view.frame = state.stats[5];
    view.colormap = if view.color_shade == 0 {
        normal
    } else {
        shaded
    };
    view.drawflags = (view.drawflags & 248)
        | if drawflags & 7 == POWER_MODE {
            POWER_MODE
        } else {
            0
        };
}

#[forbid(unsafe_code)]
fn climb(eye: &mut Vec3, gun: &mut Vec3, stair: &mut f32, z: f32, grounded: bool, dt: f64) {
    // The camera and weapon must climb together. Limit the lag to 12 units
    // even on a teleport, and snap on descent or when leaving the ground.
    if grounded && z > *stair {
        *stair = (*stair + (dt as f32).max(0.0) * 80.0).min(z);
        if z - *stair > 12.0 {
            *stair = z - 12.0;
        }
        eye[2] += *stair - z;
        gun[2] += *stair - z;
    } else {
        *stair = z;
    }
}
