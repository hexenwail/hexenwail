// SPDX-License-Identifier: GPL-2.0-or-later
// Unit and FFI replay tests for mod_placeholder.rs.
// Copyright (C) 2026 Hexenwail contributors.

include!(concat!(env!("OUT_DIR"), "/shared_abi.rs"));

#[path = "../../src/mod_placeholder.rs"]
mod mod_placeholder;

use std::process::Command;

use mod_placeholder::core_synth::{
    placeholder_color, synth_placeholder_mdl, DALIASFRAME_SIZE, DTRIANGLE_SIZE, FRAMETYPE_SIZE,
    MDL_HEADER_SIZE, PH_BUFSIZE, PH_NUMTRIS, PH_NUMVERTS, PH_SKIN_DIM, SKIN_BYTES, SKINTYPE_SIZE,
    STVERT_SIZE, TRIVERTX_SIZE,
};

const WANT_PINK_R: i32 = 159;
const WANT_PINK_G: i32 = 91;
const WANT_PINK_B: i32 = 83;
const WANT_SKIN_BLOCK: usize = 4;
const WANT_HALFSIZE: f32 = 16.0;
const WANT_IDPO: i32 = 0x4F50_4449;
const WANT_ALIAS_VERSION: i32 = 6;

#[no_mangle]
pub static mut host_basepal: *mut u8 = core::ptr::null_mut();

fn read_i32_le(buf: &[u8], off: usize) -> i32 {
    i32::from_le_bytes(buf[off..off + 4].try_into().unwrap())
}

fn read_f32_le(buf: &[u8], off: usize) -> f32 {
    f32::from_le_bytes(buf[off..off + 4].try_into().unwrap())
}

#[test]
fn palette_matching_rules_and_ties() {
    // NULL palette falls back to index 0.
    assert_eq!(placeholder_color(None, WANT_PINK_R, WANT_PINK_G, WANT_PINK_B), 0);
    assert_eq!(placeholder_color(None, 0, 0, 0), 0);

    // Transparent index 255 must be excluded even when it is an exact match.
    let mut pal = [255u8; 256 * 3];
    pal[255 * 3] = WANT_PINK_R as u8;
    pal[255 * 3 + 1] = WANT_PINK_G as u8;
    pal[255 * 3 + 2] = WANT_PINK_B as u8;
    // Index 254 is included and beats all 255-white entries.
    pal[254 * 3] = 140;
    pal[254 * 3 + 1] = 80;
    pal[254 * 3 + 2] = 75;
    assert_eq!(
        placeholder_color(Some(&pal), WANT_PINK_R, WANT_PINK_G, WANT_PINK_B),
        254
    );

    // Exact match at 255 for black is also ignored; ties go to lowest index (0).
    let mut pal_tie = [100u8; 256 * 3];
    pal_tie[255 * 3] = 0;
    pal_tie[255 * 3 + 1] = 0;
    pal_tie[255 * 3 + 2] = 0;
    assert_eq!(placeholder_color(Some(&pal_tie), 0, 0, 0), 0);

    // Ties among non-zero entries select the lower index (strict <).
    pal_tie[17 * 3] = WANT_PINK_R as u8;
    pal_tie[17 * 3 + 1] = WANT_PINK_G as u8;
    pal_tie[17 * 3 + 2] = WANT_PINK_B as u8;
    pal_tie[42 * 3] = WANT_PINK_R as u8;
    pal_tie[42 * 3 + 1] = WANT_PINK_G as u8;
    pal_tie[42 * 3 + 2] = WANT_PINK_B as u8;
    assert_eq!(
        placeholder_color(Some(&pal_tie), WANT_PINK_R, WANT_PINK_G, WANT_PINK_B),
        17
    );

    // Single-component sensitivity verifies R, G, and B channels independently.
    let mut pal_rgb = [0u8; 256 * 3];
    // Entry 1: exact pink
    pal_rgb[3] = WANT_PINK_R as u8;
    pal_rgb[4] = WANT_PINK_G as u8;
    pal_rgb[5] = WANT_PINK_B as u8;
    // Entry 2: R off by -1
    pal_rgb[6] = (WANT_PINK_R - 1) as u8;
    pal_rgb[7] = WANT_PINK_G as u8;
    pal_rgb[8] = WANT_PINK_B as u8;
    // Entry 3: G off by -1
    pal_rgb[9] = WANT_PINK_R as u8;
    pal_rgb[10] = (WANT_PINK_G - 1) as u8;
    pal_rgb[11] = WANT_PINK_B as u8;
    // Entry 4: B off by -1
    pal_rgb[12] = WANT_PINK_R as u8;
    pal_rgb[13] = WANT_PINK_G as u8;
    pal_rgb[14] = (WANT_PINK_B - 1) as u8;
    assert_eq!(
        placeholder_color(Some(&pal_rgb), WANT_PINK_R, WANT_PINK_G, WANT_PINK_B),
        1
    );
}

