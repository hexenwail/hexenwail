// SPDX-License-Identifier: GPL-2.0-or-later
// BSPX directory and lighting, from engine/h2shared/bspx.h.
// Copyright (C) 2026  Contributors of the uHexen2 project
// Copyright (C) 2026 Hexenwail contributors.
//
// The map remains owned by the caller. As in FTEQW, the directory starts
// four-aligned after the last standard lump and is accepted or dropped whole.
// Unlike FTEQW, never swap the file in place or add offsets in 32 bits.

use core::ffi::{c_char, c_int, c_long, c_void};
use core::{ptr, slice};

const NAME_LEN: usize = 24;

// All fields have byte alignment, even when the map itself is unaligned.
#[repr(C)]
struct Entry {
    name: [u8; NAME_LEN],
    offset: [u8; 4],
    length: [u8; 4],
}

#[repr(C)]
pub struct Directory {
    base: *const u8,
    filesize: c_long,
    dir: *const Entry,
    numlumps: c_int,
}

#[repr(C)]
pub enum Status {
    None,
    Ok,
    Bad,
}

#[no_mangle]
pub unsafe extern "C" fn BSPX_ReadU32(p: *const u8) -> u32 {
    u32::from_le_bytes(p.cast::<[u8; 4]>().read())
}

#[no_mangle]
pub unsafe extern "C" fn BSPX_ReadU16(p: *const u8) -> u16 {
    u16::from_le_bytes(p.cast::<[u8; 2]>().read())
}

#[no_mangle]
pub unsafe extern "C" fn BSPX_ReadFloat(p: *const u8) -> f32 {
    f32::from_bits(BSPX_ReadU32(p))
}

#[no_mangle]
pub unsafe extern "C" fn BSPX_Setup(
    bx: *mut Directory, base: *const c_void, filesize: c_long, lumps: *const c_int, numlumps: c_int,
) -> Status {
    let file = base.cast::<u8>();
    bx.write(Directory { base: file, filesize, dir: ptr::null(), numlumps: 0 });
    let size = filesize as i64;
    let mut end = 4 + 8 * i64::from(numlumps);
    if file.is_null() || numlumps < 0 || end > size {
        return Status::None;
    }
    for i in 0..numlumps as usize {
        let [offset, len] = lumps.cast::<[c_int; 2]>().add(i).read();
        // Empty standard lumps may point anywhere, even beyond the file.
        if len <= 0 {
            continue;
        }
        let next = i64::from(offset) + i64::from(len);
        if offset < 0 || next > size {
            return Status::None;
        }
        end = end.max(next);
    }
    end = (end + 3) & !3;
    if end + 8 > size {
        return Status::None;
    }
    let header = file.add(end as usize);
    if header.cast::<[u8; 4]>().read() != *b"BSPX" {
        return Status::None;
    }
    let count = BSPX_ReadU32(header.add(4)) as usize;
    let capacity = (size - end - 8) as usize / size_of::<Entry>();
    if count > capacity || count > c_int::MAX as usize {
        return Status::Bad;
    }
    let dir = header.add(8).cast::<Entry>();
    for entry in slice::from_raw_parts(dir, count) {
        let offset = i64::from(u32::from_le_bytes(entry.offset));
        let len = i64::from(u32::from_le_bytes(entry.length));
        if offset + len > size {
            return Status::Bad;
        }
    }
    (*bx).dir = dir;
    (*bx).numlumps = count as c_int;
    Status::Ok
}

unsafe fn find(bx: *const Directory, name: &[u8]) -> Option<(*const u8, c_long)> {
    let bx = bx.as_ref()?;
    if bx.dir.is_null() {
        return None;
    }
    let entries = slice::from_raw_parts(bx.dir, bx.numlumps as usize);
    let entry = entries.iter().find(|e| {
        e.name.starts_with(name) && (name.len() == NAME_LEN || e.name[name.len()] == 0)
    })?;
    // An empty first match hides later entries of the same name.
    let size = u32::from_le_bytes(entry.length) as c_long;
    if size == 0 {
        return None;
    }
    Some((bx.base.add(u32::from_le_bytes(entry.offset) as usize), size))
}

