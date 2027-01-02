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

#![deny(unsafe_op_in_unsafe_fn)]

use crate::cvar::{CvarC, Cvar_SetValueQuick};
use core::ffi::CStr;
use crate::libc_ffi::{CON_Printf, Key_GetDest};
use core::ptr::{null, null_mut};

use crate::Handle;
use crate::Text;
macro_rules! cvars {
    ($($name:ident),+ $(,)?) => { extern "C" { $(static mut $name: CvarC;)+ } };
}
macro_rules! log {
    ($fmt:literal $(, $arg:expr)* $(,)?) => { CON_Printf(0, $fmt.as_ptr(), $($arg),*) };
}
macro_rules! debug {
    ($fmt:literal $(, $arg:expr)* $(,)?) => { CON_Printf(2, $fmt.as_ptr(), $($arg),*) };
}

#[path = "platform_flags.rs"]
mod flags;
mod devices;
mod motion;
use devices::*;
pub(crate) use devices::IN_GPRumble;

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
const MOUSE2: i32 = 201;
const MOUSE4: i32 = 205;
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

/// # Safety
/// The client thread must deliver the returned edge and clear the touch flag.
#[no_mangle]
pub unsafe extern "C" fn IN_TouchKey(key: i32, down: i32) -> i32 {
    let action = keys::touch(key, down != 0);
    if action != 0 {
        // SAFETY: the C touch bridge owns this flag until Key_Event returns.
        unsafe { menu_touch_key = 1; }
    }
    action
}

/// # Safety
/// Call on the client thread that consumes touch motion.
#[no_mangle]
pub unsafe extern "C" fn IN_TouchLook(dx: f64, dy: f64) {
    // SAFETY: no delivery or other client access during accumulation.
    let touch = unsafe { &mut *(&raw mut MOUSE.touch) };
    touch[0] += dx as f32;
    touch[1] += dy as f32;
}

/// # Safety
/// Call on the client thread with SDL video available.
#[no_mangle]
pub unsafe extern "C" fn IN_ShowMouse() {
    // SAFETY: only this thread changes cursor visibility; SDL retains no borrow.
    if !unsafe { MOUSE.shown } {
        unsafe { SDL_ShowCursor(); MOUSE.shown = true; }
    }
}

/// # Safety
/// Call on the client thread with SDL video available.
#[no_mangle]
pub unsafe extern "C" fn IN_HideMouse() {
    // SAFETY: only this thread changes cursor visibility; SDL retains no borrow.
    if unsafe { MOUSE.shown } {
        unsafe { SDL_HideCursor(); MOUSE.shown = false; }
    }
}

/// # Safety
/// Client thread, with the mouse cvars registered.
unsafe fn apply_raw() {
    // SAFETY: snapshot the cvar and cached mode before calling SDL.
    let (raw, previous) = unsafe { (m_rawinput.integer != 0, MOUSE.raw) };
    if raw != previous {
        let value = if raw { c"0" } else { c"1" };
        // SAFETY: both strings are static and the cache is client-thread only.
        unsafe {
            SDL_SetHint(c"SDL_MOUSE_RELATIVE_SYSTEM_SCALE".as_ptr(), value.as_ptr());
            MOUSE.raw = raw;
        }
    }
}

// The console consumes window points; menu.c's inverse canvas transform
// expects framebuffer pixels. Keep tracking the latter even outside menus.
/// # Safety
/// Client thread with the current video transform installed.
unsafe fn menu_pointer() -> bool {
    let (mut x, mut y, mut fx, mut fy) = (0., 0., 0., 0.);
    // SAFETY: each out parameter is a distinct live local, not retained.
    unsafe {
        SDL_GetMouseState(&mut x, &mut y);
        VID_PointerToFramebuffer(x, y, &mut fx, &mut fy);
    }
    // SAFETY: the client thread owns the menu coordinates.
    let moved = unsafe { menu_mouse_x != fx as i32 || menu_mouse_y != fy as i32 };
    unsafe {
        menu_mouse_x = fx as i32;
        menu_mouse_y = fy as i32;
    }
    moved
}