#[test]
fn mdl_header_skin_and_geometry_layout() {
    assert_eq!(PH_BUFSIZE, 948);

    let mut pal = [128u8; 256 * 3];
    // Black at index 5
    pal[5 * 3] = 0;
    pal[5 * 3 + 1] = 0;
    pal[5 * 3 + 2] = 0;
    // Pink at index 19
    pal[19 * 3] = WANT_PINK_R as u8;
    pal[19 * 3 + 1] = WANT_PINK_G as u8;
    pal[19 * 3 + 2] = WANT_PINK_B as u8;
    // Off-by-one neighbors so any pink constant mutation changes the index
    pal[20 * 3] = (WANT_PINK_R - 1) as u8;
    pal[20 * 3 + 1] = WANT_PINK_G as u8;
    pal[20 * 3 + 2] = WANT_PINK_B as u8;
    pal[21 * 3] = WANT_PINK_R as u8;
    pal[21 * 3 + 1] = (WANT_PINK_G - 1) as u8;
    pal[21 * 3 + 2] = WANT_PINK_B as u8;
    pal[22 * 3] = WANT_PINK_R as u8;
    pal[22 * 3 + 1] = WANT_PINK_G as u8;
    pal[22 * 3 + 2] = (WANT_PINK_B - 1) as u8;

    let mut buf = [0xAAu8; PH_BUFSIZE];
    synth_placeholder_mdl(&mut buf, Some(&pal));

    // Header checks
    assert_eq!(&buf[0..4], b"IDPO");
    assert_eq!(read_i32_le(&buf, 0), WANT_IDPO);
    assert_eq!(read_i32_le(&buf, 4), WANT_ALIAS_VERSION);
    let expected_scale = (WANT_HALFSIZE * 2.0f32) / 255.0f32;
    for c in 0..3 {
        assert_eq!(read_f32_le(&buf, 8 + c * 4).to_bits(), expected_scale.to_bits());
        assert_eq!(read_f32_le(&buf, 20 + c * 4).to_bits(), (-WANT_HALFSIZE).to_bits());
        assert_eq!(read_f32_le(&buf, 36 + c * 4).to_bits(), 0.0f32.to_bits());
    }
    assert_eq!(
        read_f32_le(&buf, 32).to_bits(),
        (WANT_HALFSIZE * 1.7320508f32).to_bits()
    );
    assert_eq!(read_i32_le(&buf, 48), 1);
    assert_eq!(read_i32_le(&buf, 52), PH_SKIN_DIM as i32);
    assert_eq!(read_i32_le(&buf, 56), PH_SKIN_DIM as i32);
    assert_eq!(read_i32_le(&buf, 60), PH_NUMVERTS as i32);
    assert_eq!(read_i32_le(&buf, 64), PH_NUMTRIS as i32);
    assert_eq!(read_i32_le(&buf, 68), 1);
    assert_eq!(read_i32_le(&buf, 72), 0);
    assert_eq!(read_i32_le(&buf, 76), 0);
    assert_eq!(read_f32_le(&buf, 80).to_bits(), 1.0f32.to_bits());

    // Skin type + checker pattern
    let skintype_off = MDL_HEADER_SIZE;
    assert_eq!(read_i32_le(&buf, skintype_off), 0);
    let skin_off = skintype_off + SKINTYPE_SIZE;
    for y in 0..PH_SKIN_DIM {
        for x in 0..PH_SKIN_DIM {
            let odd = ((x / WANT_SKIN_BLOCK) ^ (y / WANT_SKIN_BLOCK)) & 1;
            let want = if odd != 0 { 5u8 } else { 19u8 };
            assert_eq!(buf[skin_off + y * PH_SKIN_DIM + x], want, "texel ({x},{y})");
        }
    }

    // stverts
    let stverts_off = skin_off + SKIN_BYTES;
    let expected_st = [(0, 0), (15, 0), (15, 15), (0, 15)];
    for f in 0..6 {
        for c in 0..4 {
            let off = stverts_off + (f * 4 + c) * STVERT_SIZE;
            assert_eq!(read_i32_le(&buf, off), 0);
            assert_eq!(read_i32_le(&buf, off + 4), expected_st[c].0);
            assert_eq!(read_i32_le(&buf, off + 8), expected_st[c].1);
        }
    }

    // tris
    let tris_off = stverts_off + PH_NUMVERTS * STVERT_SIZE;
    for f in 0..6 {
        let base = (f * 4) as i32;
        let t0 = tris_off + (f * 2) * DTRIANGLE_SIZE;
        assert_eq!(read_i32_le(&buf, t0), 1);
        assert_eq!(read_i32_le(&buf, t0 + 4), base);
        assert_eq!(read_i32_le(&buf, t0 + 8), base + 1);
        assert_eq!(read_i32_le(&buf, t0 + 12), base + 2);

        let t1 = tris_off + (f * 2 + 1) * DTRIANGLE_SIZE;
        assert_eq!(read_i32_le(&buf, t1), 1);
        assert_eq!(read_i32_le(&buf, t1 + 4), base);
        assert_eq!(read_i32_le(&buf, t1 + 8), base + 2);
        assert_eq!(read_i32_le(&buf, t1 + 12), base + 3);
    }

    // frametype + frame header
    let frametype_off = tris_off + PH_NUMTRIS * DTRIANGLE_SIZE;
    assert_eq!(read_i32_le(&buf, frametype_off), 0);
    let frame_off = frametype_off + FRAMETYPE_SIZE;
    assert_eq!(&buf[frame_off..frame_off + 4], &[0, 0, 0, 0]);
    assert_eq!(&buf[frame_off + 4..frame_off + 8], &[255, 255, 255, 0]);
    assert_eq!(
        &buf[frame_off + 8..frame_off + 24],
        b"placeholder\0\0\0\0\0"
    );

    // vertices: check outward normal indices and face corner positions
    let verts_off = frame_off + DALIASFRAME_SIZE;
    assert_eq!(verts_off + PH_NUMVERTS * TRIVERTX_SIZE, PH_BUFSIZE);
    let expected_normals = [52u8, 143, 32, 104, 5, 84];
    let expected_face_verts: [[[u8; 3]; 4]; 6] = [
        // +X
        [[255, 0, 0], [255, 255, 0], [255, 255, 255], [255, 0, 255]],
        // -X
        [[0, 0, 0], [0, 0, 255], [0, 255, 255], [0, 255, 0]],
        // +Y
        [[0, 255, 0], [0, 255, 255], [255, 255, 255], [255, 255, 0]],
        // -Y
        [[0, 0, 0], [255, 0, 0], [255, 0, 255], [0, 0, 255]],
        // +Z
        [[0, 0, 255], [255, 0, 255], [255, 255, 255], [0, 255, 255]],
        // -Z
        [[0, 0, 0], [0, 255, 0], [255, 255, 0], [255, 0, 0]],
    ];
    for f in 0..6 {
        for c in 0..4 {
            let off = verts_off + (f * 4 + c) * TRIVERTX_SIZE;
            assert_eq!(
                &buf[off..off + 3],
                &expected_face_verts[f][c],
                "face {f} corner {c}"
            );
            assert_eq!(buf[off + 3], expected_normals[f], "face {f} normal");
        }
    }
}

