// SPDX-License-Identifier: GPL-2.0-or-later
// SDL3 input, from engine/h2shared/in_sdl.c.
// Copyright (C) 2001  contributors of the Anvil of Thyrion project
// Copyright (C) 2005-2012  Steven Atkinson, O.Sezer, Sander van Dijk
// Copyright (C) 2025  uHexen2 contributors
// Copyright (C) 2026 Hexenwail contributors.
//
// Only the client thread enters this module. The SDL event and motion cursors
// live on the caller's stack, not in the device state: Key_Event can re-enter
// input, change destination, replace a device or abort a host frame. Return
// each delivery to C and never hold Rust references to shared state across it.

use crate::cvar::CvarC;
use core::ffi::{c_char, c_void, CStr};
use core::ptr::{null, null_mut};

type Handle = *mut c_void;
type Text = *const c_char;
macro_rules! cvars {
    ($($name:ident),+ $(,)?) => { extern "C" { $(static mut $name: CvarC;)+ } };
}
macro_rules! log {
    ($fmt:literal $(, $arg:expr)* $(,)?) => { CON_Printf(0, $fmt.as_ptr(), $($arg),*) };
}
macro_rules! debug {
    ($fmt:literal $(, $arg:expr)* $(,)?) => { CON_Printf(2, $fmt.as_ptr(), $($arg),*) };
}

mod devices;
mod motion;
use devices::*;

cvars!(ui_mouse, mwheelthreshold, _enable_mouse, m_rawinput, in_debugkeys,
       in_debugmouse, joyadvanced, joy_swapmovelook, joy_deadzone_look,
       joy_invert, gyro_mode, gyro_calibration_x, gyro_calibration_y, gyro_calibration_z);

#[repr(C)]
struct Control {
    threshold: CvarC,
    sensitivity: CvarC,
}

extern "C" {
    static mut joyadvaxis: [CvarC; 6];
    static mut joy_control: [Control; 4];
    static mut menu_mouse_x: i32;
    static mut menu_mouse_y: i32;
    static mut menu_mouse_moved: i32;
    static mut menu_mouse_motions: u32;
    static mut menu_mouse_buttons: i32;
    static mut menu_touch_key: i32;
    static mut con_mouse_button_down: i32;
    static mut scr_skipupdate: i32;
    static mut in_mode_set: i32;
    static mut safemode: i32;
    fn COM_CheckParm(name: Text) -> i32;
    fn CON_Printf(flags: u32, fmt: Text, ...);
    fn Key_GetDest() -> i32;
    fn Key_IsGameKey() -> i32;
    fn Key_KeynumToString(key: i32) -> Text;
    fn Con_MouseMove(x: i32, y: i32);
    fn S_BlockSound();
    fn S_UnblockSound();
    fn VID_GetWindow() -> Handle;
    fn VID_PointerToFramebuffer(x: f32, y: f32, fx: *mut f32, fy: *mut f32);
    fn SDL_GetModState() -> u16;
    fn SDL_GetMouseState(x: *mut f32, y: *mut f32) -> u32;
    fn SDL_GetRelativeMouseState(x: *mut f32, y: *mut f32) -> u32;
    fn SDL_GetWindowRelativeMouseMode(window: Handle) -> bool;
    fn SDL_SetWindowRelativeMouseMode(window: Handle, relative: bool) -> bool;
    fn SDL_SetHint(name: Text, value: Text) -> bool;
    fn SDL_ShowCursor() -> bool;
    fn SDL_HideCursor() -> bool;
}

const GAME: i32 = 0;
const CONSOLE: i32 = 1;
const MENU: i32 = 4;
const MENU_BIND: i32 = MENU | 8;
const ENTER: i32 = 13;
const UP: i32 = 128;
const DOWN: i32 = 129;
const LEFT: i32 = 130;
const RIGHT: i32 = 131;
const MOUSE1: i32 = 200;
const JOY1: i32 = 207;
const AUX1: i32 = 211;
const AUX29: i32 = 239;
const DPAD_RIGHT: i32 = 271;

#[derive(PartialEq)]
enum Device { None, Keyboard, Mouse, Pad, Joystick }
static mut LAST: Device = Device::None;

struct Mouse {
    initialized: bool,
    captured: bool,
    shown: bool,
    raw: bool,
    wheel: f32,
    old: [i32; 2],
    touch: [f32; 2],
}
static mut MOUSE: Mouse = Mouse {
    initialized: false, captured: false, shown: true, raw: false,
    wheel: 0.0, old: [0; 2], touch: [0.0; 2],
};

