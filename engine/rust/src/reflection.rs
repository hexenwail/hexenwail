// SPDX-License-Identifier: GPL-2.0-or-later
// Cubemap chrome and planar water, from envmap.h and waterreflect.h.
// Copyright (C) 2026 Hexenwail contributors.
// Matrices are column-major except for the 3x3 normal matrix. Keep the
// float evaluation order of the shader inputs, including mirrored views.
#![deny(unsafe_op_in_unsafe_fn)]

use core::ffi::{c_char, c_int, CStr};
use core::ptr;

fn sqrtf(n: f32) -> f32 {
    extern "C" { fn sqrtf(n: f32) -> f32; }
    // SAFETY: libm accepts all scalar inputs, including NaNs and infinities.
    unsafe { sqrtf(n) }
}

fn cosf(n: f32) -> f32 {
    extern "C" { fn cosf(n: f32) -> f32; }
    // SAFETY: libm accepts all scalar inputs, including NaNs and infinities.
    unsafe { cosf(n) }
}

fn sinf(n: f32) -> f32 {
    extern "C" { fn sinf(n: f32) -> f32; }
    // SAFETY: libm accepts all scalar inputs, including NaNs and infinities.
    unsafe { sinf(n) }
}

#[no_mangle]
pub extern "C" fn EnvMap_Strength(value: f32, mask: c_int, granted: c_int) -> f32 {
    if value > 0.0 && (mask != 0 || granted != 0) {
        value.min(4.0)
    } else {
        0.0
    }
}

/// # Safety
/// For nonzero `size`, provide that many writable bytes at `out` and a
/// null or readable NUL-terminated `skin` disjoint from the output.
#[no_mangle]
pub unsafe extern "C" fn EnvMap_MaskName(
    out: *mut c_char,
    size: usize,
    skin: *const c_char,
) -> c_int {
    if size == 0 {
        return 0;
    }
    // SAFETY: a nonempty output has room for the failure terminator.
    unsafe { out.write(0) };
    if skin.is_null() {
        return 0;
    }
    // SAFETY: non-null skin is a live C string through the copy below.
    let name = unsafe { CStr::from_ptr(skin) }.to_bytes();
    let suffix = c"_reflect".to_bytes_with_nul();
    if name.is_empty() || name.len() + suffix.len() > size {
        return 0;
    }
    // SAFETY: the combined size includes NUL, and neither source overlaps out.
    unsafe {
        ptr::copy_nonoverlapping(name.as_ptr(), out.cast(), name.len());
        ptr::copy_nonoverlapping(suffix.as_ptr(), out.add(name.len()).cast(), suffix.len());
    }
    1
}

/// # Safety
/// `n` must be readable for three floats and `out` writable for two.
#[no_mangle]
pub unsafe extern "C" fn EnvMap_OctEncode(n: *const [f32; 3], out: *mut [f32; 2]) {
    // SAFETY: copy the direction before writing a potentially overlapping result.
    let encoded = oct_encode(unsafe { *n });
    // SAFETY: the caller provides the two-float destination.
    unsafe { out.write(encoded) };
}

#[forbid(unsafe_code)]
fn oct_encode([x, y, z]: [f32; 3]) -> [f32; 2] {
    let norm = x.abs() + y.abs() + z.abs();
    if !(norm > 0.0) {
        return [0.0; 2];
    }
    let (x, y) = (x / norm, y / norm);
    // Both signed zeros fold to the positive side of the diagonal.
    let fold = |a: f32, b: f32| (1.0 - b.abs()) * if a >= 0.0 { 1.0 } else { -1.0 };
    if z < 0.0 {
        [fold(x, y), fold(y, x)]
    } else {
        [x, y]
    }
}

/// # Safety
/// `e` must be readable for two floats and `out` writable for three.
#[no_mangle]
pub unsafe extern "C" fn EnvMap_OctDecode(e: *const [f32; 2], out: *mut [f32; 3]) {
    // SAFETY: read both components before writing the caller's vector.
    let normal = oct_decode(unsafe { *e });
    // SAFETY: out points to space for the full normal.
    unsafe { out.write(normal) };
}

