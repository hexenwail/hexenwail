// SPDX-License-Identifier: GPL-2.0-or-later
// Hexen II button state from hexen2/cl_input.c.
// Quake is a trademark of Id Software, Inc., (c) 1996 Id Software, Inc.
// All rights reserved.
// Copyright (C) 1996-1997  Id Software, Inc.
// Copyright (C) 1997-1998  Raven Software Corp.
// Copyright (C) 2026 Hexenwail contributors.

use crate::cvar::CvarC;
#[cfg(feature = "cmd")]
use crate::cmd::{Cmd_AddCommand, Cmd_Argc, Cmd_Argv};
#[cfg(feature = "cvar")]
use crate::cvar::Cvar_SetQuick;
#[cfg(not(feature = "cmd"))]
extern "C" {
    fn Cmd_Argv(index: i32) -> *const c_char;
    fn Cmd_Argc() -> i32;
    fn Cmd_AddCommand(name: *const c_char, callback: Option<unsafe extern "C" fn()>);
}
#[cfg(not(feature = "cvar"))]
extern "C" {
    fn Cvar_SetQuick(var: *mut CvarC, value: *const c_char);
}
use core::ffi::c_char;

extern "C" {
    fn atoi(text: *const c_char) -> i32;
    fn CON_Printf(flags: u32, format: *const c_char, ...);
    fn Key_GetDest() -> i32;
    fn V_StartPitchDrift();
    fn CL_Muzzle_Attack();
    static mut freelook: CvarC;
    static mut lookspring: CvarC;
    static mut cl_mwheelpitch: CvarC;
    #[cfg(not(feature = "engine_storage"))]
    pub(crate) static cl_wheel_pitch: *mut f32;
}

#[cfg(feature = "engine_storage")]
pub(crate) const cl_wheel_pitch: *mut f32 = unsafe { &raw mut crate::cl_storage::cl.wheel_pitch };

const DOWN: i32 = 1;
const PRESS: i32 = 2;
const RELEASE: i32 = 4;

#[repr(C)]
pub struct Button {
    keys: [i32; 2],
    pub(crate) state: i32,
}

impl Button {
    const EMPTY: Self = Self { keys: [0; 2], state: 0 };

    // Two bindings can hold the same action. Only the first press and
    // final release produce edges. A bare console release unsticks both.
    unsafe fn press(&mut self) {
        let arg = Cmd_Argv(1);
        let key = if *arg == 0 { -1 } else { atoi(arg) };
        if self.keys.contains(&key) { return; }
        if self.keys[0] == 0 {
            self.keys[0] = key;
        } else if self.keys[1] == 0 {
            self.keys[1] = key;
        } else {
            CON_Printf(0, c"Three keys down for a button!\n".as_ptr());
            return;
        }
        if self.state & DOWN == 0 { self.state |= DOWN | PRESS; }
    }

    unsafe fn release(&mut self) {
        let arg = Cmd_Argv(1);
        if *arg == 0 {
            self.keys = [0; 2];
            self.state = RELEASE;
            return;
        }
        let key = atoi(arg);
        if self.keys[0] == key {
            self.keys[0] = 0;
        } else if self.keys[1] == key {
            self.keys[1] = 0;
        } else {
            return; // release passed through a menu
        }
        if self.keys == [0; 2] && self.state & DOWN != 0 {
            self.state = (self.state & !DOWN) | RELEASE;
        }
    }
}

macro_rules! buttons {
    ($($name:ident),*) => { $(
        #[no_mangle]
        pub static mut $name: Button = Button::EMPTY;
    )* };
}
buttons!(in_mlook, in_klook, in_strafe, in_speed, in_up, in_down, in_left, in_right,
         in_forward, in_back, in_lookup, in_lookdown, in_moveleft, in_moveright);
static mut ATTACK: Button = Button::EMPTY;
static mut JUMP: Button = Button::EMPTY;
static mut CROUCH: Button = Button::EMPTY;
static mut USE: Button = Button::EMPTY;
static mut PLAQUE: Button = Button::EMPTY;
#[no_mangle]
pub static mut info_up: i32 = 0;
#[no_mangle]
pub static mut in_impulse: i32 = 0;

