// SPDX-License-Identifier: GPL-2.0-or-later
// Unit and FFI replay tests for gl_matrix.rs.
// Copyright (C) 2026 Hexenwail contributors.

include!(concat!(env!("OUT_DIR"), "/shared_abi.rs"));

#[path = "../../src/gl_matrix.rs"]
mod gl_matrix;

use std::ffi::{c_char, c_int, CStr};
use std::process::{self, Command};

use gl_matrix::core_math::{
    mat4_apply_scale, mat4_apply_translation, mat4_multiply, mat4_transpose_4x3, Mat4,
    MatrixStack, StackError, GL_MAT_MODELVIEW, GL_MAT_PROJECTION, IDENTITY,
};

const SYS_ERROR_EXIT: i32 = 73;

#[no_mangle]
pub static mut gl_clipcontrol_able: c_int = 0;

#[no_mangle]
pub unsafe extern "C" fn Sys_Error(fmt: *const c_char) -> ! {
    let msg = unsafe { CStr::from_ptr(fmt) }.to_string_lossy();
    eprint!("{msg}");
    process::exit(SYS_ERROR_EXIT);
}

fn transform_vec4(m: &Mat4, v: [f32; 4]) -> [f32; 4] {
    [
        m[0] * v[0] + m[4] * v[1] + m[8] * v[2] + m[12] * v[3],
        m[1] * v[0] + m[5] * v[1] + m[9] * v[2] + m[13] * v[3],
        m[2] * v[0] + m[6] * v[1] + m[10] * v[2] + m[14] * v[3],
        m[3] * v[0] + m[7] * v[1] + m[11] * v[2] + m[15] * v[3],
    ]
}

#[test]
fn stack_depth_and_errors() {
    let mut s = MatrixStack::new();
    assert_eq!(s.modelview(), [0.0; 16]);
    assert_eq!(s.projection(), [0.0; 16]);

    assert_eq!(s.pop(), Err(StackError::MvUnderflow));
    assert_eq!(
        StackError::MvUnderflow.message(),
        c"GL_PopMatrix: modelview stack underflow"
    );

    s.set_mode(GL_MAT_PROJECTION);
    assert_eq!(s.pop(), Err(StackError::ProjUnderflow));
    assert_eq!(
        StackError::ProjUnderflow.message(),
        c"GL_PopMatrix: projection stack underflow"
    );

    s.load_identity();
    for i in 0..7 {
        assert_eq!(s.push(), Ok(()));
        s.translate(i as f32 + 1.0, 0.0, 0.0);
    }
    assert_eq!(s.push(), Err(StackError::ProjOverflow));
    assert_eq!(
        StackError::ProjOverflow.message(),
        c"GL_PushMatrix: projection stack overflow"
    );

    // Modelview stack is independent of projection depth.
    s.set_mode(GL_MAT_MODELVIEW);
    s.load_identity();
    for i in 0..7 {
        assert_eq!(s.push(), Ok(()));
        s.translate(0.0, i as f32 + 1.0, 0.0);
    }
    assert_eq!(s.push(), Err(StackError::MvOverflow));
    assert_eq!(
        StackError::MvOverflow.message(),
        c"GL_PushMatrix: modelview stack overflow"
    );

    for _ in 0..7 {
        assert_eq!(s.pop(), Ok(()));
    }
    assert_eq!(s.modelview(), IDENTITY);
    assert_eq!(s.pop(), Err(StackError::MvUnderflow));

    s.set_mode(GL_MAT_PROJECTION);
    for _ in 0..7 {
        assert_eq!(s.pop(), Ok(()));
    }
    assert_eq!(s.projection(), IDENTITY);
    assert_eq!(s.pop(), Err(StackError::ProjUnderflow));
}

