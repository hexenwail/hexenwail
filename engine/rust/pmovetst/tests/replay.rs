// SPDX-License-Identifier: GPL-2.0-or-later
// Copyright (C) 2026 Hexenwail contributors.

mod native;

use std::fmt::Write;

#[test]
fn frozen() {
    native::replay(include_str!("fixtures/records.txt"), &[
        ("edge", 33), ("walk", 96), ("swim", 96), ("summary", 2),
        ("mixed", 4096 / 32), ("hot", 512 / 32), ("total", 1),
    ]);
}

#[test]
fn geometry() {
    // A +X sweep hits the near face of the Minkowski-expanded box iff
    // its lateral coordinate lies in the half-open Y slab. The collision
    // epsilon backs up the impact by exactly 1/32 world unit.
    let mut input = String::new();
    for x in [64, 128, 193, 255] {
        for r in [1, 8, 17, 32] {
            let bound = r + 16;
            for y in [-bound - 1, -bound, -1, 0, bound - 1, bound, bound + 1] {
                writeln!(input, "{x} {r} {y}").unwrap();
            }
        }
    }
    let result = native::probe(&input);
    assert_eq!(result.lines().count(), 112);
    for (case, line) in input.lines().zip(result.lines()) {
        let mut inputs = case.split_whitespace().map(|v| v.parse::<i32>().unwrap());
        let x = inputs.next().unwrap();
        let bound = inputs.next().unwrap() + 16;
        let y = inputs.next().unwrap();
        let expected = if (-bound..bound).contains(&y) {
            let end = (x - bound) as f32 - 0.03125;
            [1.0, end / 256.0, end, -1.0]
        } else {
            [-1.0, 1.0, 256.0, 0.0]
        };
        // Recursive subdivision rounds each local fraction, whereas the
        // analytic solution crosses the slab in a single step.
        let mut values = line.split_whitespace().map(|v| v.parse::<f32>().unwrap());
        for (want, tolerance) in expected.into_iter().zip([0.0, f32::EPSILON, 0.000031, 0.0]) {
            let got = values.next().unwrap();
            assert!((got - want).abs() <= tolerance, "box probe {case}: {line} vs {expected:?}");
        }
        assert_eq!(values.next(), None);
    }
}
