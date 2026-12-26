// SPDX-License-Identifier: GPL-2.0-or-later
// Client SDL services from h2shared/sys_sdl.c.
// Copyright (C) 2008-2012 O.Sezer <sezero@users.sourceforge.net>
// Copyright (C) 2026 Contributors of the uHexen2 project
// Copyright (C) 2026 Hexenwail contributors.

//! Native clients (including their dedicated mode) and both Emscripten
//! renderers share one clock. C pumps input and calls Host_Frame outside Rust:
//! either can enter the engine's recovery path. The browser also has to install
//! its animation callback from C because simulate_infinite_loop escapes.

#[cfg(feature = "platform_web_soft")]
mod canvas;
#[cfg(feature = "platform_web_soft")]
mod soft;

use core::ffi::{c_char, c_ulong};

const SDL_INIT_VIDEO: u32 = 0x20;
const SDL_INIT_EVENTS: u32 = 0x4000;

extern "C" {
    fn SDL_GetTicksNS() -> u64;
    fn SDL_Delay(millis: u32);
    fn SDL_GetClipboardText() -> *mut c_char;
    fn SDL_GetVersion() -> i32;
    fn SDL_SetAppMetadata(name: *const c_char, version: *const c_char, id: *const c_char) -> bool;
    fn SDL_Init(flags: u32) -> bool;
    fn SDL_Quit();
    fn VID_MenuGetVSync() -> i32;
    fn Sys_LocalTimeString(buf: *mut c_char, size: usize, format: *const c_char);
}

#[no_mangle]
pub unsafe extern "C" fn Sys_DoubleTime() -> f64 { SDL_GetTicksNS() as f64 / 1e9 }

#[no_mangle]
pub unsafe extern "C" fn Sys_Sleep(msecs: c_ulong) { SDL_Delay(msecs as u32); }

#[no_mangle]
pub unsafe extern "C" fn Sys_SDLStart(version: *const c_char) -> i32 {
    // The Wayland app_id / X11 WM_CLASS must match the .desktop basename
    // before video init. Audio belongs to S_SDL_Init, including -nosound.
    SDL_SetAppMetadata(c"Hexenwail".as_ptr(), version, c"io.github.hexenwail.hexenwail".as_ptr());
    SDL_Init(SDL_INIT_VIDEO | SDL_INIT_EVENTS) as i32
}

#[no_mangle]
pub unsafe extern "C" fn Sys_SDLShutdown() { SDL_Quit(); }

#[no_mangle]
pub unsafe extern "C" fn Sys_SDLVersion(major: *mut i32, minor: *mut i32, micro: *mut i32) {
    let version = SDL_GetVersion();
    *major = version / 1_000_000;
    *minor = version / 1_000 % 1_000;
    *micro = version % 1_000;
}

/// The caller owns the SDL allocation even when empty. Return the exact zone
/// allocation size, including NUL, without scanning beyond MAXCMDLINE.
#[no_mangle]
pub unsafe extern "C" fn Sys_ClipboardText(text: *mut *mut c_char, capacity: i32) -> i32 {
    let src = SDL_GetClipboardText();
    *text = src;
    if src.is_null() || *src == 0 { return 0; }
    let mut size = 1;
    while size < capacity && *src.add(size as usize - 1) != 0 {
        size += 1;
    }
    size
}

#[no_mangle]
pub unsafe extern "C" fn Sys_DateTimeString(mut buf: *mut c_char) -> *mut c_char {
    static mut BUFFER: [c_char; 24] = [0; 24];
    if buf.is_null() { buf = (&raw mut BUFFER).cast(); }
    Sys_LocalTimeString(buf, 20, c"%m/%d/%Y %H:%M:%S".as_ptr());
    buf
}

#[derive(Default)]
struct Pacing {
    fast_frames: u32,
}

impl Pacing {
    fn cap(&mut self, dt: f64, vsync: i32, max_fps: f32) -> f64 {
        if vsync == 0 { return max_fps as f64; }
        // Preserve the counter while VSync is off. More than 32 consecutive
        // frames under 2 ms with VSync on means the driver isn't pacing us.
        self.fast_frames = if dt > 0.0 && dt < 0.002 {
            self.fast_frames.saturating_add(1)
        } else {
            0
        };
        if self.fast_frames > 32 { 500.0 } else { 0.0 }
    }
}

#[no_mangle]
pub unsafe extern "C" fn Sys_PaceFrame(
    previous: f64, now: *mut f64, browser: i32, dedicated: i32,
    ticrate: f32, max_fps: f32, focused: i32, hidden: i32, skip_update: *mut i32,
) -> f64 {
    static mut PACING: Pacing = Pacing { fast_frames: 0 };
    let client = dedicated == 0;
    if client {
        if hidden != 0 {
            if browser == 0 { SDL_Delay(50); }
            *skip_update = 1;
        } else if browser == 0 && focused == 0 {
            SDL_Delay(20);
        }
    }
    let mut time = Sys_DoubleTime();
    let mut dt = time - previous;
    // Discard the physics/sound backlog after alt-tab, not server ticks.
    if client && dt > 0.5 { dt = 0.1; }
    if browser == 0 {
        let minimum = if client {
            let vsync = VID_MenuGetVSync();
            let cap = (*(&raw mut PACING)).cap(dt, vsync, max_fps);
            if cap > 0.0 { 1.0 / cap } else { dt }
        } else {
            ticrate as f64
        };
        while dt < minimum {
            // Only the client's last 2 ms spin: Windows SDL_Delay(1) can
            // overshoot by an entire refresh. Dedicated always yields.
            if !client || minimum - dt > 0.002 { SDL_Delay(1); }
            time = Sys_DoubleTime();
            dt = time - previous;
        }
    }
    *now = time;
    dt
}
