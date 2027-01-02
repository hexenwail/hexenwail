// SPDX-License-Identifier: GPL-2.0-or-later
//
// gl_matrix.rs -- software matrix stack (replaces fixed-function pipeline),
// translated from engine/h2shared/gl_matrix.c.
//
// Copyright (C) 2026  Contributors of the uHexen2 project
// Copyright (C) 2026 Hexenwail contributors.

#![deny(unsafe_op_in_unsafe_fn)]

use core::ffi::c_int;

use crate::libc_ffi::Sys_Error;

extern "C" {
    static gl_clipcontrol_able: c_int;
}

#[forbid(unsafe_code)]
pub(crate) mod core_math {
    use core::ffi::{c_int, CStr};

    use crate::libm_math::{cos, sin, sqrt};

    pub const GL_MAT_MODELVIEW: c_int = 0;
    pub const GL_MAT_PROJECTION: c_int = 1;
    pub const MAT_STACK_DEPTH: usize = 8;

    pub type Mat4 = [f32; 16];
    pub type Mat4x3 = [f32; 12];

    pub const IDENTITY: Mat4 = [
        1.0, 0.0, 0.0, 0.0,
        0.0, 1.0, 0.0, 0.0,
        0.0, 0.0, 1.0, 0.0,
        0.0, 0.0, 0.0, 1.0,
    ];

    #[derive(Clone, Copy, Debug, PartialEq, Eq)]
    pub enum StackError {
        ProjOverflow,
        MvOverflow,
        ProjUnderflow,
        MvUnderflow,
    }

