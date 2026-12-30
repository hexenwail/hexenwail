// SPDX-License-Identifier: GPL-2.0-or-later
// Hexen II button state from hexen2/cl_input.c.
// Quake is a trademark of Id Software, Inc., (c) 1996 Id Software, Inc.
// All rights reserved.
// Copyright (C) 1996-1997  Id Software, Inc.
// Copyright (C) 1997-1998  Raven Software Corp.
// Copyright (C) 2026 Hexenwail contributors.

#![deny(unsafe_op_in_unsafe_fn)]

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

// SAFETY: project the address of a permanent field, without reading cl.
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

mod policy {
    #![forbid(unsafe_code)]

    use super::{Button, DOWN, PRESS, RELEASE};

    impl Button {
        pub(super) const EMPTY: Self = Self { keys: [0; 2], state: 0 };

        // Two bindings can hold the same action. Only the first press and
        // final release produce edges. Report a third key after dropping the borrow.
        pub(super) fn press(&mut self, key: i32) -> bool {
            if self.keys.contains(&key) { return true; }
            let Some(slot) = self.keys.iter_mut().find(|k| **k == 0) else { return false };
            *slot = key;
            if self.state & DOWN == 0 { self.state |= DOWN | PRESS; }
            true
        }

        pub(super) fn release(&mut self, key: Option<i32>) {
            let Some(key) = key else {
                // A bare console release unsticks both bindings.
                self.keys = [0; 2];
                self.state = RELEASE;
                return;
            };
            let Some(slot) = self.keys.iter_mut().find(|k| **k == key) else { return };
            *slot = 0;
            if self.keys == [0; 2] && self.state & DOWN != 0 {
                self.state = (self.state & !DOWN) | RELEASE;
            }
        }

        pub(super) fn fraction(&mut self) -> f32 {
            let state = self.state;
            self.state &= DOWN;
            match state & (DOWN | PRESS | RELEASE) {
                1 => 1.0,  // held throughout
                3 => 0.5,  // pressed and held
                6 => 0.25, // tapped
                7 => 0.75, // released and pressed again
                _ => 0.0,
            }
        }
    }

    pub(super) fn active(state: i32) -> bool { state & (DOWN | PRESS) != 0 }

