// SPDX-License-Identifier: GPL-2.0-or-later
//
// md5mesh.rs -- MD5 skeletal model loader, translated from
// engine/h2shared/md5mesh.c (structures from engine/h2shared/gl_model.h).
//
// Copyright (C) 1996-1997  Id Software, Inc.
// Copyright (C) 1997-1998  Raven Software Corp.
// Copyright (C) 2026 Hexenwail contributors.

#![deny(unsafe_op_in_unsafe_fn)]

use core::ffi::{c_char, c_int, c_long, c_void, CStr};
use core::mem::size_of;
use core::ptr;
use core::slice;

use crate::libc_ffi::{calloc, free, malloc, strtol, CON_Printf, FS_LoadMallocFile};
use crate::print_flags::{PRINT_DEVEL, PRINT_NORMAL};

pub use core_md5::{AliasHdr, BoneInfo, BonePose, IqmVert};

extern "C" {
    fn Hunk_Alloc(size: c_int) -> *mut c_void;
    fn Mod_LoadMeshSkin(hdr: *mut AliasHdr, modelname: *const c_char, shader: *const c_char);
    fn strtod(nptr: *const c_char, endptr: *mut *mut c_char) -> f64;
    fn strtof(nptr: *const c_char, endptr: *mut *mut c_char) -> f32;
}

fn c_strtod_at(s: &CStr, off: usize) -> (f64, usize) {
    let len = s.to_bytes().len();
    if off > len {
        return (0.0, 0);
    }
    // SAFETY: `off <= len` stays within the NUL-terminated string `s`.
    let ptr = unsafe { s.as_ptr().add(off) };
    let mut end: *mut c_char = ptr::null_mut();
    // SAFETY: `ptr` points to a valid NUL-terminated C string; `strtod` only
    // reads up to the NUL and stores a pointer within `s` into `end`.
    let val = unsafe { strtod(ptr, &mut end) };
    let consumed = if end.is_null() {
        0
    } else {
        // SAFETY: `end` points into the same allocation at or after `ptr`.
        unsafe { end.offset_from(ptr) as usize }
    };
    (val, consumed)
}

fn c_strtof_at(s: &CStr, off: usize) -> (f32, usize) {
    let len = s.to_bytes().len();
    if off > len {
        return (0.0, 0);
    }
    // SAFETY: `off <= len` stays within the NUL-terminated string `s`.
    let ptr = unsafe { s.as_ptr().add(off) };
    let mut end: *mut c_char = ptr::null_mut();
    // SAFETY: `ptr` points to a valid NUL-terminated C string; `strtof` only
    // reads up to the NUL and stores a pointer within `s` into `end`.
    let val = unsafe { strtof(ptr, &mut end) };
    let consumed = if end.is_null() {
        0
    } else {
        // SAFETY: `end` points into the same allocation at or after `ptr`.
        unsafe { end.offset_from(ptr) as usize }
    };
    (val, consumed)
}

fn c_strtol_at(s: &CStr, off: usize) -> (c_long, usize) {
    let len = s.to_bytes().len();
    if off > len {
        return (0, 0);
    }
    // SAFETY: `off <= len` stays within the NUL-terminated string `s`.
    let ptr = unsafe { s.as_ptr().add(off) };
    let mut end: *mut c_char = ptr::null_mut();
    // SAFETY: `ptr` points to a valid NUL-terminated C string; `strtol` only
    // reads up to the NUL and stores a pointer within `s` into `end`.
    let val = unsafe { strtol(ptr, &mut end, 10) };
    let consumed = if end.is_null() {
        0
    } else {
        // SAFETY: `end` points into the same allocation at or after `ptr`.
        unsafe { end.offset_from(ptr) as usize }
    };
    (val, consumed)
}

fn c_atoi_at(s: &CStr, off: usize) -> i32 {
    c_strtol_at(s, off).0 as c_int
}

struct CSlice<T> {
    ptr: *mut T,
    len: usize,
}

impl<T> CSlice<T> {
    /// # Safety
    /// All-zero bytes must be a valid bit pattern for `T`.
    unsafe fn calloc(len: usize) -> Option<Self> {
        let alloc_count = if len > 0 { len } else { 1 };
        // SAFETY: `calloc` allocates `alloc_count * size_of::<T>()` zeroed bytes
        // with max alignment suitable for any C-layout POD type `T`.
        let raw = unsafe { calloc(alloc_count, size_of::<T>()) };
        if raw.is_null() {
            return None;
        }
        Some(Self {
            ptr: raw.cast::<T>(),
            len,
        })
    }

    fn malloc_filled(len: usize, fill: T) -> Option<Self>
    where
        T: Copy,
    {
        let bytes = len.checked_mul(size_of::<T>())?;
        // SAFETY: `malloc` allocates `bytes` bytes with C max alignment.
        let raw = unsafe { malloc(bytes) };
        if raw.is_null() {
            return None;
        }
        let ptr = raw.cast::<T>();
        for i in 0..len {
            // SAFETY: `i < len` is within the freshly allocated `len` elements.
            unsafe { ptr.add(i).write(fill) };
        }
        Some(Self { ptr, len })
    }

    fn as_slice(&self) -> &[T] {
        // SAFETY: `self.ptr` points to `self.len` initialized elements owned exclusively by `self`.
        unsafe { slice::from_raw_parts(self.ptr, self.len) }
    }

    fn as_mut_slice(&mut self) -> &mut [T] {
        // SAFETY: `self.ptr` points to `self.len` initialized elements owned exclusively by `self`.
        unsafe { slice::from_raw_parts_mut(self.ptr, self.len) }
    }
}

impl<T> Drop for CSlice<T> {
    fn drop(&mut self) {
        if !self.ptr.is_null() {
            // SAFETY: `self.ptr` was allocated by `calloc` or `malloc` and is freed once here.
            unsafe { free(self.ptr.cast::<c_void>()) };
        }
    }
}

struct MallocBytes(*mut u8);

impl Drop for MallocBytes {
    fn drop(&mut self) {
        if !self.0.is_null() {
            // SAFETY: `self.0` was returned by `FS_LoadMallocFile` and is owned by this guard.
            unsafe { free(self.0.cast::<c_void>()) };
        }
    }
}

#[forbid(unsafe_code)]
pub(crate) mod core_md5 {
    use core::ffi::{c_char, c_int, CStr};
    use core::mem::{offset_of, size_of};

    use crate::libm_math::sqrtf;
    use crate::vector::length_f32;

    // Format limits from engine/h2shared/gl_model.h and md5mesh.c.
    pub const MD5_MAX_BONES: i32 = 128;
    pub const MD5_MAX_VERTS: i32 = 4096;
    pub const MD5_MAX_TRIANGLES: i32 = 8192;
    pub const MD5_MAX_FRAMES: i32 = 1024;
    pub const MD5_MAX_WEIGHTS: i32 = MD5_MAX_VERTS * 16;

    // Alias header constants from engine/h2shared/gl_model.h and common/genmodel.h.
    pub const ALIAS_IDENT: i32 =
        (b'A' as i32) | ((b'L' as i32) << 8) | ((b'S' as i32) << 16) | ((b'2' as i32) << 24);
    pub const ALIAS_VERSION_H2: i32 = 8;
    pub const PV_IQM: i32 = 2;
    pub const ST_SYNC: i32 = 0;
    pub const MAX_QPATH: usize = 64;
    pub const MAX_SKINS: usize = 32;
    pub const FRAME_NAME_LEN: usize = 16;
    pub const BONE_NAME_LEN: usize = 32;

    #[repr(C)]
    #[derive(Clone, Copy, Debug, PartialEq)]
    pub struct BonePose {
        pub mat: [f32; 12],
    }

    #[repr(C)]
    #[derive(Clone, Copy, Debug, PartialEq)]
    pub struct BoneInfo {
        pub name: [c_char; BONE_NAME_LEN],
        pub parent: c_int,
        pub translate: [f32; 3],
        pub rotate: [f32; 4],
        pub scale: [f32; 3],
    }

    #[repr(C)]
    #[derive(Clone, Copy, Debug, PartialEq)]
    pub struct IqmVert {
        pub xyz: [f32; 3],
        pub norm: [i8; 4],
        pub st: [f32; 2],
        pub weight: [u8; 4],
        pub idx: [u8; 4],
    }