    impl StackError {
        pub const fn message(self) -> &'static CStr {
            match self {
                Self::ProjOverflow => c"GL_PushMatrix: projection stack overflow",
                Self::MvOverflow => c"GL_PushMatrix: modelview stack overflow",
                Self::ProjUnderflow => c"GL_PopMatrix: projection stack underflow",
                Self::MvUnderflow => c"GL_PopMatrix: modelview stack underflow",
            }
        }
    }

    /// Column-major 4x4 matrix multiply (`a * b`), preserving C's left-to-right
    /// sum order for bit-for-bit parity.
    pub fn mat4_multiply(a: &Mat4, b: &Mat4) -> Mat4 {
        let mut tmp = [0.0f32; 16];
        for i in 0..4 {
            let bi = i * 4;
            for j in 0..4 {
                tmp[bi + j] = a[j] * b[bi]
                    + a[4 + j] * b[bi + 1]
                    + a[8 + j] * b[bi + 2]
                    + a[12 + j] * b[bi + 3];
            }
        }
        tmp
    }

    /// In-place post-multiply: `m = m * Translate(x, y, z)` (affine col3 only).
    pub fn mat4_apply_translation(m: &mut Mat4, x: f32, y: f32, z: f32) {
        m[12] += m[0] * x + m[4] * y + m[8] * z;
        m[13] += m[1] * x + m[5] * y + m[9] * z;
        m[14] += m[2] * x + m[6] * y + m[10] * z;
    }

    /// In-place post-multiply: `m = m * Scale(sx, sy, sz)` (top 3x3 columns).
    pub fn mat4_apply_scale(m: &mut Mat4, sx: f32, sy: f32, sz: f32) {
        m[0] *= sx;
        m[1] *= sx;
        m[2] *= sx;
        m[4] *= sy;
        m[5] *= sy;
        m[6] *= sy;
        m[8] *= sz;
        m[9] *= sz;
        m[10] *= sz;
    }

    /// Extract the top 3 rows of a column-major 4x4 matrix into 3 vec4 rows.
    pub fn mat4_transpose_4x3(m: &Mat4) -> Mat4x3 {
        [
            m[0], m[4], m[8], m[12],
            m[1], m[5], m[9], m[13],
            m[2], m[6], m[10], m[14],
        ]
    }

    pub struct MatrixStack {
        modelview: [Mat4; MAT_STACK_DEPTH],
        projection: [Mat4; MAT_STACK_DEPTH],
        mv_depth: usize,
        proj_depth: usize,
        current_mode: c_int,
    }

    impl MatrixStack {
        pub const fn new() -> Self {
            Self {
                modelview: [[0.0; 16]; MAT_STACK_DEPTH],
                projection: [[0.0; 16]; MAT_STACK_DEPTH],
                mv_depth: 0,
                proj_depth: 0,
                current_mode: GL_MAT_MODELVIEW,
            }
        }

        fn current_mut(&mut self) -> &mut Mat4 {
            if self.current_mode == GL_MAT_PROJECTION {
                &mut self.projection[self.proj_depth]
            } else {
                &mut self.modelview[self.mv_depth]
            }
        }

        pub fn set_mode(&mut self, mode: c_int) {
            self.current_mode = mode;
        }

        pub fn load_identity(&mut self) {
            *self.current_mut() = IDENTITY;
        }

        pub fn push(&mut self) -> Result<(), StackError> {
            if self.current_mode == GL_MAT_PROJECTION {
                if self.proj_depth >= MAT_STACK_DEPTH - 1 {
                    return Err(StackError::ProjOverflow);
                }
                self.projection[self.proj_depth + 1] = self.projection[self.proj_depth];
                self.proj_depth += 1;
            } else {
                if self.mv_depth >= MAT_STACK_DEPTH - 1 {
                    return Err(StackError::MvOverflow);
                }
                self.modelview[self.mv_depth + 1] = self.modelview[self.mv_depth];
                self.mv_depth += 1;
            }
            Ok(())
        }

        pub fn pop(&mut self) -> Result<(), StackError> {
            if self.current_mode == GL_MAT_PROJECTION {
                if self.proj_depth == 0 {
                    return Err(StackError::ProjUnderflow);
                }
                self.proj_depth -= 1;
            } else {
                if self.mv_depth == 0 {
                    return Err(StackError::MvUnderflow);
                }
                self.mv_depth -= 1;
            }
            Ok(())
        }

        pub fn load_matrix(&mut self, m: &Mat4) {
            *self.current_mut() = *m;
        }

        pub fn translate(&mut self, x: f32, y: f32, z: f32) {
            let mut t = IDENTITY;
            t[12] = x;
            t[13] = y;
            t[14] = z;
            let cur = self.current_mut();
            *cur = mat4_multiply(cur, &t);
        }

        pub fn rotate(&mut self, angle: f32, mut x: f32, mut y: f32, mut z: f32) {
            let len = sqrt(f64::from(x * x + y * y + z * z)) as f32;
            if len == 0.0 {
                return;
            }
            let ilength = 1.0f32 / len;
            x *= ilength;
            y *= ilength;
            z *= ilength;

            let rad = f64::from(angle) * core::f64::consts::PI / 180.0;
            let s = sin(rad) as f32;
            let c = cos(rad) as f32;
            let ic = 1.0f32 - c;

            let r: Mat4 = [
                x * x * ic + c,
                y * x * ic + z * s,
                z * x * ic - y * s,
                0.0,
                x * y * ic - z * s,
                y * y * ic + c,
                z * y * ic + x * s,
                0.0,
                x * z * ic + y * s,
                y * z * ic - x * s,
                z * z * ic + c,
                0.0,
                0.0,
                0.0,
                0.0,
                1.0,
            ];

            let cur = self.current_mut();
            *cur = mat4_multiply(cur, &r);
        }

        pub fn scale(&mut self, x: f32, y: f32, z: f32) {
            let m = self.current_mut();
            m[0] *= x;
            m[1] *= x;
            m[2] *= x;
            m[3] *= x;
            m[4] *= y;
            m[5] *= y;
            m[6] *= y;
            m[7] *= y;
            m[8] *= z;
            m[9] *= z;
            m[10] *= z;
            m[11] *= z;
        }

        pub fn ortho(
            &mut self,
            left: f64,
            right: f64,
            bottom: f64,
            top: f64,
            znear: f64,
            zfar: f64,
        ) {
            let mut o = [0.0f32; 16];
            o[0] = (2.0 / (right - left)) as f32;
            o[5] = (2.0 / (top - bottom)) as f32;
            o[10] = (-2.0 / (zfar - znear)) as f32;
            o[12] = (-(right + left) / (right - left)) as f32;
            o[13] = (-(top + bottom) / (top - bottom)) as f32;
            o[14] = (-(zfar + znear) / (zfar - znear)) as f32;
            o[15] = 1.0;

            let cur = self.current_mut();
            *cur = mat4_multiply(cur, &o);
        }

        pub fn frustum(
            &mut self,
            left: f64,
            right: f64,
            bottom: f64,
            top: f64,
            znear: f64,
            zfar: f64,
            clipcontrol_able: bool,
        ) {
            let mut f = [0.0f32; 16];
            f[0] = (2.0 * znear / (right - left)) as f32;
            f[5] = (2.0 * znear / (top - bottom)) as f32;
            f[8] = ((right + left) / (right - left)) as f32;
            f[9] = ((top + bottom) / (top - bottom)) as f32;
            f[11] = -1.0;
            if clipcontrol_able {
                // Reversed-Z, [0,1] clip space: near maps to NDC z=1, far to z=0.
                f[10] = (znear / (zfar - znear)) as f32;
                f[14] = (zfar * znear / (zfar - znear)) as f32;
            } else {
                f[10] = (-(zfar + znear) / (zfar - znear)) as f32;
                f[14] = (-2.0 * zfar * znear / (zfar - znear)) as f32;
            }

            let cur = self.current_mut();
            *cur = mat4_multiply(cur, &f);
        }

        pub fn modelview(&self) -> Mat4 {
            self.modelview[self.mv_depth]
        }

        pub fn projection(&self) -> Mat4 {
            self.projection[self.proj_depth]
        }

        pub fn mvp(&self) -> Mat4 {
            mat4_multiply(&self.projection[self.proj_depth], &self.modelview[self.mv_depth])
        }
    }
}

