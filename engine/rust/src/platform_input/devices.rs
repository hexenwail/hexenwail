// SPDX-License-Identifier: GPL-2.0-or-later
// SDL3 gamepad and joystick lifecycle, from engine/h2shared/in_sdl.c.
// Copyright (C) 2001  contributors of the Anvil of Thyrion project
// Copyright (C) 2005-2012  Steven Atkinson, O.Sezer, Sander van Dijk
// Copyright (C) 2025  uHexen2 contributors
// Copyright (C) 2026 Hexenwail contributors.

#![deny(unsafe_op_in_unsafe_fn)]

use super::*;

cvars!(in_gamepad, joy_device, joy_led, joy_rumble, joy_always_active, joystick,
       in_gyro_cfgver);

const GAMEPAD: u32 = 0x2000;
pub(super) const GYRO: i32 = 2;

#[cfg(feature = "cmd")]
use crate::cmd::{Cmd_Argc, Cmd_Argv};
#[cfg(not(feature = "cmd"))]
extern "C" {
    fn Cmd_Argc() -> i32;
    fn Cmd_Argv(i: i32) -> Text;
}
#[cfg(feature = "cvar")]
use crate::cvar::Cvar_SetQuick;
#[cfg(not(feature = "cvar"))]
extern "C" {
    fn Cvar_SetQuick(var: *mut CvarC, value: Text);
}
#[cfg(feature = "cvar")]
pub(super) use crate::cvar::Cvar_SetValueQuick;
#[cfg(not(feature = "cvar"))]
extern "C" {
    pub(super) fn Cvar_SetValueQuick(var: *mut CvarC, value: f32);
}
#[cfg(feature = "strlcpy")]
use crate::strlcpy::q_strlcpy;
#[cfg(not(feature = "strlcpy"))]
extern "C" {
    fn q_strlcpy(dst: *mut c_char, src: Text, len: usize) -> usize;
}

#[cfg(feature = "cfgfile")]
use crate::cfgfile::{CFG_CloseConfig, CFG_OpenConfig, CFG_ReadCvars};
#[cfg(not(feature = "cfgfile"))]
extern "C" {
    fn CFG_OpenConfig(name: Text) -> i32;
    fn CFG_CloseConfig();
    fn CFG_ReadCvars(vars: *const Text, count: i32);
}

extern "C" {
    fn SDL_InitSubSystem(flags: u32) -> bool;
    fn SDL_QuitSubSystem(flags: u32);
    fn SDL_WasInit(flags: u32) -> u32;
    fn SDL_GetError() -> Text;
    fn SDL_free(ptr: *mut c_void);
    fn SDL_GetGamepads(count: *mut i32) -> *mut u32;
    fn SDL_GetGamepadNameForID(id: u32) -> Text;
    fn SDL_GetGamepadName(pad: Handle) -> Text;
    fn SDL_GetGamepadType(pad: Handle) -> i32;
    fn SDL_OpenGamepad(id: u32) -> Handle;
    fn SDL_CloseGamepad(pad: Handle);
    fn SDL_GamepadHasSensor(pad: Handle, sensor: i32) -> bool;
    fn SDL_SetGamepadSensorEnabled(pad: Handle, sensor: i32, enabled: bool) -> bool;
    fn SDL_SetGamepadLED(pad: Handle, r: u8, g: u8, b: u8) -> bool;
    fn SDL_RumbleGamepad(pad: Handle, low: u16, high: u16, duration: u32) -> bool;
    fn SDL_IsGamepad(id: u32) -> bool;
    fn SDL_GetJoysticks(count: *mut i32) -> *mut u32;
    fn SDL_OpenJoystick(id: u32) -> Handle;
    fn SDL_CloseJoystick(stick: Handle);
    fn SDL_GetJoystickName(stick: Handle) -> Text;
    fn SDL_GetNumJoystickAxes(stick: Handle) -> i32;
    fn SDL_GetNumJoystickHats(stick: Handle) -> i32;
    pub(super) fn SDL_GetJoystickAxis(stick: Handle, axis: i32) -> i16;
    fn SDL_GetJoystickFromID(id: u32) -> Handle;
    fn SDL_SetJoystickVirtualButton(stick: Handle, index: i32, down: bool) -> bool;
    fn SDL_SetJoystickVirtualAxis(stick: Handle, index: i32, value: i16) -> bool;
    fn SDL_SetJoystickVirtualHat(stick: Handle, index: i32, value: u8) -> bool;
    fn SDL_DetachVirtualJoystick(id: u32) -> bool;
    fn IN_AttachVirtual(kind: i32) -> u32;
    fn IN_ReadLED(s: Text, rgb: *mut i32) -> i32;
    fn Key_IsDown(key: i32) -> i32;
    fn atoi(s: Text) -> i32;
    static mut joy_altmodifier_pressed: i32;
}

