// SPDX-License-Identifier: GPL-2.0-or-later
// SDL3 gamepad and joystick lifecycle, from engine/h2shared/in_sdl.c.
// Copyright (C) 2001  contributors of the Anvil of Thyrion project
// Copyright (C) 2005-2012  Steven Atkinson, O.Sezer, Sander van Dijk
// Copyright (C) 2025  uHexen2 contributors
// Copyright (C) 2026 Hexenwail contributors.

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

#[no_mangle]
pub unsafe extern "C" fn IN_GetGamepadType() -> i32 { PAD.brand }
#[no_mangle]
pub unsafe extern "C" fn IN_HasGamepad() -> i32 { (!PAD.handle.is_null()) as i32 }
#[no_mangle]
pub unsafe extern "C" fn IN_GamepadName() -> Text {
    if PAD.handle.is_null() { null() } else { SDL_GetGamepadName(PAD.handle) }
}

unsafe fn apply_led() {
    let s = joy_led.string;
    if PAD.handle.is_null() || s.is_null() || *s == 0 { return; }
    let mut rgb = [0; 3];
    if IN_ReadLED(s, rgb.as_mut_ptr()) == 3 {
        let [r, g, b] = rgb.map(|x| x.clamp(0, 255) as u8);
        SDL_SetGamepadLED(PAD.handle, r, g, b);
    }
}

#[no_mangle]
pub unsafe extern "C" fn IN_JoyLEDChanged(_: *mut CvarC) { apply_led(); }

unsafe fn close_pad(led_off: bool) {
    if PAD.handle.is_null() { return; }
    if led_off { SDL_SetGamepadLED(PAD.handle, 0, 0, 0); }
    SDL_CloseGamepad(PAD.handle);
    PAD = CLOSED;
    motion::reset_flick();
}

unsafe fn open_pad(id: u32, verb: &CStr) -> bool {
    close_pad(false);
    PAD.handle = SDL_OpenGamepad(id);
    if PAD.handle.is_null() {
        log!(c"Gamepad open failed: %s\n", SDL_GetError());
        return false;
    }
    PAD.id = id;
    let (brand, name) = match SDL_GetGamepadType(PAD.handle) {
        2..=3 => (1, c"Xbox"),
        4..=6 => (2, c"PlayStation"),
        7..=10 => (3, c"Nintendo Switch"),
        _ => (0, c"unknown"),
    };
    PAD.brand = brand;
    log!(c"Gamepad %s: \"%s\" (%s)\n", verb.as_ptr(), IN_GamepadName(), name.as_ptr());
    apply_led();
    if SDL_GamepadHasSensor(PAD.handle, GYRO) {
        PAD.gyro = SDL_SetGamepadSensorEnabled(PAD.handle, GYRO, true);
        if PAD.gyro {
            log!(c"  gyro: enabled\n");
        } else {
            log!(c"  gyro: enable failed (%s)\n", SDL_GetError());
        }
    }
    true
}

// SDL owns the list returned on each enumeration. Copy only an ID/index
// before opening a pad or invoking a cvar callback, never the whole list.
unsafe fn pad_count() -> i32 {
    let mut n = 0;
    let ids = SDL_GetGamepads(&mut n);
    if !ids.is_null() { SDL_free(ids.cast()); }
    n
}

unsafe fn pad_index(id: u32) -> i32 {
    let mut n = 0;
    let ids = SDL_GetGamepads(&mut n);
    let mut index = -1;
    if !ids.is_null() {
        for i in 0..n {
            if *ids.add(i as usize) == id { index = i; }
        }
        SDL_free(ids.cast());
    }
    index
}

unsafe fn set_device(index: i32) {
    // First: the joy_device callback compares against this index.
    PAD.index = index;
    if joy_device.value as i32 != index {
        Cvar_SetValueQuick(&raw mut joy_device, index as f32);
    }
}

unsafe fn sync_index() {
    if !PAD.handle.is_null() {
        let index = pad_index(PAD.id);
        // A second unplug may already be queued. Don't write -1 and turn
        // an unplugged pad into the player's explicit 'none' selection.
        if index >= 0 { set_device(index); }
    }
}

unsafe fn use_pad(index: i32, verb: &CStr) {
    if index < 0 {
        close_pad(true);
        set_device(-1);
        return;
    }
    let mut n = 0;
    let ids = SDL_GetGamepads(&mut n);
    if ids.is_null() { return; }
    let id = if index < n { *ids.add(index as usize) } else { 0 };
    SDL_free(ids.cast());
    if id != 0 && (id == PAD.id || open_pad(id, verb)) { set_device(index); }
}