#[test]
fn ffi_caching_and_null_palette() {
    if let Ok(case) = std::env::var("MOD_PLACEHOLDER_FFI_CASE") {
        let skin_off = MDL_HEADER_SIZE + SKINTYPE_SIZE;
        match case.as_str() {
            "null_then_cached" => unsafe {
                host_basepal = core::ptr::null_mut();
                let mut sz1: usize = 0;
                let p1 = mod_placeholder::Mod_SynthPlaceholderMDL(&mut sz1) as *const u8;
                assert!(!p1.is_null());
                assert_eq!(sz1, PH_BUFSIZE);
                assert_eq!((p1 as usize) % 4, 0);
                let slice1 = core::slice::from_raw_parts(p1, sz1);
                // With NULL palette, both pink and black resolve to 0.
                assert!(slice1[skin_off..skin_off + SKIN_BYTES].iter().all(|&b| b == 0));

                // Changing host_basepal after first synthesis must not rebuild cached buffer.
                let mut pal = [128u8; 256 * 3];
                pal[19 * 3] = WANT_PINK_R as u8;
                pal[19 * 3 + 1] = WANT_PINK_G as u8;
                pal[19 * 3 + 2] = WANT_PINK_B as u8;
                host_basepal = pal.as_mut_ptr();
                let mut sz2: usize = 0;
                let p2 = mod_placeholder::Mod_SynthPlaceholderMDL(&mut sz2) as *const u8;
                assert_eq!(p2, p1);
                assert_eq!(sz2, PH_BUFSIZE);
                let slice2 = core::slice::from_raw_parts(p2, sz2);
                assert!(slice2[skin_off..skin_off + SKIN_BYTES].iter().all(|&b| b == 0));
            },
            "palette_then_cached" => unsafe {
                let mut pal = [128u8; 256 * 3];
                pal[7 * 3] = 0;
                pal[7 * 3 + 1] = 0;
                pal[7 * 3 + 2] = 0;
                pal[33 * 3] = WANT_PINK_R as u8;
                pal[33 * 3 + 1] = WANT_PINK_G as u8;
                pal[33 * 3 + 2] = WANT_PINK_B as u8;
                host_basepal = pal.as_mut_ptr();

                let mut sz1: usize = 0;
                let p1 = mod_placeholder::Mod_SynthPlaceholderMDL(&mut sz1) as *const u8;
                assert!(!p1.is_null());
                assert_eq!(sz1, PH_BUFSIZE);
                let first = core::slice::from_raw_parts(p1, sz1).to_vec();
                assert_eq!(first[skin_off], 33);
                assert_eq!(first[skin_off + WANT_SKIN_BLOCK], 7);

                // Subsequent call with NULL host_basepal still returns cached image.
                host_basepal = core::ptr::null_mut();
                let mut sz2: usize = 0;
                let p2 = mod_placeholder::Mod_SynthPlaceholderMDL(&mut sz2) as *const u8;
                assert_eq!(p2, p1);
                assert_eq!(sz2, PH_BUFSIZE);
                let second = core::slice::from_raw_parts(p2, sz2);
                assert_eq!(second, first.as_slice());

                // Null size pointer is tolerated safely.
                let p3 = mod_placeholder::Mod_SynthPlaceholderMDL(core::ptr::null_mut()) as *const u8;
                assert_eq!(p3, p1);
            },
            other => panic!("unknown case {other}"),
        }
        return;
    }

    let exe = std::env::current_exe().unwrap();
    for case in ["null_then_cached", "palette_then_cached"] {
        let out = Command::new(&exe)
            .arg("--exact")
            .arg("ffi_caching_and_null_palette")
            .arg("--nocapture")
            .env("MOD_PLACEHOLDER_FFI_CASE", case)
            .output()
            .unwrap();
        assert!(
            out.status.success(),
            "case {case} failed:\nstdout:\n{}\nstderr:\n{}",
            String::from_utf8_lossy(&out.stdout),
            String::from_utf8_lossy(&out.stderr)
        );
    }
}