pub(super) struct Pad {
    pub handle: Handle,
    id: u32,
    index: i32,
    brand: i32,
    pub gyro: bool,
}
const CLOSED: Pad = Pad { handle: null_mut(), id: 0, index: -1, brand: 0, gyro: false };
pub(super) static mut PAD: Pad = CLOSED;

pub(super) struct Raw {
    pub stick: Handle,
    id: u32,
    pub axes: i32,
    buttons: u32,
    pub relative: [f32; 6],
}
pub(super) static mut RAW: Raw = Raw {
    stick: null_mut(), id: 0, axes: 0, buttons: 0, relative: [0.; 6],
};

mod policy {
    #![forbid(unsafe_code)]
    use super::*;

    pub(super) fn brand(kind: i32) -> (i32, &'static CStr) {
        match kind {
            2..=3 => (1, c"Xbox"),
            4..=6 => (2, c"PlayStation"),
            7..=10 => (3, c"Nintendo Switch"),
            _ => (0, c"unknown"),
        }
    }

    pub(super) fn led(rgb: [i32; 3]) -> [u8; 3] {
        rgb.map(|x| x.clamp(0, 255) as u8)
    }

    pub(super) fn rumble(v: f32, gain: f32) -> u16 {
        (v * gain * 65535.) as i32 as u16
    }

    pub(super) fn legacy_mode(version: i32, mode: i32) -> i32 {
        if version < 1 && matches!(mode, 2 | 3) { mode } else { -1 }
    }

    // Return values only: a device can be replaced between delivered edges.
    pub(super) enum Action {
        Axis(usize), Hat, Button(i32), OpenStick, Pad(Option<i32>),
        Remap(bool), Unplug(bool), Ignore,
    }

    pub(super) fn controller(e: &Event, raw: &Raw, pad: &Pad, switching: bool, advanced: bool) -> Action {
        let i = e.code as usize;
        match e.kind {
            0x600 if e.which == raw.id && advanced && (e.code as i32) < raw.axes => Action::Axis(i),
            0x602 if e.which == raw.id && !switching && i == 0 => Action::Hat,
            0x603 | 0x604 if e.which == raw.id && !switching && e.code < raw.buttons => {
                Action::Button(if i < 4 { JOY1 } else { AUX1 } + i as i32)
            }
            0x605 => Action::OpenStick,
            0x651 | 0x652 => {
                // SDL south/east/west/north, back, guide (unbound), start,
                // thumbs, shoulders, D-pad. Dedicated D-pad keys are bindable.
                const KEYS: [i32; 15] = [243, 244, 245, 246, 253, 0, 254, 251, 252,
                                         247, 248, 268, 269, 270, DPAD_RIGHT];
                Action::Pad(if !switching && (pad.handle.is_null() || pad.id == e.which) {
                    Some(signed(KEYS.get(i).copied().unwrap_or(0), e.down != 0))
                } else { None })
            }
            0x606 | 0x653 | 0x655 => Action::Remap(raw.id == e.which),
            0x654 => Action::Unplug(!pad.handle.is_null() && pad.id == e.which),
            _ => Action::Ignore,
        }
    }

    pub(super) fn relative(control: i32, value: i32, controls: &[Control; 4], debt: &mut f32) {
        if matches!(control, 18 | 20) { // relative pitch or yaw
            let v = value as f32 / 32768.;
            if v.abs() > controls[control as usize - 17].threshold.value {
                *debt += v;
            }
        }
    }

    pub(super) enum Command { Set, Remove, Add, Off, Replace(Option<i32>) }
    pub(super) enum Input { Button, Axis, Hat, Unknown }

    pub(super) fn command(verb: &[u8]) -> Command {
        if verb.eq_ignore_ascii_case(b"set") { Command::Set }
        else if verb.eq_ignore_ascii_case(b"remove") { Command::Remove }
        else if verb.eq_ignore_ascii_case(b"add") { Command::Add }
        else if verb.eq_ignore_ascii_case(b"off") { Command::Off }
        else { Command::Replace(model(verb)) }
    }

    pub(super) fn model(kind: &[u8]) -> Option<i32> {
        if kind.eq_ignore_ascii_case(b"ps5") { Some(1) }
        else if kind.eq_ignore_ascii_case(b"xbox") { Some(0) }
        else if kind.eq_ignore_ascii_case(b"stick") { Some(2) }
        else { None }
    }

    pub(super) fn input(kind: &[u8]) -> Input {
        if kind.eq_ignore_ascii_case(b"button") { Input::Button }
        else if kind.eq_ignore_ascii_case(b"axis") { Input::Axis }
        else if kind.eq_ignore_ascii_case(b"hat") { Input::Hat }
        else { Input::Unknown }
    }
}