#[no_mangle]
pub unsafe extern "C" fn BSPX_FindLump(
    bx: *const Directory, name: *const c_char, size: *mut c_long,
) -> *const u8 {
    // Match strncmp: a full-width 24-byte name need not be terminated.
    let mut n = 0;
    while n < NAME_LEN && *name.add(n) != 0 {
        n += 1;
    }
    let (data, len) = find(bx, slice::from_raw_parts(name.cast(), n)).unwrap_or((ptr::null(), 0));
    size.write(len);
    data
}

unsafe fn lighting(
    bx: *const Directory, name: &[u8], stride: c_long, mono: c_long, out: *mut *const u8,
) -> c_long {
    out.write(ptr::null());
    let Some((data, size)) = find(bx, name) else { return 0 };
    if size % stride != 0 || (mono > 0 && size / stride != mono) {
        return -1;
    }
    out.write(data);
    size / stride
}

#[no_mangle]
pub unsafe extern "C" fn BSPX_RGBLighting(
    bx: *const Directory, monolen: c_long, rgb: *mut *const u8,
) -> c_long {
    lighting(bx, b"RGBLIGHTING", 3, monolen, rgb)
}

#[no_mangle]
pub unsafe extern "C" fn BSPX_PackedLighting(
    bx: *const Directory, monolen: c_long, packed: *mut *const u8,
) -> c_long {
    lighting(bx, b"LIGHTING_E5BGR9", 4, monolen, packed)
}

// RGB9E5 stores mantissa * 2^(exponent - 24). As in FTE's r_surf.c,
// 1.0 is byte 128. Round to nearest and saturate at the byte boundary.
fn light_byte(m: u32, exponent: u32) -> u8 {
    let v = if exponent < 17 {
        (m + (1 << (16 - exponent))) >> (17 - exponent)
    } else {
        m << (exponent - 17)
    };
    v.min(255) as u8
}

#[no_mangle]
pub unsafe extern "C" fn BSPX_UnpackLighting(
    packed: *const u8, out: *mut u8, count: c_long, mono: c_int,
) {
    for i in 0..count {
        let i = i as usize;
        let word = BSPX_ReadU32(packed.add(4 * i));
        let exponent = word >> 27;
        let rgb = [word & 511, (word >> 9) & 511, (word >> 18) & 511];
        if mono != 0 {
            let [r, g, b] = rgb;
            out.add(i).write(light_byte(r.max(g).max(b), exponent));
        } else {
            out.cast::<[u8; 3]>().add(i).write(rgb.map(|m| light_byte(m, exponent)));
        }
    }
}

#[no_mangle]
pub unsafe extern "C" fn BSPX_RGBToMono(rgb: *const u8, mono: *mut u8, count: c_long) {
    for i in 0..count {
        let [r, g, b] = rgb.cast::<[u8; 3]>().add(i as usize).read();
        mono.add(i as usize).write(r.max(g).max(b));
    }
}

const BAD_SHIFT: c_int = 1;
const BAD_OFFSET: c_int = 2;
const BAD_STYLE: c_int = 4;
const BAD_DECOUPLED: c_int = 8;
const DECOUPLED_SIZE: usize = 40;

#[repr(C)]
#[derive(Default)]
pub struct LightmapLumps {
    shifts: *const u8,
    offsets: *const u8,
    styles: *const u8,
    stylebytes: c_int,
    stylesperface: c_int,
    decoupled: *const u8,
}

#[no_mangle]
pub unsafe extern "C" fn BSPX_LightmapLumps(
    bx: *const Directory, numfaces: c_long, out: *mut LightmapLumps,
) -> c_int {
    let mut mask = 0;
    let count = numfaces as i64;
    let mut sized = |name: &[u8], each: i64, flag| {
        let Some((data, size)) = find(bx, name) else { return ptr::null() };
        if count.checked_mul(each) != Some(size as i64) {
            mask |= flag;
            return ptr::null();
        }
        data
    };
    let mut lm = LightmapLumps {
        offsets: sized(b"LMOFFSET", 4, BAD_OFFSET),
        shifts: sized(b"LMSHIFT", 1, BAD_SHIFT),
        decoupled: sized(b"DECOUPLED_LM", DECOUPLED_SIZE as i64, BAD_DECOUPLED),
        ..LightmapLumps::default()
    };
    for (name, bytes) in [(b"LMSTYLE16".as_slice(), 2), (b"LMSTYLE".as_slice(), 1)] {
        let Some((data, size)) = find(bx, name) else { continue };
        let size = size as i64;
        let stride = count.saturating_mul(bytes);
        if stride <= 0 || size % stride != 0 || size / stride > 255 {
            mask |= BAD_STYLE;
            continue;
        }
        lm.styles = data;
        lm.stylebytes = bytes as c_int;
        lm.stylesperface = (size / stride) as c_int;
        break;
    }
    // Offsets and styles describe the grid a malformed LMSHIFT would scale.
    if mask & BAD_SHIFT != 0 {
        lm.offsets = ptr::null();
        lm.styles = ptr::null();
        lm.stylebytes = 0;
        lm.stylesperface = 0;
    }
    out.write(lm);
    mask
}