#[test]
fn frustum_depth_mapping_and_ortho() {
    let mut s = MatrixStack::new();
    s.set_mode(GL_MAT_PROJECTION);

    // Forward-Z: eye z = -near -> NDC -1, eye z = -far -> NDC +1
    s.load_identity();
    s.frustum(-4.0, 4.0, -3.0, 3.0, 4.0, 16384.0, false);
    let pf = s.projection();
    let near_c = transform_vec4(&pf, [0.0, 0.0, -4.0, 1.0]);
    let far_c = transform_vec4(&pf, [0.0, 0.0, -16384.0, 1.0]);
    assert!((near_c[2] / near_c[3] - (-1.0)).abs() < 1e-5);
    assert!((far_c[2] / far_c[3] - 1.0).abs() < 1e-5);

    // Reversed-Z [0,1]: eye z = -near -> NDC +1, eye z = -far -> NDC 0
    s.load_identity();
    s.frustum(-4.0, 4.0, -3.0, 3.0, 4.0, 16384.0, true);
    let pr = s.projection();
    let near_r = transform_vec4(&pr, [0.0, 0.0, -4.0, 1.0]);
    let far_r = transform_vec4(&pr, [0.0, 0.0, -16384.0, 1.0]);
    assert!((near_r[2] / near_r[3] - 1.0).abs() < 1e-5);
    assert!((far_r[2] / far_r[3] - 0.0).abs() < 1e-5);

    // Ortho HUD corners and depth endpoints:
    // (0,0,-znear) -> (-1, 1, -1), (640,480,-zfar) -> (1, -1, 1)
    s.load_identity();
    s.ortho(0.0, 640.0, 480.0, 0.0, 1.0, 9.0);
    let o = s.projection();
    let tl = transform_vec4(&o, [0.0, 0.0, -1.0, 1.0]);
    let br = transform_vec4(&o, [640.0, 480.0, -9.0, 1.0]);
    assert!((tl[0] - (-1.0)).abs() < 1e-5 && (tl[1] - 1.0).abs() < 1e-5 && (tl[2] - (-1.0)).abs() < 1e-5);
    assert!((br[0] - 1.0).abs() < 1e-5 && (br[1] - (-1.0)).abs() < 1e-5 && (br[2] - 1.0).abs() < 1e-5);
}

#[test]
fn transforms_and_mat4_ops() {
    let mut s = MatrixStack::new();
    s.set_mode(GL_MAT_MODELVIEW);
    s.load_identity();
    s.translate(10.0, 20.0, 30.0);
    let before = s.modelview();
    // Zero-axis rotation is a no-op
    s.rotate(90.0, 0.0, 0.0, 0.0);
    assert_eq!(s.modelview(), before);

    // 90 deg around Z maps +X to +Y
    s.load_identity();
    s.rotate(90.0, 0.0, 0.0, 2.0);
    let p = transform_vec4(&s.modelview(), [1.0, 0.0, 0.0, 1.0]);
    assert!(p[0].abs() < 1e-6 && (p[1] - 1.0).abs() < 1e-6 && p[2].abs() < 1e-6);

    // Non-90 deg rotation around arbitrary axis preserves axis vector (tests ic = 1 - c)
    s.load_identity();
    s.rotate(37.5, 1.0, 2.0, 3.0);
    let axis_img = transform_vec4(&s.modelview(), [1.0, 2.0, 3.0, 1.0]);
    assert!((axis_img[0] - 1.0).abs() < 1e-5);
    assert!((axis_img[1] - 2.0).abs() < 1e-5);
    assert!((axis_img[2] - 3.0).abs() < 1e-5);

    // MVP is projection * modelview, not modelview * projection
    s.set_mode(GL_MAT_PROJECTION);
    s.load_identity();
    s.scale(2.0, 3.0, 4.0);
    s.set_mode(GL_MAT_MODELVIEW);
    s.load_identity();
    s.translate(5.0, 6.0, 7.0);
    let mvp = s.mvp();
    assert_eq!(mvp, mat4_multiply(&s.projection(), &s.modelview()));
    assert_ne!(mvp, mat4_multiply(&s.modelview(), &s.projection()));

    // ApplyTranslation, ApplyScale, Transpose4x3
    let mut m: Mat4 = [
        1.0, 2.0, 3.0, 4.0,
        5.0, 6.0, 7.0, 8.0,
        9.0, 10.0, 11.0, 12.0,
        13.0, 14.0, 15.0, 16.0,
    ];
    mat4_apply_translation(&mut m, 2.0, -3.0, 4.0);
    assert_eq!(m[12], 13.0 + 1.0 * 2.0 + 5.0 * -3.0 + 9.0 * 4.0);
    assert_eq!(m[13], 14.0 + 2.0 * 2.0 + 6.0 * -3.0 + 10.0 * 4.0);
    assert_eq!(m[14], 15.0 + 3.0 * 2.0 + 7.0 * -3.0 + 11.0 * 4.0);
    assert_eq!(m[15], 16.0);

    mat4_apply_scale(&mut m, 2.0, 3.0, 4.0);
    assert_eq!(m[0], 2.0);
    assert_eq!(m[3], 4.0); // row 3 untouched
    assert_eq!(m[4], 15.0);
    assert_eq!(m[7], 8.0);
    assert_eq!(m[8], 36.0);
    assert_eq!(m[11], 12.0);

    let t = mat4_transpose_4x3(&m);
    assert_eq!(
        t,
        [
            m[0], m[4], m[8], m[12],
            m[1], m[5], m[9], m[13],
            m[2], m[6], m[10], m[14],
        ]
    );

    // GL_Scalef DOES scale row 3
    let non_affine: Mat4 = [
        1.0, 2.0, 3.0, 4.0,
        5.0, 6.0, 7.0, 8.0,
        9.0, 10.0, 11.0, 12.0,
        13.0, 14.0, 15.0, 16.0,
    ];
    s.load_matrix(&non_affine);
    s.scale(2.0, 3.0, 4.0);
    let scaled = s.modelview();
    assert_eq!(scaled[3], 8.0);
    assert_eq!(scaled[7], 24.0);
    assert_eq!(scaled[11], 48.0);
}

