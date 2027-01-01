// SPDX-License-Identifier: GPL-2.0-or-later
// Client SDL services from h2shared/sys_sdl.c.
// Copyright (C) 2008-2012 O.Sezer <sezero@users.sourceforge.net>
// Copyright (C) 2026 Contributors of the uHexen2 project
// Copyright (C) 2026 Hexenwail contributors.

//! Native clients (including their dedicated mode) and both Emscripten
//! renderers share one clock. C pumps input and calls Host_Frame outside Rust:
//! either can enter the engine's recovery path. The browser also has to install
//! its animation callback from C because simulate_infinite_loop escapes.

#![deny(unsafe_op_in_unsafe_fn)]

#[cfg(feature = "platform_web_soft")]
mod canvas;
#[cfg(feature = "platform_web_soft")]
mod soft;

use crate::libc_ffi::VID_MenuGetVSync;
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
    fn Sys_LocalTimeString(buf: *mut c_char, size: usize, format: *const c_char);
}

/// # Safety
/// SDL's timer service must be available.
#[no_mangle]
pub unsafe extern "C" fn Sys_DoubleTime() -> f64 {
    // SAFETY: SDL's clock has no pointer or thread requirements.
    let ticks = unsafe { SDL_GetTicksNS() };
    ticks as f64 / 1e9
}

/// # Safety
/// Call where blocking the current thread is permitted.
#[no_mangle]
pub unsafe extern "C" fn Sys_Sleep(msecs: c_ulong) {
    let millis = msecs as u32;
    // SAFETY: SDL_Delay takes any unsigned millisecond count.
    unsafe { SDL_Delay(millis) };
}

/// # Safety
/// Start on the main thread with `version` a live C string.
#[no_mangle]
pub unsafe extern "C" fn Sys_SDLStart(version: *const c_char) -> i32 {
    // The Wayland app_id / X11 WM_CLASS must match the .desktop basename
    // before video init. Audio belongs to S_SDL_Init, including -nosound.
    // SAFETY: SDL copies the three terminated strings on this thread.
    unsafe { SDL_SetAppMetadata(c"Hexenwail".as_ptr(), version, c"io.github.hexenwail.hexenwail".as_ptr()) };
    // SAFETY: this is the main-thread video startup, before window creation.
    (unsafe { SDL_Init(SDL_INIT_VIDEO | SDL_INIT_EVENTS) }) as i32
}

/// # Safety
/// Quit on the main thread after all users of SDL have stopped.
#[no_mangle]
pub unsafe extern "C" fn Sys_SDLShutdown() {
    // SAFETY: the caller has released SDL resources.
    unsafe { SDL_Quit() };
}

/// # Safety
/// Each output must point to a writable, aligned integer.
#[no_mangle]
pub unsafe extern "C" fn Sys_SDLVersion(major: *mut i32, minor: *mut i32, micro: *mut i32) {
    // SAFETY: SDL's version query is valid even before initialization.
    let version = unsafe { SDL_GetVersion() };
    let parts = (version / 1_000_000, version / 1_000 % 1_000, version % 1_000);
    // SAFETY: the caller supplies the three output slots.
    unsafe { (*major, *minor, *micro) = parts };
}

#[forbid(unsafe_code)]
fn clipboard_size(capacity: i32, mut next: impl FnMut() -> bool) -> i32 {
    if !next() { return 0; }
    if capacity <= 1 { return 1; }
    let mut size = 2; // first byte plus terminator
    while size < capacity && next() {
        size += 1;
    }
    size
}

/// The caller owns the SDL allocation even when empty. Return the exact zone
/// allocation size, including NUL, without scanning beyond MAXCMDLINE.
///
/// # Safety
/// Call on the SDL thread with a writable pointer slot; free its non-null
/// result with SDL_free even if the returned size is zero.
#[no_mangle]
pub unsafe extern "C" fn Sys_ClipboardText(text: *mut *mut c_char, capacity: i32) -> i32 {
    // SAFETY: SDL returns null or a fresh, terminated allocation.
    let mut src = unsafe { SDL_GetClipboardText() };
    // SAFETY: transfer ownership to the caller before inspecting the bytes.
    unsafe { *text = src };
    if src.is_null() { return 0; }
    clipboard_size(capacity, || {
        // SAFETY: only advance past non-NUL bytes, so even repeated queries
        // at the terminator stay inside the allocation.
        unsafe {
            if *src == 0 { return false; }
            src = src.add(1);
        }
        true
    })
}