/// # Safety
/// Query only on the client thread that owns the pad.
#[no_mangle]
pub unsafe extern "C" fn IN_GetGamepadType() -> i32 {
    // SAFETY: copy the client-owned brand, not a handle or reference.
    unsafe { PAD.brand }
}

/// # Safety
/// Query only on the client thread that owns the pad.
#[no_mangle]
pub unsafe extern "C" fn IN_HasGamepad() -> i32 {
    // SAFETY: the handle changes only on this thread.
    (!unsafe { PAD.handle }.is_null()) as i32
}

/// # Safety
/// Client thread only. Consume the nullable SDL name before a device change.
#[no_mangle]
pub unsafe extern "C" fn IN_GamepadName() -> Text {
    // SAFETY: the current handle stays open through SDL's lookup.
    let pad = unsafe { PAD.handle };
    if pad.is_null() { null() } else { unsafe { SDL_GetGamepadName(pad) } }
}

/// # Safety
/// Client thread with joy_led registered and pad state live.
unsafe fn apply_led() {
    // SAFETY: a non-null cvar string has at least its terminator.
    let s = unsafe { joy_led.string };
    if unsafe { PAD.handle.is_null() || s.is_null() || *s == 0 } { return; }
    let mut rgb = [0; 3];
    // SAFETY: IN_ReadLED reads the live cvar synchronously and writes at
    // most three ints; no reference to the pad spans either call.
    if unsafe { IN_ReadLED(s, rgb.as_mut_ptr()) } == 3 {
        let [r, g, b] = policy::led(rgb);
        unsafe { SDL_SetGamepadLED(PAD.handle, r, g, b); }
    }
}

/// # Safety
/// Run as joy_led's callback on the client thread.
#[no_mangle]
pub unsafe extern "C" fn IN_JoyLEDChanged(_: *mut CvarC) {
    // SAFETY: callback runs with the new joy_led string installed.
    unsafe { apply_led(); }
}

/// # Safety
/// The client thread must own any open SDL gamepad.
unsafe fn close_pad(led_off: bool) {
    // SAFETY: SDL owns the open handle until its matching close. Invalidate
    // the client cache immediately afterwards, before further input.
    if unsafe { PAD.handle.is_null() } { return; }
    if led_off { unsafe { SDL_SetGamepadLED(PAD.handle, 0, 0, 0); } }
    unsafe { SDL_CloseGamepad(PAD.handle); PAD = CLOSED; }
    // SAFETY: the same thread owns the old pad's flick state.
    unsafe { motion::reset_flick(); }
}

/// # Safety
/// Client thread with SDL gamepads initialized and device cvars registered.
unsafe fn open_pad(id: u32, verb: &CStr) -> bool {
    // SAFETY: replace the client's single owned gamepad with SDL's result.
    unsafe { close_pad(false); }
    unsafe { PAD.handle = SDL_OpenGamepad(id); }
    if unsafe { PAD.handle.is_null() } {
        // SAFETY: SDL's current error is consumed immediately as %s.
        unsafe { log!(c"Gamepad open failed: %s\n", SDL_GetError()); }
        return false;
    }
    // SAFETY: non-null, newly opened pad; publish id and brand before logging.
    unsafe { PAD.id = id; }
    let (brand, name) = policy::brand(unsafe { SDL_GetGamepadType(PAD.handle) });
    unsafe { PAD.brand = brand; }
    // SAFETY: use live C strings for the three %s fields, no device borrow.
    unsafe { log!(c"Gamepad %s: \"%s\" (%s)\n", verb.as_ptr(), IN_GamepadName(), name.as_ptr()); }
    // SAFETY: use the current device at each step, not a handle cached
    // across a client callback.
    unsafe { apply_led(); }
    if unsafe { SDL_GamepadHasSensor(PAD.handle, GYRO) } {
        unsafe { PAD.gyro = SDL_SetGamepadSensorEnabled(PAD.handle, GYRO, true); }
        // SAFETY: literal formats with at most SDL's current error string.
        if unsafe { PAD.gyro } {
            unsafe { log!(c"  gyro: enabled\n"); }
        } else {
            unsafe { log!(c"  gyro: enable failed (%s)\n", SDL_GetError()); }
        }
    }
    true
}

// SDL owns the list returned on each enumeration. Copy only an ID/index
// before opening a pad or invoking a cvar callback, never the whole list.
/// # Safety
/// Enumerate from the SDL client thread.
unsafe fn pad_count() -> i32 {
    let mut n = 0;
    // SAFETY: SDL fills the local count and transfers its list for SDL_free.
    let ids = unsafe { SDL_GetGamepads(&mut n) };
    if !ids.is_null() { unsafe { SDL_free(ids.cast()); } }
    n
}

