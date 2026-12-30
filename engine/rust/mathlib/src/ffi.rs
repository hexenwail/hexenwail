// SPDX-License-Identifier: GPL-3.0-or-later
//
// The `extern "C"` boundary: exported functions that replace mathlib.c.
//
// Copyright (C) 1996-1997  Id Software, Inc.
// Copyright (C) 2005-2012  O.Sezer <sezero@users.sourceforge.net>
// Copyright (C) 2026 Hexenwail contributors.
//
// # Why the exported names are not prefixed
//
// The engine calls these functions directly and `engine/h2shared/mathlib.h`
// is not modified by this port.  The exported names must therefore be
// byte-identical to the C originals.  What keeps the link free of duplicate
// symbols is that no engine target compiles `mathlib.c` (see
// engine/CMakeLists.txt) -- not a name prefix.
//
// # Why only the exported functions are here
//
// `IS_NAN`, `Q_rint`, `Q_sqrt`, `Q_rsqrt`, `VectorCompare`, `DotProduct`,
// `VectorLength`, `CrossProduct`, `VectorAdd`, `VectorSubtract`,
// `VectorInverse`, `VectorClear`, `VectorCopy`, `VectorSet`,
// `VectorNegate`, `VectorScale`, `VectorMA`, `VectorNormalize`,
// `VectorNormalizeFast`, `q_sindeg`, `q_sinrad`, `q_cosdeg`,
// `q_cosrad`, `q_sincosdeg`, `q_sincosrad` are `static inline` in the
// header (mathlib.h).  They have no symbol, so they cannot cross an FFI
// boundary at all: each C caller already has its own copy compiled in.
// They stay in C.  This crate only has to keep the struct layout identical,
// which `#[repr(C)]` gives us.
//
// The engine crate owns vec3_origin and the software client's sincos_tab.
// Neither is needed by this standalone math implementation.

#![deny(unsafe_op_in_unsafe_fn)]

use core::ffi::{c_char, c_int, c_float, c_double, c_uchar};

// --- C surface, declared rather than depended on ----------------------------
//
// Declaring these by hand instead of depending on the `libc` crate keeps the
// build hermetic: cargo never contacts crates.io, which would fail in a
// network-less nix sandbox, and means there is no Cargo.lock to vendor and audit.
// Math functions (sin, cos, floor) are declared here because we cannot link
// to libm in a no_std staticlib without an external dependency.  They are
// resolved by the C linker at final link time since we are linking into a C
// executable.

extern "C" {
    pub fn abort() -> !;

    fn Sys_Error(fmt: *const c_char, ...) -> !;

    // C's `sin` and `cos` take and return `double`; Rust must use f64 here
    // even though all mathlib inputs and outputs are float.
    fn sin(x: c_double) -> c_double;
    fn cos(x: c_double) -> c_double;
    fn floor(x: c_double) -> c_double;
}

// --- Type aliases matching the engine --------------------------------------

/// `typedef unsigned char byte` at common/q_stdinc.h:171
pub type Byte = c_uchar;

/// `typedef int fixed16_t` at common/q_stdinc.h:163
pub type Fixed16 = c_int;

/// `typedef float vec_t` (or `double` with DOUBLEVEC_T) at common/q_stdinc.h
/// The engine builds with float by default; DOUBLEVEC_T switches to double.
pub type VecT = c_float;

/// `typedef vec_t vec3_t[3]` at common/q_stdinc.h:158
pub type Vec3 = [VecT; 3];
pub type Vec4 = [VecT; 4];

/// `typedef struct mplane_s { vec3_t normal; float dist; byte type; byte
/// signbits; byte pad[2]; } mplane_t` at engine/h2shared/model.h:74
///
/// Field order, names and types must match exactly.  The compile-time
/// assertions below pin the resulting offsets.
#[repr(C)]
pub struct MPlane {
    pub normal: Vec3,
    pub dist: c_float,
    pub r#type: Byte,
    pub signbits: Byte,
    pub pad: [Byte; 2],
}

// --- ABI cross-check surface ------------------------------------------------
//
// Exported so the C-side layout check (scripts/check-rust-abi.sh) can assert
// that its own `offsetof(mplane_t, ...)` agrees with what Rust computed.

