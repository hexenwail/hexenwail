// SPDX-License-Identifier: GPL-2.0-or-later
// Cubemap chrome and planar water, from envmap.h and waterreflect.h.
// Copyright (C) 2026 Hexenwail contributors.
// Matrices are column-major except for the 3x3 normal matrix. Keep the
// float evaluation order of the shader inputs, including mirrored views.
use core::ffi::{c_char, c_int, CStr};
use core::ptr;

extern "C" {
    fn sqrtf(n: f32) -> f32;
    fn cosf(n: f32) -> f32;
    fn sinf(n: f32) -> f32;
}

#[no_mangle]
pub extern "C" fn EnvMap_Strength(value: f32, mask: c_int, granted: c_int) -> f32 {
    if value > 0.0 && (mask != 0 || granted != 0) {
        value.min(4.0)
    } else {
        0.0
    }
}
#[no_mangle]
pub unsafe extern "C" fn EnvMap_MaskName(
    out: *mut c_char,
    size: usize,
    skin: *const c_char,
) -> c_int {
    if size == 0 {
        return 0;
    }
    *out = 0;
    if skin.is_null() {
        return 0;
    }
    let name = CStr::from_ptr(skin).to_bytes();
    let suffix = c"_reflect".to_bytes_with_nul();
    if name.is_empty() || name.len() + suffix.len() > size {
        return 0;
    }
    ptr::copy_nonoverlapping(name.as_ptr(), out.cast(), name.len());
    ptr::copy_nonoverlapping(suffix.as_ptr(), out.add(name.len()).cast(), suffix.len());
    1
}
#[no_mangle]
pub unsafe extern "C" fn EnvMap_OctEncode(n: *const [f32; 3], out: *mut [f32; 2]) {
    let [x, y, z] = *n;
    let norm = x.abs() + y.abs() + z.abs();
    if !(norm > 0.0) {
        *out = [0.0; 2];
        return;
    }
    let (x, y) = (x / norm, y / norm);
    // Both signed zeros fold to the positive side of the diagonal.
    let fold = |a: f32, b: f32| (1.0 - b.abs()) * if a >= 0.0 { 1.0 } else { -1.0 };
    *out = if z < 0.0 {
        [fold(x, y), fold(y, x)]
    } else {
        [x, y]
    };
}
#[no_mangle]
pub unsafe extern "C" fn EnvMap_OctDecode(e: *const [f32; 2], out: *mut [f32; 3]) {
    let [mut x, mut y] = *e;
    let z = 1.0 - x.abs() - y.abs();
    let t = if z < 0.0 { -z } else { 0.0 };
    x += if x >= 0.0 { -t } else { t };
    y += if y >= 0.0 { -t } else { t };
    let len = sqrtf(x * x + y * y + z * z);
    *out = [x / len, y / len, z / len];
}
#[no_mangle]
pub unsafe extern "C" fn EnvMap_NormalMatrix(
    mv: *const [f32; 16],
    scale: *const [f32; 3],
    out: *mut [f32; 9],
) -> c_int {
    let m = &*mv;
    let mut cof = [0.0; 9];
    for r in 0..3 {
        for c in 0..3 {
            let (i, j) = ((r + 1) % 3, (r + 2) % 3);
            let (a, b) = (4 * ((c + 1) % 3), 4 * ((c + 2) % 3));
            cof[3 * r + c] = m[a + i] * m[b + j] - m[b + i] * m[a + j];
        }
    }
    let det = m[0] * cof[0] + m[4] * cof[1] + m[8] * cof[2];
    if !(det.abs() > 1e-12) {
        return 0;
    }
    // Divide by the signed determinant: negative for a mirrored view.
    for (i, v) in cof.iter_mut().enumerate() {
        *v = *v / det * (*scale)[i % 3];
    }
    *out = cof;
    1
}
#[no_mangle]
pub unsafe extern "C" fn EnvMap_Mul3(m: *const [f32; 9], v: *const [f32; 3], out: *mut [f32; 3]) {
    let [x, y, z] = *v;
    *out = core::array::from_fn(|i| (*m)[3 * i] * x + (*m)[3 * i + 1] * y + (*m)[3 * i + 2] * z);
}
#[no_mangle]
pub unsafe extern "C" fn EnvMap_Basis(m: *const [f32; 16], yaw: f32, out: *mut [f32; 16]) {
    let (cs, sn) = (cosf(yaw), sinf(yaw));
    let mut basis = [0.0; 16];
    for i in 0..3 {
        let (x, z) = (-(*m)[4 + i], (*m)[i]);
        basis[4 * i] = x * cs - z * sn;
        basis[4 * i + 1] = (*m)[8 + i];
        basis[4 * i + 2] = x * sn + z * cs;
    }
    basis[15] = 1.0;
    *out = basis;
}

