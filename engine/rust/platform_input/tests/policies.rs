// SPDX-License-Identifier: GPL-2.0-or-later
// Copyright (C) 2026 Hexenwail contributors.
include!(concat!(env!("OUT_DIR"), "/shared_abi.rs"));
#[path = "../../src"]
mod engine {
    pub mod cvar;
    pub mod platform_input;
}
use engine::{cvar, platform_input::*};
use std::mem::{align_of, size_of, MaybeUninit};

#[link(name = "input_desktop", kind = "static")]
extern "C" {
    fn input_start();
    fn input_event(event: *mut Event, size: usize, align: usize, kind: u32, scan: u32, sym: u32, y: f32);
    fn input_pointer(dest: i32, enabled: i32, x: f32, y: f32);
    fn input_sample(x: i16, y: i16, dt: f64, swap: i32, invert: i32, result: *mut f32);
    static mut menu_mouse_x: i32;
    static mut menu_mouse_y: i32;
    static mut menu_mouse_motions: u32;
}

unsafe fn event(kind: u32, scan: u32, sym: u32, y: f32) -> Event {
    let mut e = MaybeUninit::uninit();
    input_event(e.as_mut_ptr(), size_of::<Event>(), align_of::<Event>(), kind, scan, sym, y);
    e.assume_init()
}

unsafe fn keys() {
    // Every letter under every single-letter layout remapping, down and up.
    for scan in 4..=29 {
        for sym in b'a'..=b'z' {
            for (kind, sign) in [(0x300, 1), (0x301, -1)] {
                let mut e = event(kind, scan, sym.into(), 0.);
                assert_eq!(IN_InputEvent(&mut e, 1), sign * (93 + scan as i32));
                assert_eq!(IN_InputEvent(&mut e, 0), sign * i32::from(sym));
            }
        }
    }
    for key in -2..=300 {
        let accepted = if (1..=271).contains(&key) { key } else { 0 };
        assert_eq!(IN_TouchKey(key, 1), accepted);
        assert_eq!(IN_TouchKey(key, 0), -accepted);
    }
}

unsafe fn wheel() {
    // Work in signed eighths of a notch, not SDL's floating WHEEL_DELTA units.
    let mut debt: i32 = 0;
    for n in 0..4096 {
        let delta: i32 = (n * 73 % 315) - 157;
        if delta != 0 && debt.signum() != delta.signum() { debt = 0; }
        debt += delta;
        let pairs = debt.abs() / 8;
        debt = if pairs > 16 { 0 } else { debt % 8 };
        let key = if delta > 0 { 203 } else { 204 };
        let mut e = event(0x403, 0, 0, delta as f32 / 8.);
        for _ in 0..pairs.min(16) {
            assert_eq!(IN_InputEvent(&mut e, 1), key);
            assert_eq!(IN_InputEvent(&mut e, 1), -key);
        }
        assert_eq!(IN_InputEvent(&mut e, 1), 0);
    }
}

unsafe fn pointer() {
    menu_mouse_motions = u32::MAX;
    let mut count = u32::MAX;
    let mut last = (0, 0);
    for dest in [4, 12, 1, 0] { // menu, binding, console, game
        for enabled in [1, 0] {
            let owns = matches!(dest, 4 | 12) && enabled != 0;
            for i in -48..=48 {
                let (x, y) = (i as f32 / 8., i as f32 / -16.);
                input_pointer(dest, enabled, x, y);
                assert_eq!(IN_MenuOwnsPointer(), i32::from(owns));
                assert_eq!(IN_InputEvent(&mut event(0x400, 0, 0, 0.), 0), 0);
                let pixel = (i / 4, -i / 8);
                if owns && pixel != last { count = count.wrapping_add(1); }
                assert_eq!((menu_mouse_x, menu_mouse_y, menu_mouse_motions), (pixel.0, pixel.1, count));
                last = pixel;
            }
        }
    }
}

fn sample(x: i16, y: i16, dt: f64, swap: i32, invert: i32) -> [f32; 4] {
    let mut out = [0.; 4];
    unsafe { input_sample(x, y, dt, swap, invert, out.as_mut_ptr()) };
    out
}

fn sticks() {
    // The two sticks see transposed coordinates. At default settings the
    // normalized view rate and movement must lie on the same radial curve.
    let grid = [i16::MIN, -32113, -19000, -5735, -5734, -1, 0, 1, 5734, 5735, 18000, 32113, i16::MAX];
    for x in grid {
        for y in grid {
            let dt = 1. / 128.;
            let [side, forward, yaw, pitch] = sample(x, y, dt, 0, 0);
            assert_eq!(sample(x, y, dt * 2., 0, 1), [side, forward, yaw * 2., -pitch * 2.]);
            assert_eq!(sample(x, y, dt, 1, 0), sample(y, x, dt, 0, 0));
            let radius = f64::from(x).hypot(f64::from(y)) / 32768.;
            let speed = ((radius - 0.175) / 0.805).clamp(0., 1.).powi(2);
            let sx = f64::from(side) / 225.;
            let sy = -f64::from(forward) / 200.;
            assert!((sx.hypot(sy) - speed).abs() < 1e-6, "stick at {x},{y}");
            assert!((sx - f64::from(pitch) / (130. * dt)).abs() < 1e-6);
            assert!((sy + f64::from(yaw) / (240. * dt)).abs() < 1e-6);
        }
    }
}

// SDL and the client are process-global. The two fixture replays each run
// in a separate executable; keep these state transitions on one thread.
#[test]
fn input_policies() {
    unsafe {
        input_start();
        keys();
        wheel();
        pointer();
    }
    sticks();
}