#[forbid(unsafe_code)]
fn oct_decode([mut x, mut y]: [f32; 2]) -> [f32; 3] {
    let z = 1.0 - x.abs() - y.abs();
    let t = if z < 0.0 { -z } else { 0.0 };
    x += if x >= 0.0 { -t } else { t };
    y += if y >= 0.0 { -t } else { t };
    let len = sqrtf(x * x + y * y + z * z);
    [x / len, y / len, z / len]
}

/// # Safety
/// Supply a readable 4x4 matrix and scale vector, and space for a 3x3
/// result on success. The result may overlap the inputs.
#[no_mangle]
pub unsafe extern "C" fn EnvMap_NormalMatrix(
    mv: *const [f32; 16],
    scale: *const [f32; 3],
    out: *mut [f32; 9],
) -> c_int {
    // SAFETY: inputs are borrowed only until the result is computed.
    let result = unsafe { normal_matrix(&*mv, &*scale) };
    let Some(matrix) = result else { return 0; };
    // SAFETY: the caller provided nine writable floats on success.
    unsafe { out.write(matrix) };
    1
}

#[forbid(unsafe_code)]
fn normal_matrix(m: &Matrix, scale: &[f32; 3]) -> Option<[f32; 9]> {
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
        return None;
    }
    // Divide by the signed determinant: negative for a mirrored view.
    for (i, v) in cof.iter_mut().enumerate() {
        *v = *v / det * scale[i % 3];
    }
    Some(cof)
}

/// # Safety
/// `m` and `v` must be readable for nine and three floats respectively.
/// `out` must be writable for three floats and may alias `v`.
#[no_mangle]
pub unsafe extern "C" fn EnvMap_Mul3(m: *const [f32; 9], v: *const [f32; 3], out: *mut [f32; 3]) {
    // SAFETY: the input matrix and vector are read completely before output.
    let (m, [x, y, z]) = unsafe { (&*m, *v) };
    let product = core::array::from_fn(|i| m[3 * i] * x + m[3 * i + 1] * y + m[3 * i + 2] * z);
    // SAFETY: the result fits the provided vec3, including in-place use.
    unsafe { out.write(product) };
}

/// # Safety
/// Provide a readable modelview and a writable 4x4 output matrix.
#[no_mangle]
pub unsafe extern "C" fn EnvMap_Basis(m: *const [f32; 16], yaw: f32, out: *mut [f32; 16]) {
    // SAFETY: the modelview borrow expires before the output write.
    let result = basis(unsafe { &*m }, yaw);
    // SAFETY: out holds a full matrix.
    unsafe { out.write(result) };
}

#[forbid(unsafe_code)]
fn basis(m: &Matrix, yaw: f32) -> Matrix {
    let (cs, sn) = (cosf(yaw), sinf(yaw));
    let mut basis = [0.0; 16];
    for i in 0..3 {
        let (x, z) = (-m[4 + i], m[i]);
        basis[4 * i] = x * cs - z * sn;
        basis[4 * i + 1] = m[8 + i];
        basis[4 * i + 2] = x * sn + z * cs;
    }
    basis[15] = 1.0;
    basis
}

/// # Safety
/// For an enabled reflection, `scale` and `entities` must be writable,
/// nonoverlapping outputs of the indicated types.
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
    // SAFETY: enabled presets require both output slots.
    unsafe {
        scale.write(if level == 3 { 1.0 } else { 0.5 });
        entities.write((level >= 2) as c_int);
    }
    level
}

#[forbid(unsafe_code)]
fn scaled(n: c_int, scale: f32) -> c_int {
    (n as f32 * scale + 0.5) as c_int
}

/// # Safety
/// `tw` and `th` must each point to a writable integer.
#[no_mangle]
pub unsafe extern "C" fn WaterReflect_TargetSize(
    w: c_int,
    h: c_int,
    scale: f32,
    tw: *mut c_int,
    th: *mut c_int,
) {
    let (width, height) = (scaled(w, scale).max(1), scaled(h, scale).max(1));
    // SAFETY: the caller supplies both dimensions.
    unsafe {
        tw.write(width);
        th.write(height);
    }
}

