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
fn world_hull_records() {
    let fixture = match env::var("VARIANT").unwrap().as_str() {
        "h2" => include_str!("fixtures/h2.txt"),
        "hw" => include_str!("fixtures/hw.txt"),
        _ => panic!("expected VARIANT=h2 or hw"),
    };
    let output = driver(&[]);
    let mut lines = output.lines();
    for (i, expected) in fixture.lines().enumerate() {
        assert_eq!(lines.next(), Some(expected), "hull record {}", i + 1);
    }
    assert!(lines.next().is_none());
    let counts = output.lines().next_back().unwrap().strip_prefix("counts ").unwrap();
    let (calls, fatal) = counts.split_once(' ').unwrap();
    let normal: usize = calls.parse().unwrap();
    let fatal: usize = fatal.parse().unwrap();
    assert_eq!((normal, fatal), (155_280, 300));
    println!("world_hull replay: PASS ({} cases)", normal + fatal);
}

#[test]
fn box_grid() {
    let output = driver(&["--grid"]);
    let mut results = output.lines();
    // An obstacle at x=4 spans [1,9). Test physical overlap in world
    // coordinates, not the representation chosen for the clipping planes.
    for left in 0..=5 {
        for right in 0..=5 {
            for x in -8..=16 {
                let overlap = x + right >= 1 && x - left < 9;
                let contents = if overlap { "-2" } else { "-1" };
                assert_eq!(results.next(), Some(contents), "mover [{},{}]", x - left, x + right);
            }
        }
    }
    assert!(results.next().is_none());
}