/// # Safety
/// Client thread with SDL video and console state available.
unsafe fn console_pointer() {
    let (mut x, mut y) = (0., 0.);
    // SAFETY: SDL only writes these locals; the console gets copies.
    unsafe { SDL_GetMouseState(&mut x, &mut y); }
    unsafe { Con_MouseMove(x as i32, y as i32); }
}

/// # Safety
/// The client thread must own the current SDL window.
unsafe fn capture() {
    // SAFETY: use the live window immediately, then discard pending deltas
    // using SDL's optional (null) output pointers.
    unsafe { SDL_SetWindowRelativeMouseMode(VID_GetWindow(), true); }
    unsafe { SDL_GetRelativeMouseState(null_mut(), null_mut()); }
}

/// # Safety
/// Client thread with mouse settings and the current window available.
#[no_mangle]
pub unsafe extern "C" fn IN_ActivateMouse() {
    // SAFETY: only the client thread changes the capture state and settings.
    if unsafe { MOUSE.initialized && !MOUSE.captured && _enable_mouse.integer != 0 } {
        // SAFETY: publish capture first; no borrow spans the SDL calls.
        unsafe { MOUSE.captured = true; }
        unsafe { apply_raw(); capture(); }
        // SAFETY: literal format has no arguments.
        unsafe { debug!(c"mouse: captured\n"); }
    }
}

/// # Safety
/// Client thread with the captured window and video transform still live.
#[no_mangle]
pub unsafe extern "C" fn IN_DeactivateMouse() {
    // SAFETY: client owns the capture flag and the current window.
    if unsafe { MOUSE.initialized && MOUSE.captured } {
        unsafe {
            MOUSE.captured = false;
            SDL_SetWindowRelativeMouseMode(VID_GetWindow(), false);
        }
        // Relative mode can synthesize a motion at the window centre.
        // SAFETY: current client transform; literal log takes no arguments.
        unsafe { menu_pointer(); }
        unsafe { debug!(c"mouse: released\n"); }
    }
}

/// # Safety
/// Call on the client thread with key and UI state live.
#[no_mangle]
pub unsafe extern "C" fn IN_MenuOwnsPointer() -> i32 {
    // SAFETY: query the destination before reading the client-owned cvar.
    let dest = unsafe { Key_GetDest() };
    (dest & MENU != 0 && unsafe { ui_mouse.integer } != 0) as i32
}

/// # Safety
/// Client thread with key, UI and window state live.
#[no_mangle]
pub unsafe extern "C" fn IN_ReactivateMouse() {
    // SAFETY: both helpers use the current client's state without retaining it.
    if unsafe { IN_MenuOwnsPointer() } == 0 { unsafe { IN_ActivateMouse(); } }
}

/// # Safety
/// Client thread with key, UI and window state live.
#[no_mangle]
pub unsafe extern "C" fn IN_MenuPointerFollowDest() {
    // SAFETY: query ownership before changing capture on this thread.
    if unsafe { IN_MenuOwnsPointer() } != 0 {
        unsafe { IN_DeactivateMouse(); }
    } else {
        unsafe { IN_ActivateMouse(); }
    }
}

/// # Safety
/// The client thread must have installed the new video window and cvars.
#[no_mangle]
pub unsafe extern "C" fn IN_ReInit() {
    // SAFETY: startup arguments and the new window are live on this thread.
    if unsafe { flags::disabled(&[c"-nomouse"]) } {
        unsafe { SDL_SetWindowRelativeMouseMode(VID_GetWindow(), false); }
        return;
    }
    // SAFETY: publish initialized state before applying the raw mode hint.
    unsafe { MOUSE.old = [0; 2]; MOUSE.initialized = true; }
    unsafe { apply_raw(); }
    // A video restart may replace the window even with capture already set.
    // SAFETY: current client settings, fixed log format, then capture the
    // current window (never cache a window across a restart).
    if unsafe { _enable_mouse.integer != 0 && IN_MenuOwnsPointer() == 0 } {
        unsafe { MOUSE.captured = true; }
        unsafe { debug!(c"mouse: captured\n"); }
        unsafe { capture(); }
    }
}

