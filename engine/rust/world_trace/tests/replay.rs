// SPDX-License-Identifier: GPL-2.0-or-later
// Copyright (C) 2026 Hexenwail contributors.
// The native driver links the release engine archive, not the C oracle.
use std::env;
use std::process::Command;

fn driver(args: &[&str]) -> String {
    let out = Command::new("timeout")
        .args(["-k", "10"])
        .arg(env::var("HARNESS_TIMEOUT").unwrap())
        .arg(env::var_os("WORLD_DRIVER").expect("use tests/replay.sh"))
        .args(args)
        .output()
        .unwrap();
    eprint!("{}", String::from_utf8_lossy(&out.stderr));
    assert!(out.status.success(), "native driver: {}", out.status);
    String::from_utf8(out.stdout).unwrap()
}

#[test]
fn world_trace_records() {
    let fixture = match env::var("VARIANT").unwrap().as_str() {
        "h2" => include_str!("fixtures/h2.txt"),
        "hw" => include_str!("fixtures/hw.txt"),
        _ => panic!("expected VARIANT=h2 or hw"),
    };
    let output = driver(&[]);
    let mut lines = output.lines();
    let mut hangs = 0;
    for (i, expected) in fixture.lines().enumerate() {
        let actual = lines.next().expect("short trace replay");
        if let Some(head) = expected.strip_suffix(" hung") {
            // Only the IEEE C backup loop may hang. Require a clipped return
            // and the exact developer diagnostic from Rust on those IDs.
            let id = head.strip_prefix("timed ").unwrap();
            let rest = actual.strip_prefix("backup ").expect("missing backup exit");
            assert_eq!(rest.split_once(' ').unwrap().0, id);
            hangs += 1;
        } else {
            assert_eq!(actual, expected, "trace record {}", i + 1);
        }
    }
    assert!(lines.next().is_none());
    assert!(hangs >= 5);
    let counts = output.lines().next_back().unwrap().strip_prefix("counts ").unwrap();
    let mut fields = counts.split_whitespace();
    let calls: [usize; 4] = std::array::from_fn(|_| fields.next().unwrap().parse().unwrap());
    assert!(fields.next().is_none());
    assert_eq!(calls, [204_001, 210_401, 1_200, 800]);
    println!("world_trace replay: PASS ({} cases)", calls.iter().sum::<usize>());
}

#[test]
fn box_grid() {
    let output = driver(&["--grid"]);
    let mut results = output.lines();
    for x in -5..=5 {
        for y in -5..=5 {
            for z in -5..=5 {
                let inside = (-1..2).contains(&x) && (-2..3).contains(&y) && (-3..4).contains(&z);
                let contents = if inside { "-2" } else { "-1" };
                assert_eq!(results.next(), Some(contents), "point {x},{y},{z}");
            }
        }
    }
    assert!(results.next().is_none());
}
