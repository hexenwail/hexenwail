// SPDX-License-Identifier: GPL-2.0-or-later
// Copyright (C) 2026 Hexenwail contributors.
use std::path::Path;
use std::process::{Command, Stdio};

include!(concat!(env!("OUT_DIR"), "/shared_abi.rs"));

// Preserve the production module tree, including cl_content's private children.
#[path = "../../src/brush_types.rs"]
pub mod brush_types;
#[path = "../../src/bspx.rs"]
mod bspx;
#[path = "../../src"]
pub mod production {
    pub mod cl_content;
}
use production::cl_content::{HW_MD5Bounds, HW_ModelReload, Reload};

fn run(target: &str) -> String {
    if target.starts_with("core-") {
        eprint!("Rust {target}: ");
    }
    let out = Command::new(Path::new(env!("OUT_DIR")).join(target))
        .stderr(Stdio::inherit())
        .output().unwrap();
    assert!(out.status.success(), "{target}: {}", out.status);
    String::from_utf8(out.stdout).unwrap()
}

fn replay(target: &str, records: &str, floor: usize) {
    let actual = run(target);
    let mut lines = actual.lines();
    for (i, expected) in records.lines().enumerate() {
        assert_eq!(lines.next(), Some(expected), "{target}, record {}", i + 1);
    }
    assert_eq!(lines.next(), None, "{target}: unexpected record");
    assert!(records.lines().count() >= floor, "{target}: truncated fixture");
}

#[test]
fn model_dispatch() {
    for target in ["core-gl", "core-gles"] {
        replay(target, include_str!("fixtures/core-gl.txt"), 694);
    }
    replay("core-software", include_str!("fixtures/core-software.txt"), 566);
}

#[test]
fn alias_renderers() {
    replay("alias-gl", include_str!("fixtures/alias-gl.txt"), 6);
    replay("alias-software", include_str!("fixtures/alias-software.txt"), 6);
}

#[test]
fn brush_renderers() {
    let records = include_str!("fixtures/brush-gl.txt");
    assert_eq!(records.lines().filter(|l| l.starts_with("64 ")).count(), 5);
    assert_eq!(records.lines().filter(|l| l.starts_with("80 ")).count(), 4);
    for target in ["brush-gl", "brush-gles", "brush-software"] {
        replay(target, records, 9);
    }
}

#[test]
fn texture_abi() {
    // Texture always used directed C assertions rather than a second loader.
    run("texture");
}

#[test]
fn reload_policy() {
    for bits in 0..128 {
        let [alias, sprite, hunk, present, unseen, pending, stream] =
            std::array::from_fn(|i| (bits >> i) & 1);
        if alias + sprite > 1 || present + unseen > 1 {
            continue; // mutually exclusive model types and load states
        }
        let expected = match (alias, sprite, hunk) {
            (1, _, 1) if present == 1 => Reload::MeshSkin,
            (_, _, _) if unseen == 1 => Reload::Skip,
            (_, 1, _) => Reload::Sprite,
            (1, _, 0) if pending * stream == 0 => {
                if present == 1 { Reload::ResidentAlias } else { Reload::Alias }
            }
            _ => Reload::Skip,
        };
        let actual = HW_ModelReload(alias, sprite, hunk, present, unseen, pending, stream);
        assert_eq!(actual as i32, expected as i32, "reload flags {bits:07b}");
    }
}

#[test]
fn mesh_envelope() {
    let points = [[-7.0f32, 12.0, 1.0], [8.0, -16.0, 23.0], [3.0, 42.0, -8.0]];
    for offset in 0..4 {
        let mut bytes = [0xa5; 64];
        for (i, p) in points.iter().enumerate() {
            for (j, x) in p.iter().enumerate() {
                let pos = offset + i * 19 + j * 4;
                bytes[pos..pos + 4].copy_from_slice(&x.to_ne_bytes());
            }
        }
        let before = bytes;
        for count in 0..=points.len() {
            for animated in [true, false] {
                let mut lo = if animated { [-25., -2., -1.] } else { [0.; 3] };
                let mut hi = if animated { [6., 5., 38.] } else { [0.; 3] };
                let bounds = [lo, hi];
                let data = if count == 0 { std::ptr::null() } else { bytes[offset..].as_ptr() };
                let valid = unsafe { HW_MD5Bounds(data, count as i32, 19, &mut lo, &mut hi) };
                assert_eq!(valid, i32::from(animated || count > 0));
                if valid == 0 {
                    assert_eq!((lo, hi), ([-16.; 3], [16.; 3]));
                } else {
                    for axis in 0..3 {
                        let coords = points[..count].iter().chain(&bounds[..if animated { 2 } else { 0 }])
                            .map(|p| p[axis]);
                        assert_eq!(lo[axis], coords.clone().reduce(f32::min).unwrap() - 10.);
                        assert_eq!(hi[axis], coords.reduce(f32::max).unwrap() + 10.);
                    }
                }
            }
        }
        assert_eq!(bytes, before);
    }
}