/// # Safety
/// Call on the client thread before tearing down SDL video.
#[no_mangle]
pub unsafe extern "C" fn IN_ShutdownMouse() {
    // SAFETY: release the still-live window before invalidating mouse state.
    unsafe { IN_DeactivateMouse(); }
    unsafe { IN_ShowMouse(); }
    unsafe { MOUSE.initialized = false; }
}

use keys::signed;

mod keys {
    #![forbid(unsafe_code)]
    use super::*;

    pub(super) fn signed(key: i32, down: bool) -> i32 { if down { key } else { -key } }

    pub(super) fn touch(key: i32, down: bool) -> i32 {
        if (1..=DPAD_RIGHT).contains(&key) { signed(key, down) } else { 0 }
    }

    pub(super) enum Shortcut { Action(i32), Capture, None }

    pub(super) fn shortcut(e: &Event) -> Shortcut {
        if e.kind != 0x300 { return Shortcut::None; }
        match e.which {
            13 if e.value & 0x300 != 0 => Shortcut::Action(FULLSCREEN), // Alt + Return
            27 if e.value & 3 != 0 => Shortcut::Action(TOGGLE_CONSOLE), // Shift + Escape
            103 if e.value & 0xc0 != 0 => Shortcut::Capture, // Ctrl + G
            _ => Shortcut::None,
        }
    }

    pub(super) fn translate(e: &Event, game: bool, num: bool) -> i32 {
        if game { scan_key(e.code, true, num) } else { logical_key(e.which, num) }
    }

    pub(super) fn mouse_button(code: u32) -> Option<(i32, i32)> {
        let key = match code {
            1 => MOUSE1, 2 => 202, 3 => 201, 4 => 205, 5 => 206, _ => return None,
        };
        Some((key, 1 << (code - 1)))
    }

