// SPDX-License-Identifier: GPL-2.0-or-later
// WebGL2 presentation from engine/h2shared/web_canvas_gl2.c.
// Copyright (C) 2026 Hexenwail contributors
// Copyright (C) 2026 Hexenwail contributors.

//! The software client is single-threaded. The canvas owns the GL objects on
//! the current SDL context, but never the context or the caller's pixel data.
//! Keep the LUT across context shutdown, including palette writes before init.

#![deny(unsafe_op_in_unsafe_fn)]

use core::ffi::{c_char, c_void};
use core::ptr::{null, null_mut};

const TEXTURE_2D: u32 = 0x0de1;
const TEXTURE0: u32 = 0x84c0;
const NEAREST: i32 = 0x2600;
const CLAMP_TO_EDGE: i32 = 0x812f;
const RGBA8: i32 = 0x8058;
const RGBA: u32 = 0x1908;
const R8UI: i32 = 0x8232;
const RED_INTEGER: u32 = 0x8d94;
const UNSIGNED_BYTE: u32 = 0x1401;
const TRIANGLES: u32 = 4;
const COLOR_BUFFER_BIT: u32 = 0x4000;
const VERTEX_SHADER: u32 = 0x8b31;
const FRAGMENT_SHADER: u32 = 0x8b30;
const COMPILE_STATUS: u32 = 0x8b81;
const LINK_STATUS: u32 = 0x8b82;

extern "C" {
    fn glDisable(cap: u32);
    fn glPixelStorei(name: u32, value: i32);
    fn glCreateShader(kind: u32) -> u32;
    fn glShaderSource(shader: u32, count: i32, sources: *const *const c_char, lengths: *const i32);
    fn glCompileShader(shader: u32);
    fn glGetShaderiv(shader: u32, name: u32, value: *mut i32);
    fn glGetShaderInfoLog(shader: u32, size: i32, length: *mut i32, log: *mut c_char);
    fn glCreateProgram() -> u32;
    fn glAttachShader(program: u32, shader: u32);
    fn glLinkProgram(program: u32);
    fn glDeleteShader(shader: u32);
    fn glGetProgramiv(program: u32, name: u32, value: *mut i32);
    fn glGetProgramInfoLog(program: u32, size: i32, length: *mut i32, log: *mut c_char);
    fn glGetUniformLocation(program: u32, name: *const c_char) -> i32;
    fn glGenVertexArrays(count: i32, arrays: *mut u32);
    fn glGenTextures(count: i32, textures: *mut u32);
    fn glBindTexture(target: u32, texture: u32);
    fn glTexParameteri(target: u32, name: u32, value: i32);
    fn glTexImage2D(target: u32, level: i32, internal: i32, w: i32, h: i32, border: i32,
                    format: u32, ty: u32, data: *const c_void);
    fn glTexSubImage2D(target: u32, level: i32, x: i32, y: i32, w: i32, h: i32,
                       format: u32, ty: u32, data: *const c_void);
    fn glDeleteTextures(count: i32, textures: *const u32);
    fn glDeleteProgram(program: u32);
    fn glDeleteVertexArrays(count: i32, arrays: *const u32);
    fn glViewport(x: i32, y: i32, w: i32, h: i32);
    fn glClearColor(r: f32, g: f32, b: f32, a: f32);
    fn glClear(mask: u32);
    fn glUseProgram(program: u32);
    fn glUniform1i(location: i32, value: i32);
    fn glUniform2f(location: i32, x: f32, y: f32);
    fn glActiveTexture(unit: u32);
    fn glBindVertexArray(array: u32);
    fn glDrawArrays(mode: u32, first: i32, count: i32);
}

#[derive(Clone, Copy, Default)]
struct Canvas {
    ready: bool,
    indexed: u32,
    palette: u32,
    program: u32,
    vao: u32,
    u_indexed: i32,
    u_palette: i32,
    u_srcsize: i32,
    u_smooth: i32,
    width: i32,
    height: i32,
}

