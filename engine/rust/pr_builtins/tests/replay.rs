// SPDX-License-Identifier: GPL-2.0-or-later
use std::{path::Path, process::{Command, Stdio}};

const HOSTS: [&str; 3] = ["listen", "h2ded", "hwsv"];

fn driver(host: &str, scenario: &str) -> Command {
    let mut command = Command::new(Path::new(env!("OUT_DIR")).join(host));
    command.arg(scenario);
    command
}

#[test]
fn builtin_matrix() {
    let mut records = include_str!("fixtures/builtins.txt").lines();
    let common = ["success", "bounds", "bad-string", "full", "empty", "late", "channel"];
    let extra = ["prints", "name-index", "string-index", "bad-dest", "late-print"];
    for host in HOSTS {
        let hw = extra.into_iter().filter(|_| host == "hwsv");
        for scenario in common.into_iter().chain(hw) {
            let code = match scenario {
                "success" | "prints" => 0,
                "bad-string" | "channel" => 78,
                _ => 77,
            };
            // Stream each complete trace (including bytes emitted by fatal
            // callbacks) without allocating a multi-megabyte success buffer.
            let mut child = driver(host, scenario).stdout(Stdio::piped()).spawn().unwrap();
            let digest = Command::new("sha256sum")
                .stdin(child.stdout.take().unwrap())
                .output()
                .unwrap();
            assert_eq!(child.wait().unwrap().code(), Some(code), "{host} {scenario}");
            assert!(digest.status.success());
            let hash = std::str::from_utf8(&digest.stdout).unwrap().split_whitespace().next().unwrap();
            let row = format!("{host} {scenario} {code} {hash}");
            assert_eq!(records.next(), Some(row.as_str()), "{host} {scenario}");
        }
    }
    assert_eq!(records.next(), None);
}

// The eight bounding-box centres lie on a 3-4-5 ray. For every subset of
// live, solid slots, the resulting linked list must visit in descending
// order and must leave every excluded entity's chain word untouched.
#[test]
fn radius_chains() {
    for host in HOSTS {
        let output = driver(host, "radius-grid").stderr(Stdio::inherit()).output().unwrap();
        assert!(output.status.success(), "{host}: {}", output.status);
        let mut words = output.stdout.chunks_exact(4).map(|b| i32::from_ne_bytes(b.try_into().unwrap()));
        let stride = words.next().unwrap();
        assert!(stride > 0);
        for mask in 0..256 {
            for radius in -41_i32..=41 {
                let mut expected = [-1; 9];
                let mut head = 0;
                for i in 1..=8 {
                    if mask & (1 << (i - 1)) != 0 && i * 5 <= radius.abs() {
                        expected[i as usize] = head;
                        head = stride * i;
                    }
                }
                expected[0] = head;
                let actual: [i32; 9] = std::array::from_fn(|_| words.next().unwrap());
                assert_eq!(actual, expected, "{host} mask {mask} radius {radius}");
            }
        }
        assert_eq!(words.next(), None);
        assert_eq!(output.stdout.len() % 4, 0);
    }
}