#[no_mangle]
pub unsafe extern "C" fn WaterReflect_Quality(
    value: f32,
    scale: *mut f32,
    entities: *mut c_int,
) -> c_int {
    if !(value >= 1.0) {
        return 0;
    }
    let level = (value as c_int).min(3);
    *scale = if level == 3 { 1.0 } else { 0.5 };
    *entities = (level >= 2) as c_int;
    level
}
fn scaled(n: c_int, scale: f32) -> c_int {
    (n as f32 * scale + 0.5) as c_int
}
#[no_mangle]
pub unsafe extern "C" fn WaterReflect_TargetSize(
    w: c_int,
    h: c_int,
    scale: f32,
    tw: *mut c_int,
    th: *mut c_int,
) {
    *tw = scaled(w, scale).max(1);
    *th = scaled(h, scale).max(1);
}
#[no_mangle]
pub unsafe extern "C" fn WaterReflect_ScaleRect(
    rect: *const [c_int; 4],
    scale: f32,
    tw: c_int,
    th: c_int,
    out: *mut [c_int; 4],
) {
    // Round edges, not extents: adjoining rectangles still share an edge.
    let [x, y, w, h] = *rect;
    let left = scaled(x, scale).max(0).min(tw - 1);
    let top = scaled(y, scale).max(0).min(th - 1);
    *out = [
        left,
        top,
        (scaled(x + w, scale).min(tw) - left).max(1),
        (scaled(y + h, scale).min(th) - top).max(1),
    ];
}
#[no_mangle]
pub unsafe extern "C" fn WaterReflect_AtlasRect(
    rect: *const [c_int; 4],
    scale: f32,
    tw: c_int,
    th: c_int,
    col: c_int,
    out: *mut [c_int; 4],
) {
    WaterReflect_ScaleRect(rect, scale, tw, th, out);
    (*out)[0] += col * tw;
}
#[no_mangle]
pub unsafe extern "C" fn WaterReflect_MirrorView(
    eye: *const [f32; 3],
    angles: *const [f32; 3],
    h: f32,
    out_eye: *mut [f32; 3],
    out_angles: *mut [f32; 3],
) {
    let [x, y, z] = *eye;
    let [pitch, yaw, roll] = *angles;
    *out_eye = [x, y, 2.0 * h - z];
    *out_angles = [-pitch, yaw, -roll];
}
#[no_mangle]
pub unsafe extern "C" fn WaterReflect_PolyScore(
    verts: *const f32,
    n: c_int,
    stride: c_int,
    eye: *const [f32; 3],
) -> f32 {
    if n < 3 {
        return 0.0;
    }
    let vertex = |i: c_int| {
        *verts
            .offset(i as isize * stride as isize)
            .cast::<[f32; 3]>()
    };
    let mut center = [0.0; 3];
    for i in 0..n {
        let p = vertex(i);
        for j in 0..3 {
            center[j] += p[j];
        }
    }
    for v in &mut center {
        *v /= n as f32;
    }
    if !((*eye)[2] > center[2]) {
        return 0.0;
    }
    let [x, y, _] = vertex(0);
    let mut area = 0.0;
    for i in 1..n - 1 {
        let b = vertex(i);
        let e = vertex(i + 1);
        area += (b[0] - x) * (e[1] - y) - (b[1] - y) * (e[0] - x);
    }
    let [dx, dy, dz]: [f32; 3] = core::array::from_fn(|i| (*eye)[i] - center[i]);
    let d2 = dx * dx + dy * dy + dz * dz;
    0.5 * area.abs() / if d2 < 4096.0 { 4096.0 } else { d2 }
}

