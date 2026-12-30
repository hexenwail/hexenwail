// SPDX-License-Identifier: GPL-2.0-or-later
//
// BSP textures and lighting from engine/h2shared/gl_model.c and model.c.
// Copyright (C) 1996-1997  Id Software, Inc.
// Copyright (C) 1997-1998  Raven Software Corp.
// Copyright (C) 2026 Hexenwail contributors.
//
// The map, sidecars and all destinations belong to C. Read the disk bytes
// without alignment assumptions or in-place swapping: several texture slots
// can point at the same miptex. No hunk, FS, diagnostic or renderer calls here.

#![deny(unsafe_op_in_unsafe_fn)]

use core::ffi::{c_int, c_long, c_uint, c_void};
use core::mem::MaybeUninit;
use core::{ptr, slice};
use crate::bspx::{BSPX_PackedLighting, BSPX_RGBLighting, BSPX_RGBToMono, BSPX_UnpackLighting};

fn word(bytes: &[u8], offset: usize) -> u32 {
    u32::from_le_bytes(bytes[offset..offset + 4].try_into().unwrap())
}

// Count and every slot must fit in the lump. No MAX_MAP_TEXTURES limit:
// e.g. SoT's courtyard.bsp has 522. The pointer table is an int-sized hunk.
/// # Safety
/// For len >= 4, data supplies at least four bytes and count is a separate
/// writable integer. len is the lump's actual length.
#[no_mangle]
pub unsafe extern "C" fn CL_TextureCount(data: *const u8, len: c_int, count: *mut c_int) -> c_int {
    if len < 4 {
        return -1;
    }
    // SAFETY: the length check covers this byte-aligned word.
    let n = i32::from_le_bytes(unsafe { data.cast::<[u8; 4]>().read() });
    // SAFETY: the caller needs the count even if the table is malformed.
    unsafe { count.write(n) };
    (n >= 0 && n <= (len - 4) / 4 && n as usize <= i32::MAX as usize / size_of::<*const u8>()) as c_int
}

#[repr(C)]
pub struct Miptex {
    data: *const u8,
    name: [u8; 16],
    width: u32,
    height: u32,
    offsets: [i32; 4],
    pixels: c_int,
    available: c_int,
    repaired: c_int,
    sky: c_int,
    wal: c_int,
}

const BSP_HEADER: usize = 40;
const WAL_HEADER: usize = 64;
const MISSING: c_int = 1;
const OUTSIDE: c_int = 2;
const UNALIGNED: c_int = 3;
const OVERSIZE: c_int = 4;
const BAD_WAL: c_int = 5;
const WAL_VERSION: c_int = 6;

// Both headers end in the same dimensions and four offsets. Keep the full
// 16-byte name for external lookups; the renderer terminates its own copy.
#[forbid(unsafe_code)]
fn decode(bytes: &[u8], header: usize) -> Miptex {
    let wal = header == WAL_HEADER;
    let start = if wal { 8 } else { 0 };
    let name = bytes[start..start + 16].try_into().unwrap();
    Miptex {
        data: bytes[header..].as_ptr(),
        name,
        width: word(bytes, header - 24),
        height: word(bytes, header - 20),
        offsets: [0; 4],
        pixels: 0,
        available: 0,
        repaired: 0,
        sky: bytes.starts_with(b"sky") as c_int,
        wal: wal as c_int,
    }
}

