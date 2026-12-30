// SPDX-License-Identifier: GPL-2.0-or-later
// Software browser backend from engine/h2shared/vid_soft_web.c.
// Copyright (C) 1996-1997 Id Software, Inc.
// Copyright (C) 1997-1998 Raven Software Corp.
// Copyright (C) 2026 Hexenwail contributors
// Copyright (C) 2026 Hexenwail contributors.

//! The main thread owns the SDL context, the backing-store size and the 8bpp
//! framebuffer. The renderer borrows the pixels until a mode change/shutdown.
//! Hunk allocations, the engine's viddef_t and cvar callbacks stay in C.

#![deny(unsafe_op_in_unsafe_fn)]

use super::{canvas, SDL_INIT_VIDEO};
use core::ffi::{c_char, c_void, CStr};
use core::ptr::{null, null_mut};

type Handle = *mut c_void;
type Text = *const c_char;

extern "C" {
    fn SDL_GL_SetAttribute(attr: i32, value: i32) -> bool;
    fn SDL_WasInit(flags: u32) -> u32;
    fn SDL_InitSubSystem(flags: u32) -> bool;
    fn SDL_CreateWindow(title: Text, width: i32, height: i32, flags: u64) -> Handle;
    fn SDL_DestroyWindow(window: Handle);
    fn SDL_GL_CreateContext(window: Handle) -> Handle;
    fn SDL_GL_DestroyContext(context: Handle) -> bool;
    fn SDL_GL_SwapWindow(window: Handle) -> bool;
    fn SDL_GetWindowSizeInPixels(window: Handle, w: *mut i32, h: *mut i32) -> bool;
    fn SDL_SetWindowSize(window: Handle, w: i32, h: i32) -> bool;
    fn SDL_SyncWindow(window: Handle) -> bool;
    fn SDL_GetWindowFlags(window: Handle) -> u64;
    fn SDL_SetWindowTitle(window: Handle, title: Text) -> bool;
    fn q_snprintf(buf: *mut c_char, size: usize, format: Text, ...) -> i32;
    fn realloc(buf: Handle, size: usize) -> Handle;
    fn free(buf: Handle);
    static mut d_8to16table: [u16; 256];
    static mut d_8to24table: [u32; 256];
}

#[derive(Clone, Copy, PartialEq)]
struct Size(i32, i32);

struct Rect { x: i32, y: i32, w: i32, h: i32 }

#[forbid(unsafe_code)]
impl Size {
    fn update(&mut self, size: Size) -> bool {
        if size.0 <= 0 || size.1 <= 0 || size == *self { return false; }
        *self = size;
        true
    }

    fn dest(self, source: Size, stretch: bool) -> Rect {
        let Self(width, height) = self;
        if stretch { return Rect { x: 0, y: 0, w: width, h: height }; }
        let aspect = source.0 as f32 / source.1 as f32;
        let (w, h) = if width as f32 / height as f32 > aspect {
            (((height as f32 * aspect + 0.5) as i32).max(1), height)
        } else {
            (width, ((width as f32 / aspect + 0.5) as i32).max(1))
        };
        Rect { x: (width - w) / 2, y: (height - h) / 2, w, h }
    }

    fn auto_mode(self, stretch: bool) -> usize {
        // Prefer a near-integer upscale. Otherwise take the largest affordable
        // rung with at least 2x magnification on this backing store.
        let mut best = None;
        let mut largest = 0;
        for (i, &(size, _)) in MODES.iter().enumerate() {
            if size.0 * size.1 > 1024 * 768 { break; }
            let scale = self.dest(size, stretch).h as f32 / size.1 as f32;
            if scale < 2.0 { continue; }
            largest = i;
            let rounded = (scale as f64 + 0.5) as i32 as f32;
            if (scale - rounded).abs() as f64 <= 0.01 * rounded as f64 { best = Some(i); }
        }
        best.unwrap_or(largest)
    }
}