    #[repr(C)]
    #[derive(Clone, Copy, Debug, PartialEq, Eq)]
    pub struct Trivertx {
        pub v: [u8; 3],
        pub lightnormalindex: u8,
    }

    #[repr(C)]
    #[derive(Clone, Copy, Debug, PartialEq)]
    pub struct MAliasFrameDesc {
        pub firstpose: c_int,
        pub numposes: c_int,
        pub interval: f32,
        pub bboxmin: Trivertx,
        pub bboxmax: Trivertx,
        pub frame: c_int,
        pub name: [c_char; FRAME_NAME_LEN],
    }

    #[repr(C)]
    #[derive(Clone, Copy)]
    pub struct AliasHdr {
        pub ident: c_int,
        pub version: c_int,
        pub scale: [f32; 3],
        pub scale_origin: [f32; 3],
        pub boundingradius: f32,
        pub eyeposition: [f32; 3],
        pub numskins: c_int,
        pub skinwidth: c_int,
        pub skinheight: c_int,
        pub numverts: c_int,
        pub numtris: c_int,
        pub numframes: c_int,
        pub synctype: c_int,
        pub flags: c_int,
        pub size: f32,

        pub numposes: c_int,
        pub poseverts: c_int,
        pub posedata: c_int,
        pub commands: c_int,
        pub poseverttype: c_int,

        pub numbones: c_int,
        pub boneinfo: c_int,
        pub bindpose: c_int,
        pub boneposedata: c_int,
        pub triangledata: c_int,

        pub mesh_skin: [c_char; MAX_QPATH],
        pub mesh_skin_pending: u8,
        pub skin_wateralpha: u8,
        pub gl_texturenum: [[u32; 4]; MAX_SKINS],
        pub gl_fb_texturenum: [[u32; 4]; MAX_SKINS],
        pub gl_norm_texturenum: [[u32; 4]; MAX_SKINS],
        pub gl_gloss_texturenum: [[u32; 4]; MAX_SKINS],
        pub gl_orm: [[c_int; 4]; MAX_SKINS],
        pub gl_reflect_texturenum: [[u32; 4]; MAX_SKINS],
        pub gpu_mesh: c_int,
        pub gpu_mesh_gen: c_int,
        pub frames: [MAliasFrameDesc; 1],
    }

    const _: () = {
        assert!(size_of::<BonePose>() == 48);
        assert!(offset_of!(BonePose, mat) == 0);
        assert!(size_of::<BoneInfo>() == 76);
        assert!(offset_of!(BoneInfo, name) == 0);
        assert!(offset_of!(BoneInfo, parent) == 32);
        assert!(offset_of!(BoneInfo, translate) == 36);
        assert!(offset_of!(BoneInfo, rotate) == 48);
        assert!(offset_of!(BoneInfo, scale) == 64);
        assert!(size_of::<IqmVert>() == 32);
        assert!(offset_of!(IqmVert, xyz) == 0);
        assert!(offset_of!(IqmVert, norm) == 12);
        assert!(offset_of!(IqmVert, st) == 16);
        assert!(offset_of!(IqmVert, weight) == 24);
        assert!(offset_of!(IqmVert, idx) == 28);
        assert!(size_of::<Trivertx>() == 4);
        assert!(size_of::<MAliasFrameDesc>() == 40);
        assert!(offset_of!(MAliasFrameDesc, firstpose) == 0);
        assert!(offset_of!(MAliasFrameDesc, numposes) == 4);
        assert!(offset_of!(MAliasFrameDesc, interval) == 8);
        assert!(offset_of!(MAliasFrameDesc, frame) == 20);
        assert!(offset_of!(MAliasFrameDesc, name) == 24);
        assert!(size_of::<AliasHdr>() == 3312);
        assert!(offset_of!(AliasHdr, ident) == 0);
        assert!(offset_of!(AliasHdr, version) == 4);
        assert!(offset_of!(AliasHdr, scale) == 8);
        assert!(offset_of!(AliasHdr, scale_origin) == 20);
        assert!(offset_of!(AliasHdr, numverts) == 60);
        assert!(offset_of!(AliasHdr, numtris) == 64);
        assert!(offset_of!(AliasHdr, numframes) == 68);
        assert!(offset_of!(AliasHdr, synctype) == 72);
        assert!(offset_of!(AliasHdr, numposes) == 84);
        assert!(offset_of!(AliasHdr, poseverts) == 88);
        assert!(offset_of!(AliasHdr, posedata) == 92);
        assert!(offset_of!(AliasHdr, commands) == 96);
        assert!(offset_of!(AliasHdr, poseverttype) == 100);
        assert!(offset_of!(AliasHdr, numbones) == 104);
        assert!(offset_of!(AliasHdr, boneinfo) == 108);
        assert!(offset_of!(AliasHdr, bindpose) == 112);
        assert!(offset_of!(AliasHdr, boneposedata) == 116);
        assert!(offset_of!(AliasHdr, triangledata) == 120);
        assert!(offset_of!(AliasHdr, mesh_skin) == 124);
        assert!(offset_of!(AliasHdr, gl_texturenum) == 192);
        assert!(offset_of!(AliasHdr, gpu_mesh) == 3264);
        assert!(offset_of!(AliasHdr, frames) == 3272);
    };

    #[derive(Clone, Copy, Debug, PartialEq)]
    pub struct Md5Weight {
        pub bone: i32,
        pub factor: f32,
        pub pos: [f32; 3],
    }

    impl Md5Weight {
        pub const UNINIT: Self = Self {
            bone: -1,
            factor: 0.0,
            pos: [0.0; 3],
        };
    }

    #[derive(Clone, Copy, Debug, PartialEq, Eq)]
    pub struct Md5Channel {
        pub parent: i32,
        pub flags: i32,
        pub start: i32,
    }

    #[derive(Clone, Copy, Debug, PartialEq, Eq)]
    pub struct ParsedMeshGeom {
        pub numbones: i32,
        pub numverts: i32,
        pub numtris: i32,
        pub file_numweights: i32,
        pub weights_cursor: usize,
    }

    #[derive(Clone, Copy, Debug, PartialEq, Eq)]
    pub struct AnimHeader {
        pub numframes: i32,
        pub numjoints: i32,
        pub framerate: i32,
        pub numcomps: i32,
    }

    #[derive(Clone, Copy, Debug, PartialEq)]
    pub struct AnimBounds {
        pub have_bounds: bool,
        pub mins: [f32; 3],
        pub maxs: [f32; 3],
    }

    #[derive(Clone, Copy, Debug, PartialEq, Eq)]
    pub struct HunkLayout {
        pub header_size: i32,
        pub boneinfo_off: i32,
        pub bindpose_off: i32,
        pub boneposedata_off: i32,
        pub posedata_off: i32,
        pub tridata_off: i32,
        pub hunksize: i32,
    }

    // --- 3x4 row-major affine matrix and quaternion math ---

    /// Reconstruct the implicit negative W of an id-Software MD5 quaternion.
    #[inline]
    pub fn quat_w(x: f32, y: f32, z: f32) -> f32 {
        let ww = 1.0f32 - x * x - y * y - z * z;
        if ww > 0.0f32 {
            -sqrtf(ww)
        } else {
            0.0f32
        }
    }

    /// Build a 3x4 row-major affine transform from a unit quaternion + translation.
    pub fn quat_trans_to_mat3x4(q: [f32; 4], t: [f32; 3]) -> [f32; 12] {
        let (x, y, z, w) = (q[0], q[1], q[2], q[3]);
        let (xx, yy, zz) = (x * x, y * y, z * z);
        let (xy, xz, yz) = (x * y, x * z, y * z);
        let (wx, wy, wz) = (w * x, w * y, w * z);

        [
            1.0f32 - 2.0f32 * (yy + zz),
            2.0f32 * (xy - wz),
            2.0f32 * (xz + wy),
            t[0],
            2.0f32 * (xy + wz),
            1.0f32 - 2.0f32 * (xx + zz),
            2.0f32 * (yz - wx),
            t[1],
            2.0f32 * (xz - wy),
            2.0f32 * (yz + wx),
            1.0f32 - 2.0f32 * (xx + yy),
            t[2],
        ]
    }

