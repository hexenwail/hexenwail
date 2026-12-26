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

use core::ffi::{c_int, c_long, c_uint, c_void};
use core::{ptr, slice};

fn word(bytes: &[u8], offset: usize) -> u32 {
    u32::from_le_bytes(bytes[offset..offset + 4].try_into().unwrap())
}

// Count and every slot must fit in the lump. No MAX_MAP_TEXTURES limit:
// e.g. SoT's courtyard.bsp has 522. The pointer table is an int-sized hunk.
#[no_mangle]
pub unsafe extern "C" fn CL_TextureCount(data: *const u8, len: c_int, count: *mut c_int) -> c_int {
    if len < 4 {
        return -1;
    }
    let n = i32::from_le_bytes(ptr::read(data.cast::<[u8; 4]>()));
    count.write(n);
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
#[no_mangle]
pub unsafe extern "C" fn CL_TextureRead(
    data: *const u8, len: c_int, index: c_int, offset: *mut c_int, out: *mut Miptex,
) -> c_int {
    let lump = slice::from_raw_parts(data, len as usize);
    let pos = word(lump, 4 + index as usize * 4) as i32;
    if pos == -1 {
        return MISSING;
    }
    let Some(bytes) = lump.get(pos as usize..).filter(|b| b.len() >= BSP_HEADER) else {
        offset.write(pos);
        return OUTSIDE;
    };
    let mut mip = decode(bytes, BSP_HEADER);
    let status = mip.layout(bytes, BSP_HEADER);
    out.write(mip);
    status
}

// A failed replacement leaves the validated BSP descriptor intact. Software
// sky initialization is keyed to the original name even for a successful WAL.
#[no_mangle]
pub unsafe extern "C" fn CL_TextureWal(
    data: *const u8, len: c_long, version: *mut c_int, out: *mut Miptex,
) -> c_int {
    if len < WAL_HEADER as c_long || len > i32::MAX as c_long {
        return BAD_WAL;
    }
    let bytes = slice::from_raw_parts(data, len as usize);
    if !bytes.starts_with(b"HWAL") {
        return BAD_WAL;
    }
    let v = word(bytes, 4) as i32;
    if v != 1 {
        version.write(v);
        return WAL_VERSION;
    }
    let mut mip = decode(bytes, WAL_HEADER);
    let status = mip.layout(bytes, WAL_HEADER);
    if status == 0 {
        mip.sky = (*out).sky;
        out.write(mip);
    }
    status
}

// The 8-bit renderer has one palette for world, models and HUD. Do not
// translate to or from the sky/fence keys. First match wins on ties.
#[no_mangle]
pub unsafe extern "C" fn CL_TexturePalette(src: *const u8, dst: *const u8, map: *mut u8) {
    let src = &*src.cast::<[[u8; 3]; 256]>();
    let dst = &*dst.cast::<[[u8; 3]; 256]>();
    map.write(0);
    map.add(255).write(255);
    for (i, a) in src.iter().enumerate().take(255).skip(1) {
        let mut best = i32::MAX;
        for (j, b) in dst.iter().enumerate().take(255).skip(1) {
            let r = a[0] as i32 - b[0] as i32;
            let g = a[1] as i32 - b[1] as i32;
            let b = a[2] as i32 - b[2] as i32;
            let distance = r * r + g * g + b * b;
            if distance < best {
                map.add(i).write(j as u8);
                best = distance;
                if best == 0 {
                    break;
                }
            }
        }
    }
}

#[no_mangle]
pub unsafe extern "C" fn CL_TexturePixels(mip: *const Miptex, out: *mut u8, map: *const u8) {
    let mip = &*mip;
    let size = mip.available as usize;
    if map.is_null() || mip.wal != 0 {
        ptr::copy_nonoverlapping(mip.data, out, size);
    } else {
        let map = &*map.cast::<[u8; 256]>();
        for (i, &pixel) in slice::from_raw_parts(mip.data, size).iter().enumerate() {
            out.add(i).write(map[pixel as usize]);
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
#[no_mangle]
pub unsafe extern "C" fn CL_TextureAnimation(
    textures: *const *const [u8; 16], count: c_int, out: *mut Frame,
) -> c_int {
    let textures = slice::from_raw_parts(textures, count as usize);
    let key = suffix(&*textures[0]);
    let mut frames = [[-1; 10]; 2];
    let mut lengths = [0; 2];
    for (i, &tex) in textures.iter().enumerate() {
        let Some(name) = tex.as_ref() else { continue };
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
            out.add(used).write(Frame {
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
#[no_mangle]
pub unsafe extern "C" fn CL_LightSidecar(
    data: *const u8, size: c_long, path: c_uint, map_path: c_uint, expected: c_long,
) -> Sidecar {
    let mut result = Sidecar { status: 0, version: 0, samples: 0 };
    if path < map_path {
        result.status = 1;
    } else if size < 8 || &*data.cast::<[u8; 4]>() != b"QLIT" {
        result.status = 2;
    } else {
        result.version = i32::from_le_bytes(ptr::read(data.add(4).cast::<[u8; 4]>()));
        if result.version != 1 {
            result.status = 3;
        } else if expected != 0 && (size - 8) as i64 != expected as i64 * 3 {
            result.status = 4;
        } else {
            result.samples = (size - 8) / 3;
        }
    }
    result
}

// Shared pure BSPX routines also used by sv_model.c. None allocate, call
// back into the engine, or raise errors. Negative counts flag bad lengths.
extern "C" {
    fn BSPX_RGBLighting(bx: *const c_void, mono: c_long, rgb: *mut *const u8) -> c_long;
    fn BSPX_PackedLighting(bx: *const c_void, mono: c_long, packed: *mut *const u8) -> c_long;
    fn BSPX_RGBToMono(rgb: *const u8, mono: *mut u8, count: c_long);
    fn BSPX_UnpackLighting(data: *const u8, out: *mut u8, count: c_long, mono: c_int);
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
        let mut n = BSPX_RGBLighting(bx, mono as c_long, &mut data);
        plan.bad_rgb = (n < 0) as c_int;
        if n <= 0 {
            n = BSPX_PackedLighting(bx, mono as c_long, &mut data);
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
#[no_mangle]
pub unsafe extern "C" fn CL_LightBlend(rgb: *mut u8, white: *const u8, samples: c_int) {
    for (i, pixel) in slice::from_raw_parts_mut(rgb.cast::<[u8; 3]>(), samples as usize).iter_mut().enumerate() {
        let [r, g, b] = pixel.map(|v| v.max(8) as f32);
        let mono = match *white.add(i) { 0 => 8, n => n };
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
#[no_mangle]
pub unsafe extern "C" fn CL_LightRead(plan: *const Light, white: *const u8, out: *mut u8) {
    let plan = &*plan;
    let samples = plan.samples as usize;
    let mut source = white;
    if !plan.data.is_null() {
        let dest = if plan.color != 0 { out } else { out.add(plan.bytes as usize - samples) };
        if plan.packed != 0 {
            BSPX_UnpackLighting(plan.data, dest, samples as c_long, 1 - plan.color);
        } else if plan.color != 0 {
            ptr::copy_nonoverlapping(plan.data, dest, samples * 3);
        } else {
            BSPX_RGBToMono(plan.data, dest, samples as c_long);
        }
        if plan.blend != 0 {
            CL_LightBlend(out, white, plan.samples);
        }
        if plan.color != 0 || dest == out {
            return;
        }
        source = dest;
    }
    if plan.bytes == plan.samples {
        ptr::copy_nonoverlapping(source, out, samples);
    } else {
        for i in 0..samples {
            out.cast::<[u8; 3]>().add(i).write([*source.add(i); 3]);
        }
    }
}
