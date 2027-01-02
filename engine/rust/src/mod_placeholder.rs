// SPDX-License-Identifier: GPL-2.0-or-later
//
// mod_placeholder.rs -- stand-in mesh for a model the gamecode precached and
// the filesystem does not have, translated from engine/h2shared/mod_placeholder.c.
//
// Copyright (C) 2026  Hexenwail contributors
// Copyright (C) 2026 Hexenwail contributors.

#![deny(unsafe_op_in_unsafe_fn)]

use core::ffi::c_void;

#[cfg(all(feature = "engine_storage", feature = "host_tick", not(feature = "h2ded_target")))]
use crate::host_boot::host_basepal;

#[cfg(not(all(feature = "engine_storage", feature = "host_tick", not(feature = "h2ded_target"))))]
extern "C" {
    static host_basepal: *mut u8;
}

#[forbid(unsafe_code)]
pub(crate) mod core_synth {
    // Ironwail's notexture checker colour (Quake/gl_texmgr.c notexture_data).
    pub const PH_PINK_R: i32 = 159;
    pub const PH_PINK_G: i32 = 91;
    pub const PH_PINK_B: i32 = 83;

    pub const PH_SKIN_DIM: usize = 16;
    pub const PH_SKIN_BLOCK: usize = 4;
    pub const PH_NUMVERTS: usize = 24;
    pub const PH_NUMTRIS: usize = 12;
    pub const PH_HALFSIZE: f32 = 16.0;

    // Index 255 is excluded: Hexen II treats it as transparent.
    pub const PH_PALETTE_COLORS: usize = 255;
    pub const PH_PALETTE_BYTES: usize = PH_PALETTE_COLORS * 3;

    // On-disk alias v6 (IDPO) constants from common/genmodel.h.
    pub const IDPOLYHEADER: i32 =
        ((b'O' as i32) << 24) + ((b'P' as i32) << 16) + ((b'D' as i32) << 8) + (b'I' as i32);
    pub const ALIAS_VERSION: i32 = 6;
    pub const ST_SYNC: i32 = 0;
    pub const ALIAS_SKIN_SINGLE: i32 = 0;
    pub const ALIAS_SINGLE: i32 = 0;

    // Exact packed struct sizes matching common/genmodel.h.
    pub const MDL_HEADER_SIZE: usize = 84;
    pub const SKINTYPE_SIZE: usize = 4;
    pub const SKIN_BYTES: usize = PH_SKIN_DIM * PH_SKIN_DIM;
    pub const STVERT_SIZE: usize = 12;
    pub const DTRIANGLE_SIZE: usize = 16;
    pub const FRAMETYPE_SIZE: usize = 4;
    pub const DALIASFRAME_SIZE: usize = 24;
    pub const TRIVERTX_SIZE: usize = 4;

    pub const PH_BUFSIZE: usize = MDL_HEADER_SIZE
        + SKINTYPE_SIZE
        + SKIN_BYTES
        + (PH_NUMVERTS * STVERT_SIZE)
        + (PH_NUMTRIS * DTRIANGLE_SIZE)
        + FRAMETYPE_SIZE
        + DALIASFRAME_SIZE
        + (PH_NUMVERTS * TRIVERTX_SIZE);

    struct FaceSpec {
        origin: [u8; 3],
        u: [u8; 3],
        v: [u8; 3],
        normalindex: u8,
    }

    // Cube faces as (origin, edge u, edge v) in unit coords, ordered so that
    // u cross v is the outward normal. Emitting corners o, o+u, o+u+v, o+v
    // gives front-facing winding without per-face special casing.
    const PH_FACES: [FaceSpec; 6] = [
        FaceSpec { origin: [1, 0, 0], u: [0, 1, 0], v: [0, 0, 1], normalindex: 52 },  // +X
        FaceSpec { origin: [0, 0, 0], u: [0, 0, 1], v: [0, 1, 0], normalindex: 143 }, // -X
        FaceSpec { origin: [0, 1, 0], u: [0, 0, 1], v: [1, 0, 0], normalindex: 32 },  // +Y
        FaceSpec { origin: [0, 0, 0], u: [1, 0, 0], v: [0, 0, 1], normalindex: 104 }, // -Y
        FaceSpec { origin: [0, 0, 1], u: [1, 0, 0], v: [0, 1, 0], normalindex: 5 },   // +Z
        FaceSpec { origin: [0, 0, 0], u: [0, 1, 0], v: [1, 0, 0], normalindex: 84 },  // -Z
    ];