unsafe fn setup_pad() {
    let n = pad_count();
    if n > 0 { use_pad((joy_device.value as i32).clamp(-1, n - 1), c"opened"); }
}

#[no_mangle]
pub unsafe extern "C" fn Joy_Device_f(var: *mut CvarC) {
    if in_gamepad.integer != 0 && SDL_WasInit(GAMEPAD) != 0 && (*var).value as i32 != PAD.index {
        setup_pad();
    }
}

#[no_mangle]
pub unsafe extern "C" fn IN_UseNextGamepad(dir: i32) {
    let n = pad_count();
    if n < 1 || in_gamepad.integer == 0 { return; }
    let mut j = PAD.index;
    for _ in 0..n {
        j = (j + dir + n) % n;
        use_pad(j, c"opened");
        if !PAD.handle.is_null() && PAD.index == j { break; }
    }
}

// Raw sticks and mapped pads stay disjoint, even when joy_device is -1.
unsafe fn setup_joystick() {
    if !RAW.stick.is_null() || joystick.integer == 0 || SDL_WasInit(GAMEPAD) == 0 { return; }
    let mut n = 0;
    let ids = SDL_GetJoysticks(&mut n);
    if !ids.is_null() {
        for i in 0..n {
            let id = *ids.add(i as usize);
            if SDL_IsGamepad(id) { continue; }
            RAW.stick = SDL_OpenJoystick(id);
            if RAW.stick.is_null() {
                log!(c"Joystick open failed: %s\n", SDL_GetError());
                continue;
            }
            RAW.id = id;
            RAW.axes = SDL_GetNumJoystickAxes(RAW.stick).min(6);
            // AUX29..32 belong to the POV, if present.
            RAW.buttons = if SDL_GetNumJoystickHats(RAW.stick) > 0 { 28 } else { 32 };
            log!(c"Joystick opened: \"%s\" (%d axes)\n", SDL_GetJoystickName(RAW.stick), RAW.axes);
            break;
        }
    }
    SDL_free(ids.cast());
}

unsafe fn joystick_key(key: i32, down: bool) -> i32 {
    if Key_IsDown(key) == down as i32 { return 0; }
    LAST = Device::Joystick;
    if in_debugkeys.integer != 0 {
        log!(c"in_debugkeys: %s joystick -> %s\n", if down { c"down" } else { c"up" }.as_ptr(),
             Key_KeynumToString(key));
    }
    signed(key, down)
}

unsafe fn close_joystick(cursor: &mut i32) -> i32 {
    if !RAW.stick.is_null() {
        // Release just this stick, one key per trip to Key_Event.
        for key in (*cursor).max(JOY1)..=AUX29 + 3 {
            let release = joystick_key(key, false);
            if release != 0 {
                *cursor = key + 1;
                return release;
            }
        }
        SDL_CloseJoystick(RAW.stick);
        RAW.stick = null_mut();
        RAW.id = 0;
        RAW.relative = [0.; 6];
        log!(c"Joystick closed\n");
    }
    *cursor = 0;
    0
}

#[no_mangle]
pub unsafe extern "C" fn IN_JoystickChange(enable: i32, cursor: &mut i32) -> i32 {
    if enable == 0 { return close_joystick(cursor); }
    setup_joystick();
    0
}

#[no_mangle]
pub unsafe extern "C" fn IN_JoyAdvancedUpdate_f() {
    setup_joystick();
    if RAW.stick.is_null() {
        log!(c"No active unmapped joystick (joystick %d)\n", joystick.integer);
        return;
    }
    log!(c"Joystick: %s\n", SDL_GetJoystickName(RAW.stick));
    for i in 0..RAW.axes {
        log!(c"  %s: %+.3f\n", joyadvaxis[i as usize].name,
             SDL_GetJoystickAxis(RAW.stick, i) as f64 / 32768.);
    }
}

#[no_mangle]
pub unsafe extern "C" fn IN_StartupGamepad() {
    if safemode != 0 || COM_CheckParm(c"-nojoy".as_ptr()) != 0 || COM_CheckParm(c"-nogamepad".as_ptr()) != 0 {
        return;
    }
    if !SDL_InitSubSystem(GAMEPAD) {
        log!(c"Couldn't init SDL gamepad: %s\n", SDL_GetError());
        return;
    }
    setup_joystick();
    let mut n = 0;
    let ids = SDL_GetGamepads(&mut n);
    if ids.is_null() {
        log!(c"Gamepads: could not list devices (%s)\n", SDL_GetError());
        return;
    }
    if n == 0 {
        debug!(c"Gamepads: none detected\n");
    } else {
        debug!(c"Gamepads detected: %d\n", n);
        for i in 0..n {
            debug!(c"  #%d: \"%s\"\n", i, SDL_GetGamepadNameForID(*ids.add(i as usize)));
        }
        if in_gamepad.integer != 0 { setup_pad(); }
    }
    SDL_free(ids.cast());
}