// Direct calls to the production exports in the private reader modules.
extern "C" {
    fn CL_AliasIntervals(data: *const u8, count: i32, out: *mut f32) -> *const std::ffi::c_char;
    fn CL_BrushSamples(w: i32, h: i32, styles: &[u8; 4], offset: i64, samples: std::ffi::c_long) -> i32;
    fn CL_TexturePalette(src: *const u8, dst: *const u8, map: *mut u8);
    fn CL_LightBlend(rgb: *mut u8, white: *const u8, samples: i32);
}

#[test]
fn alias_intervals() {
    for offset in 0..4 {
        for invalid in 0..=4 {
            let mut bytes = [0xa5; 20];
            let mut times = [-1.0; 6];
            for j in 0..4 {
                let value = if invalid == j { 0. } else { (j + 1) as f32 / 8. };
                let pos = offset + j * 4;
                bytes[pos..pos + 4].copy_from_slice(&value.to_le_bytes());
            }
            let before = bytes;
            let err = unsafe { CL_AliasIntervals(bytes[offset..].as_ptr(), 4, times[1..].as_mut_ptr()) };
            assert_eq!(err.is_null(), invalid == 4);
            if !err.is_null() {
                assert_eq!(unsafe { std::ffi::CStr::from_ptr(err) }, c"interval <= 0");
            }
            for (j, &v) in times.iter().enumerate() {
                assert_eq!(v, if (1..=invalid).contains(&j) { j as f32 / 8. } else { -1. });
            }
            assert_eq!(bytes, before);
        }
    }
}

#[test]
fn brush_sample_spans() {
    for n in 0..=4 {
        let mut styles = [3; 4];
        if n < 4 { styles[n] = 255; }
        for w in [1, 3, 256, i32::MAX] {
            for h in [1, 5, 1024, i32::MAX] {
                let len = i128::from(w) * i128::from(h) * n as i128;
                for offset in [-1, 0, 1, 12345, i64::MAX] {
                    for limit in [0, 1, 15, 16, 60, 64, 12345, i32::MAX as i64, i64::MAX] {
                        let fits = offset >= 0 && i128::from(offset) + len <= i128::from(limit);
                        let got = unsafe { CL_BrushSamples(w, h, &styles, offset, limit) };
                        assert_eq!(got, i32::from(fits), "{w}x{h}x{n} {offset}/{limit}");
                    }
                }
            }
        }
    }
}

#[test]
fn texture_palette_and_light() {
    // Deliberately duplicate colours and exclude both transparent keys.
    let src: [[u8; 3]; 256] = std::array::from_fn(|i| [i as u8, (i * 7) as u8, (i * 13) as u8]);
    let dst: [[u8; 3]; 256] = std::array::from_fn(|i| src[(i % 89) * 2]);
    let mut map = [0xa5; 258];
    unsafe { CL_TexturePalette(src.as_ptr().cast(), dst.as_ptr().cast(), map[1..].as_mut_ptr()) };
    assert_eq!((map[0], map[1], map[256], map[257]), (0xa5, 0, 255, 0xa5));
    for i in 1..255 {
        let nearest = (1..255).min_by_key(|&j| {
            (0..3).map(|k| u32::from(src[i][k].abs_diff(dst[j][k])).pow(2)).sum::<u32>()
        }).unwrap();
        assert_eq!(map[i + 1], nearest as u8);
    }
    for level in 0..=255u8 {
        let white = [level; 256];
        let mut pixels: [[u8; 3]; 256] = std::array::from_fn(|i| [i as u8; 3]);
        unsafe { CL_LightBlend(pixels.as_mut_ptr().cast(), white.as_ptr(), 256) };
        for (i, pixel) in pixels.iter().enumerate() {
            let base = i.max(8) as f32;
            let expected = if f32::from(level) >= 1.5 * base {
                (base * (f32::from(level) / base)).ceil() as u8
            } else { base as u8 };
            assert_eq!(*pixel, [expected; 3], "grey {i} white {level}");
        }
    }
}