    pub(super) fn sample(attacking: bool, attack: &mut Button, jump: &mut Button, crouch: i32) -> (i32, i32) {
        let mut bits = i32::from(attacking);
        let mut pressed = 0;
        if attack.state & PRESS != 0 { pressed |= 1; }
        attack.state &= !PRESS;
        if active(jump.state) { bits |= 2; }
        if jump.state & PRESS != 0 { pressed |= 2; }
        jump.state &= !PRESS;
        if crouch & DOWN != 0 { bits |= 4; }
        (bits, pressed)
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

/// # Safety
/// `button` must point to a live, exclusively accessible engine button.
pub(crate) unsafe fn key_state(button: *mut Button) -> f32 {
    // SAFETY: only the non-reentrant state transition borrows the button.
    unsafe { &mut *button }.fraction()
}

/// HW keeps unsent press edges across choked packets. The muzzle fires at
/// sampling time, never again when a delayed tap finally reaches the wire.
///
/// # Safety
/// Run on the input thread with the client initialized. `edges` must be null
/// or writable for one i32 after the muzzle callback.
#[no_mangle]
pub unsafe extern "C" fn CL_GetButtonBits(edges: *mut i32) -> i32 {
    // SAFETY: the engine thread owns the buttons. Retain only a value across
    // the muzzle callback; consume the current edges after it returns.
    let attacking = policy::active(unsafe { ATTACK.state });
    if attacking {
        // SAFETY: the initialized client can sample an attack on this thread.
        unsafe { CL_Muzzle_Attack() };
    }
    // SAFETY: distinct static buttons, borrowed only for this transition.
    let (bits, pressed) = unsafe {
        policy::sample(attacking, &mut *(&raw mut ATTACK), &mut *(&raw mut JUMP), CROUCH.state)
    };
    if !edges.is_null() {
        // SAFETY: the caller supplies a live output slot in this case.
        unsafe { edges.write(pressed) };
    }
    bits
}

/// # Safety
/// The engine thread must have exclusive access to the impulse slot.
#[no_mangle]
pub unsafe extern "C" fn CL_GetImpulse() -> i32 {
    // SAFETY: the slot is initialized and no command can interleave this swap.
    unsafe { (&raw mut in_impulse).replace(0) }
}

/// # Safety
/// Read the button and freelook cvar on the engine thread.
#[no_mangle]
pub unsafe extern "C" fn CL_MouseLookActive() -> i32 {
    // SAFETY: the engine thread owns both input globals.
    unsafe { (in_mlook.state & DOWN != 0 || freelook.integer != 0) as i32 }
}

/// # Safety
/// Called from the engine's command dispatcher with live argument storage.
unsafe fn binding() -> Option<i32> {
    // SAFETY: even an absent argument yields a terminated empty string.
    let arg = unsafe { Cmd_Argv(1) };
    // SAFETY: no retokenization between lookup, inspection and conversion.
    if unsafe { *arg } == 0 { None } else { Some(unsafe { atoi(arg) }) }
}

/// # Safety
/// `button` names a live engine button exclusively available for the transition.
unsafe fn press(button: *mut Button, key: i32) {
    // SAFETY: end the button borrow before printing can reenter the engine.
    if !unsafe { &mut *button }.press(key) {
        // SAFETY: static format with no substitutions on the engine thread.
        unsafe { CON_Printf(0, c"Three keys down for a button!\n".as_ptr()) };
    }
}

// Old configs persist a bare +mlook. Migrate that to the archived cvar
// instead of latching a key the options menu cannot release.
/// # Safety
/// Engine command callback with live arguments and registered input cvars.
unsafe extern "C" fn mouse_down() {
    // SAFETY: read the current command before any cvar callbacks run.
    if let Some(key) = unsafe { binding() } {
        // SAFETY: the dispatcher serializes mouse button updates.
        unsafe { press(&raw mut in_mlook, key) };
    } else {
        // SAFETY: registered cvar and static terminated value.
        unsafe { Cvar_SetQuick(&raw mut freelook, c"1".as_ptr()) };
    }
}

/// # Safety
/// Engine command callback with live arguments and initialized view state.
unsafe extern "C" fn mouse_up() {
    // SAFETY: command dispatch owns the current tokens and registered cvars.
    let key = unsafe { binding() };
    if key.is_none() {
        // SAFETY: pass a permanent cvar and string, not a borrowed button.
        unsafe { Cvar_SetQuick(&raw mut freelook, c"0".as_ptr()) };
    }
    // SAFETY: the mouse button is exclusive until the next callback.
    unsafe { &mut *(&raw mut in_mlook) }.release(key);
    // SAFETY: sample current input after the release and any cvar change.
    if unsafe { CL_MouseLookActive() == 0 && lookspring.integer != 0 } {
        // SAFETY: the view subsystem is initialized on this thread.
        unsafe { V_StartPitchDrift() };
    }
}

/// # Safety
/// Engine command callback with an initialized wheel pitch slot and cvar.
unsafe fn wheel(direction: f32) {
    // SAFETY: command dispatch owns these tokens through the conversion.
    if unsafe { Key_GetDest() == 0 && Cmd_Argc() >= 2 } && matches!(unsafe { binding() }, Some(203 | 204)) {
        // SAFETY: the slot is writable and the cvar stable until we return.
        unsafe {
            *cl_wheel_pitch = (*cl_wheel_pitch + direction * cl_mwheelpitch.value).clamp(-90.0, 90.0);
        }
    }
}

/// # Safety
/// Engine command callback with live arguments and exclusive input access.
unsafe extern "C" fn impulse() {
    // SAFETY: Cmd_Argv returns a terminated token even when missing.
    unsafe { in_impulse = atoi(Cmd_Argv(1)) };
}

/// # Safety
/// Register once on the engine thread during command system startup.
pub(crate) unsafe fn init() {
    macro_rules! bind {
        ($name:literal, $button:ident $(, down $down:block)? $(, up $up:block)?) => {{
            /// # Safety
            /// Called by the engine dispatcher with initialized input state.
            unsafe extern "C" fn press() {
                $($down)?
                // SAFETY: current command tokens and a permanent engine button.
                unsafe { self::press(&raw mut $button, binding().unwrap_or(-1)) };
            }
            /// # Safety
            /// Called by the engine dispatcher with initialized input state.
            unsafe extern "C" fn release() {
                // SAFETY: parse first; no callback holds the button borrow.
                let key = unsafe { binding() };
                // SAFETY: dispatch serializes access to the named button.
                unsafe { &mut *(&raw mut $button) }.release(key);
                $($up)?
            }
            // SAFETY: both names are permanent C strings; these C callbacks
            // are registered during serialized startup.
            unsafe {
                Cmd_AddCommand(concat!("+", $name, "\0").as_ptr().cast(), Some(press));
                Cmd_AddCommand(concat!("-", $name, "\0").as_ptr().cast(), Some(release));
            }
        }};
    }
    bind!("moveup", in_up);
    bind!("movedown", in_down);
    bind!("left", in_left);
    bind!("right", in_right);
    bind!("forward", in_forward);
    bind!("back", in_back);
    // SAFETY: wheel runs only within a dispatched look command.
    bind!("lookup", in_lookup, up { unsafe { wheel(-1.0) }; });
    bind!("lookdown", in_lookdown, up { unsafe { wheel(1.0) }; });
    bind!("strafe", in_strafe);
    bind!("moveleft", in_moveleft);
    bind!("moveright", in_moveright);
    bind!("speed", in_speed);
    bind!("attack", ATTACK);
    bind!("use", USE);
    bind!("jump", JUMP);
    // SAFETY: permanent name and handler registered before host startup ends.
    unsafe { Cmd_AddCommand(c"impulse".as_ptr(), Some(impulse)) };
    bind!("klook", in_klook);
    // SAFETY: permanent names and handlers registered before host startup ends.
    unsafe {
        Cmd_AddCommand(c"+mlook".as_ptr(), Some(mouse_down));
        Cmd_AddCommand(c"-mlook".as_ptr(), Some(mouse_up));
    }
    // SAFETY: command dispatch runs on the thread owning key destination.
    bind!("crouch", CROUCH, down { if unsafe { Key_GetDest() } != 0 { return; } });
    bind!("infoplaque", PLAQUE, down {
        // SAFETY: the dispatcher owns the key destination and plaque flag.
        if unsafe { Key_GetDest() } != 0 { return; }
        unsafe { info_up = 1 };
    }, up {
        // SAFETY: release is serialized with other plaque commands.
        unsafe { info_up = 0 };
    });
}
