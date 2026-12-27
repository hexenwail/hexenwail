// SPDX-License-Identifier: GPL-2.0-or-later
// Copyright (C) 2026 Hexenwail contributors.

// The production archive defines its own panic handler and personality.
// Exercise it in its native C caller process, not a second Rust implementation
// or a recompiled subset with std's runtime. Only the CPU test runs C batches.
use std::io::Write;
use std::process::{Command, Stdio};

fn run(binary: &str, arg: &str, input: &str) -> String {
    let mut child = Command::new("timeout")
        .args(["30", &std::env::var(binary).unwrap(), arg])
        .stdin(Stdio::piped())
        .stdout(Stdio::piped())
        .spawn()
        .unwrap();
    if !input.is_empty() {
        child.stdin.take().unwrap().write_all(input.as_bytes()).unwrap();
    }
    let output = child.wait_with_output().unwrap();
    assert!(output.status.success(), "{binary} {arg}: {}", output.status);
    String::from_utf8(output.stdout).unwrap()
}

pub fn replay(frozen: &str, floors: &[(&str, usize)]) {
    let actual = run("PM_DRIVER", "--replay", "");
    for (i, (got, want)) in actual.lines().zip(frozen.lines()).enumerate() {
        assert_eq!(got, want, "fixture line {}", i + 1);
    }
    assert_eq!(actual.lines().count(), frozen.lines().count());
    for &(kind, count) in floors {
        let observed = actual.lines().filter(|line| line.split_once(' ').unwrap().0 == kind).count();
        assert_eq!(observed, count, "{kind} records");
    }
}

pub fn probe(input: &str) -> String {
    run("PM_DRIVER", "--probe", input)
}

#[test]
fn cpu_budget() {
    let mut seconds = [0.0; 2];
    for batch in 0..4 {
        for slot in 0..2 {
            let index = slot ^ (batch % 2);
            let binary = ["PM_ORIGINAL", "PM_DRIVER"][index];
            let time: f64 = run(binary, "--batch", "").trim().parse().unwrap();
            assert!(time > 0.0);
            seconds[index] += time;
        }
    }
    let [c, rust] = seconds;
    println!("CPU: C {c:.6}s Rust {rust:.6}s ({:.3}x; limit 2x)", rust / c);
    assert!(rust <= 2.0 * c);
}