#[forbid(unsafe_code)]
impl Canvas {
    fn resize(&mut self, width: i32, height: i32) -> Option<u32> {
        if (width, height) == (self.width, self.height) { return None; }
        (self.width, self.height) = (width, height);
        Some(self.indexed)
    }

    fn drawable(&self) -> bool {
        self.program != 0 && self.width > 0 && self.height > 0
    }
}

#[forbid(unsafe_code)]
fn expand(rgb: &[[u8; 3]; 256], lut: &mut [[u8; 4]; 256]) {
    for (pixel, &[r, g, b]) in lut.iter_mut().zip(rgb) {
        *pixel = [r, g, b, 255];
    }
}

static mut CANVAS: Canvas = Canvas {
    ready: false, indexed: 0, palette: 0, program: 0, vao: 0,
    u_indexed: 0, u_palette: 0, u_srcsize: 0, u_smooth: 0, width: 0, height: 0,
};
static mut SMOOTH: i32 = 0;
static mut LUT: [[u8; 4]; 256] = [[0; 4]; 256];

/// # Safety
/// A current WebGL2 context, a terminated shader source and a separate
/// writable `size`-byte log are required throughout compilation.
unsafe fn compile(kind: u32, source: *const c_char, log: *mut c_char, size: i32) -> Option<u32> {
    // SAFETY: the driver copies the single NUL-terminated source before returning.
    let shader = unsafe { glCreateShader(kind) };
    let mut ok = 0;
    // SAFETY: the new shader belongs to this context and COMPILE_STATUS
    // writes exactly one GLint into the local output.
    unsafe {
        glShaderSource(shader, 1, &source, null());
        glCompileShader(shader);
        glGetShaderiv(shader, COMPILE_STATUS, &mut ok);
    }
    if ok == 0 {
        // SAFETY: GL bounds the write by the supplied log capacity.
        unsafe { glGetShaderInfoLog(shader, size, null_mut(), log) };
        return None;
    }
    Some(shader)
}

/// # Safety
/// The software client's WebGL2 context must be current on this thread.
unsafe fn texture() -> u32 {
    let mut id = 0;
    // SAFETY: one local texture name, bound and configured on the same context.
    unsafe {
        glGenTextures(1, &mut id);
        glBindTexture(TEXTURE_2D, id);
        glTexParameteri(TEXTURE_2D, 0x2801, NEAREST); // minification
        glTexParameteri(TEXTURE_2D, 0x2800, NEAREST); // magnification
        glTexParameteri(TEXTURE_2D, 0x2802, CLAMP_TO_EDGE); // S
        glTexParameteri(TEXTURE_2D, 0x2803, CLAMP_TO_EDGE); // T
    }
    id
}

