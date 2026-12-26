// SPDX-License-Identifier: GPL-2.0-or-later
// WebGL2 presentation from engine/h2shared/web_canvas_gl2.c.
// Copyright (C) 2026 Hexenwail contributors
// Copyright (C) 2026 Hexenwail contributors.

//! The software client is single-threaded. The canvas owns the GL objects on
//! the current SDL context, but never the context or the caller's pixel data.
//! Keep the LUT across context shutdown, including palette writes before init.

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

#[derive(Default)]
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

static mut CANVAS: Canvas = Canvas {
    ready: false, indexed: 0, palette: 0, program: 0, vao: 0,
    u_indexed: 0, u_palette: 0, u_srcsize: 0, u_smooth: 0, width: 0, height: 0,
};
static mut SMOOTH: i32 = 0;
static mut LUT: [[u8; 4]; 256] = [[0; 4]; 256];

unsafe fn compile(kind: u32, source: *const c_char, log: *mut c_char, size: i32) -> Option<u32> {
    let shader = glCreateShader(kind);
    glShaderSource(shader, 1, &source, null());
    glCompileShader(shader);
    let mut ok = 0;
    glGetShaderiv(shader, COMPILE_STATUS, &mut ok);
    if ok == 0 {
        glGetShaderInfoLog(shader, size, null_mut(), log);
        return None;
    }
    Some(shader)
}

unsafe fn texture() -> u32 {
    let mut id = 0;
    glGenTextures(1, &mut id);
    glBindTexture(TEXTURE_2D, id);
    glTexParameteri(TEXTURE_2D, 0x2801, NEAREST); // minification
    glTexParameteri(TEXTURE_2D, 0x2800, NEAREST); // magnification
    glTexParameteri(TEXTURE_2D, 0x2802, CLAMP_TO_EDGE); // S
    glTexParameteri(TEXTURE_2D, 0x2803, CLAMP_TO_EDGE); // T
    id
}

/// The adapter supplies the generated shader strings and reports errors only
/// after this returns. No Sys_Error or Emscripten escape crosses a Rust frame.
#[no_mangle]
pub unsafe extern "C" fn WebCanvas_Build(
    vs: *const c_char, fs: *const c_char, log: *mut c_char, size: i32,
) -> *const c_char {
    CANVAS.ready = true;
    // Depth, cull, blend, scissor, stencil. One tightly packed index per pixel.
    for cap in [0x0b71, 0x0b44, 0x0be2, 0x0c11, 0x0b90] {
        glDisable(cap);
    }
    glPixelStorei(0x0cf5, 1); // UNPACK_ALIGNMENT
    let Some(vertex) = compile(VERTEX_SHADER, vs, log, size) else { return c"shader".as_ptr() };
    let Some(fragment) = compile(FRAGMENT_SHADER, fs, log, size) else { return c"shader".as_ptr() };
    let program = glCreateProgram();
    CANVAS.program = program;
    glAttachShader(program, vertex);
    glAttachShader(program, fragment);
    glLinkProgram(program);
    glDeleteShader(vertex);
    glDeleteShader(fragment);
    let mut ok = 0;
    glGetProgramiv(program, LINK_STATUS, &mut ok);
    if ok == 0 {
        glGetProgramInfoLog(program, size, null_mut(), log);
        return c"program".as_ptr();
    }
    CANVAS.u_indexed = glGetUniformLocation(program, c"u_indexed".as_ptr());
    CANVAS.u_palette = glGetUniformLocation(program, c"u_palette".as_ptr());
    CANVAS.u_srcsize = glGetUniformLocation(program, c"u_srcsize".as_ptr());
    CANVAS.u_smooth = glGetUniformLocation(program, c"u_smooth".as_ptr());
    glGenVertexArrays(1, &raw mut CANVAS.vao);
    CANVAS.indexed = texture();
    CANVAS.palette = texture();
    glTexImage2D(TEXTURE_2D, 0, RGBA8, 256, 1, 0, RGBA, UNSIGNED_BYTE, (&raw const LUT).cast());
    null()
}

#[no_mangle]
pub unsafe extern "C" fn WebCanvas_Shutdown() {
    if CANVAS.ready {
        glDeleteTextures(1, &raw const CANVAS.indexed);
        glDeleteTextures(1, &raw const CANVAS.palette);
        glDeleteProgram(CANVAS.program);
        glDeleteVertexArrays(1, &raw const CANVAS.vao);
        CANVAS = Canvas::default();
    }
}

#[no_mangle]
pub extern "C" fn WebCanvas_BackendName() -> *const c_char { c"webgl2".as_ptr() }

#[no_mangle]
pub unsafe extern "C" fn WebCanvas_SetSource(width: i32, height: i32) {
    if (width, height) != (CANVAS.width, CANVAS.height) {
        CANVAS.width = width;
        CANVAS.height = height;
        glBindTexture(TEXTURE_2D, CANVAS.indexed);
        glTexImage2D(TEXTURE_2D, 0, R8UI, width, height, 0, RED_INTEGER, UNSIGNED_BYTE, null());
    }
}

#[no_mangle]
pub unsafe extern "C" fn WebCanvas_SetPalette(palette: *const u8) {
    let rgb = &*palette.cast::<[[u8; 3]; 256]>();
    for (i, &[r, g, b]) in rgb.iter().enumerate() {
        LUT[i] = [r, g, b, 255];
    }
    if CANVAS.palette != 0 {
        glBindTexture(TEXTURE_2D, CANVAS.palette);
        glTexSubImage2D(TEXTURE_2D, 0, 0, 0, 256, 1, RGBA, UNSIGNED_BYTE, (&raw const LUT).cast());
    }
}

#[no_mangle]
pub unsafe extern "C" fn WebCanvas_SetFilter(smooth: i32) { SMOOTH = (smooth != 0) as i32; }

#[no_mangle]
pub unsafe extern "C" fn WebCanvas_Present(
    pixels: *const u8, stride: i32, canvas_w: i32, canvas_h: i32,
    x: i32, y: i32, w: i32, h: i32,
) {
    let c = &*(&raw const CANVAS);
    if c.program == 0 || c.width <= 0 || c.height <= 0 { return; }
    glBindTexture(TEXTURE_2D, c.indexed);
    if stride == c.width {
        glTexSubImage2D(TEXTURE_2D, 0, 0, 0, c.width, c.height, RED_INTEGER, UNSIGNED_BYTE, pixels.cast());
    } else {
        for row in 0..c.height {
            let data = pixels.add(row as usize * stride as usize);
            glTexSubImage2D(TEXTURE_2D, 0, 0, row, c.width, 1, RED_INTEGER, UNSIGNED_BYTE, data.cast());
        }
    }
    if x > 0 || y > 0 || w < canvas_w || h < canvas_h {
        glViewport(0, 0, canvas_w, canvas_h);
        glClearColor(0., 0., 0., 1.);
        glClear(COLOR_BUFFER_BIT);
    }
    glViewport(x, y, w, h);
    glUseProgram(c.program);
    glUniform1i(c.u_indexed, 0);
    glUniform1i(c.u_palette, 1);
    glUniform2f(c.u_srcsize, c.width as f32, c.height as f32);
    glUniform1i(c.u_smooth, SMOOTH);
    glActiveTexture(TEXTURE0);
    glBindTexture(TEXTURE_2D, c.indexed);
    glActiveTexture(TEXTURE0 + 1);
    glBindTexture(TEXTURE_2D, c.palette);
    glActiveTexture(TEXTURE0);
    glBindVertexArray(c.vao);
    glDrawArrays(TRIANGLES, 0, 3);
    glBindVertexArray(0);
}
