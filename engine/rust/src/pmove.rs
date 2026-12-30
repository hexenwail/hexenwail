// SPDX-License-Identifier: GPL-2.0-or-later
//
// HexenWorld player movement, from engine/hexenworld/shared/pmove.c
// and engine/h2shared/sv_phys.c.
// Client serverdata from engine/hexen2/cl_hw.c, frozen in pmove/tests/serverdata.c.
// Copyright (C) 1996-1997  Id Software, Inc.
// Copyright (C) 1997-1998  Raven Software Corp.
// Copyright (C) 2026 Hexenwail contributors.
//
// Both prediction and hwsv run one command at a time. Work directly on the
// live pmove, without borrowing the whole block mutably: collision queries
// read its crouch flag and physents during the move.

#![deny(unsafe_op_in_unsafe_fn)]

use core::ffi::c_int;
use core::mem::{align_of, offset_of, size_of};

use crate::mathlib::Vec3;
#[cfg(feature = "sv_user_hw")]
pub(super) use crate::pmovetst::MAX_PHYSENTS;
pub(super) use crate::pmovetst::pmove;
use crate::pmovetst::{
    layout, player_mins, PmTrace,
    PM_InitBoxHull, PM_PlayerMove, PM_PointContents, PM_TestPlayerPosition,
};

#[repr(C)]
pub(super) struct MoveVars {
    gravity: f32,
    stopspeed: f32,
    pub(super) maxspeed: f32,
    spectatormaxspeed: f32,
    accelerate: f32,
    airaccelerate: f32,
    wateraccelerate: f32,
    friction: f32,
    waterfriction: f32,
    pub(super) entgravity: f32,
}

// The isolated collision replay links the original pmove.c instead. Keep the
// engine's bounds writable: callers change them when switching player hulls.
#[cfg(feature = "engine_storage")]
pub(super) mod storage {
    use super::{c_int, MoveVars, Vec3};
    use crate::pmovetst::PlayerMoveState;

    // SAFETY: playermove_t contains only numbers, arrays and nullable model pointers.
    #[no_mangle]
    pub(crate) static mut pmove: PlayerMoveState = unsafe { core::mem::zeroed() };
    // SAFETY: all movevars_t fields are floats, for which zero is valid.
    #[no_mangle]
    pub(crate) static mut movevars: MoveVars = unsafe { core::mem::zeroed() };
    #[no_mangle]
    pub(crate) static mut onground: c_int = 0;
    #[no_mangle]
    pub(crate) static mut waterlevel: c_int = 0;
    #[no_mangle]
    pub(crate) static mut watertype: c_int = 0;
    #[no_mangle]
    pub(crate) static mut player_mins: Vec3 = [-16.0, -16.0, 0.0];
    #[no_mangle]
    pub(crate) static mut player_maxs: Vec3 = [16.0, 16.0, 56.0];
    #[no_mangle]
    pub(crate) static mut player_maxs_crouch: Vec3 = [16.0, 16.0, 28.0];
    #[no_mangle]
    pub(crate) static mut beast_mins: Vec3 = [-48.0, -48.0, 0.0];
    #[no_mangle]
    pub(crate) static mut beast_maxs: Vec3 = [48.0, 48.0, 100.0];
}

#[cfg(feature = "engine_storage")]
pub(super) use storage::{movevars, onground, waterlevel, watertype};
#[cfg(not(feature = "engine_storage"))]
extern "C" {
    pub(super) static mut movevars: MoveVars;
    pub(super) static mut onground: c_int;
    pub(super) static mut waterlevel: c_int;
    pub(super) static mut watertype: c_int;
}

extern "C" {
    pub(super) static mut realtime: f64;
}

/// The outer parser handles msg_badread, including partially read records.
///
/// # Safety
/// The engine thread must own the message reader and movement settings.
#[cfg(feature = "cl_hw_serverdata")]
pub(super) unsafe fn read_movevars(present: bool) {
    use crate::msg_io::MSG_ReadFloat;

    // SAFETY: the parser owns a live message cursor for each ordered read.
    let vars = prediction::serverdata(present, || unsafe { MSG_ReadFloat() });
    // SAFETY: signon owns the prediction settings during the reset.
    unsafe { movevars = vars };
}

