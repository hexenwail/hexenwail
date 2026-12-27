// SPDX-License-Identifier: GPL-2.0-or-later
// Copyright (C) 2026 Hexenwail contributors.
use std::env;
use std::io::{BufRead, BufReader};
use std::process::{Command, Stdio};

// A signon packet reserves 100 bytes. A full packet commits its previous
// length only when there is another usable buffer (slot eight is reserved).
fn check_flush(fatal: u32, fields: &str) {
    let mut values = fields.split_ascii_whitespace().map(|n| n.parse::<u32>().unwrap());
    let (slot, used) = (values.next().unwrap(), values.next().unwrap());
    let full = used >= 1300;
    let advance = full && slot < 7;
    assert_eq!(fatal, if full && !advance { 3 } else { 0 });
    assert_eq!(values.next(), Some(slot + u32::from(advance)));
    assert_eq!(values.next(), Some(if advance { 0 } else { used }));
    assert_eq!(values.next(), Some(if advance { used } else { 0 }));
}

#[test]
fn replay_spawn() {
    let cases: usize = env::var("REPLAY_CASES").unwrap().parse().unwrap();
    assert!((1..=3000).contains(&cases));
    let fixture = include_str!("fixtures/spawn.txt");
    let mut child = Command::new("timeout")
        .args(["-k", "10", &env::var("REPLAY_LIMIT").unwrap()])
        .arg(format!("{}/spawn", env::var("OUT").unwrap()))
        .arg(cases.to_string())
        .stdout(Stdio::piped())
        .spawn()
        .unwrap();
    let mut output = BufReader::new(child.stdout.take().unwrap());
    let mut line = String::new();
    let mut counts = [0; 7];
    let mut total = 0;
    for (i, record) in fixture.lines().enumerate() {
        let mut fields = record.split_ascii_whitespace();
        let seed: usize = fields.next().unwrap().parse().unwrap();
        let op: usize = fields.next().unwrap().parse().unwrap();
        let fatal = fields.next().unwrap().parse().unwrap();
        // Two map failures, the 65-leaf map and five baseline boundaries
        // precede the seeded sweep. Direct operations take its first third.
        if i >= 8 && seed > if op == 0 { cases } else { cases / 3 } {
            continue;
        }
        line.clear();
        assert!(output.read_line(&mut line).unwrap() > 0, "driver stopped before {record}");
        let (actual, detail) = line.trim_end().split_once('@').unwrap();
        if actual != record {
            drop(output);
            let _ = child.wait();
            panic!("frozen mismatch: expected {record}, got {actual}");
        }
        if op == 2 {
            check_flush(fatal, detail);
        }
        counts[op] += 1;
        total += 1;
    }
    line.clear();
    assert_eq!(output.read_line(&mut line).unwrap(), 0, "extra record: {line}");
    assert!(child.wait().unwrap().success());
    let n = cases / 3;
    assert_eq!(counts, [cases + 2, n, n, n, n, n + 1, n + 5]);
    println!("sv_spawn_hw: {total} frozen records {counts:?}");
}
