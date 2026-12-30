// SPDX-License-Identifier: GPL-2.0-or-later
// BSPX directory and lighting, from engine/h2shared/bspx.h.
// Copyright (C) 2026  Contributors of the uHexen2 project
// Copyright (C) 2026 Hexenwail contributors.
//
// The map remains owned by the caller. As in FTEQW, the directory starts
// four-aligned after the last standard lump and is accepted or dropped whole.
// Unlike FTEQW, never swap the file in place or add offsets in 32 bits.

#![deny(unsafe_op_in_unsafe_fn)]

use core::ffi::{c_char, c_int, c_long, c_void};
use core::mem::MaybeUninit;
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

/// # Safety
/// p must point to four readable bytes at any alignment.
#[no_mangle]
pub unsafe extern "C" fn BSPX_ReadU32(p: *const u8) -> u32 {
    // SAFETY: the four-byte array needs only byte alignment.
    u32::from_le_bytes(unsafe { p.cast::<[u8; 4]>().read() })
}

/// # Safety
/// p must point to two readable bytes at any alignment.
#[no_mangle]
pub unsafe extern "C" fn BSPX_ReadU16(p: *const u8) -> u16 {
    // SAFETY: the two-byte array needs only byte alignment.
    u16::from_le_bytes(unsafe { p.cast::<[u8; 2]>().read() })
}

/// # Safety
/// p must point to four readable bytes at any alignment.
#[no_mangle]
pub unsafe extern "C" fn BSPX_ReadFloat(p: *const u8) -> f32 {
    // SAFETY: the float and integer representations occupy the same four bytes.
    f32::from_bits(unsafe { BSPX_ReadU32(p) })
}

/// # Safety
/// bx is a separate writable directory. A non-null base supplies filesize
/// initialized bytes. For a complete standard header, lumps supplies its
/// numlumps host-order pairs. Keep the file alive and unchanged for lookups.
#[no_mangle]
pub unsafe extern "C" fn BSPX_Setup(
    bx: *mut Directory, base: *const c_void, filesize: c_long, lumps: *const c_int, numlumps: c_int,
) -> Status {
    let file = base.cast::<u8>();
    // SAFETY: C supplies a separate, possibly uninitialized directory slot.
    let slot = unsafe { &mut *bx.cast::<MaybeUninit<Directory>>() };
    // A rejected map must still support empty lookups.
    let bx = slot.write(Directory { base: file, filesize, dir: ptr::null(), numlumps: 0 });
    let size = filesize as i64;
    let end = 4 + 8 * i64::from(numlumps);
    if file.is_null() || numlumps < 0 || end > size {
        return Status::None;
    }
    // SAFETY: the complete header fits the supplied non-null file.
    let bytes = unsafe { slice::from_raw_parts(file, filesize as usize) };
    let pairs: &[[c_int; 2]] = if numlumps == 0 {
        &[]
    } else {
        // SAFETY: the caller has converted the standard pairs to host order.
        unsafe { slice::from_raw_parts(lumps.cast::<[c_int; 2]>(), numlumps as usize) }
    };
    setup(bx, bytes, pairs, end)
}

fn entries(bytes: &[u8]) -> &[Entry] {
    // SAFETY: Entry contains only byte arrays (no padding, alignment one).
    // Ignore trailing bytes that cannot hold a complete record.
    unsafe { slice::from_raw_parts(bytes.as_ptr().cast(), bytes.len() / size_of::<Entry>()) }
}

#[forbid(unsafe_code)]
fn setup(bx: &mut Directory, file: &[u8], lumps: &[[c_int; 2]], mut end: i64) -> Status {
    let size = file.len() as i64;
    for &[offset, len] in lumps {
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
    let header = &file[end as usize..];
    if &header[..4] != b"BSPX" {
        return Status::None;
    }
    let count = u32::from_le_bytes(header[4..8].try_into().unwrap()) as usize;
    let records = entries(&header[8..]);
    let capacity = records.len();
    if count > capacity || count > c_int::MAX as usize {
        return Status::Bad;
    }
    let dir = records.as_ptr();
    for entry in &records[..count] {
        let offset = i64::from(u32::from_le_bytes(entry.offset));
        let len = i64::from(u32::from_le_bytes(entry.length));
        if offset + len > size {
            return Status::Bad;
        }
    }
    bx.dir = dir;
    bx.numlumps = count as c_int;
    Status::Ok
}

struct Index<'a> {
    base: *const u8,
    entries: &'a [Entry],
}