#[repr(C)]
#[derive(Default)]
pub struct FaceLight {
    pub shift: c_int,
    pub lightofs: i64,
    pub size: [c_int; 2],
    pub vecs: [[f32; 4]; 2],
    pub hasstyles: c_int,
    pub styles: [u8; 4],
}

// The caller supplies a face below the count checked by BSPX_LightmapLumps.
unsafe fn face_lightmap(lm: &LightmapLumps, face: usize, lightofs: c_int) -> FaceLight {
    let mut f = FaceLight { shift: 4, lightofs: i64::from(lightofs), ..FaceLight::default() };
    if !lm.decoupled.is_null() {
        let d = lm.decoupled.add(face * DECOUPLED_SIZE);
        f.shift = -1;
        f.size = [BSPX_ReadU16(d) as i32, BSPX_ReadU16(d.add(2)) as i32];
        let offset = BSPX_ReadU32(d.add(4));
        f.lightofs = if offset == u32::MAX { -1 } else { i64::from(offset) };
        for (i, row) in f.vecs.iter_mut().enumerate() {
            for (j, component) in row.iter_mut().enumerate() {
                *component = BSPX_ReadFloat(d.add(8 + (i * 4 + j) * 4));
            }
        }
    } else {
        if !lm.shifts.is_null() {
            f.shift = i32::from(*lm.shifts.add(face));
        }
        if !lm.offsets.is_null() {
            f.lightofs = i64::from(BSPX_ReadU32(lm.offsets.add(face * 4)) as i32);
        }
    }
    if !lm.styles.is_null() {
        let per_face = lm.stylesperface as usize;
        let p = lm.styles.add(face * per_face * lm.stylebytes as usize);
        f.hasstyles = 1;
        f.styles = [255; 4];
        for (i, style) in f.styles.iter_mut().take(per_face).enumerate() {
            let value = if lm.stylebytes == 2 { BSPX_ReadU16(p.add(2 * i)) } else { u16::from(*p.add(i)) };
            if value >= 255 {
                break;
            }
            *style = value as u8;
        }
    }
    f
}

#[no_mangle]
pub unsafe extern "C" fn BSPX_FaceLightmap(
    lm: &LightmapLumps, face: c_long, lightofs: c_int, out: *mut FaceLight,
) {
    out.write(face_lightmap(lm, face as usize, lightofs));
}

#[no_mangle]
pub unsafe extern "C" fn BSPX_MonoSamples(
    lm: &LightmapLumps, face: c_long, lightofs: c_int, styles: &mut [u8; 4], extents: &[c_int; 2],
    data: *mut u8, samples: c_long,
) -> *mut u8 {
    if data.is_null() || extents[0] < 0 || extents[1] < 0 {
        return ptr::null_mut();
    }
    let [w, h] = extents.map(|n| i64::from(n / 16) + 1);
    let fits = |offset: i64, ids: &[u8; 4]| {
        let maps = ids.iter().take_while(|&&id| id != 255).count() as i64;
        maps > 0 && offset >= 0 && offset < samples as i64 && w * h * maps <= samples as i64 - offset
    };
    // Never pair a replacement style list with the original samples on
    // fallback. Decoupled lightmaps also have their own texture axes.
    let face = face as usize;
    if lm.decoupled.is_null() && (!lm.offsets.is_null() || !lm.styles.is_null())
        && (lm.shifts.is_null() || *lm.shifts.add(face) == 4)
    {
        let f = face_lightmap(lm, face, lightofs);
        if f.lightofs == -1 {
            return ptr::null_mut();
        }
        if fits(f.lightofs, if f.hasstyles != 0 { &f.styles } else { styles }) {
            if f.hasstyles != 0 {
                *styles = f.styles;
            }
            return data.add(f.lightofs as usize);
        }
    }
    if fits(i64::from(lightofs), styles) { data.add(lightofs as usize) } else { ptr::null_mut() }
}
