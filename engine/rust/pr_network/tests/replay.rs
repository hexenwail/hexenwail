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
fn network_records() {
    for (target, fixture, total, buffers, commands, errors) in [
        ("h2", include_str!("fixtures/h2.txt"), 246, 16, 4, 8),
        ("hw", include_str!("fixtures/hw.txt"), 205, 11, 3, 4),
    ] {
        let count = |prefix: &str| fixture.lines().filter(|l| l.starts_with(prefix)).count();
        assert_eq!(fixture.lines().count(), total);
        assert_eq!(count("buffer "), buffers);
        assert_eq!(count("command "), commands);
        assert_eq!(count("WriteDest:"), errors);
        assert_eq!(count("water "), 9 * 4 * 4);
        let sounds: usize = fixture.lines().filter(|l| l.starts_with("water "))
            .map(|l| l.split_whitespace().nth(4).unwrap().parse::<usize>().unwrap()).sum();
        assert_eq!(sounds, 686);
        compare(target, fixture, &run(target, &[], 0));
    }
}

#[test]
fn wire_grid() {
    for target in ["h2", "hw"] {
        let data = run(target, &["--wire"], 0);
        let widths = if target == "h2" { 2 } else { 1 };
        assert_eq!(data.len(), widths * 1025 * 36);
        let mut rows = data.chunks_exact(36);
        for wide in 0..widths {
            for i in -512..=512 {
                let row = rows.next().unwrap();
                let value = i as f32 + 0.875;
                let n = value as i32;
                let offset = 1 + (i + 512) as usize % 4;
                let mut expected = [0xa5; 24];
                let wire = &mut expected[offset..];
                wire[0..2].fill(n as u8);
                wire[2..4].copy_from_slice(&(n as i16).to_le_bytes());
                wire[4..8].copy_from_slice(&n.to_le_bytes());
                wire[8..10].copy_from_slice(&((value * 8.0).round() as i16).to_le_bytes());
                let size: i32 = if wide == 0 {
                    wire[10] = (value * 256.0 / 360.0).round() as i32 as u8;
                    11
                } else {
                    wire[10..14].copy_from_slice(&value.to_le_bytes());
                    14
                };
                assert_eq!(row[..4], size.to_ne_bytes());
                assert_eq!(row[4..8], 2f32.to_ne_bytes());
                assert_eq!(row[8..12], value.to_ne_bytes());
                assert_eq!(row[12..], expected, "{target} wide={wide} value={value}");
            }
        }
    }
}