// These are render sizes, not display modes. 683x512 maps exactly to the
// 2732x2048 iPad panel at 4x. Even manual entries fit the rasterizer limits.
const MODES: &[(Size, &CStr)] = &[
    (Size(320, 240), c"320 x 240"), (Size(400, 300), c"400 x 300"),
    (Size(512, 384), c"512 x 384"), (Size(640, 480), c"640 x 480"),
    (Size(683, 512), c"683 x 512"), (Size(800, 600), c"800 x 600"),
    (Size(960, 720), c"960 x 720"), (Size(1024, 768), c"1024 x 768"),
    (Size(1152, 864), c"1152 x 864"), (Size(1280, 960), c"1280 x 960"),
];
const INITIAL: Size = Size(1024, 768);
const TITLE: &CStr = c"Hexen II";
static mut WINDOW: Handle = null_mut();
static mut CONTEXT: Handle = null_mut();
static mut PANEL: Size = Size(960, 720);
static mut CURRENT: usize = usize::MAX;
static mut INITIALIZED: bool = false;
static mut FRAMEBUFFER: *mut u8 = null_mut();
static mut CAPACITY: usize = 0;
static mut LOCKS: i32 = 0;
static mut PALETTE: [[u8; 3]; 256] = [[0; 3]; 256];

// Cvars are one-based and accept anything from old configs. Invalid settings
// behave like Auto both when selecting and when stepping through the menu.
#[forbid(unsafe_code)]
fn setting(value: i32) -> i32 {
    if (1..=MODES.len() as i32).contains(&value) { value } else { 0 }
}

#[no_mangle]
pub extern "C" fn Soft_StepMode(value: i32, dir: i32) -> i32 {
    (setting(value) + if dir > 0 { 1 } else { -1 }).rem_euclid(MODES.len() as i32 + 1)
}

/// # Safety
/// Query the current mode only on the video thread.
#[no_mangle]
pub unsafe extern "C" fn Soft_MenuResolution(value: i32) -> Text {
    if setting(value) == 0 { return c"Auto".as_ptr(); }
    // SAFETY: only the video thread commits a new mode.
    Soft_ModeName(unsafe { CURRENT } as i32)
}

/// # Safety
/// Query the panel only on the video thread.
#[no_mangle]
pub unsafe extern "C" fn Soft_AutoName(stretch: i32) -> Text {
    // SAFETY: the panel is updated on this thread.
    let panel = unsafe { PANEL };
    MODES[panel.auto_mode(stretch != 0)].1.as_ptr()
}

#[no_mangle]
pub extern "C" fn Soft_ModeName(index: i32) -> Text {
    MODES.get(index as usize).map_or(null(), |m| m.1.as_ptr())
}

/// # Safety
/// Call on the video thread with writable integers for each non-null output.
#[no_mangle]
pub unsafe extern "C" fn Soft_CurrentMode(w: *mut i32, h: *mut i32) -> i32 {
    // SAFETY: the video thread owns the panel and committed mode.
    let (panel, current) = unsafe { (PANEL, CURRENT) };
    // SAFETY: each supplied output is writable, including when both coincide.
    if !w.is_null() { unsafe { *w = panel.0 }; }
    // SAFETY: null means the caller doesn't need the height.
    if !h.is_null() { unsafe { *h = panel.1 }; }
    current as i32
}

#[forbid(unsafe_code)]
fn select(value: i32, auto: impl FnOnce() -> usize, current: Option<usize>) -> Option<(usize, Size, f32)> {
    let mode = match setting(value) {
        0 => auto(),
        n => n as usize - 1,
    };
    if current == Some(mode) { return None; }
    let size @ Size(w, h) = MODES[mode].0;
    Some((mode, size, (h as f32 / w as f32) * (320.0 / 240.0)))
}

/// Return -1 for an unchanged mode. Initializing a new context forces a fresh
/// buffer setup, even if it selected the previous context's resolution.
///
/// # Safety
/// Call on the video thread with writable width, height and aspect outputs.
#[no_mangle]
pub unsafe extern "C" fn Soft_Select(
    value: i32, stretch: i32, width: *mut i32, height: *mut i32, aspect: *mut f32,
) -> i32 {
    // SAFETY: the committed mode and panel belong to this thread. Only
    // automatic selection consults the panel.
    let current = unsafe { INITIALIZED.then_some(CURRENT) };
    // SAFETY: copy the dimensions before running the scaling policy.
    let auto = || (unsafe { PANEL }).auto_mode(stretch != 0);
    let Some((mode, Size(w, h), ratio)) = select(value, auto, current) else { return -1; };
    // SAFETY: the caller owns the three writable outputs.
    unsafe { (*width, *height, *aspect) = (w, h, ratio) };
    mode as i32
}