#[forbid(unsafe_code)]
impl Miptex {
    fn layout(&mut self, bytes: &[u8], header: usize) -> c_int {
        let (w, h) = (self.width, self.height);
        if (w | h) & 15 != 0 {
            return UNALIGNED;
        }
        if self.wal == 0 && (w > 16384 || h > 16384) {
            return OVERSIZE;
        }
        // HWAL dimensions are unrestricted u32s, but the file must hold
        // *all* four levels. Check before multiplying the area by 85/64.
        let area = w as u64 * h as u64;
        let available = bytes.len() - header;
        if self.wal != 0 && (area == 0 || area > available as u64 || area / 64 * 85 > available as u64) {
            return UNALIGNED;
        }
        self.pixels = (area / 64 * 85) as i32;
        // Some Q1 compilers truncate the last texture. The hunk supplies
        // zeroes for the missing tail, not bytes from the following lump.
        self.available = available.min(self.pixels as usize) as i32;
        let mut standard = 0;
        for (i, offset) in self.offsets.iter_mut().enumerate() {
            let level = (w >> i) * (h >> i);
            let disk = word(bytes, header - 16 + i * 4);
            if disk > header as u32 + self.pixels as u32 - level {
                *offset = standard;
                self.repaired |= 1 << i;
            } else {
                // Also preserve zero offsets used by external-only BSPs.
                *offset = disk as i32 - header as i32;
            }
            standard += level as i32;
        }
        0
    }
}

// index is a slot from CL_TextureCount. Only OUTSIDE reports a bad offset;
// -1 is the ordinary checkerboard placeholder, not a malformed record.
/// # Safety
/// data is the same live len-byte lump checked by CL_TextureCount, index
/// is in the accepted table, and offset and out are distinct writable slots
/// outside the lump. The returned pixel range borrows that lump.
#[no_mangle]
pub unsafe extern "C" fn CL_TextureRead(
    data: *const u8, len: c_int, index: c_int, offset: *mut c_int, out: *mut Miptex,
) -> c_int {
    // SAFETY: the caller retained the checked table and its source bytes.
    let lump = unsafe { slice::from_raw_parts(data, len as usize) };
    let pos = word(lump, 4 + index as usize * 4) as i32;
    if pos == -1 {
        return MISSING;
    }
    let Some(bytes) = lump.get(pos as usize..).filter(|b| b.len() >= BSP_HEADER) else {
        // SAFETY: offset has space for this diagnostic.
        unsafe { offset.write(pos) };
        return OUTSIDE;
    };
    let mut mip = decode(bytes, BSP_HEADER);
    let status = mip.layout(bytes, BSP_HEADER);
    // SAFETY: out holds one descriptor, even if its layout is invalid.
    unsafe { out.write(mip) };
    status
}

// A failed replacement leaves the validated BSP descriptor intact. Software
// sky initialization is keyed to the original name even for a successful WAL.
/// # Safety
/// data supplies len readable bytes. out is an exclusive initialized BSP
/// descriptor and version a separate writable integer, both outside the
/// file. Keep the WAL alive while using a successful replacement.
#[no_mangle]
pub unsafe extern "C" fn CL_TextureWal(
    data: *const u8, len: c_long, version: *mut c_int, out: *mut Miptex,
) -> c_int {
    if len < WAL_HEADER as c_long || len > i32::MAX as c_long {
        return BAD_WAL;
    }
    // SAFETY: the size check covers the header and bounds the whole file.
    let bytes = unsafe { slice::from_raw_parts(data, len as usize) };
    if !bytes.starts_with(b"HWAL") {
        return BAD_WAL;
    }
    let v = word(bytes, 4) as i32;
    if v != 1 {
        // SAFETY: version is the caller's error output.
        unsafe { version.write(v) };
        return WAL_VERSION;
    }
    let mut mip = decode(bytes, WAL_HEADER);
    let status = mip.layout(bytes, WAL_HEADER);
    if status == 0 {
        // SAFETY: the original BSP descriptor is initialized and exclusive.
        let out = unsafe { &mut *out };
        mip.sky = out.sky;
        *out = mip;
    }
    status
}

// The 8-bit renderer has one palette for world, models and HUD. Do not
// translate to or from the sky/fence keys. First match wins on ties.
/// # Safety
/// src and dst each contain 256 initialized RGB triples. map supplies
/// 256 writable bytes, separate from both palettes.
#[no_mangle]
pub unsafe extern "C" fn CL_TexturePalette(src: *const u8, dst: *const u8, map: *mut u8) {
    // SAFETY: both complete palettes are byte-aligned read-only inputs.
    let (src, dst) = unsafe { (&*src.cast::<[[u8; 3]; 256]>(), &*dst.cast::<[[u8; 3]; 256]>()) };
    // SAFETY: the caller lends a distinct, possibly uninitialized map.
    let map = unsafe { &mut *map.cast::<[MaybeUninit<u8>; 256]>() };
    palette(src, dst, map);
}

