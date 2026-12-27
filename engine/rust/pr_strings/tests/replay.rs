// SPDX-License-Identifier: GPL-3.0-or-later
use std::{fmt::Write, path::Path, process::Command};

const TARGETS: [&str; 3] = ["listen", "h2ded", "hwsv"];
const FIXTURE: &str = include_str!("fixtures/dictionary.txt");

fn run(target: &str, case: &str, status: i32) -> String {
    let mut cmd = Command::new(Path::new(env!("OUT_DIR")).join(target));
    if case != "normal" {
        cmd.arg(case);
    }
    let result = cmd.output().unwrap();
    assert_eq!(result.status.code(), Some(status), "{target} {case}: {}",
               String::from_utf8_lossy(&result.stderr));
    String::from_utf8(result.stdout).unwrap()
}

#[test]
fn dictionary_and_host_errors() {
    for (prefix, count) in [("storage ", 1), ("hunk ", 2), ("field ", 7),
                            ("function ", 8), ("status ", 7)] {
        assert_eq!(FIXTURE.lines().filter(|s| s.starts_with(prefix)).count(), count, "{prefix}");
    }
    for target in TARGETS {
        let mut actual = String::new();
        for case in ["normal", "offset", "slot", "field", "global", "function", "folded"] {
            let status = if case == "normal" { 0 } else { 77 };
            actual.push_str(&run(target, case, status));
            writeln!(actual, "status {case} {status}").unwrap();
        }
        assert_eq!(actual, FIXTURE, "{target}");
    }
}

// All names collide on the bounded prefix. A direct first-match search must
// agree with both the indexed and the folded paths, including misses.
#[test]
fn colliding_names() {
    for target in TARGETS {
        let data = run(target, "--collisions", 0);
        let mut lines = data.lines();
        for key in 0..127 {
            let first = (0..257).find(|i| (i * 73 + 17) % 113 == key).unwrap_or(-1);
            let row = lines.next().unwrap();
            let mut values = row.split_ascii_whitespace().map(|s| s.parse::<i32>().unwrap());
            for want in [key, first, first, first, -1] {
                assert_eq!(values.next(), Some(want), "{target} key {key}: {row}");
            }
            assert!(values.next().is_none());
        }
        assert!(lines.next().is_none());
    }
}
