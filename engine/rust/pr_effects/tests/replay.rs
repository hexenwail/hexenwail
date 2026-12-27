// SPDX-License-Identifier: GPL-2.0-or-later
use std::process::Command;

fn run(target: &str, args: &[&str], exit: i32) -> Vec<u8> {
    let out = Command::new("timeout")
        .arg("30")
        .arg(format!("{}/{target}", env!("OUT_DIR")))
        .args(args)
        .output()
        .unwrap();
    assert_eq!(out.status.code(), Some(exit), "{target} {args:?}: {}: {}",
               out.status, String::from_utf8_lossy(&out.stderr));
    assert!(!out.stdout.is_empty());
    out.stdout
}

fn compare(target: &str, fixture: &str, output: &[u8]) {
    let mut rows = std::str::from_utf8(output).unwrap().split_inclusive('\n');
    for (i, expected) in fixture.split_inclusive('\n').enumerate() {
        let got = rows.next().unwrap_or_default();
        if got != expected {
            panic!("fixture mismatch: {target} line {}: {got:?} != {expected:?}", i + 1);
        }
    }
    assert!(rows.next().is_none(), "fixture mismatch: {target} extra output");
}

#[test]
fn effect_records() {
    for (target, fixture) in [
        ("listen", include_str!("fixtures/listen.txt")),
        ("h2ded", include_str!("fixtures/h2ded.txt")),
        ("hwsv", include_str!("fixtures/hwsv.txt")),
    ] {
        let hw = target == "hwsv";
        let count = |prefix: &str| fixture.lines().filter(|l| l.starts_with(prefix)).count();
        assert_eq!(fixture.lines().count(), if hw { 750 } else { 74 });
        let calls: usize = fixture.lines()
            .map(|l| l.split_whitespace().nth(2).unwrap().parse::<usize>().unwrap()).sum();
        assert_eq!(calls, if hw { 941 } else { 690 });
        assert_eq!(count("slot "), 8);
        assert_eq!(count("cancel "), 1);
        assert_eq!(count("overflow "), 1);
        if hw {
            assert_eq!(count("update "), 686);
            assert_eq!(count("boundary "), 18);
            assert_eq!(count("sound "), 3);
        } else {
            assert_eq!(count("objective "), 8);
            assert_eq!(count("item "), 28);
            assert_eq!(count("inventory "), 4);
        }
        let mut output = run(target, &[], 0);
        // Fatal writes exit with the partially committed state. Never unwind
        // through a Rust writer or accept the right prefix with a wrong status.
        let scenarios = ["end", "class", "team", "info", "turn", "chain", "bolt", "drill"];
        for scenario in &scenarios[..if hw { 8 } else { 1 }] {
            output.extend(run(target, &[scenario], 42));
        }
        compare(target, fixture, &output);
    }
}

#[test]
fn objective_grid() {
    for target in ["listen", "h2ded"] {
        let data = run(target, &["--grid"], 0);
        assert_eq!(data.len(), 8 * 64 * 2 * 8);
        let mut rows = data.chunks_exact(8);
        for mode in 0..8 {
            for index in 0..64 {
                let mask = 1u64 << index;
                for low in [0xaaaa_aaaau32, 0x5555_5555] {
                    let before = ((!low as u64) << 32) | low as u64;
                    let expected = match mode % 4 {
                        0 => before ^ mask,
                        1 => before | mask,
                        2 => before & !mask,
                        _ => before,
                    };
                    let row = rows.next().unwrap();
                    assert_eq!(row[..4], (expected as u32).to_ne_bytes());
                    assert_eq!(row[4..], ((expected >> 32) as u32).to_ne_bytes());
                }
            }
        }
    }
}

#[test]
fn class_wire_grid() {
    let data = run("hwsv", &["--grid"], 0);
    assert_eq!(data.len(), 32 * 128 * 5);
    for (i, row) in data.chunks_exact(5).enumerate() {
        let slot = (i / 128) as u8;
        let level = (i % 128) as u8;
        assert_eq!(row, [0xa5, 74, slot, (slot % 8) * 32 + level % 32, 0xa5]);
    }
}