    /// Identity 3x4 row-major affine transform.
    #[inline]
    pub const fn identity_mat3x4() -> [f32; 12] {
        [
            1.0, 0.0, 0.0, 0.0,
            0.0, 1.0, 0.0, 0.0,
            0.0, 0.0, 1.0, 0.0,
        ]
    }

    /// Multiply two 3x4 row-major affine matrices (`a * b`).
    pub fn mul_mat3x4(a: &[f32; 12], b: &[f32; 12]) -> [f32; 12] {
        let mut dst = [0.0f32; 12];
        for r in 0..3 {
            let row = r * 4;
            dst[row] = a[row] * b[0] + a[row + 1] * b[4] + a[row + 2] * b[8];
            dst[row + 1] = a[row] * b[1] + a[row + 1] * b[5] + a[row + 2] * b[9];
            dst[row + 2] = a[row] * b[2] + a[row + 1] * b[6] + a[row + 2] * b[10];
            dst[row + 3] = a[row] * b[3] + a[row + 1] * b[7] + a[row + 2] * b[11] + a[row + 3];
        }
        dst
    }

    /// Apply a 3x4 row-major affine transform to a 3D point.
    #[inline]
    pub fn transform_point(m: &[f32; 12], p: [f32; 3]) -> [f32; 3] {
        [
            m[0] * p[0] + m[1] * p[1] + m[2] * p[2] + m[3],
            m[4] * p[0] + m[5] * p[1] + m[6] * p[2] + m[7],
            m[8] * p[0] + m[9] * p[1] + m[10] * p[2] + m[11],
        ]
    }

    /// Invert a rigid 3x4 row-major affine transform (`R^T` and `-R^T t`).
    pub fn invert_rigid_mat3x4(m: &[f32; 12]) -> [f32; 12] {
        let (d0, d1, d2) = (m[0], m[4], m[8]);
        let (d4, d5, d6) = (m[1], m[5], m[9]);
        let (d8, d9, d10) = (m[2], m[6], m[10]);

        let d3 = -(d0 * m[3] + d1 * m[7] + d2 * m[11]);
        let d7 = -(d4 * m[3] + d5 * m[7] + d6 * m[11]);
        let d11 = -(d8 * m[3] + d9 * m[7] + d10 * m[11]);

        [d0, d1, d2, d3, d4, d5, d6, d7, d8, d9, d10, d11]
    }

    // --- Tokenizer & keyword search ---

    #[inline]
    fn is_c_space(b: u8) -> bool {
        matches!(b, b' ' | b'\t' | b'\n' | b'\r' | 0x0b | 0x0c)
    }

    /// Advance past the next `'\n'` (or to end of slice).
    pub fn skip_line(bytes: &[u8], mut pos: usize) -> usize {
        while pos < bytes.len() && bytes[pos] != b'\n' {
            pos += 1;
        }
        if pos < bytes.len() && bytes[pos] == b'\n' {
            pos += 1;
        }
        pos
    }

    /// Search for byte `ch` at or after `from`, matching `strchr`.
    pub fn find_char(bytes: &[u8], from: usize, ch: u8) -> Option<usize> {
        let mut i = from;
        while i < bytes.len() {
            if bytes[i] == ch {
                return Some(i);
            }
            i += 1;
        }
        None
    }

    /// Find `keyword` as a whole token at or after `from`, matching C `MD5_FindKeyword`.
    pub fn find_keyword(bytes: &[u8], from: usize, keyword: &[u8]) -> Option<usize> {
        let klen = keyword.len();
        if klen == 0 {
            return Some(from);
        }
        let mut p = from;
        while p + klen <= bytes.len() {
            if &bytes[p..p + klen] == keyword {
                let start_ok = p == from || bytes[p - 1] <= b' ';
                let after_ok = p + klen == bytes.len() || bytes[p + klen] <= b' ';
                if start_ok && after_ok {
                    return Some(p);
                }
                p += klen;
            } else {
                p += 1;
            }
        }
        None
    }

