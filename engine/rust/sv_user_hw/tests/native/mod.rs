// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Hexenwail contributors.
// Each hwsv driver runs the shipping archive in its own process (no_std
// panic handler). Only timings call the C original, never record checks.
use std::{env, process::Command};

fn run(binary: &str, mode: &str) -> String {
    let output = Command::new("timeout")
        .arg("30")
        .arg(env::var_os(binary).expect("use tests/replay.sh"))
        .arg(mode)
        .output()
        .unwrap();
    assert!(output.status.success(), "{binary} {mode}: {}\n{}", output.status,
            String::from_utf8_lossy(&output.stderr));
    String::from_utf8(output.stdout).unwrap()
}

pub fn probe() -> String {
    run("HW_DRIVER", "--probe")
}

pub fn replay(frozen: &str) -> String {
    let actual = run("HW_DRIVER", "--replay");
    for (index, (got, want)) in actual.lines().zip(frozen.lines()).enumerate() {
        assert_eq!(got, want, "fixture mismatch: line {}", index + 1);
    }
    assert_eq!(actual.lines().count(), frozen.lines().count(), "fixture mismatch: record count");
    actual
}

pub fn budget(batches: usize) {
    let mut seconds = [0.0; 2];
    for batch in 0..batches {
        for slot in 0..2 {
            let index = slot ^ (batch % 2);
            let binary = ["HW_ORIGINAL", "HW_DRIVER"][index];
            let time: f64 = run(binary, "--batch").trim().parse().unwrap();
            assert!(time > 0.0);
            seconds[index] += time;
        }
    }
    let [c, rust] = seconds;
    println!("CPU C {c:.6}s Rust {rust:.6}s ({:.3}x; limit 2x)", rust / c);
    assert!(rust <= 2.0 * c);
}