/// The adapter supplies the generated shader strings and reports errors only
/// after this returns. No Sys_Error or Emscripten escape crosses a Rust frame.
///
/// # Safety
/// The video thread must own the current WebGL2 context and an unbuilt
/// canvas. `vs` and `fs` are C strings; `log` is a disjoint `size`-byte output.
#[no_mangle]
pub unsafe extern "C" fn WebCanvas_Build(
    vs: *const c_char, fs: *const c_char, log: *mut c_char, size: i32,
) -> *const c_char {
    // SAFETY: mark even partially constructed objects for main-thread shutdown.
    unsafe { CANVAS.ready = true };
    // Depth, cull, blend, scissor, stencil. One tightly packed index per pixel.
    for cap in [0x0b71, 0x0b44, 0x0be2, 0x0c11, 0x0b90] {
        // SAFETY: each capability is a WebGL2 state on the current context.
        unsafe { glDisable(cap) };
    }
    // SAFETY: tightly packed uploads on this context; no unpack buffer is bound.
    unsafe { glPixelStorei(0x0cf5, 1) };
    // SAFETY: the caller provides both terminated sources and a reusable log.
    let Some(vertex) = (unsafe { compile(VERTEX_SHADER, vs, log, size) }) else { return c"shader".as_ptr() };
    // SAFETY: the vertex compile has released the same log.
    let Some(fragment) = (unsafe { compile(FRAGMENT_SHADER, fs, log, size) }) else { return c"shader".as_ptr() };
    // SAFETY: create the program in the shaders' current context.
    let program = unsafe { glCreateProgram() };
    let mut ok = 0;
    // SAFETY: these names belong to this thread's context; LINK_STATUS
    // writes one GLint. Publish the program before attempting to link it.
    unsafe {
        CANVAS.program = program;
        glAttachShader(program, vertex);
        glAttachShader(program, fragment);
        glLinkProgram(program);
        glDeleteShader(vertex);
        glDeleteShader(fragment);
        glGetProgramiv(program, LINK_STATUS, &mut ok);
    }
    if ok == 0 {
        // SAFETY: the caller's log is still writable for `size` bytes.
        unsafe { glGetProgramInfoLog(program, size, null_mut(), log) };
        return c"program".as_ptr();
    }
    // SAFETY: all uniform names are static C strings for the linked program;
    // only this thread accesses CANVAS, and the VAO output holds one name.
    unsafe {
        CANVAS.u_indexed = glGetUniformLocation(program, c"u_indexed".as_ptr());
        CANVAS.u_palette = glGetUniformLocation(program, c"u_palette".as_ptr());
        CANVAS.u_srcsize = glGetUniformLocation(program, c"u_srcsize".as_ptr());
        CANVAS.u_smooth = glGetUniformLocation(program, c"u_smooth".as_ptr());
        glGenVertexArrays(1, &raw mut CANVAS.vao);
    }
    // SAFETY: the second texture remains bound; LUT holds 256 packed RGBA
    // pixels and is read synchronously, even on the first (black) upload.
    unsafe {
        CANVAS.indexed = texture();
        CANVAS.palette = texture();
        glTexImage2D(TEXTURE_2D, 0, RGBA8, 256, 1, 0, RGBA, UNSIGNED_BYTE, (&raw const LUT).cast());
    }
    null()
}

/// # Safety
/// Run on the video thread before releasing the canvas's context.
#[no_mangle]
pub unsafe extern "C" fn WebCanvas_Shutdown() {
    // SAFETY: only the video thread changes the canvas lifecycle.
    if !unsafe { CANVAS.ready } { return; }
    // SAFETY: each name is a live object of this context or zero after
    // partial construction. The driver reads exactly one name per pointer.
    unsafe {
        glDeleteTextures(1, &raw const CANVAS.indexed);
        glDeleteTextures(1, &raw const CANVAS.palette);
        glDeleteProgram(CANVAS.program);
        glDeleteVertexArrays(1, &raw const CANVAS.vao);
        CANVAS = Canvas::default();
    }
}

#[no_mangle]
pub extern "C" fn WebCanvas_BackendName() -> *const c_char { c"webgl2".as_ptr() }

/// # Safety
/// Run on the video thread with the built canvas current and no unpack buffer.
#[no_mangle]
pub unsafe extern "C" fn WebCanvas_SetSource(width: i32, height: i32) {
    // SAFETY: the exclusive borrow ends before any GL call.
    let canvas = unsafe { &mut *(&raw mut CANVAS) };
    let Some(indexed) = canvas.resize(width, height) else { return; };
    // SAFETY: allocate storage on our texture; null requests no pixel upload.
    unsafe {
        glBindTexture(TEXTURE_2D, indexed);
        glTexImage2D(TEXTURE_2D, 0, R8UI, width, height, 0, RED_INTEGER, UNSIGNED_BYTE, null());
    }
}