/// # Safety
/// `mode` must be a selected mode. On the video thread, stop all users of
/// the old framebuffer first; the new pointer lasts until resize or shutdown.
#[no_mangle]
pub unsafe extern "C" fn Soft_Allocate(mode: i32) -> *mut u8 {
    let Size(w, h) = MODES[mode as usize].0;
    let pixels = (w * h) as usize;
    // SAFETY: this thread owns the allocation and its byte count.
    let (mut buffer, capacity) = unsafe { (FRAMEBUFFER, CAPACITY) };
    if capacity < pixels {
        // SAFETY: null or a live realloc allocation, with no outstanding
        // accesses. The mode table bounds the nonzero size.
        let next = unsafe { realloc(buffer.cast(), pixels) };
        if next.is_null() { return null_mut(); }
        buffer = next.cast();
        // SAFETY: publish only successful growth, preserving the old pair on failure.
        unsafe { (FRAMEBUFFER, CAPACITY) = (buffer, pixels) };
    }
    // SAFETY: the reused or grown allocation now fits every active pixel.
    unsafe { buffer.write_bytes(0, pixels) };
    buffer
}

/// # Safety
/// Commit a successfully allocated mode on the video thread with its
/// built canvas current and no unpack buffer bound.
#[no_mangle]
pub unsafe extern "C" fn Soft_Commit(mode: i32) {
    let Size(w, h) = MODES[mode as usize].0;
    // SAFETY: dimensions are from the allocated mode on the current canvas.
    unsafe { canvas::WebCanvas_SetSource(w, h) };
    // SAFETY: publish the video thread's mode after source setup completes.
    unsafe { (CURRENT, INITIALIZED) = (mode as usize, true) };
}

/// # Safety
/// Only the video thread may update the backing-store dimensions.
unsafe fn update_size(size: Size) -> bool {
    // SAFETY: no callbacks occur during this exclusive panel update.
    let panel = unsafe { &mut *(&raw mut PANEL) };
    panel.update(size)
}

/// # Safety
/// `window` must be live and owned by this SDL thread.
unsafe fn pixels(window: Handle) -> Size {
    let mut size = Size(0, 0);
    // SAFETY: SDL fills two separate writable locals synchronously.
    unsafe { SDL_GetWindowSizeInPixels(window, &mut size.0, &mut size.1) };
    size
}

/// # Safety
/// Call on the SDL main thread with no previous window or context live.
#[no_mangle]
pub unsafe extern "C" fn Soft_CreateWindow() -> Text {
    // SDL_GLAttr: RGBA8, no depth or stencil, double buffered ES 3.0.
    // A single SDL context serves the input layer and the WebGL presenter.
    for (attr, value) in [(0, 8), (1, 8), (2, 8), (3, 8), (6, 0), (7, 0),
                          (5, 1), (17, 3), (18, 0), (20, 4)] {
        // SAFETY: scalar SDL attributes set before context creation.
        unsafe { SDL_GL_SetAttribute(attr, value) };
    }
    // SAFETY: query and, only if absent, initialize video on the main thread.
    if unsafe { SDL_WasInit(SDL_INIT_VIDEO) == 0 && !SDL_InitSubSystem(SDL_INIT_VIDEO) } {
        return c"Couldn't init video".as_ptr();
    }
    const OPENGL: u64 = 0x2;
    const HIGH_PIXEL_DENSITY: u64 = 0x2000;
    // SAFETY: video is initialized; the static window title is terminated.
    let window = unsafe { SDL_CreateWindow(TITLE.as_ptr(), INITIAL.0, INITIAL.1, OPENGL | HIGH_PIXEL_DENSITY) };
    // SAFETY: publish the main thread's window before creating its context.
    unsafe { WINDOW = window };
    if window.is_null() { return c"Couldn't create the game window".as_ptr(); }
    // SAFETY: the new window was created with OPENGL on this thread.
    let context = unsafe { SDL_GL_CreateContext(window) };
    // SAFETY: no other thread can observe or replace this handle.
    unsafe { CONTEXT = context };
    if context.is_null() {
        // SAFETY: context creation failed; release the sole owned window.
        unsafe {
            SDL_DestroyWindow(window);
            WINDOW = null_mut();
        }
        return c"Couldn't create gl context".as_ptr();
    }
    // SAFETY: publish the initial size before querying the live SDL window;
    // no panel borrow crosses that query.
    unsafe {
        PANEL = INITIAL;
        update_size(pixels(window));
    }
    null()
}