/// Apply a live override. A truncated float still writes zero and sets msg_badread.
///
/// # Safety
/// The client thread owns the message reader and prediction settings and
/// dispatches only HW_SVC_MAXSPEED or HW_SVC_ENTGRAVITY here.
#[cfg(feature = "cl_hw_serverdata")]
#[no_mangle]
pub unsafe extern "C" fn HWCL_ReadMoveVar(service: c_int) {
    use crate::msg_io::MSG_ReadFloat;

    // SAFETY: the caller grants exclusive access to the cursor and movevars.
    unsafe {
        match service {
            49 => movevars.maxspeed = MSG_ReadFloat(),
            50 => movevars.entgravity = MSG_ReadFloat(),
            _ => unreachable!(),
        }
    }
}

/// Snapshot cvars at map spawn, not on each replay. Per-player gravity is
/// applied later and must not survive a server restart.
///
/// # Safety
/// Run exclusively on the engine thread at map spawn with live server cvars.
#[cfg(feature = "sv_user_hw")]
#[no_mangle]
pub unsafe extern "C" fn SV_SetMoveVars() {
    use crate::cvar::CvarC;
    extern "C" {
        static sv_gravity: CvarC;
        static sv_stopspeed: CvarC;
        static sv_maxspeed: CvarC;
        static sv_spectatormaxspeed: CvarC;
        static sv_accelerate: CvarC;
        static sv_airaccelerate: CvarC;
        static sv_wateraccelerate: CvarC;
        static sv_friction: CvarC;
        static sv_waterfriction: CvarC;
    }
    // SAFETY: the engine thread has initialized these cvars and keeps them
    // stable while the map's movement settings are collected.
    let vars = unsafe {
        MoveVars {
            gravity: sv_gravity.value,
            stopspeed: sv_stopspeed.value,
            maxspeed: sv_maxspeed.value,
            spectatormaxspeed: sv_spectatormaxspeed.value,
            accelerate: sv_accelerate.value,
            airaccelerate: sv_airaccelerate.value,
            wateraccelerate: sv_wateraccelerate.value,
            friction: sv_friction.value,
            waterfriction: sv_waterfriction.value,
            entgravity: 1.0,
        }
    };
    // SAFETY: no prediction or player command runs during this map reset.
    unsafe { movevars = vars };
}

/// # Safety
/// Run on the engine thread with no prediction queries in progress.
#[no_mangle]
pub unsafe extern "C" fn Pmove_Init() {
    // SAFETY: the caller grants exclusive access to prediction scratch storage.
    unsafe { PM_InitBoxHull() };
}

// Borrow only command outputs. The collision queries continue to read the
// disjoint physents and crouch flag from the live playermove_t.
struct Command<'a, T, C, V> {
    origin: &'a mut Vec3,
    angles: &'a mut Vec3,
    velocity: &'a mut Vec3,
    oldbuttons: &'a mut c_int,
    waterjumptime: &'a mut f32,
    cmd: &'a mut crate::msg_io::UsercmdC,
    numtouch: &'a mut c_int,
    touchindex: &'a mut [c_int],
    onground: &'a mut c_int,
    waterlevel: &'a mut c_int,
    watertype: &'a mut c_int,
    movevars: &'a MoveVars,
    teleport_time: f32,
    dead: c_int,
    spectator: c_int,
    hasted: f32,
    movetype: c_int,
    crouched: c_int,
    realtime: f64,
    mins_z: f32,
    trace: T,
    contents: C,
    valid: V,
}

/// # Safety
/// Run one command exclusively on the engine thread with initialized movement
/// state, bounds and movevars. For a moving non-spectator, the PM_PlayerMove
/// and PM_PointContents requirements must hold for the whole command. Neither
/// collision nor diagnostics may re-enter movement or access command outputs.
#[no_mangle]
pub unsafe extern "C" fn PlayerMove() {
    // SAFETY: these synchronous queries use local triples, the initialized box
    // and the caller's stable physents. None accesses the projected outputs.
    let trace = |start: Vec3, end: Vec3| unsafe { PM_PlayerMove(start.as_ptr(), end.as_ptr()) };
    // SAFETY: physent zero supplies the world BSP for this local point.
    let contents = |point: Vec3| unsafe { PM_PointContents(point.as_ptr()) };
    // SAFETY: the same sweep requirements apply to each local nudge candidate.
    let valid = |point: Vec3| unsafe { PM_TestPlayerPosition(point.as_ptr()) != 0 };

    // SAFETY: the caller grants the command exclusive access to these distinct
    // output fields and stable read access to the remaining input values.
    let mut command = unsafe {
        let state = &raw mut pmove;
        Command {
            origin: &mut (*state).origin,
            angles: &mut (*state).angles,
            velocity: &mut (*state).velocity,
            oldbuttons: &mut (*state).oldbuttons,
            waterjumptime: &mut (*state).waterjumptime,
            cmd: &mut (*state).cmd,
            numtouch: &mut (*state).numtouch,
            touchindex: &mut (*state).touchindex,
            onground: &mut *(&raw mut onground),
            waterlevel: &mut *(&raw mut waterlevel),
            watertype: &mut *(&raw mut watertype),
            movevars: &*(&raw const movevars),
            teleport_time: (*state).teleport_time,
            dead: (*state).dead,
            spectator: (*state).spectator,
            hasted: (*state).hasted,
            movetype: (*state).movetype,
            crouched: (*state).crouched,
            realtime,
            mins_z: player_mins[2],
            trace,
            contents,
            valid,
        }
    };
    command.run();
}