type Matrix = [f32; 16];
type Plane = [f32; 4];

// MESA gluInvertMatrix, column-major. Preserve the cofactor expansion's
// order so near-singular projection matrices fail at the same threshold.
#[rustfmt::skip]
fn inverse(m:&Matrix)->Option<Matrix>{
    let mut inv=[0.0;16];
    inv[0] = m[5]*m[10]*m[15] - m[5]*m[11]*m[14] - m[9]*m[6]*m[15] + m[9]*m[7]*m[14] + m[13]*m[6]*m[11] - m[13]*m[7]*m[10];
    inv[4] = -m[4]*m[10]*m[15] + m[4]*m[11]*m[14] + m[8]*m[6]*m[15] - m[8]*m[7]*m[14] - m[12]*m[6]*m[11] + m[12]*m[7]*m[10];
    inv[8] = m[4]*m[9]*m[15] - m[4]*m[11]*m[13] - m[8]*m[5]*m[15] + m[8]*m[7]*m[13] + m[12]*m[5]*m[11] - m[12]*m[7]*m[9];
    inv[12] = -m[4]*m[9]*m[14] + m[4]*m[10]*m[13] + m[8]*m[5]*m[14] - m[8]*m[6]*m[13] - m[12]*m[5]*m[10] + m[12]*m[6]*m[9];
    inv[1] = -m[1]*m[10]*m[15] + m[1]*m[11]*m[14] + m[9]*m[2]*m[15] - m[9]*m[3]*m[14] - m[13]*m[2]*m[11] + m[13]*m[3]*m[10];
    inv[5] = m[0]*m[10]*m[15] - m[0]*m[11]*m[14] - m[8]*m[2]*m[15] + m[8]*m[3]*m[14] + m[12]*m[2]*m[11] - m[12]*m[3]*m[10];
    inv[9] = -m[0]*m[9]*m[15] + m[0]*m[11]*m[13] + m[8]*m[1]*m[15] - m[8]*m[3]*m[13] - m[12]*m[1]*m[11] + m[12]*m[3]*m[9];
    inv[13] = m[0]*m[9]*m[14] - m[0]*m[10]*m[13] - m[8]*m[1]*m[14] + m[8]*m[2]*m[13] + m[12]*m[1]*m[10] - m[12]*m[2]*m[9];
    inv[2] = m[1]*m[6]*m[15] - m[1]*m[7]*m[14] - m[5]*m[2]*m[15] + m[5]*m[3]*m[14] + m[13]*m[2]*m[7] - m[13]*m[3]*m[6];
    inv[6] = -m[0]*m[6]*m[15] + m[0]*m[7]*m[14] + m[4]*m[2]*m[15] - m[4]*m[3]*m[14] - m[12]*m[2]*m[7] + m[12]*m[3]*m[6];
    inv[10] = m[0]*m[5]*m[15] - m[0]*m[7]*m[13] - m[4]*m[1]*m[15] + m[4]*m[3]*m[13] + m[12]*m[1]*m[7] - m[12]*m[3]*m[5];
    inv[14] = -m[0]*m[5]*m[14] + m[0]*m[6]*m[13] + m[4]*m[1]*m[14] - m[4]*m[2]*m[13] - m[12]*m[1]*m[6] + m[12]*m[2]*m[5];
    inv[3] = -m[1]*m[6]*m[11] + m[1]*m[7]*m[10] + m[5]*m[2]*m[11] - m[5]*m[3]*m[10] - m[9]*m[2]*m[7] + m[9]*m[3]*m[6];
    inv[7] = m[0]*m[6]*m[11] - m[0]*m[7]*m[10] - m[4]*m[2]*m[11] + m[4]*m[3]*m[10] + m[8]*m[2]*m[7] - m[8]*m[3]*m[6];
    inv[11] = -m[0]*m[5]*m[11] + m[0]*m[7]*m[9] + m[4]*m[1]*m[11] - m[4]*m[3]*m[9] - m[8]*m[1]*m[7] + m[8]*m[3]*m[5];
    inv[15] = m[0]*m[5]*m[10] - m[0]*m[6]*m[9] - m[4]*m[1]*m[10] + m[4]*m[2]*m[9] + m[8]*m[1]*m[6] - m[8]*m[2]*m[5];
    let det = m[0]*inv[0] + m[1]*inv[4] + m[2]*inv[8] + m[3]*inv[12];
    if !(det.abs() > 1e-12) { return None; }
    let reciprocal = 1.0 / det;
    for v in &mut inv { *v *= reciprocal; }
    Some(inv)
}