#[forbid(unsafe_code)]
fn palette(src: &[[u8; 3]; 256], dst: &[[u8; 3]; 256], map: &mut [MaybeUninit<u8>; 256]) {
    map[0].write(0);
    map[255].write(255);
    for (i, a) in src.iter().enumerate().take(255).skip(1) {
        let mut best = i32::MAX;
        for (j, b) in dst.iter().enumerate().take(255).skip(1) {
            let r = a[0] as i32 - b[0] as i32;
            let g = a[1] as i32 - b[1] as i32;
            let b = a[2] as i32 - b[2] as i32;
            let distance = r * r + g * g + b * b;
            if distance < best {
                map[i].write(j as u8);
                best = distance;
                if best == 0 {
                    break;
                }
            }
        }
    }
}

/// # Safety
/// mip is a successfully decoded descriptor with its file still live.
/// out has mip.available writable bytes disjoint from all inputs. A
/// non-null map for a BSP texture has 256 readable entries.
#[no_mangle]
pub unsafe extern "C" fn CL_TexturePixels(mip: *const Miptex, out: *mut u8, map: *const u8) {
    // SAFETY: C retained the validated descriptor and pixel source.
    let mip = unsafe { &*mip };
    let size = mip.available as usize;
    if map.is_null() || mip.wal != 0 {
        // SAFETY: available excludes any missing tail and fits both ranges.
        unsafe { ptr::copy_nonoverlapping(mip.data, out, size) };
    } else {
        // SAFETY: only the BSP path uses the non-null palette map.
        let map = unsafe { &*map.cast::<[u8; 256]>() };
        // SAFETY: layout bounded available by the file's pixel remainder.
        let pixels = unsafe { slice::from_raw_parts(mip.data, size) };
        for (i, &pixel) in pixels.iter().enumerate() {
            // SAFETY: each available source byte produces one output byte.
            unsafe { out.add(i).write(map[pixel as usize]) };
        }
    }
}

#[repr(C)]
pub struct Frame {
    index: c_int,
    total: c_int,
    min: c_int,
    max: c_int,
    next: c_int,
    alternate: c_int,
}

fn suffix(name: &[u8; 16]) -> &[u8] {
    let tail = &name[2..];
    &tail[..tail.iter().position(|&b| b == 0).unwrap_or(tail.len())]
}

// Both texture_t layouts begin with char name[16]. The caller starts at
// an unsequenced '+' texture and gives us 20 slots for the two cycles.
/// # Safety
/// textures is a nonempty count-entry table. The first entry and each
/// other non-null entry have a readable 16-byte name. out is a separate
/// writable array of 20 frames, not necessarily initialized.
#[no_mangle]
pub unsafe extern "C" fn CL_TextureAnimation(
    textures: *const *const [u8; 16], count: c_int, out: *mut Frame,
) -> c_int {
    // SAFETY: C supplies the remaining table starting at a '+' texture.
    let textures = unsafe { slice::from_raw_parts(textures, count as usize) };
    // SAFETY: the first texture is present and starts with its fixed name.
    let key = suffix(unsafe { &*textures[0] });
    let names = textures.iter().map(|&tex| {
        // SAFETY: every non-null entry starts with a complete name.
        unsafe { tex.as_ref() }
    });
    // SAFETY: cl_texture.h reserves both ten-frame cycles.
    let slots = unsafe { &mut *out.cast::<[MaybeUninit<Frame>; 20]>() };
    animation(key, names, slots)
}

