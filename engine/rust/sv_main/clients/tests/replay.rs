// SPDX-License-Identifier: GPL-3.0-or-later
// Each invocation links one production archive. The driver's stdout is
// observations only; the driver never receives the expected file.
use std::{env, process::{Command, Stdio}};

fn run(args: &[&str]) -> String {
    let output = Command::new("timeout")
        .args(["-k", "10", &env::var("LIMIT").unwrap(), &env::var("CLIENT_DRIVER").unwrap()])
        .args(args)
        .stderr(Stdio::inherit())
        .output()
        .unwrap();
    assert!(output.status.success(), "driver exited with {}", output.status);
    String::from_utf8(output.stdout).unwrap()
}

#[test]
fn frozen_clients() {
    let part = env!("CLIENT_PART");
    let fixture = include_str!(env!("CLIENT_FIXTURE"));
    let actual = run(&[]);
    let mut observed = actual.lines();
    let mut count = 0usize;
    let mut fatalities = 0usize;
    for line in fixture.lines() {
        let mut fields = line.split_ascii_whitespace();
        let start: usize = fields.next().unwrap().parse().unwrap();
        let size: usize = fields.next().unwrap().parse().unwrap();
        let fatal: usize = fields.next().unwrap().parse().unwrap();
        assert_eq!(start, count);
        assert!(size != 0 && fatal <= size);
        assert_eq!(observed.next(), Some(line), "{part} batch at {start}");
        count += size;
        fatalities += fatal;
    }
    assert_eq!(observed.next(), None);
    match part {
        "ents" => {
            assert_eq!(count, 12000);
            assert!(fatalities >= 100);
        }
        "datagram" => {
            assert_eq!(count, 12118);
            assert_eq!(fatalities, 0);
        }
        "connect" => {
            assert_eq!(count, 2404153);
            assert!(fatalities > 0);
            count += 12; // native + JS wire records checked separately by the driver
        }
        _ => unreachable!(),
    }
    println!("sv_main_{part} replay: PASS ({count} cases)");
}

#[test]
fn client_properties() {
    let actual = run(&["probe"]);
    let mut lines = actual.lines();
    match env!("CLIENT_PART") {
        "ents" => {
            // All 8-bit effect sets: only the one-frame flash (bit 1)
            // disappears. World and the first unused edict are not clients.
            assert_eq!(lines.next(), Some("255"));
            for effects in 0..=255 {
                assert_eq!(lines.next().unwrap().parse::<u32>().unwrap(), effects & !2);
            }
            assert_eq!(lines.next(), Some("255"));
        }
        "datagram" => {
            // Every initial length 1..32 x overflow permission, overflow
            // status and dropped status. A logical clear isn't a wipe.
            for byte in 0..=255 {
                let untouched = format!("{byte:02x}").repeat(32);
                let expected = format!("0 32 {} 0 0 {untouched}", byte & 1);
                assert_eq!(lines.next(), Some(expected.as_str()));
            }
        }
        "connect" => {
            for js in [false, true] {
                for protocol in -1..=255 {
                    let name = match protocol {
                        18 => "Raven/H2/1.11",
                        19 if js => "jsHexen2/1.21",
                        19 => "Raven/MP/1.12",
                        20 => "UQE/1.13",
                        21 => "Raven/MP/1.14",
                        100 => "Hexenwail/1",
                        _ => "-",
                    };
                    assert_eq!(lines.next(), Some(name), "js={js}, protocol={protocol}");
                }
            }
        }
        _ => unreachable!(),
    }
    assert_eq!(lines.next(), None);
}