/// # Safety
/// bx is null or a directory from BSPX_Setup. Its file, including the
/// validated directory, must stay live and unchanged for 'a.
unsafe fn index<'a>(bx: *const Directory) -> Index<'a> {
    // SAFETY: a present directory is initialized, even on setup failure.
    let Some(bx) = (unsafe { bx.as_ref() }).filter(|bx| !bx.dir.is_null()) else {
        return Index { base: ptr::null(), entries: &[] };
    };
    // SAFETY: setup checked the record count against the remaining file.
    let entries = unsafe { slice::from_raw_parts(bx.dir, bx.numlumps as usize) };
    Index { base: bx.base, entries }
}

#[forbid(unsafe_code)]
fn find(bx: &Index<'_>, name: &[u8]) -> Option<(*const u8, c_long)> {
    let entries = bx.entries;
    let entry = entries.iter().find(|e| {
        e.name.starts_with(name) && (name.len() == NAME_LEN || e.name[name.len()] == 0)
    })?;
    // An empty first match hides later entries of the same name.
    let size = u32::from_le_bytes(entry.length) as c_long;
    if size == 0 {
        return None;
    }
    Some((bx.base.wrapping_add(u32::from_le_bytes(entry.offset) as usize), size))
}

/// # Safety
/// bx is null or a setup result backed by its unchanged file. name is
/// readable through NUL or 24 bytes. size is a separate writable long.
#[no_mangle]
pub unsafe extern "C" fn BSPX_FindLump(
    bx: *const Directory, name: *const c_char, size: *mut c_long,
) -> *const u8 {
    // Match strncmp: a full-width 24-byte name need not be terminated.
    let mut n = 0;
    while n < NAME_LEN {
        // SAFETY: no previous NUL and n is below the fixed name width.
        if unsafe { *name.add(n) } == 0 { break; }
        n += 1;
    }
    // SAFETY: the bounded scan read every byte in this prefix.
    let key = unsafe { slice::from_raw_parts(name.cast(), n) };
    // SAFETY: the setup result and its file remain valid through lookup.
    let bx = unsafe { index(bx) };
    let (data, len) = find(&bx, key).unwrap_or((ptr::null(), 0));
    // SAFETY: the length slot is writable even on a miss.
    unsafe { size.write(len) };
    data
}

#[forbid(unsafe_code)]
fn lighting(
    bx: &Index<'_>, name: &[u8], stride: c_long, mono: c_long,
) -> (*const u8, c_long) {
    let Some((data, size)) = find(bx, name) else { return (ptr::null(), 0) };
    if size % stride != 0 || (mono > 0 && size / stride != mono) {
        return (ptr::null(), -1);
    }
    (data, size / stride)
}

/// # Safety
/// bx is null or a setup result backed by its unchanged file. rgb is a
/// separate writable pointer slot. Returned bytes borrow that file.
#[no_mangle]
pub unsafe extern "C" fn BSPX_RGBLighting(
    bx: *const Directory, monolen: c_long, rgb: *mut *const u8,
) -> c_long {
    // SAFETY: the directory is backed by the live map.
    let bx = unsafe { index(bx) };
    let (data, samples) = lighting(&bx, b"RGBLIGHTING", 3, monolen);
    // SAFETY: the caller provided a separate pointer slot.
    unsafe { rgb.write(data) };
    samples
}

/// # Safety
/// bx is null or a setup result backed by its unchanged file. packed is a
/// separate writable pointer slot. Returned bytes borrow that file.
#[no_mangle]
pub unsafe extern "C" fn BSPX_PackedLighting(
    bx: *const Directory, monolen: c_long, packed: *mut *const u8,
) -> c_long {
    // SAFETY: the directory is backed by the live map.
    let bx = unsafe { index(bx) };
    let (data, samples) = lighting(&bx, b"LIGHTING_E5BGR9", 4, monolen);
    // SAFETY: the caller provided a separate pointer slot.
    unsafe { packed.write(data) };
    samples
}