/// # Safety
/// Enumerate from the SDL client thread.
unsafe fn pad_index(id: u32) -> i32 {
    let mut n = 0;
    // SAFETY: SDL returns null or a private allocation with n initialized IDs.
    let ids = unsafe { SDL_GetGamepads(&mut n) };
    let mut index = -1;
    if !ids.is_null() {
        // SAFETY: the slice is confined to the search and dead before free.
        let list = unsafe { core::slice::from_raw_parts(ids, n as usize) };
        if let Some(i) = list.iter().rposition(|&v| v == id) { index = i as i32; }
        unsafe { SDL_free(ids.cast()); }
    }
    index
}

/// # Safety
/// Client thread with the joy_device cvar registered.
unsafe fn set_device(index: i32) {
    // First: the joy_device callback compares against this index.
    // SAFETY: publish by value, never borrow state across the setter.
    unsafe { PAD.index = index; }
    if unsafe { joy_device.value } as i32 != index {
        unsafe { Cvar_SetValueQuick(&raw mut joy_device, index as f32); }
    }
}

/// # Safety
/// Client thread with SDL and joy_device live.
unsafe fn sync_index() {
    // SAFETY: copy only the current id into the SDL enumeration.
    if !unsafe { PAD.handle }.is_null() {
        let index = unsafe { pad_index(PAD.id) };
        // A second unplug may already be queued. Don't write -1 and turn
        // an unplugged pad into the player's explicit 'none' selection.
        // SAFETY: no enumeration data survives this cvar callback.
        if index >= 0 { unsafe { set_device(index); } }
    }
}

/// # Safety
/// Client thread with the SDL gamepad subsystem and device cvars live.
unsafe fn use_pad(index: i32, verb: &CStr) {
    if index < 0 {
        // SAFETY: close the owned device before publishing explicit 'none'.
        unsafe { close_pad(true); }
        unsafe { set_device(-1); }
        return;
    }
    let mut n = 0;
    // SAFETY: SDL supplies n IDs or null. The index is nonnegative and
    // checked against n, and the list is freed before opening or reentry.
    let ids = unsafe { SDL_GetGamepads(&mut n) };
    if ids.is_null() { return; }
    let id = if index < n { unsafe { *ids.add(index as usize) } } else { 0 };
    unsafe { SDL_free(ids.cast()); }
    // SAFETY: use only the ID, and call the setter after opening succeeds.
    if id != 0 && unsafe { id == PAD.id || open_pad(id, verb) } {
        unsafe { set_device(index); }
    }
}

/// # Safety
/// Client thread with SDL and device cvars live.
unsafe fn setup_pad() {
    // SAFETY: read the client setting after enumeration and pass only values.
    let n = unsafe { pad_count() };
    if n > 0 {
        let index = (unsafe { joy_device.value } as i32).clamp(-1, n - 1);
        unsafe { use_pad(index, c"opened"); }
    }
}

/// # Safety
/// On the client thread, `var` must point to the live joy_device cvar.
#[no_mangle]
pub unsafe extern "C" fn Joy_Device_f(var: *mut CvarC) {
    // SAFETY: finish reading the callback argument before reentering cvars.
    if unsafe { in_gamepad.integer != 0 && SDL_WasInit(GAMEPAD) != 0 && (*var).value as i32 != PAD.index } {
        unsafe { setup_pad(); }
    }
}

/// # Safety
/// Call on the SDL client thread with device cvars registered.
#[no_mangle]
pub unsafe extern "C" fn IN_UseNextGamepad(dir: i32) {
    // SAFETY: snapshot the count and initial index, never the device list.
    let n = unsafe { pad_count() };
    if n < 1 || unsafe { in_gamepad.integer } == 0 { return; }
    let mut j = unsafe { PAD.index };
    for _ in 0..n {
        j = (j + dir + n) % n;
        // SAFETY: read back the actual selection after any setter callback.
        unsafe { use_pad(j, c"opened"); }
        if unsafe { !PAD.handle.is_null() && PAD.index == j } { break; }
    }
}

