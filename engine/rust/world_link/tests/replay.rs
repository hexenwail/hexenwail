// SPDX-License-Identifier: GPL-2.0-or-later
use std::{env, process::Command};

#[test]
fn world_link_records() {
    let expected = match env::var("VARIANT").unwrap().as_str() {
        "h2" => include_str!("fixtures/h2.txt"),
        "hw" => include_str!("fixtures/hw.txt"),
        _ => panic!("unknown variant"),
    };
    let mut run = Command::new("timeout");
    run.args(["-k", "10"]).arg(env::var_os("HARNESS_TIMEOUT").unwrap())
        .arg(env::var_os("AREA_RUN").unwrap());
    // Never follow a stale cursor into another node's circular list. Only the
    // C audit can designate undefined walks; Rust doesn't get to add any.
    let mut skipped = 0;
    for line in expected.lines() {
        if let Some(id) = line.strip_prefix("undefined ") {
            run.arg(id.parse::<usize>().unwrap().to_string());
            skipped += 1;
        }
    }
    assert!(skipped <= 400);
    let output = run.output().unwrap();
    eprint!("{}", String::from_utf8_lossy(&output.stderr));
    assert!(output.status.success(), "link scenarios: {}", output.status);
    let actual = std::str::from_utf8(&output.stdout).unwrap();
    let mut lines = actual.lines();
    for line in expected.lines() {
        assert_eq!(lines.next(), Some(line), "area record mismatch");
    }
    assert_eq!(lines.next(), None);
    let mut blocks = actual.lines().filter(|s| s.starts_with("through "));
    for end in (32..=4000).step_by(32) {
        assert!(blocks.next().unwrap().starts_with(&format!("through {end} ")));
    }
    assert_eq!(blocks.next(), None);
    let calls: usize = actual.lines().last().unwrap().strip_prefix("calls ").unwrap().parse().unwrap();
    assert!(calls >= 10_000);
    println!("world_link replay: PASS ({} cases)", 4000 + calls);
}