#[no_mangle]
pub extern "C" fn MathlibMPlane_sizeof() -> usize {
    core::mem::size_of::<MPlane>()
}

#[no_mangle]
pub extern "C" fn MathlibMPlane_offsetof_normal() -> usize {
    core::mem::offset_of!(MPlane, normal)
}

#[no_mangle]
pub extern "C" fn MathlibMPlane_offsetof_dist() -> usize {
    core::mem::offset_of!(MPlane, dist)
}

#[no_mangle]
pub extern "C" fn MathlibMPlane_offsetof_type() -> usize {
    core::mem::offset_of!(MPlane, r#type)
}

#[no_mangle]
pub extern "C" fn MathlibMPlane_offsetof_signbits() -> usize {
    core::mem::offset_of!(MPlane, signbits)
}

// --- M_PI constant ---------------------------------------------------------
const M_PI: f32 = 3.14159265358979323846_f32;

// --- BoxOnPlaneSide --------------------------------------------------------
//
// `int BoxOnPlaneSide(vec3_t emins, vec3_t emaxs, mplane_t *plane)`
// Returns 1, 2, or 1 + 2.
//
// This is the only exported function that takes an `mplane_t *`, so the
// `MPlane` struct definition matters here.

struct Plane {
    normal: Vec3,
    dist: c_float,
    signbits: Byte,
}

/// # Safety
/// Unless `plane` is null, it must have readable, aligned normal, dist and
/// signbits fields and both bounds must point to three readable, aligned
/// floats. Invalid signbits require the engine thread and `Sys_Error`.
#[no_mangle]
pub unsafe extern "C" fn BoxOnPlaneSide(
    emins: *const f32,
    emaxs: *const f32,
    plane: *const MPlane,
) -> c_int {
    if plane.is_null() {
        return 0;
    }
    // SAFETY: the caller supplies both bounds and the plane fields. Read
    // only the used fields: C need not initialize type or the padding bytes.
    let (mins, maxs, p) = unsafe {
        let p = Plane {
            normal: (*plane).normal,
            dist: (*plane).dist,
            signbits: (*plane).signbits,
        };
        (*emins.cast::<Vec3>(), *emaxs.cast::<Vec3>(), p)
    };
    match box_side(mins, maxs, p) {
        Some(sides) => sides,
        // SAFETY: the caller provides the error handler; no C borrows remain.
        None => unsafe { BOPS_Error() },
    }
}

#[forbid(unsafe_code)]
fn box_side(emins_slice: Vec3, emaxs_slice: Vec3, p: Plane) -> Option<c_int> {
    // Match mathlib.c exactly.  Its axial fast path is compiled out; callers
    // use the BOX_ON_PLANE_SIDE macro for that case.
    let (dist1, dist2) = match p.signbits {
        0 => (
            p.normal[0] * emaxs_slice[0] + p.normal[1] * emaxs_slice[1] + p.normal[2] * emaxs_slice[2],
            p.normal[0] * emins_slice[0] + p.normal[1] * emins_slice[1] + p.normal[2] * emins_slice[2],
        ),
        1 => (
            p.normal[0] * emins_slice[0] + p.normal[1] * emaxs_slice[1] + p.normal[2] * emaxs_slice[2],
            p.normal[0] * emaxs_slice[0] + p.normal[1] * emins_slice[1] + p.normal[2] * emins_slice[2],
        ),
        2 => (
            p.normal[0] * emaxs_slice[0] + p.normal[1] * emins_slice[1] + p.normal[2] * emaxs_slice[2],
            p.normal[0] * emins_slice[0] + p.normal[1] * emaxs_slice[1] + p.normal[2] * emins_slice[2],
        ),
        3 => (
            p.normal[0] * emins_slice[0] + p.normal[1] * emins_slice[1] + p.normal[2] * emaxs_slice[2],
            p.normal[0] * emaxs_slice[0] + p.normal[1] * emaxs_slice[1] + p.normal[2] * emins_slice[2],
        ),
        4 => (
            p.normal[0] * emaxs_slice[0] + p.normal[1] * emaxs_slice[1] + p.normal[2] * emins_slice[2],
            p.normal[0] * emins_slice[0] + p.normal[1] * emins_slice[1] + p.normal[2] * emaxs_slice[2],
        ),
        5 => (
            p.normal[0] * emins_slice[0] + p.normal[1] * emaxs_slice[1] + p.normal[2] * emins_slice[2],
            p.normal[0] * emaxs_slice[0] + p.normal[1] * emins_slice[1] + p.normal[2] * emaxs_slice[2],
        ),
        6 => (
            p.normal[0] * emaxs_slice[0] + p.normal[1] * emins_slice[1] + p.normal[2] * emins_slice[2],
            p.normal[0] * emins_slice[0] + p.normal[1] * emaxs_slice[1] + p.normal[2] * emaxs_slice[2],
        ),
        7 => (
            p.normal[0] * emins_slice[0] + p.normal[1] * emins_slice[1] + p.normal[2] * emins_slice[2],
            p.normal[0] * emaxs_slice[0] + p.normal[1] * emaxs_slice[1] + p.normal[2] * emaxs_slice[2],
        ),
        _ => return None,
    };

    let mut sides = 0;
    if dist1 >= p.dist {
        sides = 1;
    }
    if dist2 < p.dist {
        sides |= 2;
    }

    Some(sides)
}

// --- AngleVectors ----------------------------------------------------------
//
// `void AngleVectors(vec3_t angles, vec3_t forward, vec3_t right, vec3_t up)`
// Computes forward/right/up vectors from Euler angles (pitch, yaw, roll).
// `angles[0]` = pitch, `angles[1]` = yaw, `angles[2]` = roll.

#[inline]
fn axis_sin_cos(angle: f32) -> (f32, f32) {
    // Upright entities often rotate only in yaw. Keep the sign of sin(-0).
    if angle == 0.0 {
        return (angle, 1.0);
    }
    // SAFETY: both libm functions take a double by value, with no pointers.
    unsafe { (sin(angle as c_double) as c_float, cos(angle as c_double) as c_float) }
}

/// # Safety
/// When both `angles` and `forward` are non-null, `angles` must point to
/// three readable, aligned floats and every non-null output must have room
/// for three aligned writes. Outputs may alias and are written in C order.
#[no_mangle]
pub unsafe extern "C" fn AngleVectors(
    angles: *const f32,
    forward: *mut f32,
    right: *mut f32,
    up: *mut f32,
) {
    // C checks: if (!angles || !forward) return;
    if angles.is_null() || forward.is_null() {
        return;
    }

    // SAFETY: read the complete input before any possibly aliasing output.
    let angles = unsafe { *angles.cast::<Vec3>() };
    let store = |dst: *mut f32| move |value: Vec3| {
        // SAFETY: each closure targets a checked non-null output. A raw
        // write needs no initialized destination or simultaneous borrows.
        unsafe { dst.cast::<Vec3>().write(value) };
    };
    angle_vectors(
        angles,
        store(forward),
        (!right.is_null()).then(|| store(right)),
        (!up.is_null()).then(|| store(up)),
    );
}

#[forbid(unsafe_code)]
fn angle_vectors(
    angles_slice: Vec3,
    forward: impl FnOnce(Vec3),
    right: Option<impl FnOnce(Vec3)>,
    up: Option<impl FnOnce(Vec3)>,
) {
    let yaw = angles_slice[1] * (M_PI * 2.0 / 360.0);
    let pitch = angles_slice[0] * (M_PI * 2.0 / 360.0);
    let roll = angles_slice[2] * (M_PI * 2.0 / 360.0);

    let (sy, cy) = axis_sin_cos(yaw);
    let (sp, cp) = axis_sin_cos(pitch);

    forward([cp * cy, cp * sy, -sp]);

    // Roll rotates the other two axes around forward.
    if right.is_none() && up.is_none() {
        return;
    }
    let (sr, cr) = axis_sin_cos(roll);

    if let Some(right) = right {
        right([
            -1.0 * (sr * sp * cy + cr * -sy),
            -1.0 * (sr * sp * sy + cr * cy),
            -1.0 * (sr * cp),
        ]);
    }

    if let Some(up) = up {
        up([
            cr * sp * cy + -sr * -sy,
            cr * sp * sy + -sr * cy,
            cr * cp,
        ]);
    }
}

// --- R_ConcatRotations ----------------------------------------------------
//
// `void R_ConcatRotations(float in1[3][3], float in2[3][3], float out[3][3])`
// Multiplies two 3x3 rotation matrices.

/// # Safety
/// Unless any pointer is null, both inputs must be readable, aligned 3x3
/// matrices and `out` must be aligned and writable for a separate matrix.
#[no_mangle]
pub unsafe extern "C" fn R_ConcatRotations(
    in1: *const [[c_float; 3]; 3],
    in2: *const [[c_float; 3]; 3],
    out: *mut [[c_float; 3]; 3],
) {
    if in1.is_null() || in2.is_null() || out.is_null() {
        return;
    }
    // SAFETY: the input matrices are live, initialized and read-only.
    let (a, b) = unsafe { (&*in1, &*in2) };
    let product = rotations(a, b);
    // SAFETY: the output is writable and need not be initialized.
    unsafe { out.write(product) };
}

#[forbid(unsafe_code)]
fn rotations(a: &[Vec3; 3], b: &[Vec3; 3]) -> [Vec3; 3] {
    let mut o = [[0.0; 3]; 3];
    for i in 0..3 {
        for j in 0..3 {
            o[i][j] = a[i][0] * b[0][j]
                    + a[i][1] * b[1][j]
                    + a[i][2] * b[2][j];
        }
    }
    o
}

// --- R_ConcatTransforms ---------------------------------------------------
//
// `void R_ConcatTransforms(float in1[3][4], float in2[3][4], float out[3][4])`
// Multiplies two 3x4 affine transforms.

/// # Safety
/// Unless any pointer is null, both inputs must be readable, aligned 3x4
/// matrices and `out` must be aligned and writable for a separate matrix.
#[no_mangle]
pub unsafe extern "C" fn R_ConcatTransforms(
    in1: *const [[c_float; 4]; 3],
    in2: *const [[c_float; 4]; 3],
    out: *mut [[c_float; 4]; 3],
) {
    if in1.is_null() || in2.is_null() || out.is_null() {
        return;
    }
    // SAFETY: the input matrices are live, initialized and read-only.
    let (a, b) = unsafe { (&*in1, &*in2) };
    let product = transforms(a, b);
    // SAFETY: the output is writable and need not be initialized.
    unsafe { out.write(product) };
}

#[forbid(unsafe_code)]
fn transforms(a: &[Vec4; 3], b: &[Vec4; 3]) -> [Vec4; 3] {
    let mut o = [[0.0; 4]; 3];
    for i in 0..3 {
        for j in 0..4 {
            o[i][j] = a[i][0] * b[0][j]
                    + a[i][1] * b[1][j]
                    + a[i][2] * b[2][j]
                    + if j == 3 { a[i][3] } else { 0.0 };
        }
    }
    o
}

// --- Q_isnan --------------------------------------------------------------
//
// `int Q_isnan(float x)`
// Returns 1 if x is NaN, 0 otherwise.

#[no_mangle]
pub extern "C" fn Q_isnan(x: c_float) -> c_int {
    is_nan(x)
}

#[forbid(unsafe_code)]
fn is_nan(x: c_float) -> c_int {
    let bits: u32 = f32::to_bits(x);
    let exponent = (bits >> 23) & 0xFF;
    let mantissa = bits & 0x7FFFFF;
    if exponent == 0xFF && mantissa != 0 {
        1
    } else {
        0
    }
}

// --- anglemod -------------------------------------------------------------
//
// `float anglemod(float a)`
// Wraps an angle into [0, 65536).

#[no_mangle]
pub extern "C" fn anglemod(a: c_float) -> c_float {
    wrap_angle(a)
}

#[forbid(unsafe_code)]
fn wrap_angle(a: c_float) -> c_float {
    // C: a = (360.0/65536) * ((int)(a*(65536/360.0)) & 65535).  The constants
    // are doubles, so `a` is promoted and the whole expression runs in double;
    // doing it in f32 truncates a different integer for some inputs.
    ((360.0_f64 / 65536.0) * (((a as c_double) * (65536.0_f64 / 360.0)) as c_int & 65535) as c_double)
        as c_float
}

// --- GreatestCommonDivisor ------------------------------------------------
//
// `int GreatestCommonDivisor(int i1, int i2)`
// Euclidean algorithm.

#[no_mangle]
pub extern "C" fn GreatestCommonDivisor(i1: c_int, i2: c_int) -> c_int {
    gcd(i1, i2)
}

#[forbid(unsafe_code)]
fn gcd(mut i1: c_int, mut i2: c_int) -> c_int {
    while i2 != 0 {
        let t = i2;
        i2 = i1 % i2;
        i1 = t;
    }
    i1.abs()
}

// --- NearestMultiple ------------------------------------------------------
//
// `int NearestMultiple(int num, int mul)`
// Returns the nearest multiple of `mul` to `num`.

#[no_mangle]
pub extern "C" fn NearestMultiple(num: c_int, mul: c_int) -> c_int {
    nearest_multiple(num, mul)
}

#[forbid(unsafe_code)]
fn nearest_multiple(num: c_int, mul: c_int) -> c_int {
    if mul == 0 {
        return 0;
    }
    if num >= 0 {
        (num / mul) * mul
    } else {
        ((num - mul + 1) / mul) * mul
    }
}

// --- Q_log2 ---------------------------------------------------------------
//
// `int Q_log2(int val)`
// Returns floor(log2(val)).

#[no_mangle]
pub extern "C" fn Q_log2(val: c_int) -> c_int {
    log2(val)
}

#[forbid(unsafe_code)]
fn log2(mut val: c_int) -> c_int {
    let mut answer = 0;
    while val > 1 {
        val >>= 1;
        answer += 1;
    }
    answer
}

// --- Invert24To16 ---------------------------------------------------------
//
// `fixed16_t Invert24To16(fixed16_t val)`
// Inverts an 8.24 value to a 16.16 value.

#[no_mangle]
pub extern "C" fn Invert24To16(val: Fixed16) -> Fixed16 {
    invert(val)
}

#[forbid(unsafe_code)]
fn invert(val: Fixed16) -> Fixed16 {
    if val < 256 {
        return -1;
    }
    (65536.0 * 16777216.0 / val as f64 + 0.5) as Fixed16
}

// --- BOPS_Error -----------------------------------------------------------
//
// `FUNC_NORETURN void BOPS_Error(void)`
// Called from BoxOnPlaneSide when signbits are invalid.

/// # Safety
/// Call on the engine thread with the fatal error handler installed.
#[no_mangle]
pub unsafe extern "C" fn BOPS_Error() -> ! {
    let msg = c"BoxOnPlaneSide:  Bad signbits".as_ptr();
    // SAFETY: the static string has no format arguments.
    unsafe { Sys_Error(msg) }
}

// --- FloorDivMod ----------------------------------------------------------
//
// `void FloorDivMod(double numer, double denom, int *quotient, int *rem)`
// Returns mathematically correct (floor-based) quotient and remainder.

/// # Safety
/// Non-null outputs must each be aligned and writable for one int. They
/// may coincide. A non-positive denominator requires the engine thread and
/// its non-returning error handler.
#[no_mangle]
pub unsafe extern "C" fn FloorDivMod(
    numer: c_double,
    denom: c_double,
    quotient: *mut c_int,
    rem: *mut c_int,
) {
    if denom <= 0.0 {
        let msg = c"FloorDivMod: bad denominator".as_ptr();
        // SAFETY: the static format has no conversions and C permits the
        // original extra variadic double argument.
        unsafe { Sys_Error(msg, denom) }
    }

    let (q, r) = floor_div_mod(numer, denom);
    if !quotient.is_null() {
        // SAFETY: the caller grants write access to this non-null output.
        unsafe { *quotient = q };
    }
    if !rem.is_null() {
        // SAFETY: rem is writable and the first store has completed.
        unsafe { *rem = r };
    }
}

fn floor_double(value: c_double) -> c_double {
    // SAFETY: libm floor accepts a double by value with no pointer arguments.
    unsafe { floor(value) }
}

#[forbid(unsafe_code)]
fn floor_div_mod(numer: c_double, denom: c_double) -> (c_int, c_int) {
    if numer >= 0.0 {
        let x = floor_double(numer / denom);
        let q = x as c_int;
        let r = floor_double(numer - x * denom) as c_int;
        (q, r)
    } else {
        let x = floor_double(-numer / denom);
        let mut q = -(x as c_int);
        let mut r = floor_double(-numer - x * denom) as c_int;
        if r != 0 {
            q -= 1;
            r = (denom as c_int) - r;
        }
        (q, r)
    }
}