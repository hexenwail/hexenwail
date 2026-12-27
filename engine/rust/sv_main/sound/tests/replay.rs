// SPDX-License-Identifier: GPL-2.0-or-later
use std::{env, process::Command};
fn run(args: &[&str]) -> String {
    let result = Command::new("timeout")
        .args(["-k", "10"])
        .arg(env::var("HARNESS_TIMEOUT").unwrap_or_else(|_| "600".into()))
        .arg(env::var_os("SOUND_DRIVER").unwrap())
        .args(args)
        .output()
        .unwrap();
    assert!(
        result.status.success(),
        "{}: {} {}",
        result.status,
        String::from_utf8_lossy(&result.stderr),
        String::from_utf8_lossy(&result.stdout)
    );
    String::from_utf8(result.stdout).unwrap()
}
#[test]
fn frozen_packets() {
    let directed = env::var_os("PACKETS_ONLY").is_some();
    let log = run(if directed { &["--packets"] } else { &[] });
    let mut records = log
        .lines()
        .filter(|line| line.starts_with("seed ") || line.starts_with("packet "));
    let mut number = if directed { 120000 } else { 0 };
    for line in include_str!("fixtures/sound.txt").lines() {
        if directed && line.starts_with("seed ") {
            continue;
        }
        number = if number < 120000 {
            (number + 256).min(120000)
        } else {
            number + 1
        };
        assert_eq!(
            line.split_whitespace()
                .nth(1)
                .unwrap()
                .parse::<usize>()
                .unwrap(),
            number
        );
        assert_eq!(records.next(), Some(line), "sound case ending at {number}");
    }
    assert_eq!(number, 120466);
    assert!(records.next().is_none());
    for line in log.lines().filter(|s| {
        s.starts_with("sv_main_sound replay: PASS")
            || s.starts_with("outcomes:")
            || s.starts_with("directed packets:")
    }) {
        println!("{line}");
    }
}
#[test]
fn entity_channel_width() {
    let log = run(&["--stops"]);
    let mut rows = log.lines();
    for large in [0, 1] {
        for entity in 8190..=8193 {
            for channel in 0..8 {
                let row = rows
                    .next()
                    .unwrap()
                    .split_whitespace()
                    .map(|w| w.parse::<u32>().unwrap())
                    .collect::<Vec<_>>();
                assert_eq!(row[..3], [large, entity, channel]);
                if entity < 8192 {
                    let n = entity * 8 + channel;
                    assert_eq!(row[4..], [n & 255, n >> 8]);
                } else if large == 1 {
                    assert_eq!(row[4..], [entity & 255, entity >> 8, channel]);
                } else {
                    assert_eq!(row.len(), 3);
                }
            }
        }
    }
    assert!(rows.next().is_none());
}
