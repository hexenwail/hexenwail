// SPDX-License-Identifier: GPL-2.0-or-later
use std::io::{BufRead, BufReader};
use std::process::{Command, Stdio};

fn driver() -> Command {
    let mut cmd = Command::new("timeout");
    cmd.args(["-k", "10"])
        .arg(std::env::var("HARNESS_TIMEOUT").unwrap_or_else(|_| "900".into()))
        .arg(std::env::var_os("EFFECT_DRIVER").unwrap());
    cmd
}

#[test]
fn slot_expiry() {
    let result = driver().arg("--slots").output().unwrap();
    assert!(
        result.status.success(),
        "{}",
        String::from_utf8_lossy(&result.stderr)
    );
    let text = String::from_utf8(result.stdout).unwrap();
    let mut lines = text.lines();
    for slot in 0..256 {
        for kind in 0..8 {
            // +0, -0, NaN and positive infinity never expire. The deadline
            // itself is inclusive. Otherwise the next slot is empty, unless
            // we are testing the very last one.
            let chosen = if (4..=6).contains(&kind) {
                slot
            } else {
                slot + 1
            };
            let expected = if chosen == 256 {
                format!("{slot} {kind} 0 -1 0")
            } else {
                format!("{slot} {kind} 1 {chosen} 9")
            };
            assert_eq!(lines.next(), Some(expected.as_str()));
        }
    }
    assert!(lines.next().is_none());
}

#[test]
fn effects() {
    let records = include_str!("fixtures/effects.txt");
    let seeds = std::env::var("MUTANT_SEEDS").map_or(3000, |s| s.parse::<usize>().unwrap());
    assert!(seeds > 0 && seeds <= 3000 && seeds % 50 == 0);
    let mut expected = records.lines();
    let mut child = driver()
        .arg(seeds.to_string())
        .stdout(Stdio::piped())
        .spawn()
        .unwrap();
    let mut random = 0;
    let mut sweep = 0;
    let mut baseline = None;
    let mut seconds = None;
    let mut lines = BufReader::new(child.stdout.take().unwrap()).lines();
    for line in lines.by_ref() {
        let line = line.unwrap();
        if line.starts_with("block ") {
            let want = expected.next();
            if want != Some(line.as_str()) {
                // Closing stdout stops a mutant at its first divergent block.
                drop(lines);
                child.wait().unwrap();
                panic!("effect mismatch: expected {want:?}, got {line}");
            }
            let fields: Vec<_> = line.split_whitespace().collect();
            let num = |i: usize| fields[i].parse::<usize>().unwrap();
            match fields[1] {
                "sweep" => {
                    sweep += 1;
                    assert_eq!(num(3), 128 * sweep);
                }
                "directed" => {
                    assert!(num(3) >= 9327 && num(4) >= 5900 && num(5) >= 9);
                    baseline = Some(num(3));
                }
                "random" => {
                    random += 50;
                    assert_eq!(num(2), random);
                    assert_eq!(num(3), baseline.unwrap() + random * 6);
                }
                _ => panic!("unknown block"),
            }
        } else if let Some(value) = line.strip_prefix("seconds ") {
            seconds = Some(value.parse::<f64>().unwrap());
        }
    }
    assert!(child.wait().unwrap().success(), "driver failed");
    assert!(sweep >= 60);
    assert_eq!(random, seeds);
    if seeds == 3000 {
        assert!(expected.next().is_none());
    }
    if let Ok(timing) = std::env::var("EFFECT_BASELINE") {
        let c = timing.parse::<f64>().unwrap();
        let rust = seconds.unwrap();
        println!("H2 effects CPU: {rust}s Rust vs {c}s C");
        assert!(c > 0. && rust > 0. && rust <= 2. * c);
    }
}