// Raw sticks and mapped pads stay disjoint, even when joy_device is -1.
/// # Safety
/// Call on the SDL client thread with the joystick cvar live.
unsafe fn setup_joystick() {
    // SAFETY: check the current client state before asking SDL for devices.
    if unsafe { !RAW.stick.is_null() || joystick.integer == 0 || SDL_WasInit(GAMEPAD) == 0 } { return; }
    let mut n = 0;
    // SAFETY: SDL transfers a list of n initialized IDs, or null.
    let ids = unsafe { SDL_GetJoysticks(&mut n) };
    if !ids.is_null() {
        for i in 0..n {
            // SAFETY: i is in the private list. Copy the ID before SDL or
            // console calls, publishing the returned handle on this thread.
            let id = unsafe { *ids.add(i as usize) };
            if unsafe { SDL_IsGamepad(id) } { continue; }
            unsafe { RAW.stick = SDL_OpenJoystick(id); }
            if unsafe { RAW.stick.is_null() } {
                // SAFETY: consume SDL's current error as %s.
                unsafe { log!(c"Joystick open failed: %s\n", SDL_GetError()); }
                continue;
            }
            // SAFETY: query the newly opened joystick and bound its axes
            // by the six registered controls. AUX29..32 belong to the POV.
            unsafe {
                RAW.id = id;
                RAW.axes = SDL_GetNumJoystickAxes(RAW.stick).min(6);
                RAW.buttons = if SDL_GetNumJoystickHats(RAW.stick) > 0 { 28 } else { 32 };
            }
            // SAFETY: immediate SDL name and int axis count match the format.
            unsafe { log!(c"Joystick opened: \"%s\" (%d axes)\n", SDL_GetJoystickName(RAW.stick), RAW.axes); }
            break;
        }
    }
    // SAFETY: free the enumeration once; SDL_free accepts null.
    unsafe { SDL_free(ids.cast()); }
}

/// # Safety
/// Client thread with live key state and a JOY or AUX key number.
unsafe fn joystick_key(key: i32, down: bool) -> i32 {
    // SAFETY: the caller bounded the joystick key before this lookup.
    if unsafe { Key_IsDown(key) } == down as i32 { return 0; }
    // SAFETY: client-owned state and names consumed by the two %s fields.
    unsafe { LAST = Device::Joystick; }
    if unsafe { in_debugkeys.integer } != 0 {
        unsafe {
            log!(c"in_debugkeys: %s joystick -> %s\n", if down { c"down" } else { c"up" }.as_ptr(),
                 Key_KeynumToString(key));
        }
    }
    signed(key, down)
}

/// # Safety
/// Client thread with SDL and key state live. Cursor belongs to this caller.
unsafe fn close_joystick(cursor: &mut i32) -> i32 {
    // SAFETY: query the client-owned stick on every resumed call.
    if !unsafe { RAW.stick }.is_null() {
        // Release just this stick, one key per trip to Key_Event.
        for key in (*cursor).max(JOY1)..=AUX29 + 3 {
            // SAFETY: key is bounded by the joystick key range.
            let release = unsafe { joystick_key(key, false) };
            if release != 0 {
                *cursor = key + 1;
                return release;
            }
        }
        // SAFETY: release the owned stick once, invalidating it before logging.
        unsafe {
            SDL_CloseJoystick(RAW.stick);
            RAW.stick = null_mut();
            RAW.id = 0;
            RAW.relative = [0.; 6];
        }
        // SAFETY: literal format, no arguments.
        unsafe { log!(c"Joystick closed\n"); }
    }
    *cursor = 0;
    0
}

/// # Safety
/// Client thread with a private cursor initially zero. Deliver each returned
/// release before resuming with that cursor.
#[no_mangle]
pub unsafe extern "C" fn IN_JoystickChange(enable: i32, cursor: &mut i32) -> i32 {
    // SAFETY: the client owns the active stick; no state borrow spans delivery.
    if enable == 0 { return unsafe { close_joystick(cursor) }; }
    unsafe { setup_joystick(); }
    0
}

/// # Safety
/// Client command with joystick and axis cvars registered.
#[no_mangle]
pub unsafe extern "C" fn IN_JoyAdvancedUpdate_f() {
    // SAFETY: query client state after discovery. The format takes an int.
    unsafe { setup_joystick(); }
    if unsafe { RAW.stick.is_null() } {
        unsafe { log!(c"No active unmapped joystick (joystick %d)\n", joystick.integer); }
        return;
    }
    // SAFETY: consume the SDL name immediately; setup bounded axes by six.
    unsafe { log!(c"Joystick: %s\n", SDL_GetJoystickName(RAW.stick)); }
    for i in 0..unsafe { RAW.axes } {
        // SAFETY: live cvar name and a promoted double match the format.
        unsafe {
            log!(c"  %s: %+.3f\n", joyadvaxis[i as usize].name,
                 SDL_GetJoystickAxis(RAW.stick, i) as f64 / 32768.);
        }
    }
}