/// # Safety
/// The video thread must supply 256 readable RGB triples disjoint from LUT
/// and keep the canvas context current if it has been built.
#[no_mangle]
pub unsafe extern "C" fn WebCanvas_SetPalette(palette: *const u8) {
    // SAFETY: RGB triples have byte alignment. The private LUT is exclusively
    // writable here; neither borrow crosses the driver call.
    let (rgb, lut) = unsafe { (&*palette.cast::<[[u8; 3]; 256]>(), &mut *(&raw mut LUT)) };
    expand(rgb, lut);
    // SAFETY: the video thread owns this texture name.
    let texture = unsafe { CANVAS.palette };
    if texture == 0 { return; }
    // SAFETY: GL consumes exactly the 256 packed RGBA entries just written.
    unsafe {
        glBindTexture(TEXTURE_2D, texture);
        glTexSubImage2D(TEXTURE_2D, 0, 0, 0, 256, 1, RGBA, UNSIGNED_BYTE, (&raw const LUT).cast());
    }
}

/// # Safety
/// Set the filter on the video thread only.
#[no_mangle]
pub unsafe extern "C" fn WebCanvas_SetFilter(smooth: i32) {
    let filter = (smooth != 0) as i32;
    // SAFETY: the presenter reads this value on the same thread.
    unsafe { SMOOTH = filter };
}

/// # Safety
/// Run on the video thread with the canvas current, tightly packed GL
/// unpack state and no unpack buffer. `pixels` must span all configured
/// rows, each readable for the source width at the given positive stride.
#[no_mangle]
pub unsafe extern "C" fn WebCanvas_Present(
    pixels: *const u8, stride: i32, canvas_w: i32, canvas_h: i32,
    x: i32, y: i32, w: i32, h: i32,
) {
    // SAFETY: snapshot the video thread's scalar state without borrowing
    // the canvas across GL calls.
    let (c, smooth) = unsafe { (CANVAS, SMOOTH) };
    if !c.drawable() { return; }
    // SAFETY: the built canvas owns the index texture on this context.
    unsafe { glBindTexture(TEXTURE_2D, c.indexed) };
    if stride == c.width {
        // SAFETY: contiguous image, one unsigned byte per source pixel.
        unsafe { glTexSubImage2D(TEXTURE_2D, 0, 0, 0, c.width, c.height, RED_INTEGER, UNSIGNED_BYTE, pixels.cast()) };
    } else {
        for row in 0..c.height {
            let offset = row as usize * stride as usize;
            // SAFETY: each configured row has c.width readable bytes even
            // when the caller pads rows; GL consumes only this row.
            unsafe {
                let data = pixels.add(offset);
                glTexSubImage2D(TEXTURE_2D, 0, 0, row, c.width, 1, RED_INTEGER, UNSIGNED_BYTE, data.cast());
            }
        }
    }
    if x > 0 || y > 0 || w < canvas_w || h < canvas_h {
        // SAFETY: clear the full default framebuffer on this context.
        unsafe {
            glViewport(0, 0, canvas_w, canvas_h);
            glClearColor(0., 0., 0., 1.);
            glClear(COLOR_BUFFER_BIT);
        }
    }
    // SAFETY: the program, locations, textures and empty VAO belong to
    // this context. The triangle uses vertex IDs, not client-side arrays.
    unsafe {
        glViewport(x, y, w, h);
        glUseProgram(c.program);
        glUniform1i(c.u_indexed, 0);
        glUniform1i(c.u_palette, 1);
        glUniform2f(c.u_srcsize, c.width as f32, c.height as f32);
        glUniform1i(c.u_smooth, smooth);
        glActiveTexture(TEXTURE0);
        glBindTexture(TEXTURE_2D, c.indexed);
        glActiveTexture(TEXTURE0 + 1);
        glBindTexture(TEXTURE_2D, c.palette);
        glActiveTexture(TEXTURE0);
        glBindVertexArray(c.vao);
        glDrawArrays(TRIANGLES, 0, 3);
        glBindVertexArray(0);
    }
}