    // Skin texcoords for the four corners emitted per face, in the same order.
    const PH_FACEST: [[i32; 2]; 4] = [
        [0, 0],
        [(PH_SKIN_DIM - 1) as i32, 0],
        [(PH_SKIN_DIM - 1) as i32, (PH_SKIN_DIM - 1) as i32],
        [0, (PH_SKIN_DIM - 1) as i32],
    ];

    #[inline]
    fn write_i32_le(buf: &mut [u8], pos: usize, val: i32) {
        buf[pos..pos + 4].copy_from_slice(&val.to_le_bytes());
    }

    #[inline]
    fn write_f32_le(buf: &mut [u8], pos: usize, val: f32) {
        buf[pos..pos + 4].copy_from_slice(&val.to_le_bytes());
    }

    /// Nearest palette entry to an RGB triplet in indices `0..255` (index 255
    /// is excluded because Hexen II treats it as transparent). Returns `0`
    /// when no palette is available.
    pub fn placeholder_color(pal: Option<&[u8]>, r: i32, g: i32, b: i32) -> u8 {
        let Some(pal) = pal else {
            return 0;
        };
        let mut best: u8 = 0;
        let mut bestdist: i64 = -1;
        let mut i: usize = 0;
        while i < PH_PALETTE_COLORS {
            let dr = pal[i * 3] as i64 - r as i64;
            let dg = pal[i * 3 + 1] as i64 - g as i64;
            let db = pal[i * 3 + 2] as i64 - b as i64;
            let dist = dr * dr + dg * dg + db * db;
            if bestdist < 0 || dist < bestdist {
                bestdist = dist;
                best = i as u8;
            }
            i += 1;
        }
        best
    }

    /// Synthesize the complete little-endian IDPO v6 placeholder cube image
    /// into `buf`.
    pub fn synth_placeholder_mdl(buf: &mut [u8; PH_BUFSIZE], pal: Option<&[u8]>) {
        buf.fill(0);

        let mut p = 0usize;

        // mdl_t header (84 bytes)
        let hdr_off = p;
        p += MDL_HEADER_SIZE;
        write_i32_le(buf, hdr_off, IDPOLYHEADER);
        write_i32_le(buf, hdr_off + 4, ALIAS_VERSION);

        // Byte vertex coords 0..255 map onto -PH_HALFSIZE..+PH_HALFSIZE.
        let scale = (PH_HALFSIZE * 2.0f32) / 255.0f32;
        let origin = -PH_HALFSIZE;
        for c in 0..3 {
            write_f32_le(buf, hdr_off + 8 + c * 4, scale);
            write_f32_le(buf, hdr_off + 20 + c * 4, origin);
            write_f32_le(buf, hdr_off + 36 + c * 4, 0.0f32);
        }
        write_f32_le(buf, hdr_off + 32, PH_HALFSIZE * 1.7320508f32);
        write_i32_le(buf, hdr_off + 48, 1);
        write_i32_le(buf, hdr_off + 52, PH_SKIN_DIM as i32);
        write_i32_le(buf, hdr_off + 56, PH_SKIN_DIM as i32);
        write_i32_le(buf, hdr_off + 60, PH_NUMVERTS as i32);
        write_i32_le(buf, hdr_off + 64, PH_NUMTRIS as i32);
        write_i32_le(buf, hdr_off + 68, 1);
        write_i32_le(buf, hdr_off + 72, ST_SYNC);
        write_i32_le(buf, hdr_off + 76, 0);
        write_f32_le(buf, hdr_off + 80, 1.0f32);

        // daliasskintype_t (4 bytes)
        write_i32_le(buf, p, ALIAS_SKIN_SINGLE);
        p += SKINTYPE_SIZE;

        // Skin texels (16x16)
        let skin_off = p;
        p += SKIN_BYTES;
        let pink = placeholder_color(pal, PH_PINK_R, PH_PINK_G, PH_PINK_B);
        let black = placeholder_color(pal, 0, 0, 0);
        for y in 0..PH_SKIN_DIM {
            for x in 0..PH_SKIN_DIM {
                let odd = ((x / PH_SKIN_BLOCK) ^ (y / PH_SKIN_BLOCK)) & 1;
                buf[skin_off + y * PH_SKIN_DIM + x] = if odd != 0 { black } else { pink };
            }
        }

        // stvert_t[24] (288 bytes)
        let stverts_off = p;
        p += PH_NUMVERTS * STVERT_SIZE;

        // dtriangle_t[12] (192 bytes)
        let tris_off = p;
        p += PH_NUMTRIS * DTRIANGLE_SIZE;

        // daliasframetype_t (4 bytes)
        write_i32_le(buf, p, ALIAS_SINGLE);
        p += FRAMETYPE_SIZE;

        // daliasframe_t (24 bytes): bboxmin (4), bboxmax (4), name[16]
        let frame_off = p;
        p += DALIASFRAME_SIZE;
        for c in 0..3 {
            buf[frame_off + c] = 0;
            buf[frame_off + 4 + c] = 255;
        }
        let frame_name = b"placeholder";
        buf[frame_off + 8..frame_off + 8 + frame_name.len()].copy_from_slice(frame_name);

        // trivertx_t[24] (96 bytes)
        let verts_off = p;
        p += PH_NUMVERTS * TRIVERTX_SIZE;
        debug_assert_eq!(p, PH_BUFSIZE);

        for (f, face) in PH_FACES.iter().enumerate() {
            let base = f * 4;
            for c in 0..4 {
                let n = base + c;
                // corner order o, o+u, o+u+v, o+v
                let su = c == 1 || c == 2;
                let sv = c == 2 || c == 3;

                let v_off = verts_off + n * TRIVERTX_SIZE;
                for axis in 0..3 {
                    let pos = face.origin[axis]
                        + if su { face.u[axis] } else { 0 }
                        + if sv { face.v[axis] } else { 0 };
                    buf[v_off + axis] = if pos != 0 { 255 } else { 0 };
                }
                buf[v_off + 3] = face.normalindex;

                let st_off = stverts_off + n * STVERT_SIZE;
                write_i32_le(buf, st_off, 0);
                write_i32_le(buf, st_off + 4, PH_FACEST[c][0]);
                write_i32_le(buf, st_off + 8, PH_FACEST[c][1]);
            }

            let t0_off = tris_off + (f * 2) * DTRIANGLE_SIZE;
            write_i32_le(buf, t0_off, 1);
            write_i32_le(buf, t0_off + 4, (base + 0) as i32);
            write_i32_le(buf, t0_off + 8, (base + 1) as i32);
            write_i32_le(buf, t0_off + 12, (base + 2) as i32);

            let t1_off = tris_off + (f * 2 + 1) * DTRIANGLE_SIZE;
            write_i32_le(buf, t1_off, 1);
            write_i32_le(buf, t1_off + 4, (base + 0) as i32);
            write_i32_le(buf, t1_off + 8, (base + 2) as i32);
            write_i32_le(buf, t1_off + 12, (base + 3) as i32);
        }
    }
}

