// SPDX-License-Identifier: GPL-2.0-or-later
// Copyright (C) 2026 Hexenwail contributors.
// The subprocess links the release engine archive and the production hwsv adapter.
use std::env;
use std::fmt::Write as _;
use std::io::{BufRead, BufReader, Write};
use std::process::{Command, Stdio};

const FIXTURE: &str = include_str!("fixtures/effects.txt");
const STREAMS: usize = 11;
const SEEDS: usize = 14_000;

fn driver() -> Command {
    let mut cmd = Command::new("timeout");
    cmd.args(["-k", "10"])
        .arg(env::var("EFFECT_TIMEOUT").unwrap())
        .arg(env::var_os("EFFECT_DRIVER").expect("run tests/replay.sh"));
    cmd
}

#[test]
fn effect_records() {
    let seeds: usize = env::var("EFFECT_SEEDS").unwrap().parse().unwrap();
    assert!((1..=SEEDS).contains(&seeds));
    assert_eq!(FIXTURE.lines().count(), STREAMS + SEEDS);
    assert_eq!(FIXTURE.lines().filter(|s| s.starts_with("D ")).count(), STREAMS);
    assert_eq!(FIXTURE.lines().filter(|s| s.starts_with("S ")).count(), SEEDS);
    let mut child = driver().arg(seeds.to_string()).stdout(Stdio::piped()).spawn().unwrap();
    let mut reader = BufReader::new(child.stdout.take().unwrap());
    let mut actual = String::new();
    for (i, expected) in FIXTURE.lines().take(STREAMS + seeds).enumerate() {
        actual.clear();
        reader.read_line(&mut actual).unwrap();
        if actual.strip_suffix('\n') != Some(expected) {
            // Close the pipe on a mismatch, so mutants stop on the first bad seed.
            drop(reader);
            let status = child.wait().unwrap();
            let (kind, index) = if i < STREAMS { ("stream", i) } else { ("seed", i - STREAMS) };
            panic!("{kind} {index}: expected {expected}, got {actual:?} ({status})");
        }
    }
    assert!(reader.fill_buf().unwrap().is_empty());
    assert!(child.wait().unwrap().success(), "effect driver failed");
}

#[test]
fn save_load_state() {
    // Build a full input of reversed, repeated indices. Loading replaces the entire
    // slot, not just the shorter payload, and saving emits one line per live slot
    // in ascending order. Use exact binary fractions and both old and new tails.
    let mut input = String::from("Effects: 256\n");
    let mut expected = String::from("Effects: 128\n");
    for i in (0..128).rev() {
        let slot = 2 * i + 1;
        writeln!(input, "Effect: {slot} 1 7: 1 2 3 4 5 6 7 8 9 10 11 12 13 14 15").unwrap();
        let fields = match i % 4 {
            0 => "3 1.5: 1 2 3 4",
            1 => "39 2: 4 5 6 0 -0 0 -0",
            2 => "39 3: 7 8 9 -1 0.5 10 11",
            _ => "4 4: 1 2 3 4 5 6 0.25 2",
        };
        writeln!(input, "Effect: {slot} {fields}\r").unwrap();
    }
    input.push_str("ENTITIES");
    for i in 0..128 {
        let fields = match i % 4 {
            0 => "3 1.500000: 1.000000 2.000000 3.000000 4.000000",
            1 => "39 2.000000: 4.000000 5.000000 6.000000",
            2 => "39 3.000000: 7.000000 8.000000 9.000000 -1.000000 0.500000 10.000000 11.000000",
            _ => "4 4.000000: 1.000000 2.000000 3.000000 4.000000 5.000000 6.000000 0.250000 2.000000",
        };
        writeln!(expected, "Effect: {} {fields}", 2 * i + 1).unwrap();
    }
    expected.push_str("ENTITIES");
    let mut child = driver().arg("--roundtrip").stdin(Stdio::piped()).stdout(Stdio::piped()).spawn().unwrap();
    child.stdin.take().unwrap().write_all(input.as_bytes()).unwrap();
    let out = child.wait_with_output().unwrap();
    assert!(out.status.success(), "round trip failed: {}", out.status);
    assert_eq!(String::from_utf8(out.stdout).unwrap(), expected);
}

#[test]
fn seed_recurrence() {
    let out = driver().arg("--seeds").output().unwrap();
    assert!(out.status.success());
    assert_eq!(out.stdout.len(), 9968 * 4);
    for (seed, bytes) in out.stdout.chunks_exact(4).enumerate() {
        let next = (seed * 877 + 573) % 9968;
        let value = next as f32 * (1.0 / 9968.0);
        assert_eq!(bytes, value.to_le_bytes(), "seed {seed}");
    }
}

#[test]
fn effect_cpu_budget() {
    if env::var_os("HARNESS_SKIP_BENCH").is_some() {
        return;
    }
    let c: u64 = env::var("EFFECT_C_TICKS").unwrap().parse().unwrap();
    let out = driver().arg("--bench").output().unwrap();
    assert!(out.status.success());
    let rust: u64 = std::str::from_utf8(&out.stdout).unwrap().trim().parse().unwrap();
    eprintln!("CPU: IEEE C {c} ticks, Rust {rust} ticks ({:.3}x)", rust as f64 / c as f64);
    assert!(c > 0 && rust > 0 && rust <= 2 * c);
}