    pub struct Md5Tok<'a> {
        text: &'a CStr,
        bytes: &'a [u8],
        pub pos: usize,
    }

    impl<'a> Md5Tok<'a> {
        pub fn new(text: &'a CStr, pos: usize) -> Self {
            Self {
                text,
                bytes: text.to_bytes(),
                pos,
            }
        }

        pub fn skip_fluff(&mut self) {
            loop {
                while self.pos < self.bytes.len() && self.bytes[self.pos] <= b' ' {
                    self.pos += 1;
                }
                if self.pos + 1 < self.bytes.len()
                    && self.bytes[self.pos] == b'/'
                    && self.bytes[self.pos + 1] == b'/'
                {
                    while self.pos < self.bytes.len() && self.bytes[self.pos] != b'\n' {
                        self.pos += 1;
                    }
                    continue;
                }
                if self.pos < self.bytes.len()
                    && (self.bytes[self.pos] == b'(' || self.bytes[self.pos] == b')')
                {
                    self.pos += 1;
                    continue;
                }
                break;
            }
        }

        pub fn read_float(&mut self) -> Option<f32> {
            self.skip_fluff();
            let (val, consumed) = super::c_strtod_at(self.text, self.pos);
            if consumed == 0 {
                return None;
            }
            self.pos += consumed;
            Some(val as f32)
        }

        pub fn read_int(&mut self) -> Option<i32> {
            self.read_float().map(|f| f as i32)
        }

        pub fn read_name_bytes(&mut self, out: &mut [u8]) -> bool {
            self.skip_fluff();
            if self.pos >= self.bytes.len() || self.bytes[self.pos] != b'"' {
                return false;
            }
            self.pos += 1;
            let mut n = 0usize;
            while self.pos < self.bytes.len() && self.bytes[self.pos] != b'"' {
                if n + 1 < out.len() {
                    out[n] = self.bytes[self.pos];
                    n += 1;
                }
                self.pos += 1;
            }
            if !out.is_empty() {
                out[n] = 0;
            }
            if self.pos >= self.bytes.len() || self.bytes[self.pos] != b'"' {
                return false;
            }
            self.pos += 1;
            true
        }

        pub fn expect(&mut self, ch: u8) -> bool {
            self.skip_fluff();
            if self.pos >= self.bytes.len() || self.bytes[self.pos] != ch {
                return false;
            }
            self.pos += 1;
            true
        }
    }

    // --- sscanf equivalents for .md5mesh lines ---

    fn skip_c_spaces(bytes: &[u8], pos: &mut usize) {
        while *pos < bytes.len() && is_c_space(bytes[*pos]) {
            *pos += 1;
        }
    }

    fn match_lit(bytes: &[u8], pos: &mut usize, lit: &[u8]) -> bool {
        if *pos + lit.len() <= bytes.len() && &bytes[*pos..*pos + lit.len()] == lit {
            *pos += lit.len();
            true
        } else {
            false
        }
    }

    fn scan_int(text: &CStr, pos: &mut usize) -> Option<i32> {
        let (val, consumed) = super::c_strtol_at(text, *pos);
        if consumed == 0 {
            return None;
        }
        *pos += consumed;
        Some(val as c_int)
    }

    fn scan_f32(text: &CStr, pos: &mut usize) -> Option<f32> {
        let (val, consumed) = super::c_strtof_at(text, *pos);
        if consumed == 0 {
            return None;
        }
        *pos += consumed;
        Some(val)
    }

    /// Matches C `sscanf(p, "%d ( %f %f %f ) ( %f %f %f )", ...) == 7`.
    fn scan_joint(text: &CStr, mut pos: usize) -> Option<(i32, [f32; 3], [f32; 3])> {
        let bytes = text.to_bytes();
        let parent = scan_int(text, &mut pos)?;
        skip_c_spaces(bytes, &mut pos);
        if !match_lit(bytes, &mut pos, b"(") {
            return None;
        }
        let tx = scan_f32(text, &mut pos)?;
        let ty = scan_f32(text, &mut pos)?;
        let tz = scan_f32(text, &mut pos)?;
        skip_c_spaces(bytes, &mut pos);
        if !match_lit(bytes, &mut pos, b")") {
            return None;
        }
        skip_c_spaces(bytes, &mut pos);
        if !match_lit(bytes, &mut pos, b"(") {
            return None;
        }
        let qx = scan_f32(text, &mut pos)?;
        let qy = scan_f32(text, &mut pos)?;
        let qz = scan_f32(text, &mut pos)?;
        Some((parent, [tx, ty, tz], [qx, qy, qz]))
    }

    /// Matches C `sscanf(p, "vert %d ( %f %f ) %d %d", ...) == 5`.
    fn scan_vert(text: &CStr, mut pos: usize) -> Option<(f32, f32, i32, i32)> {
        let bytes = text.to_bytes();
        if !match_lit(bytes, &mut pos, b"vert") {
            return None;
        }
        let _idx = scan_int(text, &mut pos)?;
        skip_c_spaces(bytes, &mut pos);
        if !match_lit(bytes, &mut pos, b"(") {
            return None;
        }
        let u = scan_f32(text, &mut pos)?;
        let v = scan_f32(text, &mut pos)?;
        skip_c_spaces(bytes, &mut pos);
        if !match_lit(bytes, &mut pos, b")") {
            return None;
        }
        let startweight = scan_int(text, &mut pos)?;
        let countweight = scan_int(text, &mut pos)?;
        Some((u, v, startweight, countweight))
    }

    /// Matches C `sscanf(p, "tri %d %d %d %d", ...) == 4`.
    fn scan_tri(text: &CStr, mut pos: usize) -> Option<(i32, i32, i32)> {
        let bytes = text.to_bytes();
        if !match_lit(bytes, &mut pos, b"tri") {
            return None;
        }
        let _idx = scan_int(text, &mut pos)?;
        let a = scan_int(text, &mut pos)?;
        let b = scan_int(text, &mut pos)?;
        let c = scan_int(text, &mut pos)?;
        Some((a, b, c))
    }

    /// Matches C `sscanf(p, "weight %d %d %f ( %f %f %f )", ...) == 6`.
    fn scan_weight(text: &CStr, mut pos: usize) -> Option<(i32, i32, f32, [f32; 3])> {
        let bytes = text.to_bytes();
        if !match_lit(bytes, &mut pos, b"weight") {
            return None;
        }
        let wi = scan_int(text, &mut pos)?;
        let bone_idx = scan_int(text, &mut pos)?;
        let wf = scan_f32(text, &mut pos)?;
        skip_c_spaces(bytes, &mut pos);
        if !match_lit(bytes, &mut pos, b"(") {
            return None;
        }
        let wx = scan_f32(text, &mut pos)?;
        let wy = scan_f32(text, &mut pos)?;
        let wz = scan_f32(text, &mut pos)?;
        Some((wi, bone_idx, wf, [wx, wy, wz]))
    }

    // --- .md5mesh parsing ---

    /// Parse joints, optional shader, verts, tris, and validate weight ranges.
    /// Returns the weight count and cursor for `parse_mesh_weights`.
    pub fn parse_mesh_geom(
        text: &CStr,
        bones: &mut [BoneInfo],
        verts: &mut [IqmVert],
        first_weight: &mut [i32],
        num_weights: &mut [i32],
        tris: &mut [i32],
        shader_out: &mut [u8; MAX_QPATH],
    ) -> Option<ParsedMeshGeom> {
        let bytes = text.to_bytes();

        let p_nj = find_keyword(bytes, 0, b"numJoints")?;
        let numjoints = super::c_atoi_at(text, p_nj + 9);
        if numjoints <= 0 || numjoints > MD5_MAX_BONES {
            return None;
        }

        let p_joints = find_keyword(bytes, p_nj + 9, b"joints")?;
        let mut p = find_char(bytes, p_joints, b'{')? + 1;

        for bone in bones.iter_mut().take(numjoints as usize) {
            let mut joint = Md5Tok::new(text, p);
            let mut name_buf = [0u8; BONE_NAME_LEN];
            if !joint.read_name_bytes(&mut name_buf) {
                return None;
            }
            p = joint.pos;

            let (parent, t, q) = scan_joint(text, p)?;
            let qw = quat_w(q[0], q[1], q[2]);

            for (dst, &src) in bone.name.iter_mut().zip(name_buf.iter()) {
                *dst = src as c_char;
            }
            bone.parent = parent;
            bone.translate = t;
            bone.rotate = [q[0], q[1], q[2], qw];
            bone.scale = [1.0, 1.0, 1.0];

            p = skip_line(bytes, p);
        }

        let p_end_joints = find_char(bytes, p, b'}')?;
        let mesh_start = p_end_joints + 1;

        // Optional skin path in the mesh preamble ahead of numverts.
        shader_out[0] = 0;
        let sh = find_keyword(bytes, mesh_start, b"shader");
        let nv = find_keyword(bytes, mesh_start, b"numverts");
        if let Some(sh_pos) = sh {
            if nv.is_none_or(|nv_pos| sh_pos < nv_pos) {
                let mut st = Md5Tok::new(text, sh_pos + 6);
                if !st.read_name_bytes(shader_out) {
                    shader_out[0] = 0;
                }
            }
        }

        // --- verts ---
        let p_nv = nv?;
        let numverts = super::c_atoi_at(text, p_nv + 8);
        if numverts <= 0 || numverts > MD5_MAX_VERTS {
            return None;
        }

        p = p_nv + 8;
        for i in 0..numverts as usize {
            p = find_keyword(bytes, p, b"vert")?;
            let (u, v, startweight, countweight) = scan_vert(text, p)?;
            if startweight < 0 || countweight < 0 {
                return None;
            }
            verts[i] = IqmVert {
                xyz: [0.0; 3],
                norm: [0; 4],
                st: [u, v],
                weight: [0; 4],
                idx: [0; 4],
            };
            first_weight[i] = startweight;
            num_weights[i] = countweight;
            p = skip_line(bytes, p);
        }

        // --- triangles ---
        let p_nt = find_keyword(bytes, mesh_start, b"numtris")?;
        let numtris = super::c_atoi_at(text, p_nt + 7);
        if numtris <= 0 || numtris > MD5_MAX_TRIANGLES {
            return None;
        }

        p = p_nt + 7;
        for i in 0..numtris as usize {
            p = find_keyword(bytes, p, b"tri")?;
            let (a, b, c) = scan_tri(text, p)?;
            if a < 0 || a >= numverts || b < 0 || b >= numverts || c < 0 || c >= numverts {
                return None;
            }
            tris[i * 3] = a;
            tris[i * 3 + 1] = b;
            tris[i * 3 + 2] = c;
            p = skip_line(bytes, p);
        }

        // --- weights header & range validation ---
        let p_nw = find_keyword(bytes, mesh_start, b"numweights")?;
        let file_numweights = super::c_atoi_at(text, p_nw + 10);
        if file_numweights <= 0 || file_numweights > MD5_MAX_WEIGHTS {
            return None;
        }
        for i in 0..numverts as usize {
            if num_weights[i] <= 0
                || num_weights[i] > MD5_MAX_BONES
                || first_weight[i] > file_numweights - num_weights[i]
            {
                return None;
            }
        }

        Some(ParsedMeshGeom {
            numbones: numjoints,
            numverts,
            numtris,
            file_numweights,
            weights_cursor: p_nw + 10,
        })
    }

    /// Populate the weight table (pre-initialized with `bone == -1`).
    pub fn parse_mesh_weights(
        text: &CStr,
        weights_cursor: usize,
        numjoints: i32,
        weights: &mut [Md5Weight],
    ) -> bool {
        let bytes = text.to_bytes();
        let file_numweights = weights.len() as i32;
        let mut p = weights_cursor;

        for _ in 0..weights.len() {
            let Some(kw) = find_keyword(bytes, p, b"weight") else {
                return false;
            };
            p = kw;
            let Some((wi, bone_idx, wf, pos)) = scan_weight(text, p) else {
                return false;
            };
            if wi < 0
                || wi >= file_numweights
                || weights[wi as usize].bone != -1
                || bone_idx < 0
                || bone_idx >= numjoints
            {
                return false;
            }
            weights[wi as usize] = Md5Weight {
                bone: bone_idx,
                factor: wf,
                pos,
            };
            p = skip_line(bytes, p);
        }

        true
    }

    /// Validate parent-before-child ordering and compute rest-pose world and inverse matrices.
    /// Returns `Err((bone_index, parent_index))` if a joint has `parent >= b`.
    pub fn build_rest_poses(
        bones: &[BoneInfo],
        rest_world: &mut [[f32; 12]],
        inv_rest: &mut [[f32; 12]],
    ) -> Result<(), (i32, i32)> {
        for (b, bone) in bones.iter().enumerate() {
            if bone.parent >= b as i32 {
                return Err((b as i32, bone.parent));
            }
            rest_world[b] = quat_trans_to_mat3x4(bone.rotate, bone.translate);
            inv_rest[b] = invert_rigid_mat3x4(&rest_world[b]);
        }
        Ok(())
    }

    /// Select top-4 weights by magnitude and pack into `dst.idx`/`dst.weight` summing to 255.
    pub fn pack_top_four_weights(src: &[Md5Weight], dst: &mut IqmVert) -> bool {
        let mut top = [-1i32; 4];
        let mut top_w = [0.0f32; 4];

        for (i, w_entry) in src.iter().enumerate() {
            let w = w_entry.factor;
            for j in 0..4 {
                if w > top_w[j] {
                    for k in (j + 1..4).rev() {
                        top_w[k] = top_w[k - 1];
                        top[k] = top[k - 1];
                    }
                    top_w[j] = w;
                    top[j] = i as i32;
                    break;
                }
            }
        }

        let sum = top_w[0] + top_w[1] + top_w[2] + top_w[3];
        if sum <= 0.0f32 {
            return false;
        }

        for j in 0..4 {
            if top[j] < 0 {
                dst.idx[j] = 0;
                dst.weight[j] = 0;
                continue;
            }
            dst.idx[j] = src[top[j] as usize].bone as u8;
            let nw = top_w[j] / sum;
            let q = (nw * 255.0f32 + 0.5f32) as i32;
            dst.weight[j] = q.min(255) as u8;
        }

        let s = i32::from(dst.weight[0])
            + i32::from(dst.weight[1])
            + i32::from(dst.weight[2])
            + i32::from(dst.weight[3]);
        if s != 255 {
            dst.weight[0] = (i32::from(dst.weight[0]) + (255 - s)).clamp(0, 255) as u8;
        }

        true
    }

    /// Accumulate rest-pose vertex XYZ from weights and pack top-4 bone influences.
    pub fn bake_rest_vertices(
        verts: &mut [IqmVert],
        wpool: &[Md5Weight],
        wfirst: &[i32],
        wcount: &[i32],
        rest_world: &[[f32; 12]],
    ) -> bool {
        for i in 0..verts.len() {
            let start = wfirst[i] as usize;
            let count = wcount[i] as usize;
            let vw = &wpool[start..start + count];

            let mut acc = [0.0f32; 3];
            for entry in vw {
                let world = transform_point(&rest_world[entry.bone as usize], entry.pos);
                acc[0] += world[0] * entry.factor;
                acc[1] += world[1] * entry.factor;
                acc[2] += world[2] * entry.factor;
            }
            verts[i].xyz = acc;

            if !pack_top_four_weights(vw, &mut verts[i]) {
                return false;
            }
        }
        true
    }

    /// Compute smooth area-weighted per-vertex normals from rest-pose XYZ.
    /// `acc` must be a zeroed buffer of length `verts.len() * 3` when `Some`.
    pub fn compute_normals(verts: &mut [IqmVert], tris: &[i32], acc: Option<&mut [f32]>) {
        for v in verts.iter_mut() {
            v.norm = [0; 4];
        }
        let Some(acc) = acc else {
            return;
        };

        let numverts = verts.len() as i32;
        let numtris = tris.len() / 3;
        for i in 0..numtris {
            let i0 = tris[i * 3];
            let i1 = tris[i * 3 + 1];
            let i2 = tris[i * 3 + 2];
            if i0 < 0 || i0 >= numverts || i1 < 0 || i1 >= numverts || i2 < 0 || i2 >= numverts {
                continue;
            }
            let p0 = verts[i0 as usize].xyz;
            let p1 = verts[i1 as usize].xyz;
            let p2 = verts[i2 as usize].xyz;

            let e1 = [p1[0] - p0[0], p1[1] - p0[1], p1[2] - p0[2]];
            let e2 = [p2[0] - p0[0], p2[1] - p0[1], p2[2] - p0[2]];

            // MD5 triangles wind clockwise from outside: CrossProduct(e2, e1) points outward.
            let n = [
                e2[1] * e1[2] - e2[2] * e1[1],
                e2[2] * e1[0] - e2[0] * e1[2],
                e2[0] * e1[1] - e2[1] * e1[0],
            ];

            for vi in [i0 as usize, i1 as usize, i2 as usize] {
                acc[vi * 3] += n[0];
                acc[vi * 3 + 1] += n[1];
                acc[vi * 3 + 2] += n[2];
            }
        }

        for (i, v) in verts.iter_mut().enumerate() {
            let n = [acc[i * 3], acc[i * 3 + 1], acc[i * 3 + 2]];
            let len = length_f32(n);
            if len > 0.001f32 {
                let scale = 127.0f32 / len;
                v.norm[0] = (n[0] * scale) as i8;
                v.norm[1] = (n[1] * scale) as i8;
                v.norm[2] = (n[2] * scale) as i8;
            }
        }
    }

    // --- .md5anim path derivation and parsing ---

    /// Swap the final path component's extension to `.md5anim`, matching C `MD5_LoadAnim`.
    pub fn make_anim_path(meshname: &[u8], out: &mut [u8; MAX_QPATH]) -> bool {
        if meshname.len() >= MAX_QPATH {
            return false;
        }
        let mut dot_pos: Option<usize> = None;
        for (i, &b) in meshname.iter().enumerate() {
            if b == b'.' {
                dot_pos = Some(i);
            }
        }
        let Some(dot) = dot_pos else {
            return false;
        };
        if meshname[dot..].iter().any(|&b| b == b'/' || b == b'\\') {
            return false;
        }
        const EXT: &[u8] = b".md5anim";
        if dot + EXT.len() + 1 > MAX_QPATH {
            return false;
        }
        out[..dot].copy_from_slice(&meshname[..dot]);
        out[dot..dot + EXT.len()].copy_from_slice(EXT);
        out[dot + EXT.len()] = 0;
        true
    }

    /// Parse the `.md5anim` scalar header fields before allocating scratch arrays.
    pub fn parse_anim_header(text: &CStr, numbones: i32) -> Option<AnimHeader> {
        let bytes = text.to_bytes();

        let p = find_keyword(bytes, 0, b"numFrames")?;
        let numframes = super::c_atoi_at(text, p + 9);
        if numframes <= 0 || numframes > MD5_MAX_FRAMES {
            return None;
        }

        let p = find_keyword(bytes, 0, b"numJoints")?;
        let numjoints = super::c_atoi_at(text, p + 9);
        if numjoints != numbones {
            return None;
        }

        let mut framerate = 24i32;
        if let Some(p) = find_keyword(bytes, 0, b"frameRate") {
            framerate = super::c_atoi_at(text, p + 9);
            if framerate <= 0 {
                framerate = 24;
            }
        }

        let p = find_keyword(bytes, 0, b"numAnimatedComponents")?;
        let numcomps = super::c_atoi_at(text, p + 21);
        if numcomps < 0 || numcomps > numjoints * 6 {
            return None;
        }

        Some(AnimHeader {
            numframes,
            numjoints,
            framerate,
            numcomps,
        })
    }

    /// Parse `hierarchy`, optional `bounds`, `baseframe`, and `frame 0..numframes` blocks,
    /// filling `poses` with `frame_world[b] * inv_rest[b]`.
    #[allow(clippy::too_many_arguments)]
    pub fn parse_anim_body(
        text: &CStr,
        header: &AnimHeader,
        bones: &[BoneInfo],
        inv_rest: &[[f32; 12]],
        chan: &mut [Md5Channel],
        basepos: &mut [f32],
        baserot: &mut [f32],
        world: &mut [[f32; 12]],
        comps: &mut [f32],
        poses: &mut [BonePose],
    ) -> Option<AnimBounds> {
        let bytes = text.to_bytes();
        let numframes = header.numframes as usize;
        let numjoints = header.numjoints as usize;
        let numcomps = header.numcomps as usize;

        // --- hierarchy ---
        let p = find_keyword(bytes, 0, b"hierarchy")?;
        let mut t = Md5Tok::new(text, p + 9);
        if !t.expect(b'{') {
            return None;
        }
        for i in 0..numjoints {
            let mut name = [0u8; 64];
            if !t.read_name_bytes(&mut name) {
                return None;
            }
            let parent = t.read_int()?;
            let flags = t.read_int()?;
            let start = t.read_int()?;

            if parent >= i as i32 {
                return None;
            }
            if parent != bones[i].parent {
                return None;
            }
            if start < 0 || start > header.numcomps {
                return None;
            }
            chan[i] = Md5Channel {
                parent,
                flags,
                start,
            };
        }
        if !t.expect(b'}') {
            return None;
        }

        // --- bounds (optional; malformed bounds falls back to rest-pose bbox) ---
        let mut bounds = AnimBounds {
            have_bounds: false,
            mins: [0.0; 3],
            maxs: [0.0; 3],
        };
        if let Some(bp) = find_keyword(bytes, t.pos, b"bounds") {
            let mut bt = Md5Tok::new(text, bp + 6);
            if bt.expect(b'{') {
                let mut good = true;
                for _ in 0..numframes {
                    let mut v = [0.0f32; 6];
                    for slot in &mut v {
                        let Some(val) = bt.read_float() else {
                            good = false;
                            break;
                        };
                        *slot = val;
                    }
                    if !good {
                        break;
                    }
                    if !bounds.have_bounds {
                        bounds.mins = [v[0], v[1], v[2]];
                        bounds.maxs = [v[3], v[4], v[5]];
                        bounds.have_bounds = true;
                    } else {
                        for axis in 0..3 {
                            if v[axis] < bounds.mins[axis] {
                                bounds.mins[axis] = v[axis];
                            }
                            if v[3 + axis] > bounds.maxs[axis] {
                                bounds.maxs[axis] = v[3 + axis];
                            }
                        }
                    }
                }
                if !good {
                    bounds.have_bounds = false;
                }
            }
        }

        // --- baseframe ---
        let p = find_keyword(bytes, t.pos, b"baseframe")?;
        t.pos = p + 9;
        if !t.expect(b'{') {
            return None;
        }
        for i in 0..numjoints {
            basepos[i * 3] = t.read_float()?;
            basepos[i * 3 + 1] = t.read_float()?;
            basepos[i * 3 + 2] = t.read_float()?;
            let qx = t.read_float()?;
            let qy = t.read_float()?;
            let qz = t.read_float()?;
            baserot[i * 4] = qx;
            baserot[i * 4 + 1] = qy;
            baserot[i * 4 + 2] = qz;
            baserot[i * 4 + 3] = quat_w(qx, qy, qz);
        }
        if !t.expect(b'}') {
            return None;
        }

        // --- frame 0..numframes ---
        for f in 0..numframes {
            let p = find_keyword(bytes, t.pos, b"frame")?;
            t.pos = p + 5;
            let index = t.read_int()?;
            if index != f as i32 {
                return None;
            }
            if !t.expect(b'{') {
                return None;
            }
            for slot in comps.iter_mut().take(numcomps) {
                *slot = t.read_float()?;
            }
            if !t.expect(b'}') {
                return None;
            }

            for b in 0..numjoints {
                let mut pos = [basepos[b * 3], basepos[b * 3 + 1], basepos[b * 3 + 2]];
                let mut q = [baserot[b * 4], baserot[b * 4 + 1], baserot[b * 4 + 2], 0.0];
                let flags = chan[b].flags;
                let mut k = chan[b].start as usize;

                if (flags & 1) != 0 && k < numcomps {
                    pos[0] = comps[k];
                    k += 1;
                }
                if (flags & 2) != 0 && k < numcomps {
                    pos[1] = comps[k];
                    k += 1;
                }
                if (flags & 4) != 0 && k < numcomps {
                    pos[2] = comps[k];
                    k += 1;
                }
                if (flags & 8) != 0 && k < numcomps {
                    q[0] = comps[k];
                    k += 1;
                }
                if (flags & 16) != 0 && k < numcomps {
                    q[1] = comps[k];
                    k += 1;
                }
                if (flags & 32) != 0 && k < numcomps {
                    q[2] = comps[k];
                }

                q[3] = quat_w(q[0], q[1], q[2]);
                let local = quat_trans_to_mat3x4(q, pos);

                if chan[b].parent < 0 {
                    world[b] = local;
                } else {
                    world[b] = mul_mat3x4(&world[chan[b].parent as usize], &local);
                }

                poses[f * numjoints + b].mat = mul_mat3x4(&world[b], &inv_rest[b]);
            }
        }

        Some(bounds)
    }

    // --- Hunk layout & serialization ---

    #[inline]
    fn write_i32_ne(buf: &mut [u8], off: usize, val: i32) {
        buf[off..off + 4].copy_from_slice(&val.to_ne_bytes());
    }

    #[inline]
    fn write_u16_ne(buf: &mut [u8], off: usize, val: u16) {
        buf[off..off + 2].copy_from_slice(&val.to_ne_bytes());
    }

    #[inline]
    fn write_f32_ne(buf: &mut [u8], off: usize, val: f32) {
        buf[off..off + 4].copy_from_slice(&val.to_ne_bytes());
    }

    #[inline]
    fn write_vec3_ne(buf: &mut [u8], off: usize, v: [f32; 3]) {
        write_f32_ne(buf, off, v[0]);
        write_f32_ne(buf, off + 4, v[1]);
        write_f32_ne(buf, off + 8, v[2]);
    }

    #[inline]
    fn write_mat3x4_ne(buf: &mut [u8], off: usize, m: &[f32; 12]) {
        for (i, &v) in m.iter().enumerate() {
            write_f32_ne(buf, off + i * 4, v);
        }
    }

    pub fn compute_hunk_layout(
        numbones: i32,
        numverts: i32,
        numtris: i32,
        numframes: i32,
        numposes: i32,
    ) -> HunkLayout {
        let header_size =
            size_of::<AliasHdr>() as i32 + (numframes - 1) * size_of::<MAliasFrameDesc>() as i32;
        let boneinfo_off = header_size;
        let bindpose_off = boneinfo_off + numbones * size_of::<BoneInfo>() as i32;
        let boneposedata_off = bindpose_off + numbones * size_of::<BonePose>() as i32;
        let posedata_off = boneposedata_off + numposes * numbones * size_of::<BonePose>() as i32;
        let tridata_off = posedata_off + numverts * size_of::<IqmVert>() as i32;
        let hunksize = tridata_off + numtris * 3 * size_of::<u16>() as i32;

        HunkLayout {
            header_size,
            boneinfo_off,
            bindpose_off,
            boneposedata_off,
            posedata_off,
            tridata_off,
            hunksize,
        }
    }

    #[allow(clippy::too_many_arguments)]
    pub fn emit_mesh_bytes(
        layout: &HunkLayout,
        numbones: usize,
        numverts: usize,
        numtris: usize,
        numframes: usize,
        numposes: usize,
        frameinterval: f32,
        bones: &[BoneInfo],
        rest_world: &[[f32; 12]],
        verts: &[IqmVert],
        tris: &[i32],
        anim_poses: Option<&[BonePose]>,
        out: &mut [u8],
    ) {
        let header_size = layout.header_size as usize;
        out[..header_size].fill(0);

        write_i32_ne(out, offset_of!(AliasHdr, ident), ALIAS_IDENT);
        write_i32_ne(out, offset_of!(AliasHdr, version), ALIAS_VERSION_H2);
        write_vec3_ne(out, offset_of!(AliasHdr, scale), [1.0, 1.0, 1.0]);
        write_vec3_ne(out, offset_of!(AliasHdr, scale_origin), [0.0, 0.0, 0.0]);
        write_i32_ne(out, offset_of!(AliasHdr, numverts), numverts as i32);
        write_i32_ne(out, offset_of!(AliasHdr, numtris), numtris as i32);
        write_i32_ne(out, offset_of!(AliasHdr, numframes), numframes as i32);
        write_i32_ne(out, offset_of!(AliasHdr, synctype), ST_SYNC);
        write_i32_ne(out, offset_of!(AliasHdr, numposes), numposes as i32);
        write_i32_ne(out, offset_of!(AliasHdr, poseverts), numverts as i32);
        write_i32_ne(out, offset_of!(AliasHdr, posedata), layout.posedata_off);
        write_i32_ne(out, offset_of!(AliasHdr, poseverttype), PV_IQM);
        write_i32_ne(out, offset_of!(AliasHdr, numbones), numbones as i32);
        write_i32_ne(out, offset_of!(AliasHdr, boneinfo), layout.boneinfo_off);
        write_i32_ne(out, offset_of!(AliasHdr, bindpose), layout.bindpose_off);
        write_i32_ne(
            out,
            offset_of!(AliasHdr, boneposedata),
            layout.boneposedata_off,
        );
        write_i32_ne(out, offset_of!(AliasHdr, triangledata), layout.tridata_off);

        let frames_dst_base = offset_of!(AliasHdr, frames);
        let frame_desc_size = size_of::<MAliasFrameDesc>();
        for f in 0..numframes {
            let dst = frames_dst_base + f * frame_desc_size;
            write_i32_ne(out, dst + offset_of!(MAliasFrameDesc, firstpose), f as i32);
            write_i32_ne(out, dst + offset_of!(MAliasFrameDesc, numposes), 1);
            write_f32_ne(out, dst + offset_of!(MAliasFrameDesc, interval), frameinterval);
            write_i32_ne(out, dst + offset_of!(MAliasFrameDesc, frame), f as i32);

            let name_off = dst + offset_of!(MAliasFrameDesc, name);
            let mut num_buf = [0u8; 16];
            let start = crate::prepend_decimal(&mut num_buf, f as i64);
            let digits = &num_buf[start..];
            out[name_off..name_off + 5].copy_from_slice(b"frame");
            out[name_off + 5..name_off + 5 + digits.len()].copy_from_slice(digits);
            out[name_off + 5 + digits.len()] = 0;
        }

        // boneinfo array
        let boneinfo_base = layout.boneinfo_off as usize;
        let boneinfo_sz = size_of::<BoneInfo>();
        for (b, bone) in bones.iter().take(numbones).enumerate() {
            let dst = boneinfo_base + b * boneinfo_sz;
            for (k, &ch) in bone.name.iter().enumerate() {
                out[dst + k] = ch as u8;
            }
            write_i32_ne(out, dst + offset_of!(BoneInfo, parent), bone.parent);
            write_vec3_ne(out, dst + offset_of!(BoneInfo, translate), bone.translate);
            for k in 0..4 {
                write_f32_ne(
                    out,
                    dst + offset_of!(BoneInfo, rotate) + k * 4,
                    bone.rotate[k],
                );
            }
            write_vec3_ne(out, dst + offset_of!(BoneInfo, scale), bone.scale);
        }

        // bindpose array (rest-pose world transform per bone)
        let bindpose_base = layout.bindpose_off as usize;
        let bonepose_sz = size_of::<BonePose>();
        for (b, mat) in rest_world.iter().take(numbones).enumerate() {
            write_mat3x4_ne(out, bindpose_base + b * bonepose_sz, mat);
        }

        // boneposedata array
        let poses_base = layout.boneposedata_off as usize;
        if let Some(poses) = anim_poses {
            for (i, pose) in poses.iter().take(numposes * numbones).enumerate() {
                write_mat3x4_ne(out, poses_base + i * bonepose_sz, &pose.mat);
            }
        } else {
            let ident = identity_mat3x4();
            for b in 0..numbones {
                write_mat3x4_ne(out, poses_base + b * bonepose_sz, &ident);
            }
        }

        // posedata (iqmvert_t array)
        let verts_base = layout.posedata_off as usize;
        let vert_sz = size_of::<IqmVert>();
        for (i, v) in verts.iter().take(numverts).enumerate() {
            let dst = verts_base + i * vert_sz;
            write_vec3_ne(out, dst + offset_of!(IqmVert, xyz), v.xyz);
            for k in 0..4 {
                out[dst + offset_of!(IqmVert, norm) + k] = v.norm[k] as u8;
            }
            write_f32_ne(out, dst + offset_of!(IqmVert, st), v.st[0]);
            write_f32_ne(out, dst + offset_of!(IqmVert, st) + 4, v.st[1]);
            out[dst + offset_of!(IqmVert, weight)..dst + offset_of!(IqmVert, weight) + 4]
                .copy_from_slice(&v.weight);
            out[dst + offset_of!(IqmVert, idx)..dst + offset_of!(IqmVert, idx) + 4]
                .copy_from_slice(&v.idx);
        }

        // triangledata (u16 indices)
        let tri_base = layout.tridata_off as usize;
        for (t, &idx) in tris.iter().take(numtris * 3).enumerate() {
            write_u16_ne(out, tri_base + t * 2, idx as u16);
        }
    }
}