// RGB9E5 stores mantissa * 2^(exponent - 24). As in FTE's r_surf.c,
// 1.0 is byte 128. Round to nearest and saturate at the byte boundary.
#[forbid(unsafe_code)]
fn light_byte(m: u32, exponent: u32) -> u8 {
    let v = if exponent < 17 {
        (m + (1 << (16 - exponent))) >> (17 - exponent)
    } else {
        m << (exponent - 17)
    };
    v.min(255) as u8
}

/// # Safety
/// For each of count samples, packed supplies four readable bytes and out
/// supplies one writable byte if mono is nonzero, three otherwise. Writes
/// must not clobber unread samples.
#[no_mangle]
pub unsafe extern "C" fn BSPX_UnpackLighting(
    packed: *const u8, out: *mut u8, count: c_long, mono: c_int,
) {
    for i in 0..count {
        let i = i as usize;
        // SAFETY: i is below count and packed records are four bytes.
        let word = unsafe { BSPX_ReadU32(packed.add(4 * i)) };
        let exponent = word >> 27;
        let rgb = [word & 511, (word >> 9) & 511, (word >> 18) & 511];
        if mono != 0 {
            let [r, g, b] = rgb;
            let value = light_byte(r.max(g).max(b), exponent);
            // SAFETY: mono has one destination byte per sample.
            unsafe { out.add(i).write(value) };
        } else {
            let value = rgb.map(|m| light_byte(m, exponent));
            // SAFETY: color has one destination triplet per sample.
            unsafe { out.cast::<[u8; 3]>().add(i).write(value) };
        }
    }
}

