// SPDX-License-Identifier: GPL-2.0-or-later
use std::{ffi::CStr, path::PathBuf, process::Command};

include!(concat!(env!("OUT_DIR"), "/shared_abi.rs"));

#[path = "../../src/platform_web/canvas.rs"]
mod canvas;
#[path = "../../src/platform_web/soft.rs"]
mod soft;
const SDL_INIT_VIDEO: u32 = 0x20;
const SOFTWARE: &str = include_str!("fixtures/software.txt");

// Spawn each failure in its own process. Sys_Error deliberately calls exit(7);
// an assertion or segmentation fault is not an equivalent failure.
#[test]
fn driver_replay() {
    let bin = PathBuf::from(env!("OUT_DIR"));
    for (name, expected, errors) in [
        ("launcher", include_str!("fixtures/launcher.txt"), 0),
        ("native", include_str!("fixtures/native.txt"), 1),
        ("browser", include_str!("fixtures/browser.txt"), 1),
        ("software", SOFTWARE, 8),
    ] {
        let mut actual = String::new();
        for n in 0..=errors {
            let mut child = Command::new(bin.join(name));
            let status = if n == 0 { 0 } else { 7 };
            let case = match (name, n) {
                (_, 0) => "ok".to_owned(),
                ("software", n) => n.to_string(),
                _ => "init-error".to_owned(),
            };
            if n != 0 {
                child.arg(&case);
            }
            let out = child.env("TZ", "UTC").output().unwrap();
            assert_eq!(
                out.status.code(),
                Some(status),
                "{name} {case}: {}",
                String::from_utf8_lossy(&out.stderr)
            );
            actual.push_str(&format!("case {case} {status}\n"));
            actual.push_str(std::str::from_utf8(&out.stdout).unwrap());
        }
        let (prefix, floor) = match name {
            "launcher" => ("ok ", 9),
            "software" => ("mode ", 26),
            _ => ("frame ", 45),
        };
        assert!(expected.lines().filter(|s| s.starts_with(prefix)).count() >= floor);
        let mut lines = actual.lines();
        for (i, line) in expected.lines().enumerate() {
            assert_eq!(lines.next(), Some(line), "{name} line {}", i + 1);
        }
        assert_eq!(lines.next(), None, "{name}");
        assert_eq!(actual.len(), expected.len());
    }
}

#[test]
fn manual_modes() {
    let mut modes = [false; 10];
    for line in SOFTWARE.lines().filter_map(|s| s.strip_prefix("mode ")) {
        if line.starts_with("Auto ") {
            continue;
        }
        let (label, fields) = line.split_once(" 1 Stretch ").unwrap();
        let index = (0..10)
            .find(|&i| {
                let p = soft::Soft_ModeName(i);
                !p.is_null() && unsafe { CStr::from_ptr(p) }.to_bytes() == label.as_bytes()
            })
            .unwrap();
        modes[index as usize] = true;
        let mode = soft::Soft_StepMode(index, 1);
        assert_eq!(mode, index + 1);
        assert_eq!(soft::Soft_StepMode(mode, -1), index);
        let mut dims = fields.split_whitespace();
        let (mut w, mut h, mut a) = (0, 0, 0.0);
        assert_eq!(
            unsafe { soft::Soft_Select(mode, 1, &mut w, &mut h, &mut a) },
            mode - 1
        );
        assert_eq!(w, dims.next().unwrap().parse::<i32>().unwrap());
        assert_eq!(h, dims.next().unwrap().parse::<i32>().unwrap());
        assert_eq!(a, dims.nth(3).unwrap().parse::<f32>().unwrap());
    }
    assert!(modes.into_iter().all(|seen| seen));
    assert_eq!(soft::Soft_StepMode(10, 1), 0);
    for invalid in [i32::MIN, -1, 0, 11, i32::MAX] {
        assert_eq!(soft::Soft_StepMode(invalid, 1), 1);
        assert_eq!(soft::Soft_StepMode(invalid, -1), 10);
    }
}

#[test]
fn pointer_bounds() {
    for width in [1, 319, 800, 1366, 2732, 3840] {
        for height in [1, 240, 512, 1023, 2048] {
            for stretch in [0, 1] {
                let (mut x, mut y, mut w, mut h) = (0, 0, 0, 0);
                unsafe {
                    soft::Soft_PointerRect(
                        width, height, 320, 240, stretch, &mut x, &mut y, &mut w, &mut h,
                    );
                }
                assert!(w > 0 && h > 0 && x >= 0 && y >= 0);
                assert!((0..=1).contains(&(width - w - 2 * x)));
                assert!((0..=1).contains(&(height - h - 2 * y)));
                if stretch == 1 {
                    assert_eq!((w, h), (width, height));
                } else {
                    assert!(w == width || h == height);
                    assert!((3 * w - 4 * h).abs() <= 2);
                }
            }
        }
    }
}