#[no_mangle]
pub unsafe extern "C" fn IN_ShutdownGamepad() {
    close_pad(true);
    if SDL_WasInit(GAMEPAD) != 0 { SDL_QuitSubSystem(GAMEPAD); }
}

pub(super) unsafe fn controller_event(e: &mut Event) -> i32 {
    let i = e.code as usize;
    match e.kind {
        0x600 if e.which == RAW.id && joyadvanced.integer != 0 && (e.code as i32) < RAW.axes => {
            let control = joyadvaxis[i].integer;
            if matches!(control, 18 | 20) { // relative pitch or yaw
                let v = e.value as f32 / 32768.;
                if v.abs() > joy_control[control as usize - 17].threshold.value {
                    RAW.relative[i] += v;
                }
            }
        }
        0x602 if e.which == RAW.id && in_mode_set == 0 && i == 0 => {
            while e.cursor < 4 {
                let dir = e.cursor;
                e.cursor += 1;
                let key = joystick_key(AUX29 + dir, e.value & (1 << dir) != 0);
                if key != 0 { return key; }
            }
        }
        0x603 | 0x604 if e.which == RAW.id && in_mode_set == 0 && e.code < RAW.buttons => {
            let base = if i < 4 { JOY1 } else { AUX1 };
            return joystick_key(base + i as i32, e.down != 0);
        }
        0x605 => setup_joystick(),
        0x651 | 0x652 => {
            LAST = Device::Pad;
            if in_mode_set == 0 && (PAD.handle.is_null() || PAD.id == e.which) {
                // SDL south/east/west/north, back, guide (unbound), start,
                // thumbs, shoulders, D-pad. Dedicated D-pad keys are bindable.
                const KEYS: [i32; 15] = [243, 244, 245, 246, 253, 0, 254, 251, 252,
                                         247, 248, 268, 269, 270, DPAD_RIGHT];
                return signed(KEYS.get(i).copied().unwrap_or(0), e.down != 0);
            }
        }
        0x606 | 0x653 | 0x655 => {
            // Removal or promotion of an unmapped stick by a new mapping.
            if RAW.id == e.which {
                let key = close_joystick(&mut e.cursor);
                if key != 0 { return key; }
                setup_joystick();
            }
            if e.kind == 0x653 {
                if !PAD.handle.is_null() {
                    sync_index();
                } else if in_gamepad.integer != 0 && joy_device.value as i32 != -1 {
                    use_pad(pad_index(e.which), c"connected");
                }
            }
        }
        0x654 => {
            if !PAD.handle.is_null() && PAD.id == e.which {
                log!(c"Gamepad disconnected\n");
                close_pad(false);
                if in_gamepad.integer != 0 { setup_pad(); }
            } else {
                sync_index();
            }
            setup_joystick();
        }
        _ => (),
    }
    e.cursor = 0;
    0
}

pub(super) unsafe fn joy_active() -> bool {
    !PAD.handle.is_null() && (joy_always_active.integer != 0 || LAST == Device::Pad)
}

#[no_mangle]
pub unsafe extern "C" fn IN_GPRumble(low: f32, high: f32, duration: u32) {
    if !joy_active() || motion::calibrating() || joy_rumble.value <= 0. { return; }
    let level = |v: f32| (v * joy_rumble.value * 65535.) as i32 as u16;
    SDL_RumbleGamepad(PAD.handle, level(low), level(high), duration);
}

#[no_mangle]
pub unsafe extern "C" fn IN_JoyAltModifierDown() { joy_altmodifier_pressed = 1; }
#[no_mangle]
pub unsafe extern "C" fn IN_JoyAltModifierUp() { joy_altmodifier_pressed = 0; }

// Config files written before #723 used 2 for stick suppression and 3 for
// off-while-held. Peek at config.cfg only; consume the remap exactly once
// on the matching assignment, so later autoexec/console changes stand.
static mut LEGACY_MODE: i32 = -1;