/// # Safety
/// Call on the SDL client thread after argument and device cvar initialization.
#[no_mangle]
pub unsafe extern "C" fn IN_StartupGamepad() {
    // SAFETY: read startup state with static argument strings.
    if unsafe { safemode != 0 || COM_CheckParm(c"-nojoy".as_ptr()) != 0 ||
                COM_CheckParm(c"-nogamepad".as_ptr()) != 0 } {
        return;
    }
    // SAFETY: initialize on SDL's thread and consume its current error as %s.
    if !unsafe { SDL_InitSubSystem(GAMEPAD) } {
        unsafe { log!(c"Couldn't init SDL gamepad: %s\n", SDL_GetError()); }
        return;
    }
    // SAFETY: subsystem now live; SDL transfers n IDs or a null error result.
    unsafe { setup_joystick(); }
    let mut n = 0;
    let ids = unsafe { SDL_GetGamepads(&mut n) };
    if ids.is_null() {
        // SAFETY: SDL's error string is consumed immediately.
        unsafe { log!(c"Gamepads: could not list devices (%s)\n", SDL_GetError()); }
        return;
    }
    // SAFETY: literal formats with no arguments or the int list count.
    if n == 0 {
        unsafe { debug!(c"Gamepads: none detected\n"); }
    } else {
        unsafe { debug!(c"Gamepads detected: %d\n", n); }
        for i in 0..n {
            // SAFETY: bounded ID from the private list; name used immediately.
            let id = unsafe { *ids.add(i as usize) };
            unsafe { debug!(c"  #%d: \"%s\"\n", i, SDL_GetGamepadNameForID(id)); }
        }
        // SAFETY: no list borrow crosses the client setup callback.
        if unsafe { in_gamepad.integer } != 0 { unsafe { setup_pad(); } }
    }
    // SAFETY: release this enumeration exactly once.
    unsafe { SDL_free(ids.cast()); }
}

/// # Safety
/// Client thread, after releasing any unmapped joystick.
#[no_mangle]
pub unsafe extern "C" fn IN_ShutdownGamepad() {
    // SAFETY: close the owned pad before shutting down its subsystem.
    unsafe { close_pad(true); }
    if unsafe { SDL_WasInit(GAMEPAD) } != 0 { unsafe { SDL_QuitSubSystem(GAMEPAD); } }
}

/// # Safety
/// Client thread with a decoded SDL event and its own resumable stack cursor.
pub(super) unsafe fn controller_event(e: &mut Event) -> i32 {
    use policy::Action;
    // SAFETY: the client owns these devices. Policy only inspects them; all
    // borrows expire before any SDL, key, cvar or console call.
    let action = unsafe {
        policy::controller(e, &*(&raw const RAW), &*(&raw const PAD),
                           in_mode_set != 0, joyadvanced.integer != 0)
    };
    match action {
        Action::Axis(i) => {
            // SAFETY: decoded axis is a byte below RAW.axes (at most six).
            // The control cvars and the relative accumulator are disjoint.
            let (control, controls, debt) = unsafe {
                (joyadvaxis[i].integer, &*(&raw const joy_control), &mut *(&raw mut RAW.relative[i]))
            };
            policy::relative(control, e.value, controls, debt);
        }
        Action::Hat => {
            while e.cursor < 4 {
                let dir = e.cursor;
                e.cursor += 1;
                // SAFETY: the four hat positions own AUX29..32.
                let key = unsafe { joystick_key(AUX29 + dir, e.value & (1 << dir) != 0) };
                if key != 0 { return key; }
            }
        }
        // SAFETY: controller classified a button in the owned key range.
        Action::Button(key) => return unsafe { joystick_key(key, e.down != 0) },
        // SAFETY: discovery runs on the owning SDL thread.
        Action::OpenStick => unsafe { setup_joystick() },
        Action::Pad(key) => {
            // SAFETY: even suppressed pad edges update the client's last device.
            unsafe { LAST = Device::Pad; }
            if let Some(key) = key { return key; }
        }
        Action::Remap(was_raw) => {
            // Removal or promotion of an unmapped stick by a new mapping.
            if was_raw {
                // SAFETY: release through the caller's private cursor.
                let key = unsafe { close_joystick(&mut e.cursor) };
                if key != 0 { return key; }
                // SAFETY: the old stick has finished releasing.
                unsafe { setup_joystick(); }
            }
            if e.kind == 0x653 {
                // SAFETY: consult the live selection after any stick change.
                if !unsafe { PAD.handle }.is_null() {
                    unsafe { sync_index(); }
                } else if unsafe { in_gamepad.integer != 0 && joy_device.value as i32 != -1 } {
                    unsafe { use_pad(pad_index(e.which), c"connected"); }
                }
            }
        }
        Action::Unplug(selected) => {
            if selected {
                // SAFETY: no arguments in the log; close the selected pad
                // before choosing a replacement from the fresh SDL list.
                unsafe { log!(c"Gamepad disconnected\n"); }
                unsafe { close_pad(false); }
                if unsafe { in_gamepad.integer } != 0 { unsafe { setup_pad(); } }
            } else {
                // SAFETY: sync the client's index without changing selection.
                unsafe { sync_index(); }
            }
            // SAFETY: rediscover unmapped devices only after pad callbacks.
            unsafe { setup_joystick(); }
        }
        Action::Ignore => (),
    }
    e.cursor = 0;
    0
}