#[test]
fn ffi_exports_and_aliasing() {
    unsafe {
        let mut a = [0.0f32; 16];
        let mut b = [0.0f32; 16];
        gl_matrix::Mat4_Identity(&mut a);
        gl_matrix::Mat4_Copy(&a, &mut b);
        assert_eq!(a, IDENTITY);
        assert_eq!(b, IDENTITY);

        gl_matrix::Mat4_ApplyTranslation(&mut a, 1.0, 2.0, 3.0);
        gl_matrix::Mat4_ApplyScale(&mut b, 2.0, 3.0, 4.0);
        let expected = mat4_multiply(&a, &b);
        gl_matrix::Mat4_Multiply(&a, &b, &mut a);
        assert_eq!(a, expected);

        let mut t = [0.0f32; 12];
        gl_matrix::Mat4_Transpose4x3(&a, &mut t);
        assert_eq!(t, mat4_transpose_4x3(&a));

        gl_clipcontrol_able = 1;
        gl_matrix::GL_MatrixMode(GL_MAT_PROJECTION);
        gl_matrix::GL_LoadIdentity();
        gl_matrix::GL_Frustum(-4.0, 4.0, -3.0, 3.0, 4.0, 16384.0);
        let mut proj = [0.0f32; 16];
        gl_matrix::GL_GetProjection(&mut proj);
        assert!((proj[10] - (4.0f64 / (16384.0 - 4.0)) as f32).abs() == 0.0);

        gl_matrix::GL_MatrixMode(GL_MAT_MODELVIEW);
        gl_matrix::GL_LoadMatrixf(&a);
        let mut mv = [0.0f32; 16];
        let mut mvp = [0.0f32; 16];
        gl_matrix::GL_GetModelview(&mut mv);
        gl_matrix::GL_GetMVP(&mut mvp);
        assert_eq!(mv, a);
        assert_eq!(mvp, mat4_multiply(&proj, &mv));
    }
}

#[test]
fn ffi_fatal_sys_error_paths() {
    if let Ok(case) = std::env::var("GL_MATRIX_FATAL_CASE") {
        unsafe {
            match case.as_str() {
                "mv_under" => {
                    gl_matrix::GL_MatrixMode(GL_MAT_MODELVIEW);
                    gl_matrix::GL_PopMatrix();
                }
                "proj_under" => {
                    gl_matrix::GL_MatrixMode(GL_MAT_PROJECTION);
                    gl_matrix::GL_PopMatrix();
                }
                "mv_over" => {
                    gl_matrix::GL_MatrixMode(GL_MAT_MODELVIEW);
                    for _ in 0..8 {
                        gl_matrix::GL_PushMatrix();
                    }
                }
                "proj_over" => {
                    gl_matrix::GL_MatrixMode(GL_MAT_PROJECTION);
                    for _ in 0..8 {
                        gl_matrix::GL_PushMatrix();
                    }
                }
                other => panic!("unknown case {other}"),
            }
        }
        panic!("expected Sys_Error to exit");
    }

    let exe = std::env::current_exe().unwrap();
    for (case, expected) in [
        ("mv_under", "GL_PopMatrix: modelview stack underflow"),
        ("proj_under", "GL_PopMatrix: projection stack underflow"),
        ("mv_over", "GL_PushMatrix: modelview stack overflow"),
        ("proj_over", "GL_PushMatrix: projection stack overflow"),
    ] {
        let out = Command::new(&exe)
            .arg("--exact")
            .arg("ffi_fatal_sys_error_paths")
            .arg("--nocapture")
            .env("GL_MATRIX_FATAL_CASE", case)
            .output()
            .unwrap();
        assert_eq!(out.status.code(), Some(SYS_ERROR_EXIT), "case {case}");
        assert_eq!(String::from_utf8_lossy(&out.stderr), expected, "case {case}");
    }
}