    // Count individual edges, bank fractional notches in WHEEL_DELTA units,
    // cancel opposite debt and drop a fling after 16 completed pairs.
    pub(super) fn wheel(e: &mut Event, debt: &mut f32, changing_mode: bool, threshold: f32) -> i32 {
        let up = e.wheel > 0.;
        let key = if up { 203 } else { 204 };
        if e.cursor == 0 {
            if changing_mode || e.wheel == 0. { return 0; }
            e.threshold = threshold;
            if e.threshold <= 0. {
                e.cursor = 1;
                return key;
            }
            if (*debt > 0.) != up { *debt = 0.; }
            *debt += e.wheel * 120.;
        }
        if e.cursor & 1 != 0 {
            e.cursor = if e.threshold <= 0. { 0 } else { e.cursor + 1 };
            return -key;
        }
        if debt.abs() >= e.threshold {
            if e.cursor < 32 {
                *debt -= if up { e.threshold } else { -e.threshold };
                e.cursor += 1;
                return key;
            }
            *debt = 0.;
        }
        e.cursor = 0;
        0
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
}

// Actions outside the key space (see IN_SendKeyEvents). Negative keys release.
const TEXT: i32 = 300;
const CLEAR: i32 = 301;
const FULLSCREEN: i32 = 302;
const TOGGLE_CONSOLE: i32 = 303;
const QUIT: i32 = 304;
const RESIZE: i32 = 305;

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

/// # Safety
/// Client thread with a decoded key event and live key and window state.
unsafe fn keyboard(e: &Event, game: bool) -> i32 {
    match keys::shortcut(e) {
        keys::Shortcut::Action(key) => return key,
        keys::Shortcut::Capture => {
            // SAFETY: query and toggle the current SDL window on its thread.
            unsafe {
                let w = VID_GetWindow();
                SDL_SetWindowRelativeMouseMode(w, !SDL_GetWindowRelativeMouseMode(w));
            }
            return 0;
        }
        keys::Shortcut::None => (),
    }
    // SAFETY: use the client-thread modifier state at this event.
    unsafe { LAST = Device::Keyboard; }
    let num = unsafe { SDL_GetModState() } & 0x1000 != 0;
    let key = keys::translate(e, game, num);
    // SAFETY: keys are bounded engine numbers; names are consumed by the
    // matching variadic format before any further key translation.
    if unsafe { in_debugkeys.integer } != 0 {
        unsafe {
            log!(c"in_debugkeys: %s scancode %d keycode 0x%X -> %s\n",
                 if e.down != 0 { c"down" } else { c"up  " }.as_ptr(), e.code as i32, e.which,
                 if key == 0 { c"<unmapped>".as_ptr() } else { Key_KeynumToString(key) });
        }
    }
    signed(key, e.down != 0)
}

/// # Safety
/// Client thread with the decoded event, UI, console and window live.
unsafe fn button(e: &Event) -> i32 {
    // SAFETY: only client delivery changes the last device.
    unsafe { LAST = Device::Mouse; }
    let Some((key, bit)) = keys::mouse_button(e.code) else { return 0; };
    let down = e.down != 0;
    // SAFETY: clear the client's released bit before querying destination.
    if !down { unsafe { menu_mouse_buttons &= !bit; } }
    let mut reason = None;
    // SAFETY: no state is borrowed across key or pointer callbacks.
    if unsafe { IN_MenuOwnsPointer() } != 0 {
        if down {
            // A bind is not a navigation click. The release may arrive back
            // in key_menu and must not select the row under a resting cursor.
            if unsafe { Key_GetDest() } != MENU_BIND {
                if key == MOUSE1 {
                    // SAFETY: publish the click after sampling current pixels.
                    unsafe { menu_pointer(); menu_mouse_moved = 1; }
                } else if key != MOUSE2 && key != MOUSE4 {
                    reason = Some(c"menu navigation");
                }
            }
            // SAFETY: only client delivery modifies the held mask.
            if reason.is_none() { unsafe { menu_mouse_buttons |= bit; } }
        }
    } else if unsafe { Key_GetDest() } == CONSOLE && key == MOUSE1 {
        // SAFETY: update client selection only after reporting the position.
        unsafe { console_pointer(); con_mouse_button_down = e.down; }
        if down { reason = Some(c"console selection"); }
    } else if down {
        // SAFETY: sample current capture flags on the video thread.
        let (captured, switching) = unsafe { (MOUSE.captured, in_mode_set != 0) };
        if !captured || switching {
            reason = Some(if switching { c"video mode change" } else { c"mouse inactive" });
        }
    }
    // SAFETY: current client flags; all %s arguments are literals or the
    // immediate key name and the remaining arguments are promoted ints.
    if unsafe { in_debugkeys.integer != 0 || in_debugmouse.integer != 0 } {
        unsafe {
            log!(c"%s: %s mouse button %d -> %s (dest %d, captured %d) %s%s\n",
                 if in_debugkeys.integer != 0 { c"in_debugkeys" } else { c"in_debugmouse" }.as_ptr(),
                 if down { c"down" } else { c"up" }.as_ptr(), e.code as i32,
                 Key_KeynumToString(key), Key_GetDest(), MOUSE.captured as i32,
                 if reason.is_some() { c"not sent to Key_Event: " } else { c"sent to Key_Event" }.as_ptr(),
                 reason.unwrap_or(c"").as_ptr());
        }
    }
    if reason.is_some() { 0 } else { signed(key, down) }
}

/// # Safety
/// Start a poll on the client thread with key and input state live.
#[no_mangle]
pub unsafe extern "C" fn IN_BeginEvents() -> i32 {
    // Snapshot once per poll, even if the first key opens a menu.
    // SAFETY: client thread queries key state before resetting per-poll data.
    let game = unsafe { Key_IsGameKey() };
    if unsafe { Key_GetDest() } & MENU == 0 { unsafe { menu_mouse_buttons = 0; } }
    // SAFETY: no other access to the stick during reset.
    if !unsafe { RAW.stick }.is_null() { unsafe { RAW.relative = [0.; 6]; } }
    game
}

/// # Safety
/// Client thread only. `e` is the exclusive stack event from IN_Decode,
/// including a live NUL-terminated string for text input. Resume its cursor
/// only after delivering the returned action, with the same poll snapshot.
#[no_mangle]
pub unsafe extern "C" fn IN_InputEvent(e: &mut Event, game: i32) -> i32 {
    // SDL3 SDL_EventType values; IN_Decode provides the union payload only.
    match e.kind {
        0x100 => return QUIT,
        0x20e => { // focus gained
            // SAFETY: restore client subsystems in order, querying destination
            // anew after callbacks; no shared state is borrowed across them.
            unsafe { S_UnblockSound(); }
            unsafe { IN_ReactivateMouse(); }
            if unsafe { IN_MenuOwnsPointer() } != 0 {
                unsafe { menu_pointer(); menu_mouse_moved = 0; }
            }
            unsafe { scr_skipupdate = 0; }
        }
        0x20f => { // focus lost: the button-up may land in another window
            // SAFETY: release the live window before clearing client buttons.
            unsafe { S_BlockSound(); }
            unsafe { IN_DeactivateMouse(); }
            unsafe { menu_mouse_buttons = 0; }
            return CLEAR;
        }
        // SAFETY: only this thread updates the presentation flag.
        0x209 => unsafe { scr_skipupdate = 1 }, // minimized
        0x20b | 0x204 => unsafe { scr_skipupdate = 0 }, // restored, exposed
        // Resize, pixel size, DPI and fullscreen changes may all arrive
        // asynchronously after SDL_SyncWindow. Re-adopt on the next frame.
        0x206 | 0x207 | 0x214 | 0x217 | 0x218 => return RESIZE,
        0x303 => {
            // SAFETY: client owns LAST; SDL text lives through this %s call.
            unsafe { LAST = Device::Keyboard; }
            if unsafe { in_debugkeys.integer } != 0 {
                unsafe { log!(c"in_debugkeys: text \"%s\"\n", e.text); }
            }
            return TEXT;
        }
        // SAFETY: IN_Decode supplied key fields; game is the poll snapshot.
        0x300 | 0x301 => return unsafe { keyboard(e, game != 0) },
        0x400 => {
            // SAFETY: live client window; pass only copied positions to C.
            let moved = unsafe { menu_pointer() };
            if unsafe { Key_GetDest() } == CONSOLE {
                unsafe { console_pointer(); }
            } else if unsafe { IN_MenuOwnsPointer() } != 0 && moved {
                // SAFETY: menu counters belong to this thread.
                unsafe {
                    menu_mouse_moved = 1;
                    menu_mouse_motions = menu_mouse_motions.wrapping_add(1);
                }
            }
        }
        // SAFETY: IN_Decode supplied button fields on the client thread.
        0x401 | 0x402 => return unsafe { button(e) },
        0x403 => {
            // SAFETY: wheel processing cannot call out. The exclusive debt
            // borrow ends before the caller can deliver an edge and re-enter.
            if e.cursor == 0 { unsafe { LAST = Device::Mouse; } }
            let (debt, switching, threshold) = unsafe {
                (&mut *(&raw mut MOUSE.wheel), in_mode_set != 0, mwheelthreshold.value)
            };
            return keys::wheel(e, debt, switching, threshold);
        }
        // SAFETY: client-thread controller event with its own stack cursor.
        0x600..=0x606 | 0x651..=0x655 => return unsafe { controller_event(e) },
        _ => (),
    }
    0
}