#[no_mangle]
pub unsafe extern "C" fn WaterReflect_Invert(m: *const Matrix, out: *mut Matrix) -> c_int {
    let Some(inv) = inverse(&*m) else {
        return 0;
    };
    *out = inv;
    1
}
fn dot(a: Plane, b: Plane) -> f32 {
    a[0] * b[0] + a[1] * b[1] + a[2] * b[2] + a[3] * b[3]
}
fn row(m: &Matrix, i: usize) -> Plane {
    core::array::from_fn(|j| m[j * 4 + i])
}
fn transform_plane(p: Plane, inv: &Matrix) -> Plane {
    core::array::from_fn(|j| {
        let i = j * 4;
        dot(p, [inv[i], inv[i + 1], inv[i + 2], inv[i + 3]])
    })
}
unsafe fn eye_plane(m: *const Matrix, plane: Plane, out: *mut Plane) -> c_int {
    let Some(inv) = inverse(&*m) else {
        return 0;
    };
    *out = transform_plane(plane, &inv);
    1
}
#[no_mangle]
pub unsafe extern "C" fn WaterReflect_EyePlane(m: *const Matrix, h: f32, out: *mut Plane) -> c_int {
    eye_plane(m, [0.0, 0.0, 1.0, -h], out)
}
#[no_mangle]
pub unsafe extern "C" fn WaterReflect_EyePlaneBelow(
    m: *const Matrix,
    h: f32,
    out: *mut Plane,
) -> c_int {
    eye_plane(m, [0.0, 0.0, -1.0, h], out)
}
#[no_mangle]
pub extern "C" fn WaterReflect_RefractWanted(
    value: f32,
    translucent: c_int,
    height: f32,
    width: c_int,
    max_size: c_int,
) -> c_int {
    (value >= 1.0 && translucent != 0 && height > 2.0 && width >= 1 && width <= max_size / 2)
        as c_int
}
fn sign(v: f32) -> f32 {
    if v > 0.0 {
        1.0
    } else if v < 0.0 {
        -1.0
    } else {
        0.0
    }
}
#[no_mangle]
pub unsafe extern "C" fn WaterReflect_Oblique(
    proj: *mut Matrix,
    plane: *const Plane,
    reversed: c_int,
) -> c_int {
    let Some(inv) = inverse(&*proj) else {
        return 0;
    };
    let c = *plane;
    // Choose the far clip corner on the visible side of the plane.
    let clip = transform_plane(c, &inv);
    let q = [
        sign(clip[0]),
        sign(clip[1]),
        if reversed != 0 { 0.0 } else { 1.0 },
        1.0,
    ];
    let eye = core::array::from_fn(|i| dot(row(&inv, i), q));
    let cq = dot(c, eye);
    if !(cq > 0.0) {
        return 0;
    }
    let w = row(&*proj, 3);
    let a = dot(w, eye);
    // Reversed [0,1] uses w-z as the near plane; GL uses z+w.
    let scale = if reversed != 0 { a / cq } else { 2.0 * a / cq };
    for i in 0..4 {
        (*proj)[4 * i + 2] = if reversed != 0 {
            w[i] - scale * c[i]
        } else {
            scale * c[i] - w[i]
        };
    }
    1
}