struct LoadedAnim {
    numframes: i32,
    framerate: f32,
    poses: CSlice<BonePose>,
    bounds: core_md5::AnimBounds,
}

fn load_anim(
    meshname: &[u8],
    bones: &[BoneInfo],
    inv_rest: &[[f32; 12]],
) -> Option<LoadedAnim> {
    let mut animname = [0u8; core_md5::MAX_QPATH];
    if !core_md5::make_anim_path(meshname, &mut animname) {
        return None;
    }

    // SAFETY: `animname` is NUL-terminated by `make_anim_path`.
    let raw_text = unsafe { FS_LoadMallocFile(animname.as_ptr().cast::<c_char>(), ptr::null_mut()) };
    if raw_text.is_null() {
        return None;
    }
    let _text_guard = MallocBytes(raw_text);

    // SAFETY: `FS_LoadMallocFile` returns a NUL-terminated malloc buffer.
    let anim_cstr = unsafe { CStr::from_ptr(raw_text.cast::<c_char>()) };
    let parsed = parse_anim_alloc(anim_cstr, bones, inv_rest);
    drop(_text_guard);

    if parsed.is_none() {
        // SAFETY: `animname` is NUL-terminated and matches `%s`.
        unsafe {
            CON_Printf(
                PRINT_NORMAL,
                c"MD5: %s failed to parse; using rest pose\n".as_ptr(),
                animname.as_ptr().cast::<c_char>(),
            );
        }
    }
    parsed
}