#[repr(C, align(4))]
struct AlignedBuf([u8; core_synth::PH_BUFSIZE]);

static mut PH_BUFFER: AlignedBuf = AlignedBuf([0; core_synth::PH_BUFSIZE]);
static mut PH_BUILT: bool = false;

/// # Safety
/// Must be called exclusively on the client main thread without concurrent
/// access to `Mod_SynthPlaceholderMDL`. `size` must be null or aligned and
/// writable for one `usize`. When `host_basepal` is non-null, it must point
/// to at least 765 readable palette bytes (`255 * 3`) that are not mutated
/// during first-call synthesis.
#[no_mangle]
pub unsafe extern "C" fn Mod_SynthPlaceholderMDL(size: *mut usize) -> *mut c_void {
    if !size.is_null() {
        // SAFETY: caller supplies a writable `size_t` slot at `size`.
        unsafe { size.write(core_synth::PH_BUFSIZE) };
    }
    // SAFETY: client main-thread serialization guarantees exclusive access to
    // `PH_BUILT` and `PH_BUFFER` on first synthesis; once built, `PH_BUFFER` is
    // immutable for the rest of the process lifetime and no `&mut` is formed again.
    if unsafe { !PH_BUILT } {
        // SAFETY: `host_basepal` is published on the client main thread and,
        // when non-null, points to a 256-color RGB palette covering the 765
        // opaque bytes read here.
        let pal_ptr = unsafe { host_basepal } as *const u8;
        let pal: Option<&[u8]> = if pal_ptr.is_null() {
            None
        } else {
            // SAFETY: non-null `host_basepal` points to at least 765 readable bytes.
            Some(unsafe { &*pal_ptr.cast::<[u8; core_synth::PH_PALETTE_BYTES]>() })
        };
        // SAFETY: `PH_BUILT` is false, so no caller holds a pointer into `PH_BUFFER` yet.
        unsafe {
            core_synth::synth_placeholder_mdl(&mut (*(&raw mut PH_BUFFER)).0, pal);
            PH_BUILT = true;
        }
    }
    (&raw mut PH_BUFFER).cast::<c_void>()
}