static mut STACK: core_math::MatrixStack = core_math::MatrixStack::new();

/// # Safety
/// `out` must be aligned and writable for 16 floats.
#[no_mangle]
pub unsafe extern "C" fn Mat4_Identity(out: *mut [f32; 16]) {
    // SAFETY: caller supplies 16 writable floats.
    unsafe { out.write(core_math::IDENTITY) };
}

/// # Safety
/// `src` must be aligned and readable for 16 floats, and `dst` aligned and
/// writable for 16 floats. `src` and `dst` may alias.
#[no_mangle]
pub unsafe extern "C" fn Mat4_Copy(src: *const [f32; 16], dst: *mut [f32; 16]) {
    // SAFETY: copy by value first so overlapping src and dst remain sound.
    let m = unsafe { *src };
    // SAFETY: caller supplies 16 writable floats at dst.
    unsafe { dst.write(m) };
}

/// # Safety
/// `a` and `b` must each be aligned and readable for 16 floats, and `out`
/// aligned and writable for 16 floats. `out` may alias `a` or `b`.
#[no_mangle]
pub unsafe extern "C" fn Mat4_Multiply(
    a: *const [f32; 16],
    b: *const [f32; 16],
    out: *mut [f32; 16],
) {
    // SAFETY: copy both inputs by value before writing potentially aliased out.
    let (a, b) = unsafe { (*a, *b) };
    let product = core_math::mat4_multiply(&a, &b);
    // SAFETY: caller supplies 16 writable floats at out.
    unsafe { out.write(product) };
}

