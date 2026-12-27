// SPDX-License-Identifier: GPL-2.0-or-later
// The native adapter supplies engine storage, LAN callbacks and the real codec.
// Fresh processes isolate command registrations, poll lists and fatal children.
use std::{env, path::PathBuf, process::Command};

fn control() -> bool {
    env::var("DGRAM_KIND").unwrap() == "control"
}

fn run(implementation: &str, mode: &str, operation: &str) -> String {
    let kind = env::var("DGRAM_KIND").unwrap();
    let variant = env::var("VARIANT").unwrap();
    let exe = PathBuf::from(env::var_os("OUT").unwrap())
        .join(format!("{implementation}-{kind}-{variant}-{mode}"));
    let output = Command::new(&exe).arg(operation).output().unwrap();
    assert!(output.status.success(), "{exe:?} {operation}: {}\n{}",
        output.status, String::from_utf8_lossy(&output.stderr));
    String::from_utf8(output.stdout).unwrap()
}

fn floor(text: &str, kinds: &[(&str, usize)]) {
    for &(kind, min) in kinds {
        let count = text.lines().filter(|line| line.split_ascii_whitespace().next() == Some(kind)).count();
        assert!(count >= min, "only {count} {kind} records, expected >= {min}");
    }
}

fn replay(mode: &str, fixture: &str) {
    let actual = run("rust", mode, "trace");
    let mut lines = actual.split_inclusive('\n');
    for (i, expected) in fixture.split_inclusive('\n').enumerate() {
        assert_eq!(lines.next(), Some(expected), "{mode} line {}", i + 1);
    }
    assert_eq!(lines.next(), None, "extra {mode} record");
    println!("{mode}: {} records", fixture.lines().count());
}

#[test]
fn frozen_trace() {
    let client = env::var("VARIANT").unwrap() == "client";
    if control() {
        let fixture = if client {
            include_str!("fixtures/control-client-release.txt")
        } else {
            include_str!("fixtures/control-h2ded-release.txt")
        };
        floor(fixture, &[("init", 9), ("listen", 4), ("shutdown", 3), ("check", 26),
            ("register", 7), ("ban", 5), ("net_stats", 4), ("allocate", 7), ("free", 6),
            ("open", 4), ("connect", 3), ("close", 3), ("NET_Close", 2), ("socket", 2),
            ("result", 26), ("console", 35), ("client", 2), ("rule", 3), ("local", 4),
            ("read", 25), ("write", 12)]);
        if client {
            floor(fixture, &[("register", 11), ("result", 86), ("console", 64), ("read", 122),
                ("write", 49), ("connect", 16), ("open", 23), ("close", 19), ("socket", 5),
                ("schedule", 46), ("poll", 46), ("cache", 12), ("menu", 19), ("retry", 4),
                ("time", 34), ("tick", 32), ("refresh", 14), ("status", 8), ("fatal", 1),
                ("resolve", 30), ("reverse", 4), ("test", 6), ("test2", 7), ("forward", 1)]);
        }
        assert!(fixture.lines().count() >= if client { 769 } else { 199 });
        replay("release", fixture);
    } else {
        let (release, debug) = if client {
            (include_str!("fixtures/data-client-release.txt"), include_str!("fixtures/data-client-debug.txt"))
        } else {
            (include_str!("fixtures/data-h2ded-release.txt"), include_str!("fixtures/data-h2ded-debug.txt"))
        };
        for text in [release, debug] {
            floor(text, &[("get", if client { 136 } else { 120 }), ("can", if client { 36 } else { 24 }),
                ("can_unrel", 1), ("send", if client { 20 } else { 14 }), ("unrel", 3)]);
        }
        floor(release, &[("send", if client { 21 } else { 15 }), ("unrel", 4), ("fatal", 1)]);
        floor(debug, &[("fatal", 6)]);
        replay("release", release);
        replay("debug", debug);
    }
}

#[test]
fn wire_properties() {
    if control() {
        // Only protocol 5 gets the listening socket's port in little endian.
        let trace = run("rust", "release", "versions");
        let mut replies = trace.lines().filter(|s| s.starts_with("write "));
        for version in 0..=255 {
            let expected = if version == 5 {
                "write 22 10.0.0.7:29500 800000098134120000"
            } else {
                "write 22 10.0.0.7:29500 8000001c82496e636f6d70617469626c652076657273696f6e2e0a00"
            };
            assert_eq!(replies.next(), Some(expected), "version {version}");
        }
        assert_eq!(replies.next(), None);
    } else {
        // Incrementally hash the unaligned input prefix. Each wire packet must
        // carry it intact, with network-order length, flags and wrapping sequence.
        for mode in ["release", "debug"] {
            let trace = run("rust", mode, "lengths");
            let mut packets = trace.lines();
            let mut hash = 0xcbf29ce484222325u64;
            for n in 1u32..=4096 {
                let (header, payload) = packets.next().unwrap().split_once(' ').unwrap();
                let seq = (u32::MAX - 7).wrapping_add(n - 1);
                let wire = (u64::from(0x10_0000 | (n + 8)) << 32) | u64::from(seq);
                assert_eq!(u64::from_str_radix(header, 16).unwrap(), wire, "{mode} length {n}");
                hash ^= u64::from((37 * n + n / 239) as u8);
                hash = hash.wrapping_mul(0x100000001b3);
                assert_eq!(u64::from_str_radix(payload, 16).unwrap(), hash, "{mode} length {n}");
            }
            assert_eq!(packets.next(), None);
        }
    }
}

#[test]
fn cpu_budget() {
    // Only CPU ticks are compared across binaries, never behavioral results.
    let mut best = [u64::MAX; 2];
    for _ in 0..5 {
        for (i, implementation) in ["original", "rust"].iter().enumerate() {
            let ticks = run(implementation, "release", "budget").trim().parse::<u64>().unwrap();
            assert!(ticks > 0);
            best[i] = best[i].min(ticks);
        }
    }
    println!("CPU ticks: C {}, Rust {} ({:.2}x, limit 2x)", best[0], best[1], best[1] as f64 / best[0] as f64);
    assert!(best[1] <= 2 * best[0]);
}