#[forbid(unsafe_code)]
fn animation<'a>(
    key: &[u8], names: impl Iterator<Item = Option<&'a [u8; 16]>>,
    out: &mut [MaybeUninit<Frame>; 20],
) -> c_int {
    let mut frames = [[-1; 10]; 2];
    let mut lengths = [0; 2];
    for (i, name) in names.enumerate() {
        let Some(name) = name else { continue };
        if name[0] != b'+' || suffix(name) != key {
            continue;
        }
        let (cycle, slot) = match name[1].to_ascii_uppercase() {
            n @ b'0'..=b'9' => (0, (n - b'0') as usize),
            n @ b'A'..=b'J' => (1, (n - b'A') as usize),
            _ => return -1,
        };
        frames[cycle][slot] = i as c_int;
        lengths[cycle] = lengths[cycle].max(slot + 1);
    }
    let mut used = 0;
    for (cycle, &len) in lengths.iter().enumerate() {
        for i in 0..len {
            let index = frames[cycle][i];
            if index < 0 {
                return -2 - i as c_int;
            }
            out[used].write(Frame {
                index,
                total: len as i32 * 2,
                min: i as i32 * 2,
                max: (i as i32 + 1) * 2,
                next: frames[cycle][(i + 1) % len],
                alternate: frames[1 - cycle][0],
            });
            used += 1;
        }
    }
    used as c_int
}

#[repr(C)]
pub struct Sidecar {
    status: c_int,
    version: c_int,
    samples: c_long,
}

// Both .lit and deluxemaps are QLIT v1 arrays. A stale sidecar indexes the
// wrong face samples. Only a .lit without a white lump has no reference size.
/// # Safety
/// When the path has priority and size >= 8, data starts with eight
/// readable bytes. size is the actual file size and expected is the
/// engine's nonnegative sample count (zero if unknown).
#[no_mangle]
pub unsafe extern "C" fn CL_LightSidecar(
    data: *const u8, size: c_long, path: c_uint, map_path: c_uint, expected: c_long,
) -> Sidecar {
    let mut result = Sidecar { status: 0, version: 0, samples: 0 };
    if path < map_path {
        result.status = 1;
        return result;
    }
    if size < 8 {
        result.status = 2;
        return result;
    }
    // SAFETY: the sidecar contains the entire byte-aligned header.
    let header = unsafe { slice::from_raw_parts(data, 8) };
    if !header.starts_with(b"QLIT") {
        result.status = 2;
    } else {
        result.version = word(header, 4) as i32;
        if result.version != 1 {
            result.status = 3;
        } else if expected != 0 && (expected as i64).checked_mul(3) != Some((size - 8) as i64) {
            result.status = 4;
        } else {
            result.samples = (size - 8) / 3;
        }
    }
    result
}

#[repr(C)]
pub struct Light {
    data: *const u8,
    samples: c_int,
    bytes: c_int,
    packed: c_int,
    color: c_int,
    blend: c_int,
    bad_rgb: c_int,
    bad_packed: c_int,
}

// The software renderer never replaces white. GL prefers RGB, then packed,
// unless white was requested and the BSP has it. For -novanilla maps both
// renderers can reconstruct the missing white samples from either format.
/// # Safety
/// bx is null or a BSPX_Setup result with its unchanged file still live.
/// mono is the checked white lump length. Use mode zero for software.
/// The chosen lighting bytes borrow the file until CL_LightRead.
#[no_mangle]
pub unsafe extern "C" fn CL_LightPlan(
    bx: *const c_void, mono: c_int, mode: c_int, software: c_int,
) -> Light {
    let mut plan = Light {
        data: ptr::null(), samples: mono, bytes: 0, packed: 0, color: 0, blend: 0,
        bad_rgb: 0, bad_packed: 0,
    };
    if software == 0 || mono == 0 {
        let mut data = ptr::null();
        // SAFETY: bx borrows the loaded map; data is a local pointer slot.
        let mut n = unsafe { BSPX_RGBLighting(bx.cast(), mono as c_long, &mut data) };
        plan.bad_rgb = (n < 0) as c_int;
        if n <= 0 {
            // SAFETY: the same map and slot remain live for the fallback.
            n = unsafe { BSPX_PackedLighting(bx.cast(), mono as c_long, &mut data) };
            plan.bad_packed = (n < 0) as c_int;
            plan.packed = (n > 0) as c_int;
        }
        if n > 0 && (mode != 0 || mono == 0) {
            plan.data = data;
            plan.samples = n as c_int;
            plan.color = (mode != 0) as c_int;
            plan.blend = (mode == 2 && mono != 0) as c_int;
        }
    }
    plan.bytes = if software != 0 { plan.samples } else { plan.samples.checked_mul(3).unwrap_or(-1) };
    plan
}