#[no_mangle]
pub unsafe extern "C" fn IN_TouchKey(key: i32, down: i32) -> i32 {
    if !(1..=DPAD_RIGHT).contains(&key) { return 0; }
    menu_touch_key = 1;
    signed(key, down != 0)
}

#[no_mangle]
pub unsafe extern "C" fn IN_TouchLook(dx: f64, dy: f64) {
    MOUSE.touch[0] += dx as f32;
    MOUSE.touch[1] += dy as f32;
}

#[no_mangle]
pub unsafe extern "C" fn IN_ShowMouse() {
    if !MOUSE.shown {
        SDL_ShowCursor();
        MOUSE.shown = true;
    }
}

#[no_mangle]
pub unsafe extern "C" fn IN_HideMouse() {
    if MOUSE.shown {
        SDL_HideCursor();
        MOUSE.shown = false;
    }
}

unsafe fn apply_raw() {
    let raw = m_rawinput.integer != 0;
    if raw != MOUSE.raw {
        SDL_SetHint(c"SDL_MOUSE_RELATIVE_SYSTEM_SCALE".as_ptr(), if raw { c"0" } else { c"1" }.as_ptr());
        MOUSE.raw = raw;
    }
}

// The console consumes window points; menu.c's inverse canvas transform
// expects framebuffer pixels. Keep tracking the latter even outside menus.
unsafe fn menu_pointer() -> bool {
    let (mut x, mut y, mut fx, mut fy) = (0., 0., 0., 0.);
    SDL_GetMouseState(&mut x, &mut y);
    VID_PointerToFramebuffer(x, y, &mut fx, &mut fy);
    let moved = menu_mouse_x != fx as i32 || menu_mouse_y != fy as i32;
    menu_mouse_x = fx as i32;
    menu_mouse_y = fy as i32;
    moved
}

unsafe fn console_pointer() {
    let (mut x, mut y) = (0., 0.);
    SDL_GetMouseState(&mut x, &mut y);
    Con_MouseMove(x as i32, y as i32);
}

unsafe fn capture() {
    SDL_SetWindowRelativeMouseMode(VID_GetWindow(), true);
    SDL_GetRelativeMouseState(null_mut(), null_mut());
}

#[no_mangle]
pub unsafe extern "C" fn IN_ActivateMouse() {
    if MOUSE.initialized && !MOUSE.captured && _enable_mouse.integer != 0 {
        MOUSE.captured = true;
        apply_raw();
        capture();
        debug!(c"mouse: captured\n");
    }
}

#[no_mangle]
pub unsafe extern "C" fn IN_DeactivateMouse() {
    if MOUSE.initialized && MOUSE.captured {
        MOUSE.captured = false;
        SDL_SetWindowRelativeMouseMode(VID_GetWindow(), false);
        // Relative mode can synthesize a motion at the window centre.
        menu_pointer();
        debug!(c"mouse: released\n");
    }
}

#[no_mangle]
pub unsafe extern "C" fn IN_MenuOwnsPointer() -> i32 {
    (Key_GetDest() & MENU != 0 && ui_mouse.integer != 0) as i32
}

#[no_mangle]
pub unsafe extern "C" fn IN_ReactivateMouse() {
    if IN_MenuOwnsPointer() == 0 { IN_ActivateMouse(); }
}

#[no_mangle]
pub unsafe extern "C" fn IN_MenuPointerFollowDest() {
    if IN_MenuOwnsPointer() != 0 { IN_DeactivateMouse(); } else { IN_ActivateMouse(); }
}

#[no_mangle]
pub unsafe extern "C" fn IN_ReInit() {
    if safemode != 0 || COM_CheckParm(c"-nomouse".as_ptr()) != 0 {
        SDL_SetWindowRelativeMouseMode(VID_GetWindow(), false);
        return;
    }
    MOUSE.old = [0; 2];
    MOUSE.initialized = true;
    apply_raw();
    // A video restart may replace the window even with capture already set.
    if _enable_mouse.integer != 0 && IN_MenuOwnsPointer() == 0 {
        MOUSE.captured = true;
        debug!(c"mouse: captured\n");
        capture();
    }
}

#[no_mangle]
pub unsafe extern "C" fn IN_ShutdownMouse() {
    IN_DeactivateMouse();
    IN_ShowMouse();
    MOUSE.initialized = false;
}

