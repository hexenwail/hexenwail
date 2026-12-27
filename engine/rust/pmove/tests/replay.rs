// SPDX-License-Identifier: GPL-2.0-or-later
// Copyright (C) 2026 Hexenwail contributors.

#[path = "../../pmovetst/tests/native.rs"]
mod native;

use std::fmt::Write;

#[test]
fn frozen() {
    native::replay(include_str!("fixtures/records.txt"), &[
        ("init", 1), ("cmd", 676), ("walk", 1), ("swim", 1), ("fatal", 1),
    ]);
}

#[test]
fn geometry() {
    // Starting at rest far above the ground, position advances before
    // gravity. The only displacement this frame is the 0.124 nudge.
    let mut input = String::new();
    for ms in 0..=50 {
        for (z, gravity) in [(16, 800), (2048, 400), (64, 0), (127, 1200)] {
            writeln!(input, "{ms} {z} {gravity}").unwrap();
        }
    }
    let result = native::probe(&input);
    assert_eq!(result.lines().count(), 204);
    for (case, line) in input.lines().zip(result.lines()) {
        let mut inputs = case.split_whitespace().map(|v| v.parse::<f64>().unwrap());
        let ms = inputs.next().unwrap();
        let height = inputs.next().unwrap();
        let gravity = inputs.next().unwrap();
        let mut out = line.split_whitespace();
        let z = out.next().unwrap().parse::<f32>().unwrap();
        let vz = out.next().unwrap().parse::<f64>().unwrap();
        assert_eq!(z, (height + 0.124) as f32, "{case}");
        assert!((vz + ms * gravity / 1000.0).abs() < 0.00001, "{case}: {vz}");
        assert!(out.eq(["-1", "0", "0"]), "ground, water or touch at {case}");
    }
}
