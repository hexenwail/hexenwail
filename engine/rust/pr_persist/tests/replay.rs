// SPDX-License-Identifier: GPL-3.0-or-later
use std::{path::Path, process::Command};

fn run(target: &str, args: &[&str]) -> Vec<u8> {
    let result = Command::new(Path::new(env!("OUT_DIR")).join(target))
        .args(args).output().unwrap();
    assert!(result.status.success(), "{target} {}: {}", result.status,
            String::from_utf8_lossy(&result.stderr));
    result.stdout
}

#[test]
fn dictionaries_and_host_errors() {
    for (target, expected, count, fatal) in [
        ("h2", include_str!("fixtures/h2.txt"), 41, 17),
        ("hw", include_str!("fixtures/hw.txt"), 28, 10),
    ] {
        for prefix in ["case ", "vars ", "globals ", "hunk ", "status "] {
            assert_eq!(expected.lines().filter(|s| s.starts_with(prefix)).count(), count,
                       "{target} {prefix}");
        }
        assert_eq!(expected.lines().filter(|s| *s == "status 42").count(), fatal, "{target}");
        let actual = String::from_utf8(run(target, &[])).unwrap();
        let mut lines = actual.split_inclusive('\n');
        for (i, line) in expected.split_inclusive('\n').enumerate() {
            assert_eq!(lines.next(), Some(line), "{target} line {}", i + 1);
        }
        assert_eq!(lines.next(), None, "extra {target} output");
    }
}

// The hunk starts zeroed, including the extra byte swallowed by a final
// backslash. Unknown escapes retain the slash but not the following byte.
#[test]
fn escapes_and_save_limits() {
    for target in ["h2", "hw"] {
        let actual = run(target, &["--buffers"]);
        let mut bytes = actual.as_slice();
        for len in 0..=6 {
            for ordinal in 0..4usize.pow(len) {
                let mut input = (0..len).map(|i| b"an\\_"[(ordinal >> (2 * i)) & 3]);
                let mut want = [0xa5; 10];
                want[1..=len as usize + 1].fill(0);
                for slot in &mut want[1..] {
                    let Some(ch) = input.next() else { break };
                    *slot = if ch == b'\\' && input.next() == Some(b'n') { b'\n' } else { ch };
                }
                let (got, rest) = bytes.split_at(want.len());
                assert_eq!(got, want, "{target}: length {len}, ordinal {ordinal}");
                bytes = rest;
            }
        }
        let vector = b"-0.000000 3.250000 -5.500000";
        for size in 0..=36 {
            let mut want = [0xa5; 40];
            if size > 0 {
                let n = vector.len().min(size - 1);
                want[1..1 + n].copy_from_slice(&vector[..n]);
                want[1 + n] = 0;
            }
            let (got, rest) = bytes.split_at(want.len());
            assert_eq!(got, want, "{target}: size {size}");
            bytes = rest;
        }
        assert!(bytes.is_empty());
    }
}
