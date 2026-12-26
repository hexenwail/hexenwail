// SPDX-License-Identifier: GPL-2.0-or-later
// Software browser backend from engine/h2shared/vid_soft_web.c.
// Copyright (C) 1996-1997 Id Software, Inc.
// Copyright (C) 1997-1998 Raven Software Corp.
// Copyright (C) 2026 Hexenwail contributors
// Copyright (C) 2026 Hexenwail contributors.

//! The main thread owns the SDL context, the backing-store size and the 8bpp
//! framebuffer. The renderer borrows the pixels until a mode change/shutdown.
//! Hunk allocations, the engine's viddef_t and cvar callbacks stay in C.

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

impl Size {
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
fn setting(value: i32) -> i32 {
    if (1..=MODES.len() as i32).contains(&value) { value } else { 0 }
}

#[no_mangle]
pub extern "C" fn Soft_StepMode(value: i32, dir: i32) -> i32 {
    (setting(value) + if dir > 0 { 1 } else { -1 }).rem_euclid(MODES.len() as i32 + 1)
}

#[no_mangle]
pub unsafe extern "C" fn Soft_MenuResolution(value: i32) -> Text {
    if setting(value) == 0 { c"Auto".as_ptr() } else { Soft_ModeName(CURRENT as i32) }
}

#[no_mangle]
pub unsafe extern "C" fn Soft_AutoName(stretch: i32) -> Text {
    MODES[PANEL.auto_mode(stretch != 0)].1.as_ptr()
}

#[no_mangle]
pub extern "C" fn Soft_ModeName(index: i32) -> Text {
    MODES.get(index as usize).map_or(null(), |m| m.1.as_ptr())
}

#[no_mangle]
pub unsafe extern "C" fn Soft_CurrentMode(w: *mut i32, h: *mut i32) -> i32 {
    if !w.is_null() { *w = PANEL.0; }
    if !h.is_null() { *h = PANEL.1; }
    CURRENT as i32
}

/// Return -1 for an unchanged mode. Initializing a new context forces a fresh
/// buffer setup, even if it selected the previous context's resolution.
#[no_mangle]
pub unsafe extern "C" fn Soft_Select(
    value: i32, stretch: i32, width: *mut i32, height: *mut i32, aspect: *mut f32,
) -> i32 {
    let mode = match setting(value) {
        0 => PANEL.auto_mode(stretch != 0),
        n => n as usize - 1,
    };
    if INITIALIZED && mode == CURRENT { return -1; }
    let Size(w, h) = MODES[mode].0;
    *width = w;
    *height = h;
    *aspect = (h as f32 / w as f32) * (320.0 / 240.0);
    mode as i32
}

#[no_mangle]
pub unsafe extern "C" fn Soft_Allocate(mode: i32) -> *mut u8 {
    let Size(w, h) = MODES[mode as usize].0;
    let pixels = (w * h) as usize;
    if CAPACITY < pixels {
        let next = realloc(FRAMEBUFFER.cast(), pixels);
        if next.is_null() { return null_mut(); }
        FRAMEBUFFER = next.cast();
        CAPACITY = pixels;
    }
    FRAMEBUFFER.write_bytes(0, pixels);
    FRAMEBUFFER
}

#[no_mangle]
pub unsafe extern "C" fn Soft_Commit(mode: i32) {
    let Size(w, h) = MODES[mode as usize].0;
    canvas::WebCanvas_SetSource(w, h);
    CURRENT = mode as usize;
    INITIALIZED = true;
}

unsafe fn update_size(size: Size) -> bool {
    if size.0 <= 0 || size.1 <= 0 || size == PANEL { return false; }
    PANEL = size;
    true
}

unsafe fn pixels() -> Size {
    let mut size = Size(0, 0);
    SDL_GetWindowSizeInPixels(WINDOW, &mut size.0, &mut size.1);
    size
}

#[no_mangle]
pub unsafe extern "C" fn Soft_CreateWindow() -> Text {
    // SDL_GLAttr: RGBA8, no depth or stencil, double buffered ES 3.0.
    // A single SDL context serves the input layer and the WebGL presenter.
    for (attr, value) in [(0, 8), (1, 8), (2, 8), (3, 8), (6, 0), (7, 0),
                          (5, 1), (17, 3), (18, 0), (20, 4)] {
        SDL_GL_SetAttribute(attr, value);
    }
    if SDL_WasInit(SDL_INIT_VIDEO) == 0 && !SDL_InitSubSystem(SDL_INIT_VIDEO) {
        return c"Couldn't init video".as_ptr();
    }
    const OPENGL: u64 = 0x2;
    const HIGH_PIXEL_DENSITY: u64 = 0x2000;
    WINDOW = SDL_CreateWindow(TITLE.as_ptr(), INITIAL.0, INITIAL.1, OPENGL | HIGH_PIXEL_DENSITY);
    if WINDOW.is_null() { return c"Couldn't create the game window".as_ptr(); }
    CONTEXT = SDL_GL_CreateContext(WINDOW);
    if CONTEXT.is_null() {
        SDL_DestroyWindow(WINDOW);
        WINDOW = null_mut();
        return c"Couldn't create gl context".as_ptr();
    }
    PANEL = INITIAL;
    update_size(pixels());
    null()
}

#[no_mangle]
pub unsafe extern "C" fn Soft_Resize(width: i32, height: i32) -> i32 {
    if WINDOW.is_null() || width <= 0 || height <= 0 { return 0; }
    SDL_SetWindowSize(WINDOW, width, height);
    SDL_SyncWindow(WINDOW);
    (update_size(pixels()) && INITIALIZED) as i32
}

#[no_mangle]
pub unsafe extern "C" fn Soft_Shutdown() {
    INITIALIZED = false;
    canvas::WebCanvas_Shutdown();
    free(FRAMEBUFFER.cast());
    FRAMEBUFFER = null_mut();
    CAPACITY = 0;
    if !CONTEXT.is_null() {
        SDL_GL_DestroyContext(CONTEXT);
        CONTEXT = null_mut();
    }
    if !WINDOW.is_null() {
        SDL_DestroyWindow(WINDOW);
        WINDOW = null_mut();
    }
}

#[no_mangle]
pub unsafe extern "C" fn Soft_BeginFrame(filter: i32) -> i32 {
    if !INITIALIZED || FRAMEBUFFER.is_null() { return 0; }
    canvas::WebCanvas_SetFilter(filter);
    update_size(pixels());
    1
}

#[no_mangle]
pub unsafe extern "C" fn Soft_Present(width: i32, height: i32, stride: i32, stretch: i32) {
    let rect = PANEL.dest(Size(width, height), stretch != 0);
    canvas::WebCanvas_Present(FRAMEBUFFER, stride, PANEL.0, PANEL.1, rect.x, rect.y, rect.w, rect.h);
    SDL_GL_SwapWindow(WINDOW);
}

/// Pointer conversion and presentation must use exactly the same rounded rect.
#[no_mangle]
pub unsafe extern "C" fn Soft_PointerRect(
    pw: i32, ph: i32, width: i32, height: i32, stretch: i32,
    x: *mut i32, y: *mut i32, w: *mut i32, h: *mut i32,
) {
    update_size(Size(pw, ph));
    let rect = PANEL.dest(Size(width, height), stretch != 0);
    *x = rect.x;
    *y = rect.y;
    *w = rect.w;
    *h = rect.h;
}

#[no_mangle]
pub unsafe extern "C" fn VID_SetPalette(palette: *const u8) {
    let colors = &*palette.cast::<[[u8; 3]; 256]>();
    if *colors == *(&raw const PALETTE) { return; }
    PALETTE = *colors;
    for (i, &[r, g, b]) in colors.iter().enumerate() {
        d_8to24table[i] = u32::from_le_bytes([r, g, b, if i == 255 { 0 } else { 255 }]);
        d_8to16table[i] = ((r as u16 >> 3) << 11) | ((g as u16 >> 2) << 5) | (b as u16 >> 3);
    }
    // The canvas LUT is opaque even for the engine's transparent index.
    canvas::WebCanvas_SetPalette(palette);
}

#[no_mangle]
pub unsafe extern "C" fn VID_ShiftPalette(palette: *const u8) { VID_SetPalette(palette); }

#[no_mangle]
pub unsafe extern "C" fn Soft_Lock() -> *mut u8 {
    LOCKS += 1;
    if LOCKS > 1 { null_mut() } else { FRAMEBUFFER }
}

#[no_mangle]
pub unsafe extern "C" fn Soft_Unlock() -> i32 {
    LOCKS -= 1;
    LOCKS
}

#[no_mangle]
pub unsafe extern "C" fn VID_GetWindow() -> Handle { WINDOW }

#[no_mangle]
pub unsafe extern "C" fn VID_SetWindowTitle(title: Text) {
    if WINDOW.is_null() { return; }
    if title.is_null() || *title == 0 {
        SDL_SetWindowTitle(WINDOW, TITLE.as_ptr());
    } else {
        let mut buf = [0; 1024];
        q_snprintf(buf.as_mut_ptr(), buf.len(), c"%sHexen II".as_ptr(), title);
        SDL_SetWindowTitle(WINDOW, buf.as_ptr());
    }
}

#[no_mangle]
pub unsafe extern "C" fn VID_HasMouseOrInputFocus() -> i32 {
    const FOCUS: u64 = 0x0200 | 0x0400;
    (!WINDOW.is_null() && SDL_GetWindowFlags(WINDOW) & FOCUS != 0) as i32
}

#[no_mangle]
pub unsafe extern "C" fn VID_IsMinimized() -> i32 {
    const MINIMIZED: u64 = 0x0040;
    (!WINDOW.is_null() && SDL_GetWindowFlags(WINDOW) & MINIMIZED != 0) as i32
}