/// # Safety
/// Supply a readable rectangle, positive target dimensions and writable
/// rectangle storage. In-place scaling is allowed.
#[no_mangle]
pub unsafe extern "C" fn WaterReflect_ScaleRect(
    rect: *const [c_int; 4],
    scale: f32,
    tw: c_int,
    th: c_int,
    out: *mut [c_int; 4],
) {
    // SAFETY: read all four edges before writing the destination.
    let result = scale_rect(unsafe { *rect }, scale, tw, th);
    // SAFETY: out holds one rectangle.
    unsafe { out.write(result) };
}

#[forbid(unsafe_code)]
fn scale_rect([x, y, w, h]: [c_int; 4], scale: f32, tw: c_int, th: c_int) -> [c_int; 4] {
    // Round edges, not extents: adjoining rectangles still share an edge.
    let left = scaled(x, scale).max(0).min(tw - 1);
    let top = scaled(y, scale).max(0).min(th - 1);
    [
        left,
        top,
        (scaled(x + w, scale).min(tw) - left).max(1),
        (scaled(y + h, scale).min(th) - top).max(1),
    ]
}

/// # Safety
/// As for `WaterReflect_ScaleRect`, with a valid atlas column.
#[no_mangle]
pub unsafe extern "C" fn WaterReflect_AtlasRect(
    rect: *const [c_int; 4],
    scale: f32,
    tw: c_int,
    th: c_int,
    col: c_int,
    out: *mut [c_int; 4],
) {
    // SAFETY: the input rectangle can be overwritten after scaling.
    let mut result = scale_rect(unsafe { *rect }, scale, tw, th);
    result[0] += col * tw;
    // SAFETY: out holds one atlas rectangle.
    unsafe { out.write(result) };
}

/// # Safety
/// Provide two readable input vectors and two writable output vectors.
/// Inputs and outputs may coincide.
#[no_mangle]
pub unsafe extern "C" fn WaterReflect_MirrorView(
    eye: *const [f32; 3],
    angles: *const [f32; 3],
    h: f32,
    out_eye: *mut [f32; 3],
    out_angles: *mut [f32; 3],
) {
    // SAFETY: snapshot both vectors before either potentially in-place write.
    let ([x, y, z], [pitch, yaw, roll]) = unsafe { (*eye, *angles) };
    // SAFETY: each output holds three floats.
    unsafe {
        out_eye.write([x, y, 2.0 * h - z]);
        out_angles.write([-pitch, yaw, -roll]);
    }
}

/// # Safety
/// For `n >= 3`, supply a readable eye and `n` readable xyz triples in
/// one allocation at `stride`-float intervals starting at `verts`.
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
    let vertices = (0..n as usize).map(|i| {
        // SAFETY: i is bounded by n; read only xyz, not potentially
        // uninitialized texture coordinates or padding between vertices.
        unsafe { *verts.offset(i as isize * stride as isize).cast::<[f32; 3]>() }
    });
    // SAFETY: only a nondegenerate polygon requires the eye vector.
    poly_score(vertices, unsafe { *eye })
}

#[forbid(unsafe_code)]
fn poly_score(mut vertices: impl ExactSizeIterator<Item = [f32; 3]> + Clone, eye: [f32; 3]) -> f32 {
    let n = vertices.len();
    let mut center = [0.0; 3];
    for p in vertices.clone() {
        for j in 0..3 {
            center[j] += p[j];
        }
    }
    for v in &mut center {
        *v /= n as f32;
    }
    if !(eye[2] > center[2]) {
        return 0.0;
    }
    let [x, y, _] = vertices.next().unwrap();
    let mut b = vertices.next().unwrap();
    let mut area = 0.0;
    for e in vertices {
        area += (b[0] - x) * (e[1] - y) - (b[1] - y) * (e[0] - x);
        b = e;
    }
    let [dx, dy, dz]: [f32; 3] = core::array::from_fn(|i| eye[i] - center[i]);
    let d2 = dx * dx + dy * dy + dz * dz;
    0.5 * area.abs() / if d2 < 4096.0 { 4096.0 } else { d2 }
}