#[forbid(unsafe_code)]
mod prediction {
    use super::{c_int, Command, PmTrace, Vec3};
    #[cfg(feature = "cl_hw_serverdata")]
    use super::MoveVars;
    use crate::c_cast::cvt_c;
    use crate::movement::{
        self, advance, basis, dot, length_f32, normalize, wish_velocity, Slide, GROUND_NORMAL_Z, STEP_SIZE,
    };
    use crate::movement::water::{self, Probe};
    use crate::world_trace::{CONTENTS_EMPTY, CONTENTS_SOLID, CONTENTS_WATER};

    const MOVETYPE_NONE: c_int = 0;
    const MOVETYPE_FLY: c_int = 5;
    const CONTENTS_SLIME: c_int = -4;
    const BUTTON_JUMP: c_int = 2;

    #[cfg(feature = "cl_hw_serverdata")]
    pub(super) fn serverdata(present: bool, mut read: impl FnMut() -> f32) -> MoveVars {
        if !present {
            // Protocol 24: reset prediction to hwsv defaults on every signon,
            // but leave the server's cleared per-player overrides alone.
            return MoveVars {
                gravity: 800.0,
                stopspeed: 100.0,
                maxspeed: 360.0,
                spectatormaxspeed: 500.0,
                accelerate: 10.0,
                airaccelerate: 0.7,
                wateraccelerate: 10.0,
                friction: 4.0,
                waterfriction: 1.0,
                entgravity: 1.0,
            };
        }
        // SV_New_f writes these in movevars_t field order.
        MoveVars {
            gravity: read(),
            stopspeed: read(),
            maxspeed: read(),
            spectatormaxspeed: read(),
            accelerate: read(),
            airaccelerate: read(),
            wateraccelerate: read(),
            friction: read(),
            waterfriction: read(),
            entgravity: read(),
        }
    }

    #[inline]
    fn trapped(hit: &PmTrace) -> bool {
        hit.startsolid != 0 || hit.allsolid != 0
    }

    #[derive(Clone, Copy, PartialEq)]
    enum Accel {
        Normal,
        Air,
        Water,
        Spectator,
    }

    #[inline]
    fn capped(speed: f32, limit: f32) -> f32 {
        if speed > limit { limit } else { speed }
    }

