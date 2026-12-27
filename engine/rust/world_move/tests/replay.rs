// SPDX-License-Identifier: GPL-2.0-or-later
use std::{env, process::Command};

#[test]
fn world_move_records() {
    let variant = env::var("VARIANT").unwrap();
    let expected = match variant.as_str() {
        "h2" => include_str!("fixtures/h2.txt"),
        "hw" => include_str!("fixtures/hw.txt"),
        _ => panic!("unknown variant"),
    };
    let output = Command::new("timeout")
        .args(["-k", "10"])
        .arg(env::var_os("HARNESS_TIMEOUT").unwrap())
        .arg(env::var_os("AREA_RUN").unwrap())
        .output().unwrap();
    eprint!("{}", String::from_utf8_lossy(&output.stderr));
    assert!(output.status.success(), "movement scenarios: {}", output.status);
    let actual = std::str::from_utf8(&output.stdout).unwrap();
    let mut lines = actual.lines();
    let mut triggers = 0;
    let mut worlds = 0;
    for line in expected.lines() {
        if let Some(fatal) = line.strip_prefix("fatal ") {
            // C aborted on this entity. Rust must identify the same stale
            // trigger, rate-limit its warning and still hit the later solid.
            let (index, error) = fatal.split_once(' ').unwrap();
            let index: usize = index.parse().unwrap();
            assert!((1..24).contains(&index));
            if variant == "h2" {
                assert_eq!(error, format!("Sys_Error|Trigger in clipping list (class_{})", 1000 + index));
            } else {
                assert_eq!(error, "SV_Error|Trigger in clipping list");
            }
            assert_eq!(lines.next().unwrap(), format!("recovered {index}"));
            triggers += 1;
        } else {
            assert_eq!(lines.next(), Some(line), "movement record mismatch");
            if line.starts_with("through ") {
                worlds += 10;
                assert!(line.starts_with(&format!("through {worlds} ")));
            }
        }
    }
    assert_eq!(lines.next(), None);
    assert_eq!(worlds, 1500);
    assert!(triggers >= 100);
    let counts = actual.lines().last().unwrap();
    assert_eq!(counts, format!("cases 90000 90000 15000 {triggers} 6000"));
    println!("world_move replay: PASS ({} cases)", 201_000 + triggers);
}