/// # Safety
/// Run on the video thread; the window must survive SDL's resize callbacks.
#[no_mangle]
pub unsafe extern "C" fn Soft_Resize(width: i32, height: i32) -> i32 {
    // SAFETY: read the video thread's current window without borrowing it.
    let window = unsafe { WINDOW };
    if window.is_null() || width <= 0 || height <= 0 { return 0; }
    // SAFETY: the window remains live through the sync and size query.
    let size = unsafe {
        SDL_SetWindowSize(window, width, height);
        SDL_SyncWindow(window);
        pixels(window)
    };
    // SAFETY: update only after SDL callbacks have returned.
    (unsafe { update_size(size) && INITIALIZED }) as i32
}

/// # Safety
/// Shut down on the video thread with no framebuffer users and any live
/// canvas context still current. Do not reenter teardown from SDL.
#[no_mangle]
pub unsafe extern "C" fn Soft_Shutdown() {
    // SAFETY: stop presentation before releasing the canvas on its context.
    unsafe {
        INITIALIZED = false;
        canvas::WebCanvas_Shutdown();
    }
    // SAFETY: the sole realloc allocation (or null) has no remaining users.
    let context = unsafe {
        free(FRAMEBUFFER.cast());
        FRAMEBUFFER = null_mut();
        CAPACITY = 0;
        CONTEXT
    };
    if !context.is_null() {
        // SAFETY: release our live context before its window.
        unsafe {
            SDL_GL_DestroyContext(context);
            CONTEXT = null_mut();
        }
    }
    // SAFETY: the video thread retains ownership through destruction.
    let window = unsafe { WINDOW };
    if !window.is_null() {
        // SAFETY: this handle has not yet been destroyed.
        unsafe {
            SDL_DestroyWindow(window);
            WINDOW = null_mut();
        }
    }
}

/// # Safety
/// Run on the video thread; a committed framebuffer requires a live window.
#[no_mangle]
pub unsafe extern "C" fn Soft_BeginFrame(filter: i32) -> i32 {
    // SAFETY: the video thread owns all three state fields.
    let (initialized, buffer, window) = unsafe { (INITIALIZED, FRAMEBUFFER, WINDOW) };
    if !initialized || buffer.is_null() { return 0; }
    // SAFETY: the committed window is live; no panel borrow spans SDL.
    unsafe {
        canvas::WebCanvas_SetFilter(filter);
        update_size(pixels(window));
    }
    1
}

/// # Safety
/// Present on the video thread with the committed canvas current, matching
/// dimensions and a stride that keeps every row within the live framebuffer.
#[no_mangle]
pub unsafe extern "C" fn Soft_Present(width: i32, height: i32, stride: i32, stretch: i32) {
    // SAFETY: the video thread controls panel changes and framebuffer lifetime.
    let (panel, buffer) = unsafe { (PANEL, FRAMEBUFFER) };
    let rect = panel.dest(Size(width, height), stretch != 0);
    // SAFETY: the row layout matches the committed canvas; both calls run
    // on its current context and neither keeps a Rust borrow.
    unsafe {
        canvas::WebCanvas_Present(buffer, stride, panel.0, panel.1, rect.x, rect.y, rect.w, rect.h);
        SDL_GL_SwapWindow(WINDOW);
    }
}

/// Pointer conversion and presentation must use exactly the same rounded rect.
///
/// # Safety
/// Run on the video thread with four writable integer outputs.
#[no_mangle]
pub unsafe extern "C" fn Soft_PointerRect(
    pw: i32, ph: i32, width: i32, height: i32, stretch: i32,
    x: *mut i32, y: *mut i32, w: *mut i32, h: *mut i32,
) {
    // SAFETY: update and sample the video thread's panel without reentry.
    let panel = unsafe {
        update_size(Size(pw, ph));
        PANEL
    };
    let rect = panel.dest(Size(width, height), stretch != 0);
    // SAFETY: the caller provides writable rectangle fields.
    unsafe { (*x, *y, *w, *h) = (rect.x, rect.y, rect.w, rect.h) };
}

#[forbid(unsafe_code)]
fn convert(colors: &[[u8; 3]; 256], rgba: &mut [u32; 256], rgb565: &mut [u16; 256]) {
    for (i, &[r, g, b]) in colors.iter().enumerate() {
        rgba[i] = u32::from_le_bytes([r, g, b, if i == 255 { 0 } else { 255 }]);
        rgb565[i] = ((r as u16 >> 3) << 11) | ((g as u16 >> 2) << 5) | (b as u16 >> 3);
    }
}