    impl<T, C, V> Command<'_, T, C, V>
    where
        T: Fn(Vec3, Vec3) -> PmTrace,
        C: Fn(Vec3) -> c_int,
        V: Fn(Vec3) -> bool,
    {
        #[inline]
        fn touch(&mut self, ent: c_int) {
            // Keep duplicates, including contacts from both attempts at a step.
            self.touchindex[*self.numtouch as usize] = ent;
            *self.numtouch += 1;
        }

        // PM_FlyMove: the collision slide shared by all non-spectator movement.
        fn slide_move(&mut self, dt: f32) {
            let original = *self.velocity;
            let mut slide = Slide::new(dt);
            for _ in 0..Slide::BUMPS {
                let end = slide.endpoint(*self.origin, *self.velocity);
                let hit = (self.trace)(*self.origin, end);
                if trapped(&hit) {
                    *self.velocity = [0.0; 3];
                    return;
                }
                if hit.fraction > 0.0 {
                    *self.origin = hit.endpos;
                }
                if hit.fraction == 1.0 {
                    break;
                }
                self.touch(hit.ent);
                *self.velocity = slide.clip(hit.fraction, hit.plane.normal, original, None).unwrap_or([0.0; 3]);
                if dot(*self.velocity, original) <= 0.0 {
                    *self.velocity = [0.0; 3];
                    break;
                }
            }
            if *self.waterjumptime != 0.0 {
                *self.velocity = original;
            }
        }

        fn ground_move(&mut self, dt: f32) {
            self.velocity[2] = 0.0;
            if self.velocity[0] == 0.0 && self.velocity[1] == 0.0 {
                return;
            }
            let start = *self.origin;
            let velocity = *self.velocity;
            let dest = [start[0] + velocity[0] * dt, start[1] + velocity[1] * dt, start[2]];
            let hit = (self.trace)(start, dest);
            if hit.fraction == 1.0 {
                *self.origin = hit.endpos;
                return;
            }

            // Compare a plain slide with a step up, slide and press back down.
            self.slide_move(dt);
            let down = *self.origin;
            let down_velocity = *self.velocity;
            *self.origin = start;
            *self.velocity = velocity;
            let mut above = start;
            above[2] += STEP_SIZE;
            let hit = (self.trace)(start, above);
            if !trapped(&hit) {
                *self.origin = hit.endpos;
            }
            self.slide_move(dt);
            let mut below = *self.origin;
            below[2] -= STEP_SIZE;
            let hit = (self.trace)(*self.origin, below);
            let distance_squared = |p: Vec3| {
                let x = p[0] - start[0];
                let y = p[1] - start[1];
                x * x + y * y
            };
            let up = if trapped(&hit) { *self.origin } else { hit.endpos };
            if (hit.plane.normal[2] as f64) < GROUND_NORMAL_Z || distance_squared(down) > distance_squared(up) {
                *self.origin = down;
                *self.velocity = down_velocity;
            } else {
                *self.origin = up;
                self.velocity[2] = down_velocity[2];
            }
        }

        fn friction(&mut self, dt: f32) {
            let spectator = self.spectator != 0;
            if !spectator && *self.waterjumptime != 0.0 {
                return;
            }
            let speed = length_f32(*self.velocity);
            if speed < 1.0 {
                self.velocity[0] = 0.0;
                self.velocity[1] = 0.0;
                if spectator {
                    self.velocity[2] = 0.0;
                }
                return;
            }
            let mut drop = 0.0;
            if spectator || *self.onground != -1 || self.movetype == MOVETYPE_FLY {
                let control = if speed < self.movevars.stopspeed { self.movevars.stopspeed } else { speed };
                let mut friction = self.movevars.friction;
                if spectator {
                    friction = (friction as f64 * 1.5) as f32;
                }
                drop += control * friction * dt;
            }
            if !spectator && *self.waterlevel != 0 {
                drop += speed * self.movevars.waterfriction * *self.waterlevel as f32 * dt;
            }
            movement::apply_friction(self.velocity, speed, speed - drop);
        }

        // The spectator also skips position integration when no speed can be added.
        fn accelerate(&mut self, dir: Vec3, speed: f32, dt: f32, mode: Accel) -> bool {
            if mode != Accel::Spectator && (self.dead != 0 || *self.waterjumptime != 0.0) {
                return false;
            }
            let target = if mode == Accel::Air { movement::air_target(speed) } else { speed };
            let add = target - dot(*self.velocity, dir);
            // PM_AirAccelerate uses accelerate (not airaccelerate), the uncapped
            // speed and a different multiply order from PM_Accelerate.
            let amount = match mode {
                Accel::Air => self.movevars.accelerate * speed * dt,
                Accel::Water => self.movevars.wateraccelerate * dt * speed,
                _ => self.movevars.accelerate * dt * speed,
            };
            movement::accelerate(self.velocity, dir, add, amount)
        }

        // Clamp each input separately so strafe running works.
        #[inline]
        fn command_axis(&self, input: i16, limit: f32, divisor: f32) -> f32 {
            let mut value = input as f32;
            if value.abs() > limit {
                value = if value < 0.0 { -limit } else { limit };
            }
            value / divisor * self.movevars.maxspeed
        }

        fn water_move(&mut self, dt: f32, forward: Vec3, right: Vec3) {
            let limit = self.movevars.maxspeed * self.hasted;
            let crouched = self.crouched != 0;
            let divisor = if crouched { 600.0 } else { 400.0 };
            let f = self.command_axis(self.cmd.forwardmove, limit, divisor);
            let s = self.command_axis(self.cmd.sidemove, limit, divisor);
            let mut dir = wish_velocity(forward, right, f, s);
            let idle = self.cmd.forwardmove == 0 && self.cmd.sidemove == 0 && self.cmd.upmove == 0;
            if idle && crouched {
                dir[2] -= 120.0;
            } else if idle || crouched {
                dir[2] -= 60.0;
            } else {
                dir[2] += self.cmd.upmove as f32;
            }
            let speed = capped(normalize(&mut dir), limit);
            let speed = capped((speed as f64 * 0.7) as f32, limit);
            self.accelerate(dir, speed, dt, Accel::Water);

            let dest = advance(*self.origin, dt, *self.velocity);
            let mut above = dest;
            above[2] += STEP_SIZE + 1.0;
            let hit = (self.trace)(above, dest);
            if trapped(&hit) {
                self.slide_move(dt);
            } else {
                *self.origin = hit.endpos;
            }
        }

        fn air_move(&mut self, dt: f32, mut forward: Vec3, mut right: Vec3) {
            let (f, s) = if (self.teleport_time as f64) < self.realtime {
                (self.cmd.forwardmove, self.cmd.sidemove)
            } else {
                (0, 0)
            };
            let haste = self.hasted;
            let limit = self.movevars.maxspeed * haste;
            let f = self.command_axis(f, limit, 400.0);
            let s = self.command_axis(s, limit, 400.0);
            forward[2] = 0.0;
            right[2] = 0.0;
            normalize(&mut forward);
            normalize(&mut right);
            let mut dir = [0.0; 3];
            for i in 0..2 {
                dir[i] = forward[i] * f * haste + right[i] * s * haste;
            }
            let speed = capped(normalize(&mut dir), limit);
            if *self.onground != -1 {
                self.velocity[2] = 0.0;
                self.accelerate(dir, speed, dt, Accel::Normal);
                self.ground_move(dt);
            } else {
                self.accelerate(dir, speed, dt, Accel::Air);
                self.slide_move(dt);
                self.velocity[2] -= self.movevars.entgravity * self.movevars.gravity * dt;
            }
        }

        // Ring of flight: clamp the three axes, not the combined wish speed.
        fn flying_move(&mut self, dt: f32, mut forward: Vec3, mut right: Vec3, mut up: Vec3) {
            let limit = self.movevars.maxspeed * self.hasted;
            let f = self.command_axis(self.cmd.forwardmove, limit, 400.0);
            let s = self.command_axis(self.cmd.sidemove, limit, 400.0);
            let u = self.command_axis(self.cmd.upmove, limit, 400.0);
            normalize(&mut forward);
            normalize(&mut right);
            normalize(&mut up);
            let wish = wish_velocity(forward, right, f, s);
            let mut dir = core::array::from_fn(|i| wish[i] + up[i] * u);
            let speed = normalize(&mut dir);
            self.accelerate(dir, speed, dt, Accel::Normal);
            self.slide_move(dt);
        }

        fn categorize_position(&mut self) {
            let mut point = *self.origin;
            point[2] -= 1.0;
            if self.velocity[2] > 180.0 {
                *self.onground = -1;
            } else {
                let hit = (self.trace)(*self.origin, point);
                *self.onground = if (hit.plane.normal[2] as f64) < GROUND_NORMAL_Z { -1 } else { hit.ent };
                if *self.onground != -1 {
                    *self.waterjumptime = 0.0;
                    if !trapped(&hit) {
                        *self.origin = hit.endpos;
                    }
                }
                if hit.ent > 0 {
                    self.touch(hit.ent);
                }
            }

            // Keep the pre-trace horizontal coordinates, but sample the new height.
            (*self.waterlevel, *self.watertype) = water::depth(|probe| {
                match probe {
                    Probe::Feet => point[2] = self.origin[2] + self.mins_z + 1.0,
                    Probe::Waist => point[2] += 26.0,
                    Probe::Eyes => point[2] += 22.0,
                }
                (self.contents)(point)
            });
        }

        fn jump_button(&mut self, dt: f32) {
            if self.dead != 0 {
                *self.oldbuttons |= BUTTON_JUMP;
            } else if *self.waterjumptime != 0.0 {
                *self.waterjumptime -= dt;
                if *self.waterjumptime < 0.0 {
                    *self.waterjumptime = 0.0;
                }
            } else if *self.waterlevel >= 2 {
                *self.onground = -1;
                self.velocity[2] = match *self.watertype {
                    CONTENTS_WATER => 100.0,
                    CONTENTS_SLIME => 80.0,
                    _ => 50.0,
                };
            } else if *self.onground != -1 && *self.oldbuttons & BUTTON_JUMP == 0 {
                *self.onground = -1;
                self.velocity[2] += 270.0;
                *self.oldbuttons |= BUTTON_JUMP;
            }
        }

        fn check_water_jump(&mut self, forward: Vec3) {
            if *self.waterjumptime != 0.0 || self.velocity[2] < -180.0 {
                return;
            }
            let mut flat = [forward[0], forward[1], 0.0];
            normalize(&mut flat);
            let mut spot = advance(*self.origin, 24.0, flat);
            spot[2] += 32.0;
            if (self.contents)(spot) != CONTENTS_SOLID {
                return;
            }
            spot[2] += 24.0;
            if (self.contents)(spot) == CONTENTS_EMPTY {
                *self.velocity = [forward[0] * 200.0, forward[1] * 200.0, 275.0];
                *self.waterjumptime = 2.0;
                *self.oldbuttons |= BUTTON_JUMP;
            }
        }

        fn nudge_position(&mut self) {
            let base = *self.origin;
            let mut point = base.map(|x| cvt_c(x * 8.0) as f32 * 0.125);
            point[2] = (point[2] as f64 + 0.124) as f32;
            if (self.valid)(point) {
                *self.origin = point;
                return;
            }
            // Retry around the unquantized position in the original z/x/y order.
            for z in [-0.125, 0.0, 0.125] {
                for x in [-0.125, 0.0, 0.125] {
                    for y in [-0.125, 0.0, 0.125] {
                        point = [base[0] + x, base[1] + y, base[2] + z];
                        if (self.valid)(point) {
                            *self.origin = point;
                            return;
                        }
                    }
                }
            }
        }

        fn spectator_move(&mut self, dt: f32, mut forward: Vec3, mut right: Vec3) {
            self.friction(dt);
            let f = self.cmd.forwardmove as f32;
            let s = self.cmd.sidemove as f32;
            normalize(&mut forward);
            normalize(&mut right);
            let mut dir = wish_velocity(forward, right, f, s);
            dir[2] += self.cmd.upmove as f32;
            let speed = capped(normalize(&mut dir), self.movevars.spectatormaxspeed);
            if self.accelerate(dir, speed, dt, Accel::Spectator) {
                *self.origin = advance(*self.origin, dt, *self.velocity);
            }
        }

        pub(super) fn run(&mut self) {
            let dt = (self.cmd.msec as f64 * 0.001) as f32;
            *self.numtouch = 0;
            if self.movetype == MOVETYPE_NONE {
                *self.oldbuttons = 0;
                self.cmd.buttons = 0;
                return;
            }

            // The basis uses the incoming angles, before copying the command angles.
            let (forward, right, up) = basis(*self.angles);
            if self.spectator != 0 {
                self.spectator_move(dt, forward, right);
                return;
            }

            self.nudge_position();
            *self.angles = self.cmd.angles;
            self.categorize_position();
            if *self.waterlevel == 1 {
                self.check_water_jump(forward);
            }
            if self.velocity[2] < 0.0 && *self.waterjumptime != 0.0 {
                *self.waterjumptime = 0.0;
            }
            if self.cmd.buttons as c_int & BUTTON_JUMP != 0 {
                self.jump_button(dt);
            } else {
                *self.oldbuttons &= !BUTTON_JUMP;
            }
            self.friction(dt);
            if *self.waterlevel >= 2 {
                self.water_move(dt, forward, right);
            } else if self.movetype == MOVETYPE_FLY {
                self.flying_move(dt, forward, right, up);
            } else {
                self.air_move(dt, forward, right);
            }
            self.categorize_position();
        }
    }
}

layout!(MoveVars, PMMoveVars_sizeof, PMMoveVars_alignof,
    gravity => PMMoveVars_offsetof_gravity, stopspeed => PMMoveVars_offsetof_stopspeed,
    maxspeed => PMMoveVars_offsetof_maxspeed, spectatormaxspeed => PMMoveVars_offsetof_spectatormaxspeed,
    accelerate => PMMoveVars_offsetof_accelerate, airaccelerate => PMMoveVars_offsetof_airaccelerate,
    wateraccelerate => PMMoveVars_offsetof_wateraccelerate, friction => PMMoveVars_offsetof_friction,
    waterfriction => PMMoveVars_offsetof_waterfriction, entgravity => PMMoveVars_offsetof_entgravity);