// gl_coloredlight 2. Round the single-precision product upward, including
// when it lies just above an integer. Rust's float-to-byte cast saturates.
/// # Safety
/// rgb exclusively supplies samples initialized triplets, and white is a
/// disjoint readable array of samples bytes.
#[no_mangle]
pub unsafe extern "C" fn CL_LightBlend(rgb: *mut u8, white: *const u8, samples: c_int) {
    if samples <= 0 { return; }
    // SAFETY: the validated sidecar or RGB plan supplied all these triples.
    let pixels = unsafe { slice::from_raw_parts_mut(rgb.cast::<[u8; 3]>(), samples as usize) };
    // SAFETY: callers blend only after matching the separate white count.
    let white = unsafe { slice::from_raw_parts(white, samples as usize) };
    blend(pixels, white);
}

#[forbid(unsafe_code)]
fn blend(pixels: &mut [[u8; 3]], white: &[u8]) {
    for (pixel, &value) in pixels.iter_mut().zip(white) {
        let [r, g, b] = pixel.map(|v| v.max(8) as f32);
        let mono = match value { 0 => 8, n => n };
        let gain = mono as f32 / ((r + g + b) / 3.0);
        let gain = if gain < 1.5 { 1.0 } else { gain };
        *pixel = [r, g, b].map(|v| {
            let x = v * gain;
            let floor = x as u8;
            floor.saturating_add((x > floor as f32) as u8)
        });
    }
}

// Called after C has allocated plan.bytes. For grey RGB, put reconstructed
// white at the end and expand forwards, reading each byte before overwriting.
/// # Safety
/// plan is the unmodified CL_LightPlan result with nonnegative bytes and
/// its source file live. out supplies plan.bytes writable bytes disjoint
/// from inputs. white supplies plan.samples bytes when copying or blending
/// native white, and may otherwise be null.
#[no_mangle]
pub unsafe extern "C" fn CL_LightRead(plan: *const Light, white: *const u8, out: *mut u8) {
    // SAFETY: C keeps the selected plan and its source live through this call.
    let plan = unsafe { &*plan };
    if plan.samples == 0 { return; }
    let samples = plan.samples as usize;
    let mut source = white;
    if !plan.data.is_null() {
        let dest = if plan.color != 0 { out } else { out.wrapping_add(plan.bytes as usize - samples) };
        if plan.packed != 0 {
            // SAFETY: the packed lump has four bytes per sample; dest
            // has either the full RGB allocation or its mono-sized tail.
            unsafe { BSPX_UnpackLighting(plan.data, dest, samples as c_long, 1 - plan.color) };
        } else if plan.color != 0 {
            // SAFETY: the checked RGB lump exactly fills the separate hunk.
            unsafe { ptr::copy_nonoverlapping(plan.data, dest, samples * 3) };
        } else {
            // SAFETY: the checked RGB count matches the mono destination.
            unsafe { BSPX_RGBToMono(plan.data, dest, samples as c_long); }
        }
        if plan.blend != 0 {
            // SAFETY: blend requires full initialized RGB and matched white.
            unsafe { CL_LightBlend(out, white, plan.samples) };
        }
        if plan.color != 0 || dest == out {
            return;
        }
        source = dest;
    }
    if plan.bytes == plan.samples {
        // SAFETY: software's reconstructed mono already returned above;
        // only the separate native white source reaches this copy.
        unsafe { ptr::copy_nonoverlapping(source, out, samples) };
    } else {
        for i in 0..samples {
            // SAFETY: when source is the output tail, 3*i <= 2*samples+i;
            // reading first keeps even the final overlapping sample intact.
            let value = unsafe { *source.add(i) };
            // SAFETY: the GL plan reserved a full triplet for each sample.
            unsafe { out.cast::<[u8; 3]>().add(i).write([value; 3]) };
        }
    }
}