fn parse_anim_alloc(
    text: &CStr,
    bones: &[BoneInfo],
    inv_rest: &[[f32; 12]],
) -> Option<LoadedAnim> {
    let header = core_md5::parse_anim_header(text, bones.len() as i32)?;
    let nj = header.numjoints as usize;
    let nf = header.numframes as usize;
    let nc = header.numcomps as usize;

    // SAFETY: all six types are POD structs/primitives where all-zero bits are valid.
    let (mut chan, mut basepos, mut baserot, mut world, mut comps, mut poses) = unsafe {
        let c = CSlice::<core_md5::Md5Channel>::calloc(nj);
        let bp = CSlice::<f32>::calloc(nj * 3);
        let br = CSlice::<f32>::calloc(nj * 4);
        let w = CSlice::<[f32; 12]>::calloc(nj);
        let co = CSlice::<f32>::calloc(nc);
        let po = CSlice::<BonePose>::calloc(nf * bones.len());
        (c?, bp?, br?, w?, co?, po?)
    };

    let bounds = core_md5::parse_anim_body(
        text,
        &header,
        bones,
        inv_rest,
        chan.as_mut_slice(),
        basepos.as_mut_slice(),
        baserot.as_mut_slice(),
        world.as_mut_slice(),
        comps.as_mut_slice(),
        poses.as_mut_slice(),
    )?;

    Some(LoadedAnim {
        numframes: header.numframes,
        framerate: header.framerate as f32,
        poses,
        bounds,
    })
}