/// # Safety
/// rgb supplies count readable triplets and mono has count writable bytes.
/// Writes must not clobber unread samples.
#[no_mangle]
pub unsafe extern "C" fn BSPX_RGBToMono(rgb: *const u8, mono: *mut u8, count: c_long) {
    for i in 0..count {
        // SAFETY: read the current triplet before reducing it to one byte.
        let [r, g, b] = unsafe { rgb.cast::<[u8; 3]>().add(i as usize).read() };
        // SAFETY: i is below the mono capacity.
        unsafe { mono.add(i as usize).write(r.max(g).max(b)) };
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

/// # Safety
/// bx is null or a setup result backed by its unchanged file. out is a
/// separate writable descriptor. Its pointers borrow the file.
#[no_mangle]
pub unsafe extern "C" fn BSPX_LightmapLumps(
    bx: *const Directory, numfaces: c_long, out: *mut LightmapLumps,
) -> c_int {
    // SAFETY: the setup result and map remain available during validation.
    let bx = unsafe { index(bx) };
    let (lm, mask) = lightmap_lumps(&bx, numfaces);
    // SAFETY: the caller reserved one complete descriptor.
    unsafe { out.write(lm) };
    mask
}

#[forbid(unsafe_code)]
fn lightmap_lumps(bx: &Index<'_>, numfaces: c_long) -> (LightmapLumps, c_int) {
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
    (lm, mask)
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

/// # Safety
/// lm must be the validated descriptor for the still-live file and face
/// must be below the numfaces passed to BSPX_LightmapLumps.
unsafe fn face_lightmap(lm: &LightmapLumps, face: usize, lightofs: c_int) -> FaceLight {
    let mut f = FaceLight { shift: 4, lightofs: i64::from(lightofs), ..FaceLight::default() };
    if !lm.decoupled.is_null() {
        // SAFETY: exact-size validation guarantees a complete 40-byte record.
        let d = unsafe { &*lm.decoupled.cast::<[u8; DECOUPLED_SIZE]>().add(face) };
        f.shift = -1;
        f.size = [u16::from_le_bytes([d[0], d[1]]) as i32, u16::from_le_bytes([d[2], d[3]]) as i32];
        let offset = u32::from_le_bytes(d[4..8].try_into().unwrap());
        f.lightofs = if offset == u32::MAX { -1 } else { i64::from(offset) };
        for (i, row) in f.vecs.iter_mut().enumerate() {
            for (j, component) in row.iter_mut().enumerate() {
                let start = 8 + (i * 4 + j) * 4;
                *component = f32::from_le_bytes(d[start..start + 4].try_into().unwrap());
            }
        }
    } else {
        if !lm.shifts.is_null() {
            // SAFETY: validated LMSHIFT has one byte per face.
            f.shift = i32::from(unsafe { *lm.shifts.add(face) });
        }
        if !lm.offsets.is_null() {
            // SAFETY: validated LMOFFSET has four bytes per face.
            let offset = unsafe { BSPX_ReadU32(lm.offsets.add(face * 4)) };
            f.lightofs = i64::from(offset as i32);
        }
    }
    if !lm.styles.is_null() {
        let per_face = lm.stylesperface as usize;
        let start = face * per_face * lm.stylebytes as usize;
        // SAFETY: the validated style stride is 1..=255 entries of one or
        // two bytes; this face lies entirely within the accepted lump.
        let p = unsafe { slice::from_raw_parts(lm.styles.add(start), per_face * lm.stylebytes as usize) };
        f.hasstyles = 1;
        f.styles = [255; 4];
        for (i, style) in f.styles.iter_mut().take(per_face).enumerate() {
            let value = if lm.stylebytes == 2 {
                u16::from_le_bytes([p[2 * i], p[2 * i + 1]])
            } else {
                u16::from(p[i])
            };
            if value >= 255 {
                break;
            }
            *style = value as u8;
        }
    }
    f
}

/// # Safety
/// lm is the unchanged result for a live map, face is in 0..numfaces
/// used to validate it, and out is a separate writable face descriptor.
#[no_mangle]
pub unsafe extern "C" fn BSPX_FaceLightmap(
    lm: &LightmapLumps, face: c_long, lightofs: c_int, out: *mut FaceLight,
) {
    // SAFETY: the face index belongs to this validated map.
    let result = unsafe { face_lightmap(lm, face as usize, lightofs) };
    // SAFETY: the complete result fits the caller's single slot.
    unsafe { out.write(result) };
}

/// # Safety
/// lm is the unchanged result for a live map, face is in 0..numfaces used
/// to validate it, and non-null data supplies samples bytes. styles is a
/// distinct initialized four-byte in/out list; extents is readable.
#[no_mangle]
pub unsafe extern "C" fn BSPX_MonoSamples(
    lm: &LightmapLumps, face: c_long, lightofs: c_int, styles: &mut [u8; 4], extents: &[c_int; 2],
    data: *mut u8, samples: c_long,
) -> *mut u8 {
    if data.is_null() || extents[0] < 0 || extents[1] < 0 {
        return ptr::null_mut();
    }
    let face = face as usize;
    let replacement = if lm.decoupled.is_null() && (!lm.offsets.is_null() || !lm.styles.is_null())
        // SAFETY: an accepted LMSHIFT contains one byte per checked face.
        && (lm.shifts.is_null() || unsafe { *lm.shifts.add(face) } == 4)
    {
        // SAFETY: the face is in range for all validated lumps.
        Some(unsafe { face_lightmap(lm, face, lightofs) })
    } else {
        None
    };
    mono_offset(replacement, lightofs, styles, extents, samples)
        .map_or(ptr::null_mut(), |offset| data.wrapping_add(offset))
}

#[forbid(unsafe_code)]
fn mono_offset(
    replacement: Option<FaceLight>, lightofs: c_int, styles: &mut [u8; 4],
    extents: &[c_int; 2], samples: c_long,
) -> Option<usize> {
    let [w, h] = extents.map(|n| i64::from(n / 16) + 1);
    let fits = |offset: i64, ids: &[u8; 4]| {
        let maps = ids.iter().take_while(|&&id| id != 255).count() as i64;
        maps > 0 && offset >= 0 && offset < samples as i64 && w * h * maps <= samples as i64 - offset
    };
    // Never pair a replacement style list with the original samples on
    // fallback. Decoupled lightmaps also have their own texture axes.
    if let Some(f) = replacement {
        if f.lightofs == -1 {
            return None;
        }
        if fits(f.lightofs, if f.hasstyles != 0 { &f.styles } else { styles }) {
            if f.hasstyles != 0 {
                *styles = f.styles;
            }
            return Some(f.lightofs as usize);
        }
    }
    fits(i64::from(lightofs), styles).then_some(lightofs as usize)
}
