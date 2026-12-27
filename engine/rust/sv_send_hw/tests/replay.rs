// SPDX-License-Identifier: GPL-2.0-or-later
// Copyright (C) 2026 Hexenwail contributors.
use std::env;
use std::io::{BufRead, BufReader};
use std::process::{Command, Stdio};

// The PIV timer is advanced only on a frame at least one second overdue.
// The two standalone operations never run the visibility walk.
fn check_piv(op: usize, clocks: &str) {
    let mut fields = clocks.split_ascii_whitespace().map(|n| n.parse::<f64>().unwrap());
    let now = fields.next().unwrap();
    let before = fields.next().unwrap();
    let after = fields.next().unwrap();
    let due = op <= 1 && now - before >= 1.0;
    assert_eq!(after, if due { now + 1.0 } else { before });
}

#[test]
fn replay_send() {
    let cases: usize = env::var("REPLAY_CASES").unwrap().parse().unwrap();
    assert!((1..=10000).contains(&cases));
    let fixture = if env::var("VM_CALLBACKS").as_deref() == Ok("1") {
        include_str!("fixtures/send-vm.txt")
    } else {
        include_str!("fixtures/send.txt")
    };
    let mut child = Command::new("timeout")
        .args(["-k", "10", &env::var("REPLAY_LIMIT").unwrap()])
        .arg(format!("{}/send", env::var("OUT").unwrap()))
        .arg(cases.to_string())
        .stdout(Stdio::piped())
        .spawn()
        .unwrap();
    let mut output = BufReader::new(child.stdout.take().unwrap());
    let mut line = String::new();
    let mut counts = [0; 4];
    let mut total = 0;
    for (i, record) in fixture.lines().enumerate() {
        let mut fields = record.split_ascii_whitespace();
        let seed: usize = fields.next().unwrap().parse().unwrap();
        let op: usize = fields.next().unwrap().parse().unwrap();
        assert_eq!(seed, i);
        if i >= cases {
            continue;
        }
        assert_eq!(op, match seed % 10 {
            0..=5 => 0,
            6..=7 => 1,
            8 => 2,
            _ => 3,
        });
        line.clear();
        assert!(output.read_line(&mut line).unwrap() > 0, "driver stopped before {record}");
        let (actual, detail) = line.trim_end().split_once('@').unwrap();
        if actual != record {
            drop(output);
            let _ = child.wait();
            panic!("frozen mismatch: expected {record}, got {actual}");
        }
        check_piv(op, detail);
        counts[op] += 1;
        total += 1;
    }
    line.clear();
    assert_eq!(output.read_line(&mut line).unwrap(), 0, "extra record: {line}");
    assert!(child.wait().unwrap().success());
    assert_eq!(total, cases);
    if cases == 10000 {
        assert_eq!(counts, [6000, 2000, 1000, 1000]);
    }
    println!("sv_send_hw: {total} frozen records {counts:?}");
}