/// # Safety
/// `name` must be null or a valid NUL-terminated C string. `buffer` must be null
/// or a valid NUL-terminated C string containing `.md5mesh` text that remains
/// immutable for the duration of this call (matching C `md5mesh.c`, `size` is
/// ignored because engine callers pass a nominal ceiling over a NUL-terminated
/// file buffer). `out_mins` and `out_maxs` must each be null or aligned and
/// writable for three `f32` components. Must be called on the client main thread
/// where `FS_LoadMallocFile`, `Hunk_Alloc`, `Mod_LoadMeshSkin`, and `CON_Printf`
/// are serialized.
#[no_mangle]
pub unsafe extern "C" fn MD5_LoadMesh(
    name: *const c_char,
    buffer: *const u8,
    _size: c_int,
    out_mins: *mut [f32; 3],
    out_maxs: *mut [f32; 3],
) -> *mut AliasHdr {
    let safe_name = if name.is_null() { c"".as_ptr() } else { name };
    if buffer.is_null() {
        // SAFETY: `safe_name` is a valid NUL-terminated C string.
        unsafe {
            CON_Printf(
                PRINT_DEVEL,
                c"MD5_LoadMesh: parse failed for %s\n".as_ptr(),
                safe_name,
            );
        }
        return ptr::null_mut();
    }

    // SAFETY: all five scratch element types are POD where all-zero bits are valid.
    let (mut bones, mut verts, mut tris, mut wfirst, mut wcount) = unsafe {
        let b = CSlice::<BoneInfo>::calloc(core_md5::MD5_MAX_BONES as usize);
        let v = CSlice::<IqmVert>::calloc(core_md5::MD5_MAX_VERTS as usize);
        let t = CSlice::<i32>::calloc((core_md5::MD5_MAX_TRIANGLES * 3) as usize);
        let wf = CSlice::<i32>::calloc(core_md5::MD5_MAX_VERTS as usize);
        let wc = CSlice::<i32>::calloc(core_md5::MD5_MAX_VERTS as usize);
        match (b, v, t, wf, wc) {
            (Some(b), Some(v), Some(t), Some(wf), Some(wc)) => (b, v, t, wf, wc),
            _ => return ptr::null_mut(),
        }
    };

    // SAFETY: caller guarantees `buffer` is a valid NUL-terminated C string.
    let text = unsafe { CStr::from_ptr(buffer.cast::<c_char>()) };
    let mut shader = [0u8; core_md5::MAX_QPATH];

    let Some(geom) = core_md5::parse_mesh_geom(
        text,
        bones.as_mut_slice(),
        verts.as_mut_slice(),
        wfirst.as_mut_slice(),
        wcount.as_mut_slice(),
        tris.as_mut_slice(),
        &mut shader,
    ) else {
        // SAFETY: `safe_name` is a valid NUL-terminated C string.
        unsafe {
            CON_Printf(
                PRINT_DEVEL,
                c"MD5_LoadMesh: parse failed for %s\n".as_ptr(),
                safe_name,
            );
        }
        return ptr::null_mut();
    };

    let Some(mut wpool) =
        CSlice::<core_md5::Md5Weight>::malloc_filled(geom.file_numweights as usize, core_md5::Md5Weight::UNINIT)
    else {
        // SAFETY: `safe_name` is a valid NUL-terminated C string.
        unsafe {
            CON_Printf(
                PRINT_DEVEL,
                c"MD5_LoadMesh: parse failed for %s\n".as_ptr(),
                safe_name,
            );
        }
        return ptr::null_mut();
    };

    if !core_md5::parse_mesh_weights(text, geom.weights_cursor, geom.numbones, wpool.as_mut_slice())
    {
        // SAFETY: `safe_name` is a valid NUL-terminated C string.
        unsafe {
            CON_Printf(
                PRINT_DEVEL,
                c"MD5_LoadMesh: parse failed for %s\n".as_ptr(),
                safe_name,
            );
        }
        return ptr::null_mut();
    }

    let numbones = geom.numbones as usize;
    let numverts = geom.numverts as usize;
    let numtris = geom.numtris as usize;

    // SAFETY: `[f32; 12]` allows all-zero bit patterns.
    let (mut rest_world, mut inv_rest) = unsafe {
        let rw = CSlice::<[f32; 12]>::calloc(numbones);
        let ir = CSlice::<[f32; 12]>::calloc(numbones);
        match (rw, ir) {
            (Some(rw), Some(ir)) => (rw, ir),
            _ => return ptr::null_mut(),
        }
    };

    if let Err((b, parent)) = core_md5::build_rest_poses(
        &bones.as_slice()[..numbones],
        rest_world.as_mut_slice(),
        inv_rest.as_mut_slice(),
    ) {
        // SAFETY: `safe_name` is a valid NUL-terminated C string matching `%s`.
        unsafe {
            CON_Printf(
                PRINT_DEVEL,
                c"MD5_LoadMesh: bad parent index in %s (bone %d parent %d)\n".as_ptr(),
                safe_name,
                b as c_int,
                parent as c_int,
            );
        }
        return ptr::null_mut();
    }

    if !core_md5::bake_rest_vertices(
        &mut verts.as_mut_slice()[..numverts],
        wpool.as_slice(),
        &wfirst.as_slice()[..numverts],
        &wcount.as_slice()[..numverts],
        rest_world.as_slice(),
    ) {
        return ptr::null_mut();
    }

    {
        // SAFETY: `f32` allows all-zero bit patterns.
        let mut acc = unsafe { CSlice::<f32>::calloc(numverts * 3) };
        core_md5::compute_normals(
            &mut verts.as_mut_slice()[..numverts],
            &tris.as_slice()[..numtris * 3],
            acc.as_mut().map(CSlice::as_mut_slice),
        );
    }

    // SAFETY: `safe_name` is a valid NUL-terminated C string.
    let name_bytes = unsafe { CStr::from_ptr(safe_name) }.to_bytes();
    let anim = load_anim(name_bytes, &bones.as_slice()[..numbones], inv_rest.as_slice());

    let (numframes, numposes, frameinterval) = match &anim {
        Some(a) => (a.numframes, a.numframes, 1.0f32 / a.framerate),
        None => (1, 1, 0.1f32),
    };

    let layout = core_md5::compute_hunk_layout(
        geom.numbones,
        geom.numverts,
        geom.numtris,
        numframes,
        numposes,
    );

    // SAFETY: `layout.hunksize` is positive and bounded by format ceilings;
    // `Hunk_Alloc` returns null or a suitably aligned block of `layout.hunksize` bytes.
    let raw = unsafe { Hunk_Alloc(layout.hunksize as c_int) };
    if raw.is_null() {
        return ptr::null_mut();
    }

    {
        // SAFETY: `raw` is a fresh exclusive hunk block of `layout.hunksize` bytes;
        // the mutable slice ends before calling `Mod_LoadMeshSkin`.
        let out_bytes =
            unsafe { slice::from_raw_parts_mut(raw.cast::<u8>(), layout.hunksize as usize) };
        core_md5::emit_mesh_bytes(
            &layout,
            numbones,
            numverts,
            numtris,
            numframes as usize,
            numposes as usize,
            frameinterval,
            bones.as_slice(),
            rest_world.as_slice(),
            verts.as_slice(),
            tris.as_slice(),
            anim.as_ref().map(|a| a.poses.as_slice()),
            out_bytes,
        );
    }

    let ahdr = raw.cast::<AliasHdr>();
    // SAFETY: `ahdr` is fully initialized with no active Rust borrows; `safe_name`
    // and `shader` are NUL-terminated C strings.
    unsafe {
        Mod_LoadMeshSkin(ahdr, safe_name, shader.as_ptr().cast::<c_char>());
    }

    if !out_mins.is_null() && !out_maxs.is_null() {
        let (mins, maxs) = match &anim {
            Some(a) if a.bounds.have_bounds => (a.bounds.mins, a.bounds.maxs),
            _ => ([0.0f32; 3], [0.0f32; 3]),
        };
        // SAFETY: both `out_mins` and `out_maxs` are non-null writable vec3_t pointers;
        // local copies allow safe writes even if the pointers alias.
        unsafe {
            out_mins.write(mins);
            out_maxs.write(maxs);
        }
    }

    // SAFETY: `safe_name` is a valid NUL-terminated C string matching `%s`.
    unsafe {
        CON_Printf(
            PRINT_DEVEL,
            c"MD5_LoadMesh: loaded %s (%d bones, %d verts, %d tris, %d frames)\n".as_ptr(),
            safe_name,
            geom.numbones as c_int,
            geom.numverts as c_int,
            geom.numtris as c_int,
            numframes as c_int,
        );
    }

    ahdr
}
