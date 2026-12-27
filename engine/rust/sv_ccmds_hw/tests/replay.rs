// SPDX-License-Identifier: GPL-2.0-or-later
// Copyright (C) 2026 Hexenwail contributors.
// Run the actual release archive in a fresh C host. Each command callback is
// obtained from Cmd_AddCommand, not reconstructed by name in the test.
use std::env;
use std::fs;
use std::io::{BufRead, BufReader};
use std::path::PathBuf;
use std::process::{Command, Stdio};

const RECORDS: &str = include_str!("fixtures/commands.txt");
const SEEDS: usize = 6000;

// A quit stops dispatch immediately. A heartbeat always forces -9999, and
// no command other than setmaster can change that clock again. The latter
// may abort on a failed address or "none", leaving the old clock intact.
fn check_trace(seed: usize, trace: &str, status: usize) -> u8 {
    let mut lines = trace.trim_end().split('\t');
    let clock: f64 = lines.next().unwrap().strip_prefix("trace ").unwrap().parse().unwrap();
    let mut expected = 123.5;
    let mut quit = false;
    let mut count = 0;
    let mut seen = 0;
    for line in lines {
        let mut words = line.split_ascii_whitespace();
        let command = words.next().unwrap();
        assert!(!quit, "command after quit at {seed}");
        count += 1;
        match command {
            "quit" => {
                quit = true;
                seen |= 1;
            }
            "heartbeat" => {
                expected = -9999.0;
                seen |= 2;
            }
            "setmaster" => {
                // Slots 1..8 must parse. At slot 9 the explicit "none"
                // still wins, but even a bad address would be ignored.
                if words.take(9).enumerate().all(|(index, address)| {
                    address != "none"
                        && (index == 8 || (address != "\"\"" && !address.starts_with("bad")))
                }) {
                    expected = -99999.0;
                }
                seen |= 4;
            }
            _ => {}
        }
    }
    assert!((1..=3).contains(&count), "bad dispatch count at {seed}");
    assert_eq!(status, if quit { 5 } else { 0 }, "quit at {seed}");
    assert_eq!(clock, expected, "heartbeat at {seed}");
    seen
}

#[test]
fn operator_commands() {
    let out = PathBuf::from(env::var_os("OUT").expect("run tests/replay.sh"));
    let seeds: usize = env::var("CCMDS_SEEDS").unwrap().parse().unwrap();
    assert!((1..=SEEDS).contains(&seeds), "choose 1..={SEEDS} frozen seeds");
    let mut child = Command::new("timeout")
        .args(["-k", "10", &env::var("CCMDS_LIMIT").unwrap()])
        .arg(out.join("replay_host"))
        .arg(seeds.to_string())
        .current_dir(&out)
        .stdout(Stdio::piped())
        .spawn()
        .unwrap();
    let mut stream = BufReader::new(child.stdout.take().unwrap());
    let mut line = String::new();
    let mut expected = RECORDS.lines();
    let mut paths = 0u8;
    let mut seen = 0;
    for (kind, count) in [("masters", 1), ("fix", 12), ("restart", 3), ("seed", SEEDS)] {
        for id in 1..=count {
            let frozen = expected.next().expect("truncated commands.txt");
            let mut fields = frozen.split_ascii_whitespace();
            assert_eq!(fields.next(), Some(kind));
            assert_eq!(fields.next().unwrap().parse::<usize>().unwrap(), id);
            if kind == "seed" && id > seeds {
                continue;
            }
            line.clear();
            if stream.read_line(&mut line).unwrap() == 0 {
                panic!("host stopped at {kind} {id}: {}", child.wait().unwrap());
            }
            if line.strip_suffix('\n') != Some(frozen) {
                // Stop at the first wrong seed, including for mutation runs.
                drop(stream);
                let _ = child.wait();
                if kind == "seed" {
                    fs::write(out.join("mismatch"), id.to_string()).unwrap();
                }
                panic!("ccmds record mismatch: expected {frozen}, got {line}");
            }
            if kind == "seed" {
                let status = fields.next().unwrap().parse().unwrap();
                paths |= u8::from_str_radix(fields.next().unwrap(), 16).unwrap();
                if status < 1000 {
                    line.clear();
                    stream.read_line(&mut line).unwrap();
                    seen |= check_trace(id, &line, status);
                }
            }
        }
    }
    assert_eq!(expected.next(), None);
    assert_eq!(paths, 0xff, "not all eight edge paths ran");
    assert_eq!(seen, 7, "missing quit, heartbeat or setmaster");
    if env::var_os("HARNESS_SKIP_BENCH").is_none() {
        line.clear();
        stream.read_line(&mut line).unwrap();
        let rust: f64 = line.strip_prefix("cpu ").unwrap().trim_end().parse().unwrap();
        let costs = fs::read_to_string(out.join("cpu")).unwrap();
        let mut times = costs.split_ascii_whitespace().map(|s| s.parse::<f64>().unwrap());
        let ieee = times.next().unwrap();
        let fast = times.next().unwrap();
        println!("CPU C {ieee:.3}s Rust {rust:.3}s ({:.3}x), fast C {fast:.3}s ({:.3}x)", rust / ieee, rust / fast);
        assert!(ieee > 0.0 && fast > 0.0 && rust > 0.0 && rust <= 2.0 * ieee);
    }
    line.clear();
    assert_eq!(stream.read_line(&mut line).unwrap(), 0, "extra record: {line}");
    assert!(child.wait().unwrap().success());
    println!("sv_ccmds_hw: 16 directed and {seeds} seeded records matched");
}