// SDL3 scancodes are USB usage IDs. Printable gameplay bindings are
// physical; menus, chat and console use the layout's logical keycode.
fn scan_key(scan: u32, physical: bool, num: bool) -> i32 {
    match scan {
        4..=29 if physical => 97 + scan as i32 - 4,
        30..=38 if physical => 49 + scan as i32 - 30,
        39..=56 if physical => b"0\r\x1b\x7f\t -=[]\\\0;'`,./"[scan as usize - 39] as i32,
        58..=69 => 135 + scan as i32 - 58, // F1..F12
        72 => 255, // pause
        76 if !physical => 0, // SDLK_DELETE is ASCII DEL, not a masked scan
        73..=82 => [147, 151, 150, 148, 152, 149, RIGHT, LEFT, DOWN, UP][scan as usize - 73],
        83..=99 if physical => [153, 154, 155, 156, 160, 167, 164, 165, 166,
                                161, 162, 163, 157, 158, 159, 168, 169][scan as usize - 83],
        84..=88 => b"/*-+\r"[scan as usize - 84] as i32,
        89..=99 if num => b"1234567890."[scan as usize - 89] as i32,
        89..=99 => [152, DOWN, 149, LEFT, 53, RIGHT, 151, UP, 150, 147, 148][scan as usize - 89],
        103 if !physical => 61, // keypad equals
        224..=231 => [133, 134, 132, 170][scan as usize & 3], // ctrl, shift, alt, GUI
        _ => 0,
    }
}

fn logical_key(sym: u32, num: bool) -> i32 {
    match sym {
        8 => 127,
        127 => 148,
        1..=255 => sym as i32,
        _ if sym & (1 << 30) != 0 => scan_key(sym ^ (1 << 30), false, num),
        _ => 0,
    }
}

// Actions outside the key space (see IN_SendKeyEvents). Negative keys release.
const TEXT: i32 = 300;
const CLEAR: i32 = 301;
const FULLSCREEN: i32 = 302;
const TOGGLE_CONSOLE: i32 = 303;
const QUIT: i32 = 304;
const RESIZE: i32 = 305;
fn signed(key: i32, down: bool) -> i32 { if down { key } else { -key } }

#[repr(C)]
pub struct Event {
    kind: u32,
    which: u32,
    code: u32,
    value: i32,
    down: i32,
    wheel: f32,
    threshold: f32,
    text: Text,
    cursor: i32,
}

unsafe fn keyboard(e: &Event, game: bool) -> i32 {
    if e.kind == 0x300 {
        match e.which {
            13 if e.value & 0x300 != 0 => return FULLSCREEN, // Alt + Return
            27 if e.value & 3 != 0 => return TOGGLE_CONSOLE, // Shift + Escape
            103 if e.value & 0xc0 != 0 => { // Ctrl + G
                let w = VID_GetWindow();
                SDL_SetWindowRelativeMouseMode(w, !SDL_GetWindowRelativeMouseMode(w));
                return 0;
            }
            _ => (),
        }
    }
    LAST = Device::Keyboard;
    let num = SDL_GetModState() & 0x1000 != 0;
    let key = if game { scan_key(e.code, true, num) } else { logical_key(e.which, num) };
    if in_debugkeys.integer != 0 {
        log!(c"in_debugkeys: %s scancode %d keycode 0x%X -> %s\n",
             if e.down != 0 { c"down" } else { c"up  " }.as_ptr(), e.code as i32, e.which,
             if key == 0 { c"<unmapped>".as_ptr() } else { Key_KeynumToString(key) });
    }
    signed(key, e.down != 0)
}