/// # Safety
/// Must be called exclusively from the render thread; no concurrent access to
/// the global matrix stack is permitted.
#[no_mangle]
pub unsafe extern "C" fn GL_MatrixMode(mode: c_int) {
    // SAFETY: render-thread serialization guarantees exclusive access to STACK.
    unsafe { (&mut *(&raw mut STACK)).set_mode(mode) };
}

/// # Safety
/// Must be called exclusively from the render thread; no concurrent access to
/// the global matrix stack is permitted.
#[no_mangle]
pub unsafe extern "C" fn GL_LoadIdentity() {
    // SAFETY: render-thread serialization guarantees exclusive access to STACK.
    unsafe { (&mut *(&raw mut STACK)).load_identity() };
}

/// # Safety
/// Must be called exclusively from the render thread; no concurrent access to
/// the global matrix stack is permitted. Overflow terminates via `Sys_Error`.
#[no_mangle]
pub unsafe extern "C" fn GL_PushMatrix() {
    // SAFETY: render-thread serialization guarantees exclusive access to STACK;
    // the mutable borrow ends before any Sys_Error call.
    let res = unsafe { (&mut *(&raw mut STACK)).push() };
    if let Err(err) = res {
        // SAFETY: err.message() is a static NUL-terminated string without
        // format specifiers, and Sys_Error does not return.
        unsafe { Sys_Error(err.message().as_ptr()) };
    }
}

/// # Safety
/// Must be called exclusively from the render thread; no concurrent access to
/// the global matrix stack is permitted. Underflow terminates via `Sys_Error`.
#[no_mangle]
pub unsafe extern "C" fn GL_PopMatrix() {
    // SAFETY: render-thread serialization guarantees exclusive access to STACK;
    // the mutable borrow ends before any Sys_Error call.
    let res = unsafe { (&mut *(&raw mut STACK)).pop() };
    if let Err(err) = res {
        // SAFETY: err.message() is a static NUL-terminated string without
        // format specifiers, and Sys_Error does not return.
        unsafe { Sys_Error(err.message().as_ptr()) };
    }
}

/// # Safety
/// Must be called exclusively from the render thread, with `m` aligned and
/// readable for 16 floats.
#[no_mangle]
pub unsafe extern "C" fn GL_LoadMatrixf(m: *const [f32; 16]) {
    // SAFETY: copy input by value before borrowing STACK.
    let mat = unsafe { *m };
    // SAFETY: render-thread serialization guarantees exclusive access to STACK.
    unsafe { (&mut *(&raw mut STACK)).load_matrix(&mat) };
}

/// # Safety
/// Must be called exclusively from the render thread; no concurrent access to
/// the global matrix stack is permitted.
#[no_mangle]
pub unsafe extern "C" fn GL_Translatef(x: f32, y: f32, z: f32) {
    // SAFETY: render-thread serialization guarantees exclusive access to STACK.
    unsafe { (&mut *(&raw mut STACK)).translate(x, y, z) };
}

/// # Safety
/// Must be called exclusively from the render thread; no concurrent access to
/// the global matrix stack is permitted.
#[no_mangle]
pub unsafe extern "C" fn GL_Rotatef(angle: f32, x: f32, y: f32, z: f32) {
    // SAFETY: render-thread serialization guarantees exclusive access to STACK.
    unsafe { (&mut *(&raw mut STACK)).rotate(angle, x, y, z) };
}

/// # Safety
/// Must be called exclusively from the render thread; no concurrent access to
/// the global matrix stack is permitted.
#[no_mangle]
pub unsafe extern "C" fn GL_Scalef(x: f32, y: f32, z: f32) {
    // SAFETY: render-thread serialization guarantees exclusive access to STACK.
    unsafe { (&mut *(&raw mut STACK)).scale(x, y, z) };
}

/// # Safety
/// Must be called exclusively from the render thread; no concurrent access to
/// the global matrix stack is permitted.
#[no_mangle]
pub unsafe extern "C" fn GL_Ortho(
    left: f64,
    right: f64,
    bottom: f64,
    top: f64,
    znear: f64,
    zfar: f64,
) {
    // SAFETY: render-thread serialization guarantees exclusive access to STACK.
    unsafe { (&mut *(&raw mut STACK)).ortho(left, right, bottom, top, znear, zfar) };
}