type Matrix = [f32; 16];
type Plane = [f32; 4];

// MESA gluInvertMatrix, column-major. Preserve the cofactor expansion's
// order so near-singular projection matrices fail at the same threshold.
#[forbid(unsafe_code)]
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

/// # Safety
/// `m` must point to a readable 4x4 matrix and `out` to space for its
/// inverse on success. In-place inversion is allowed.
#[no_mangle]
pub unsafe extern "C" fn WaterReflect_Invert(m: *const Matrix, out: *mut Matrix) -> c_int {
    // SAFETY: m remains readable until the inversion completes.
    let Some(inv) = inverse(unsafe { &*m }) else {
        return 0;
    };
    // SAFETY: the input borrow has ended and out holds a full matrix.
    unsafe { out.write(inv) };
    1
}

#[forbid(unsafe_code)]
fn dot(a: Plane, b: Plane) -> f32 {
    a[0] * b[0] + a[1] * b[1] + a[2] * b[2] + a[3] * b[3]
}
#[forbid(unsafe_code)]
fn row(m: &Matrix, i: usize) -> Plane {
    core::array::from_fn(|j| m[j * 4 + i])
}
#[forbid(unsafe_code)]
fn transform_plane(p: Plane, inv: &Matrix) -> Plane {
    core::array::from_fn(|j| {
        let i = j * 4;
        dot(p, [inv[i], inv[i + 1], inv[i + 2], inv[i + 3]])
    })
}

#[forbid(unsafe_code)]
fn eye_plane(m: &Matrix, plane: Plane) -> Option<Plane> {
    Some(transform_plane(plane, &inverse(m)?))
}

/// # Safety
/// Supply a readable 4x4 matrix and four writable floats on success.
#[no_mangle]
pub unsafe extern "C" fn WaterReflect_EyePlane(m: *const Matrix, h: f32, out: *mut Plane) -> c_int {
    // SAFETY: m is borrowed only while transforming the plane.
    let Some(p) = eye_plane(unsafe { &*m }, [0.0, 0.0, 1.0, -h]) else { return 0; };
    // SAFETY: out holds the resulting plane.
    unsafe { out.write(p) };
    1
}

/// # Safety
/// Supply a readable 4x4 matrix and four writable floats on success.
#[no_mangle]
pub unsafe extern "C" fn WaterReflect_EyePlaneBelow(
    m: *const Matrix,
    h: f32,
    out: *mut Plane,
) -> c_int {
    // SAFETY: m is borrowed only while transforming the plane.
    let Some(p) = eye_plane(unsafe { &*m }, [0.0, 0.0, -1.0, h]) else { return 0; };
    // SAFETY: out holds the resulting plane.
    unsafe { out.write(p) };
    1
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
#[forbid(unsafe_code)]
fn sign(v: f32) -> f32 {
    if v > 0.0 {
        1.0
    } else if v < 0.0 {
        -1.0
    } else {
        0.0
    }
}

/// # Safety
/// `proj` must point to an initialized, exclusively writable matrix and
/// `plane` to four readable floats, possibly inside `proj`.
#[no_mangle]
pub unsafe extern "C" fn WaterReflect_Oblique(
    proj: *mut Matrix,
    plane: *const Plane,
    reversed: c_int,
) -> c_int {
    // SAFETY: snapshot the plane before borrowing the projection exclusively.
    let c = unsafe { *plane };
    // SAFETY: no other access to proj occurs during the in-place adjustment.
    oblique(unsafe { &mut *proj }, c, reversed)
}

#[forbid(unsafe_code)]
fn oblique(proj: &mut Matrix, c: Plane, reversed: c_int) -> c_int {
    let Some(inv) = inverse(proj) else {
        return 0;
    };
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
    let w = row(proj, 3);
    let a = dot(w, eye);
    // Reversed [0,1] uses w-z as the near plane; GL uses z+w.
    let scale = if reversed != 0 { a / cq } else { 2.0 * a / cq };
    for i in 0..4 {
        proj[4 * i + 2] = if reversed != 0 {
            w[i] - scale * c[i]
        } else {
            scale * c[i] - w[i]
        };
    }
    1
}