#[no_mangle]
pub unsafe extern "C" fn IN_GyroPeekConfig() {
    let mut mode = [0; 64];
    let mut version = [0; 64];
    LEGACY_MODE = -1;
    q_strlcpy(mode.as_mut_ptr(), gyro_mode.string, mode.len());
    q_strlcpy(version.as_mut_ptr(), in_gyro_cfgver.string, version.len());
    Cvar_SetQuick(&raw mut in_gyro_cfgver, c"0".as_ptr());
    Cvar_SetQuick(&raw mut gyro_mode, gyro_mode.default_string);
    let vars = [c"in_gyro_cfgver".as_ptr(), c"gyro_mode".as_ptr()];
    CFG_ReadCvars(vars.as_ptr(), 2);
    let pending = if in_gyro_cfgver.integer < 1 && matches!(gyro_mode.integer, 2 | 3) {
        gyro_mode.integer
    } else { -1 };
    Cvar_SetQuick(&raw mut in_gyro_cfgver, version.as_ptr());
    // Force a transition when the config is executed, even on a game switch.
    Cvar_SetQuick(&raw mut gyro_mode, if pending < 0 { mode.as_ptr() } else { gyro_mode.default_string });
    LEGACY_MODE = pending;
}

#[no_mangle]
pub unsafe extern "C" fn IN_GyroNewGame() {
    if gyro_mode.flags & (1 << 10) != 0 {
        CFG_OpenConfig(c"config.cfg".as_ptr());
        IN_GyroPeekConfig();
        CFG_CloseConfig();
    }
}

#[no_mangle]
pub unsafe extern "C" fn IN_GyroModeChanged(var: *mut CvarC) {
    let old = LEGACY_MODE;
    if old < 0 || (*var).integer != old { return; }
    LEGACY_MODE = -1;
    Cvar_SetValueQuick(var, if old == 2 { 4. } else { 2. });
    log!(c"gyro_mode %d from an older config.cfg is now %d (#723)\n", old, (*var).integer);
}

// in_virtualpad goes through real SDL attach/detach and hotplug events.
const MAX_VIRTUAL: usize = 4;
static mut VIRTUAL: [u32; MAX_VIRTUAL] = [0; MAX_VIRTUAL];
static mut COUNT: usize = 0;

unsafe fn detach(n: usize) {
    SDL_DetachVirtualJoystick(VIRTUAL[n]);
    COUNT -= 1;
    for j in n..COUNT { VIRTUAL[j] = VIRTUAL[j + 1]; }
}

#[no_mangle]
pub unsafe extern "C" fn IN_VirtualPad_f() {
    let arg = |n| CStr::from_ptr(Cmd_Argv(n)).to_bytes();
    let verb = arg(1);
    if verb.eq_ignore_ascii_case(b"set") {
        if Cmd_Argc() != 6 {
            log!(c"usage: in_virtualpad set N button|axis|hat INDEX VALUE\n");
            return;
        }
        let n = atoi(Cmd_Argv(2)) as usize;
        let input = arg(3);
        let index = atoi(Cmd_Argv(4));
        let value = atoi(Cmd_Argv(5));
        let stick = if n < COUNT { SDL_GetJoystickFromID(VIRTUAL[n]) } else { null_mut() };
        if stick.is_null() {
            log!(c"in_virtualpad: device not open\n");
        } else if input.eq_ignore_ascii_case(b"button") {
            SDL_SetJoystickVirtualButton(stick, index, value != 0);
        } else if input.eq_ignore_ascii_case(b"axis") {
            SDL_SetJoystickVirtualAxis(stick, index, value as i16);
        } else if input.eq_ignore_ascii_case(b"hat") {
            SDL_SetJoystickVirtualHat(stick, index, value as u8);
        }
        return;
    }
    if verb.eq_ignore_ascii_case(b"remove") {
        let n = atoi(Cmd_Argv(2)) as usize;
        if n < COUNT { detach(n); }
        return;
    }
    let kind = if verb.eq_ignore_ascii_case(b"add") {
        arg(2)
    } else {
        while COUNT != 0 { detach(COUNT - 1); }
        if verb.eq_ignore_ascii_case(b"off") { return; }
        verb
    };
    let model = if kind.eq_ignore_ascii_case(b"ps5") { 1 }
        else if kind.eq_ignore_ascii_case(b"xbox") { 0 }
        else if kind.eq_ignore_ascii_case(b"stick") { 2 }
        else {
            log!(c"usage: in_virtualpad [add] ps5 | xbox | stick, remove N, set N button|axis|hat INDEX VALUE, off\n");
            return;
        };
    if COUNT == MAX_VIRTUAL {
        log!(c"in_virtualpad: %d virtual pads already\n", MAX_VIRTUAL as i32);
        return;
    }
    let id = if SDL_WasInit(GAMEPAD) != 0 || SDL_InitSubSystem(GAMEPAD) {
        IN_AttachVirtual(model)
    } else { 0 };
    if id == 0 {
        log!(c"in_virtualpad: %s\n", SDL_GetError());
    } else {
        VIRTUAL[COUNT] = id;
        COUNT += 1;
    }
}