unsafe fn button(e: &Event) -> i32 {
    LAST = Device::Mouse;
    let key = match e.code {
        1 => MOUSE1, 2 => 202, 3 => 201, 4 => 205, 5 => 206, _ => return 0,
    };
    let bit = 1 << (e.code - 1);
    let down = e.down != 0;
    if !down { menu_mouse_buttons &= !bit; }
    let mut reason = None;
    if IN_MenuOwnsPointer() != 0 {
        if down {
            // A bind is not a navigation click. The release may arrive back
            // in key_menu and must not select the row under a resting cursor.
            if Key_GetDest() != MENU_BIND {
                if key == MOUSE1 {
                    menu_pointer();
                    menu_mouse_moved = 1;
                } else {
                    reason = Some(c"menu navigation");
                }
            }
            if reason.is_none() { menu_mouse_buttons |= bit; }
        }
    } else if Key_GetDest() == CONSOLE && key == MOUSE1 {
        console_pointer();
        con_mouse_button_down = e.down;
        if down { reason = Some(c"console selection"); }
    } else if down && (!MOUSE.captured || in_mode_set != 0) {
        reason = Some(if in_mode_set != 0 { c"video mode change" } else { c"mouse inactive" });
    }
    if in_debugkeys.integer != 0 || in_debugmouse.integer != 0 {
        log!(c"%s: %s mouse button %d -> %s (dest %d, captured %d) %s%s\n",
             if in_debugkeys.integer != 0 { c"in_debugkeys" } else { c"in_debugmouse" }.as_ptr(),
             if down { c"down" } else { c"up" }.as_ptr(), e.code as i32,
             Key_KeynumToString(key), Key_GetDest(), MOUSE.captured as i32,
             if reason.is_some() { c"not sent to Key_Event: " } else { c"sent to Key_Event" }.as_ptr(),
             reason.unwrap_or(c"").as_ptr());
    }
    if reason.is_some() { 0 } else { signed(key, down) }
}

// cursor counts individual edges. Bank fractional notches in WHEEL_DELTA
// units, cancel opposite debt, and drop a fling after 16 completed pairs.
unsafe fn wheel(e: &mut Event) -> i32 {
    let up = e.wheel > 0.;
    let key = if up { 203 } else { 204 };
    if e.cursor == 0 {
        LAST = Device::Mouse;
        if in_mode_set != 0 || e.wheel == 0. { return 0; }
        e.threshold = mwheelthreshold.value;
        if e.threshold <= 0. {
            e.cursor = 1;
            return key;
        }
        if (MOUSE.wheel > 0.) != up { MOUSE.wheel = 0.; }
        MOUSE.wheel += e.wheel * 120.;
    }
    if e.cursor & 1 != 0 {
        e.cursor = if e.threshold <= 0. { 0 } else { e.cursor + 1 };
        return -key;
    }
    if MOUSE.wheel.abs() >= e.threshold {
        if e.cursor < 32 {
            MOUSE.wheel -= if up { e.threshold } else { -e.threshold };
            e.cursor += 1;
            return key;
        }
        MOUSE.wheel = 0.;
    }
    e.cursor = 0;
    0
}

#[no_mangle]
pub unsafe extern "C" fn IN_BeginEvents() -> i32 {
    // Snapshot once per poll, even if the first key opens a menu.
    let game = Key_IsGameKey();
    if Key_GetDest() & MENU == 0 { menu_mouse_buttons = 0; }
    if !RAW.stick.is_null() { RAW.relative = [0.; 6]; }
    game
}

#[no_mangle]
pub unsafe extern "C" fn IN_InputEvent(e: &mut Event, game: i32) -> i32 {
    // SDL3 SDL_EventType values; IN_Decode provides the union payload only.
    match e.kind {
        0x100 => return QUIT,
        0x20e => { // focus gained
            S_UnblockSound();
            IN_ReactivateMouse();
            if IN_MenuOwnsPointer() != 0 {
                menu_pointer();
                menu_mouse_moved = 0;
            }
            scr_skipupdate = 0;
        }
        0x20f => { // focus lost: the button-up may land in another window
            S_BlockSound();
            IN_DeactivateMouse();
            menu_mouse_buttons = 0;
            return CLEAR;
        }
        0x209 => scr_skipupdate = 1, // minimized
        0x20b | 0x204 => scr_skipupdate = 0, // restored, exposed
        // Resize, pixel size, DPI and fullscreen changes may all arrive
        // asynchronously after SDL_SyncWindow. Re-adopt on the next frame.
        0x206 | 0x207 | 0x214 | 0x217 | 0x218 => return RESIZE,
        0x303 => {
            LAST = Device::Keyboard;
            if in_debugkeys.integer != 0 { log!(c"in_debugkeys: text \"%s\"\n", e.text); }
            return TEXT;
        }
        0x300 | 0x301 => return keyboard(e, game != 0),
        0x400 => {
            let moved = menu_pointer();
            if Key_GetDest() == CONSOLE {
                console_pointer();
            } else if IN_MenuOwnsPointer() != 0 && moved {
                menu_mouse_moved = 1;
                menu_mouse_motions = menu_mouse_motions.wrapping_add(1);
            }
        }
        0x401 | 0x402 => return button(e),
        0x403 => return wheel(e),
        0x600..=0x606 | 0x651..=0x655 => return controller_event(e),
        _ => (),
    }
    0
}