/// # Safety
/// Must be called exclusively from the render thread; `gl_clipcontrol_able`
/// must not be concurrently mutated during this call.
#[no_mangle]
pub unsafe extern "C" fn GL_Frustum(
    left: f64,
    right: f64,
    bottom: f64,
    top: f64,
    znear: f64,
    zfar: f64,
) {
    // SAFETY: gl_clipcontrol_able is a live C qboolean (c_int) updated only on
    // the render thread outside GL_Frustum.
    let clipcontrol = unsafe { gl_clipcontrol_able != 0 };
    // SAFETY: render-thread serialization guarantees exclusive access to STACK.
    unsafe {
        (&mut *(&raw mut STACK)).frustum(left, right, bottom, top, znear, zfar, clipcontrol);
    }
}

/// # Safety
/// Must be called exclusively from the render thread, with `out` aligned and
/// writable for 16 floats.
#[no_mangle]
pub unsafe extern "C" fn GL_GetModelview(out: *mut [f32; 16]) {
    // SAFETY: render-thread serialization guarantees no concurrent writes to STACK.
    let mat = unsafe { (&*(&raw const STACK)).modelview() };
    // SAFETY: caller supplies 16 writable floats at out.
    unsafe { out.write(mat) };
}

/// # Safety
/// Must be called exclusively from the render thread, with `out` aligned and
/// writable for 16 floats.
#[no_mangle]
pub unsafe extern "C" fn GL_GetProjection(out: *mut [f32; 16]) {
    // SAFETY: render-thread serialization guarantees no concurrent writes to STACK.
    let mat = unsafe { (&*(&raw const STACK)).projection() };
    // SAFETY: caller supplies 16 writable floats at out.
    unsafe { out.write(mat) };
}

/// # Safety
/// Must be called exclusively from the render thread, with `out` aligned and
/// writable for 16 floats.
#[no_mangle]
pub unsafe extern "C" fn GL_GetMVP(out: *mut [f32; 16]) {
    // SAFETY: render-thread serialization guarantees no concurrent writes to STACK.
    let mat = unsafe { (&*(&raw const STACK)).mvp() };
    // SAFETY: caller supplies 16 writable floats at out.
    unsafe { out.write(mat) };
}

/// # Safety
/// `m` must be aligned and exclusively readable and writable for 16 floats.
#[no_mangle]
pub unsafe extern "C" fn Mat4_ApplyTranslation(m: *mut [f32; 16], x: f32, y: f32, z: f32) {
    // SAFETY: caller provides exclusive access to a 16-float matrix at m.
    unsafe { core_math::mat4_apply_translation(&mut *m, x, y, z) };
}

/// # Safety
/// `m` must be aligned and exclusively readable and writable for 16 floats.
#[no_mangle]
pub unsafe extern "C" fn Mat4_ApplyScale(m: *mut [f32; 16], sx: f32, sy: f32, sz: f32) {
    // SAFETY: caller provides exclusive access to a 16-float matrix at m.
    unsafe { core_math::mat4_apply_scale(&mut *m, sx, sy, sz) };
}

/// # Safety
/// `m` must be aligned and readable for 16 floats, and `out` aligned and
/// writable for 12 floats. `out` may alias `m`.
#[no_mangle]
pub unsafe extern "C" fn Mat4_Transpose4x3(m: *const [f32; 16], out: *mut [f32; 12]) {
    // SAFETY: copy input by value before writing potentially aliased out.
    let mat = unsafe { *m };
    let transposed = core_math::mat4_transpose_4x3(&mat);
    // SAFETY: caller supplies 12 writable floats at out.
    unsafe { out.write(transposed) };
}