/// # Safety
/// `buf` must have 20 writable bytes or be null. Serialize uses of the
/// fallback buffer, whose contents last only until the next such call.
#[no_mangle]
pub unsafe extern "C" fn Sys_DateTimeString(mut buf: *mut c_char) -> *mut c_char {
    static mut BUFFER: [c_char; 24] = [0; 24];
    if buf.is_null() { buf = (&raw mut BUFFER).cast(); }
    // SAFETY: both buffer choices fit the fixed format and its terminator.
    unsafe { Sys_LocalTimeString(buf, 20, c"%m/%d/%Y %H:%M:%S".as_ptr()) };
    buf
}

#[derive(Default)]
struct Pacing {
    fast_frames: u32,
}

#[forbid(unsafe_code)]
impl Pacing {
    fn idle(client: bool, browser: i32, focused: i32, hidden: i32) -> (u32, bool) {
        let skip = client && hidden != 0;
        let delay = if !client || browser != 0 { 0 }
            else if skip { 50 } else if focused == 0 { 20 } else { 0 };
        (delay, skip)
    }

    fn elapsed(client: bool, mut dt: f64) -> f64 {
        // Discard the physics/sound backlog after alt-tab, not server ticks.
        if client && dt > 0.5 { dt = 0.1; }
        dt
    }

    fn should_yield(client: bool, minimum: f64, dt: f64) -> bool {
        // Only the client's last 2 ms spin: Windows SDL_Delay(1) can
        // overshoot by an entire refresh. Dedicated always yields.
        !client || minimum - dt > 0.002
    }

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

/// # Safety
/// Run serially on the engine thread with SDL timers and the client video
/// state available. `now` and (for hidden clients) `skip_update` must be
/// writable through the final timing query.
#[no_mangle]
pub unsafe extern "C" fn Sys_PaceFrame(
    previous: f64, now: *mut f64, browser: i32, dedicated: i32,
    ticrate: f32, max_fps: f32, focused: i32, hidden: i32, skip_update: *mut i32,
) -> f64 {
    static mut PACING: Pacing = Pacing { fast_frames: 0 };
    let client = dedicated == 0;
    let (delay, skip) = Pacing::idle(client, browser, focused, hidden);
    // SAFETY: browser frames never block; native pacing runs on the engine thread.
    if delay != 0 { unsafe { SDL_Delay(delay) }; }
    // SAFETY: the hidden client supplies its skip flag.
    if skip { unsafe { *skip_update = 1 }; }
    // SAFETY: the timer is live for this frame.
    let mut time = unsafe { Sys_DoubleTime() };
    let mut dt = Pacing::elapsed(client, time - previous);
    if browser == 0 {
        let minimum = if client {
            // SAFETY: query the client before borrowing the frame counter.
            let vsync = unsafe { VID_MenuGetVSync() };
            // SAFETY: only the engine thread updates PACING; cap makes no callbacks.
            let pacing = unsafe { &mut *(&raw mut PACING) };
            let cap = pacing.cap(dt, vsync, max_fps);
            if cap > 0.0 { 1.0 / cap } else { dt }
        } else {
            ticrate as f64
        };
        while dt < minimum {
            // SAFETY: only native frames reach this wait, with SDL timers live.
            if Pacing::should_yield(client, minimum, dt) { unsafe { SDL_Delay(1) }; }
            // SAFETY: same timer as the initial sample.
            time = unsafe { Sys_DoubleTime() };
            dt = time - previous;
        }
    }
    // SAFETY: the caller's output remains writable after the final sample.
    unsafe { *now = time };
    dt
}