/// # Safety
/// Call on the client thread with the device cvars live.
pub(super) unsafe fn joy_active() -> bool {
    // SAFETY: copy status without borrowing LAST or retaining a handle.
    let (open, always, used) = unsafe {
        (!PAD.handle.is_null(), joy_always_active.integer != 0, matches!(LAST, Device::Pad))
    };
    open && (always || used)
}

/// # Safety
/// Call on the client thread that owns gamepad and calibration state.
#[no_mangle]
pub unsafe extern "C" fn IN_GPRumble(low: f32, high: f32, duration: u32) {
    // SAFETY: read client calibration and gain without calling out.
    if unsafe { !joy_active() || motion::calibrating() } { return; }
    let gain = unsafe { joy_rumble.value };
    if gain <= 0. { return; }
    let [low, high] = [low, high].map(|v| policy::rumble(v, gain));
    // SAFETY: joy_active established an open pad; no intervening callbacks.
    unsafe { SDL_RumbleGamepad(PAD.handle, low, high, duration); }
}

/// # Safety
/// Client command thread only.
#[no_mangle]
pub unsafe extern "C" fn IN_JoyAltModifierDown() {
    // SAFETY: this thread owns the modifier flag.
    unsafe { joy_altmodifier_pressed = 1; }
}

/// # Safety
/// Client command thread only.
#[no_mangle]
pub unsafe extern "C" fn IN_JoyAltModifierUp() {
    // SAFETY: this thread owns the modifier flag.
    unsafe { joy_altmodifier_pressed = 0; }
}

// Config files written before #723 used 2 for stick suppression and 3 for
// off-while-held. Peek at config.cfg only; consume the remap exactly once
// on the matching assignment, so later autoexec/console changes stand.
static mut LEGACY_MODE: i32 = -1;

/// # Safety
/// Client thread, with gyro cvars registered and the config reader set up.
#[no_mangle]
pub unsafe extern "C" fn IN_GyroPeekConfig() {
    let mut mode = [0; 64];
    let mut version = [0; 64];
    // SAFETY: copy registered strings into disjoint bounded stack buffers
    // before any setter can invalidate them. No cvar references are held.
    unsafe {
        LEGACY_MODE = -1;
        q_strlcpy(mode.as_mut_ptr(), gyro_mode.string, mode.len());
        q_strlcpy(version.as_mut_ptr(), in_gyro_cfgver.string, version.len());
    }
    // SAFETY: setters copy the static and registered default strings.
    unsafe { Cvar_SetQuick(&raw mut in_gyro_cfgver, c"0".as_ptr()); }
    unsafe { Cvar_SetQuick(&raw mut gyro_mode, gyro_mode.default_string); }
    let vars = [c"in_gyro_cfgver".as_ptr(), c"gyro_mode".as_ptr()];
    // SAFETY: exactly two static names; read back values after callbacks.
    unsafe { CFG_ReadCvars(vars.as_ptr(), 2); }
    let (cfgver, current) = unsafe { (in_gyro_cfgver.integer, gyro_mode.integer) };
    let pending = policy::legacy_mode(cfgver, current);
    // SAFETY: saved strings are terminated and copied before returning.
    unsafe { Cvar_SetQuick(&raw mut in_gyro_cfgver, version.as_ptr()); }
    // Force a transition when the config is executed, even on a game switch.
    let restore = if pending < 0 { mode.as_ptr() } else { unsafe { gyro_mode.default_string } };
    // SAFETY: publish the pending migration after any setter reentry.
    unsafe { Cvar_SetQuick(&raw mut gyro_mode, restore); }
    unsafe { LEGACY_MODE = pending; }
}

/// # Safety
/// Client thread with exclusive access to the config reader.
#[no_mangle]
pub unsafe extern "C" fn IN_GyroNewGame() {
    // SAFETY: registration makes the cvar strings live; bracket the peek
    // with matching config calls, even if the file does not exist.
    if unsafe { gyro_mode.flags } & (1 << 10) != 0 {
        unsafe { CFG_OpenConfig(c"config.cfg".as_ptr()); }
        unsafe { IN_GyroPeekConfig(); }
        unsafe { CFG_CloseConfig(); }
    }
}

/// # Safety
/// Client callback; `var` must be the registered, stable gyro_mode node.
#[no_mangle]
pub unsafe extern "C" fn IN_GyroModeChanged(var: *mut CvarC) {
    // SAFETY: inspect the live node and consume the migration before
    // reentering this callback. No cvar reference spans the setter.
    let old = unsafe { LEGACY_MODE };
    if old < 0 || unsafe { (*var).integer } != old { return; }
    unsafe { LEGACY_MODE = -1; }
    unsafe { Cvar_SetValueQuick(var, if old == 2 { 4. } else { 2. }); }
    // SAFETY: reread the stable node; both arguments are ints.
    unsafe { log!(c"gyro_mode %d from an older config.cfg is now %d (#723)\n", old, (*var).integer); }
}