/// # Safety
/// On the video thread provide 256 readable RGB triples separate from the
/// exclusively writable engine tables. Keep any built canvas current.
#[no_mangle]
pub unsafe extern "C" fn VID_SetPalette(palette: *const u8) {
    // SAFETY: RGB triples have byte alignment and the private cache is
    // accessed exclusively by this thread.
    let (colors, saved) = unsafe { (&*palette.cast::<[[u8; 3]; 256]>(), &mut *(&raw mut PALETTE)) };
    if *colors == *saved { return; }
    *saved = *colors;
    // SAFETY: the distinct engine arrays each contain 256 entries. Their
    // exclusive borrows end at conversion, before entering the GL driver.
    let (rgba, rgb565) = unsafe { (&mut *(&raw mut d_8to24table), &mut *(&raw mut d_8to16table)) };
    convert(colors, rgba, rgb565);
    // SAFETY: the same input remains live for the separate opaque canvas LUT.
    unsafe { canvas::WebCanvas_SetPalette(palette) };
}

/// # Safety
/// The palette and video thread must meet `VID_SetPalette`'s contract.
#[no_mangle]
pub unsafe extern "C" fn VID_ShiftPalette(palette: *const u8) {
    // SAFETY: forward the same palette without retaining it.
    unsafe { VID_SetPalette(palette) };
}

/// # Safety
/// Lock on the video thread; release all framebuffer accesses before resize
/// or shutdown and pair each lock with an unlock.
#[no_mangle]
pub unsafe extern "C" fn Soft_Lock() -> *mut u8 {
    // SAFETY: only this thread modifies the lock count or allocation.
    let locks = unsafe {
        LOCKS += 1;
        LOCKS
    };
    // SAFETY: only the outermost lock exposes the current allocation.
    if locks > 1 { null_mut() } else { unsafe { FRAMEBUFFER } }
}

/// # Safety
/// Unlock on the video thread. A negative result requires C error recovery.
#[no_mangle]
pub unsafe extern "C" fn Soft_Unlock() -> i32 {
    // SAFETY: only the video thread adjusts this count, including underflow.
    let locks = unsafe { &mut *(&raw mut LOCKS) };
    *locks -= 1;
    *locks
}

/// # Safety
/// Query on the video thread. The borrowed handle expires at shutdown.
#[no_mangle]
pub unsafe extern "C" fn VID_GetWindow() -> Handle {
    // SAFETY: same thread as window creation and destruction.
    unsafe { WINDOW }
}

/// # Safety
/// Call on the video thread with a null title or a live C string.
#[no_mangle]
pub unsafe extern "C" fn VID_SetWindowTitle(title: Text) {
    // SAFETY: the video thread owns any live handle throughout this update.
    let window = unsafe { WINDOW };
    if window.is_null() { return; }
    // SAFETY: a non-null title is readable at least through its terminator.
    if title.is_null() || unsafe { *title == 0 } {
        // SAFETY: the static default is terminated and SDL copies it.
        unsafe { SDL_SetWindowTitle(window, TITLE.as_ptr()) };
    } else {
        let mut buf = [0; 1024];
        // SAFETY: the sole %s argument is terminated; q_snprintf bounds
        // and terminates the local buffer, which SDL copies synchronously.
        unsafe {
            q_snprintf(buf.as_mut_ptr(), buf.len(), c"%sHexen II".as_ptr(), title);
            SDL_SetWindowTitle(window, buf.as_ptr());
        }
    }
}

/// # Safety
/// Call on the SDL video thread while it owns any non-null window.
unsafe fn window_flags() -> u64 {
    // SAFETY: same thread as creation and destruction.
    let window = unsafe { WINDOW };
    if window.is_null() { return 0; }
    // SAFETY: the window is live for the synchronous query.
    unsafe { SDL_GetWindowFlags(window) }
}

/// # Safety
/// Query input focus on the video thread.
#[no_mangle]
pub unsafe extern "C" fn VID_HasMouseOrInputFocus() -> i32 {
    const FOCUS: u64 = 0x0200 | 0x0400;
    // SAFETY: the video thread owns the window being queried.
    (unsafe { window_flags() } & FOCUS != 0) as i32
}

/// # Safety
/// Query minimized state on the video thread.
#[no_mangle]
pub unsafe extern "C" fn VID_IsMinimized() -> i32 {
    const MINIMIZED: u64 = 0x0040;
    // SAFETY: the video thread owns the window being queried.
    (unsafe { window_flags() } & MINIMIZED != 0) as i32
}