pub(crate) unsafe fn key_state(button: *mut Button) -> f32 {
    let state = (*button).state;
    (*button).state &= DOWN;
    match state & (DOWN | PRESS | RELEASE) {
        1 => 1.0,  // held throughout
        3 => 0.5,  // pressed and held
        6 => 0.25, // tapped
        7 => 0.75, // released and pressed again
        _ => 0.0,
    }
}

// HW keeps unsent press edges across choked packets. The muzzle fires at
// sampling time, never again when a delayed tap finally reaches the wire.
#[no_mangle]
pub unsafe extern "C" fn CL_GetButtonBits(edges: *mut i32) -> i32 {
    let mut bits = 0;
    let mut pressed = 0;
    if ATTACK.state & (DOWN | PRESS) != 0 {
        bits |= 1;
        CL_Muzzle_Attack();
    }
    if ATTACK.state & PRESS != 0 { pressed |= 1; }
    ATTACK.state &= !PRESS;
    if JUMP.state & (DOWN | PRESS) != 0 { bits |= 2; }
    if JUMP.state & PRESS != 0 { pressed |= 2; }
    JUMP.state &= !PRESS;
    if CROUCH.state & DOWN != 0 { bits |= 4; }
    if !edges.is_null() { *edges = pressed; }
    bits
}

#[no_mangle]
pub unsafe extern "C" fn CL_GetImpulse() -> i32 {
    let value = in_impulse;
    in_impulse = 0;
    value
}

#[no_mangle]
pub unsafe extern "C" fn CL_MouseLookActive() -> i32 {
    (in_mlook.state & DOWN != 0 || freelook.integer != 0) as i32
}

// Old configs persist a bare +mlook. Migrate that to the archived cvar
// instead of latching a key the options menu cannot release.
unsafe extern "C" fn mouse_down() {
    if *Cmd_Argv(1) == 0 {
        Cvar_SetQuick(&raw mut freelook, c"1".as_ptr());
    } else {
        (*(&raw mut in_mlook)).press();
    }
}

unsafe extern "C" fn mouse_up() {
    if *Cmd_Argv(1) == 0 { Cvar_SetQuick(&raw mut freelook, c"0".as_ptr()); }
    (*(&raw mut in_mlook)).release();
    if CL_MouseLookActive() == 0 && lookspring.integer != 0 { V_StartPitchDrift(); }
}

unsafe fn wheel(direction: f32) {
    if Key_GetDest() == 0 && Cmd_Argc() >= 2 && matches!(atoi(Cmd_Argv(1)), 203 | 204) {
        *cl_wheel_pitch = (*cl_wheel_pitch + direction * cl_mwheelpitch.value).clamp(-90.0, 90.0);
    }
}

unsafe extern "C" fn impulse() { in_impulse = atoi(Cmd_Argv(1)); }

pub(crate) unsafe fn init() {
    macro_rules! bind {
        ($name:literal, $button:ident $(, down $down:block)? $(, up $up:block)?) => {{
            unsafe extern "C" fn press() {
                $($down)?
                (*(&raw mut $button)).press();
            }
            unsafe extern "C" fn release() {
                (*(&raw mut $button)).release();
                $($up)?
            }
            Cmd_AddCommand(concat!("+", $name, "\0").as_ptr().cast(), Some(press));
            Cmd_AddCommand(concat!("-", $name, "\0").as_ptr().cast(), Some(release));
        }};
    }
    bind!("moveup", in_up);
    bind!("movedown", in_down);
    bind!("left", in_left);
    bind!("right", in_right);
    bind!("forward", in_forward);
    bind!("back", in_back);
    bind!("lookup", in_lookup, up { wheel(-1.0); });
    bind!("lookdown", in_lookdown, up { wheel(1.0); });
    bind!("strafe", in_strafe);
    bind!("moveleft", in_moveleft);
    bind!("moveright", in_moveright);
    bind!("speed", in_speed);
    bind!("attack", ATTACK);
    bind!("use", USE);
    bind!("jump", JUMP);
    Cmd_AddCommand(c"impulse".as_ptr(), Some(impulse));
    bind!("klook", in_klook);
    Cmd_AddCommand(c"+mlook".as_ptr(), Some(mouse_down));
    Cmd_AddCommand(c"-mlook".as_ptr(), Some(mouse_up));
    bind!("crouch", CROUCH, down { if Key_GetDest() != 0 { return; } });
    bind!("infoplaque", PLAQUE, down {
        if Key_GetDest() != 0 { return; }
        info_up = 1;
    }, up { info_up = 0; });
}