// in_virtualpad goes through real SDL attach/detach and hotplug events.
const MAX_VIRTUAL: usize = 4;
static mut VIRTUAL: [u32; MAX_VIRTUAL] = [0; MAX_VIRTUAL];
static mut COUNT: usize = 0;

/// # Safety
/// Client thread with `n` a live virtual slot. SDL queues, rather than
/// delivering, the resulting hotplug event.
unsafe fn detach(n: usize) {
    // SAFETY: copy the slot ID and release it before compacting the table.
    unsafe { SDL_DetachVirtualJoystick(VIRTUAL[n]); }
    // SAFETY: only this command changes slots, and no callbacks run here.
    let (slots, count) = unsafe { (&mut *(&raw mut VIRTUAL), &mut *(&raw mut COUNT)) };
    *count -= 1;
    for j in n..*count { slots[j] = slots[j + 1]; }
}

/// # Safety
/// Client command thread with Cmd_Argv strings live until the next command.
#[no_mangle]
pub unsafe extern "C" fn IN_VirtualPad_f() {
    use policy::{Command, Input};
    // SAFETY: Cmd_Argv returns a terminated string (empty for absent args).
    // Decode each token immediately, never retaining it across SDL calls.
    let command = policy::command(unsafe { CStr::from_ptr(Cmd_Argv(1)) }.to_bytes());
    if let Command::Set = command {
        // SAFETY: current command context; literal log takes no arguments.
        if unsafe { Cmd_Argc() } != 6 {
            unsafe { log!(c"usage: in_virtualpad set N button|axis|hat INDEX VALUE\n"); }
            return;
        }
        // SAFETY: these arguments belong to the checked invocation. Keep
        // libc's integer conversion; it does not retain the argument.
        let n = unsafe { atoi(Cmd_Argv(2)) } as usize;
        let input = policy::input(unsafe { CStr::from_ptr(Cmd_Argv(3)) }.to_bytes());
        let index = unsafe { atoi(Cmd_Argv(4)) };
        let value = unsafe { atoi(Cmd_Argv(5)) };
        // SAFETY: only active slots can supply a device ID.
        let stick = if n < unsafe { COUNT } { unsafe { SDL_GetJoystickFromID(VIRTUAL[n]) } }
                    else { null_mut() };
        if stick.is_null() {
            // SAFETY: literal format, no arguments.
            unsafe { log!(c"in_virtualpad: device not open\n"); }
        } else {
            // SAFETY: SDL validates index on this just-looked-up open stick.
            match input {
                Input::Button => unsafe { SDL_SetJoystickVirtualButton(stick, index, value != 0); },
                Input::Axis => unsafe { SDL_SetJoystickVirtualAxis(stick, index, value as i16); },
                Input::Hat => unsafe { SDL_SetJoystickVirtualHat(stick, index, value as u8); },
                Input::Unknown => (),
            }
        }
        return;
    }
    if let Command::Remove = command {
        // SAFETY: immediate conversion, then remove only an active slot.
        let n = unsafe { atoi(Cmd_Argv(2)) } as usize;
        if n < unsafe { COUNT } { unsafe { detach(n); } }
        return;
    }
    let model = if let Command::Add = command {
        // SAFETY: parse the current terminated argument synchronously.
        policy::model(unsafe { CStr::from_ptr(Cmd_Argv(2)) }.to_bytes())
    } else {
        // SAFETY: detach from the end of the client's live prefix.
        while unsafe { COUNT } != 0 { unsafe { detach(COUNT - 1); } }
        let Command::Replace(model) = command else { return; };
        model
    };
    let Some(model) = model else {
        // SAFETY: literal format, no arguments.
        unsafe { log!(c"usage: in_virtualpad [add] ps5 | xbox | stick, remove N, set N button|axis|hat INDEX VALUE, off\n"); }
        return;
    };
    // SAFETY: client-only table; count argument matches %d.
    if unsafe { COUNT } == MAX_VIRTUAL {
        unsafe { log!(c"in_virtualpad: %d virtual pads already\n", MAX_VIRTUAL as i32); }
        return;
    }
    // SAFETY: attach a recognized model only after initializing SDL.
    let id = if unsafe { SDL_WasInit(GAMEPAD) != 0 || SDL_InitSubSystem(GAMEPAD) } {
        unsafe { IN_AttachVirtual(model) }
    } else { 0 };
    if id == 0 {
        // SAFETY: SDL's current error matches %s.
        unsafe { log!(c"in_virtualpad: %s\n", SDL_GetError()); }
    } else {
        // SAFETY: a slot was reserved above; SDL only queues hotplug events.
        unsafe { VIRTUAL[COUNT] = id; COUNT += 1; }
    }
}
