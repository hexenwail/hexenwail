// SPDX-License-Identifier: GPL-2.0-or-later
// One process per test: the engine owns globals, including a persistent
// userid counter and a previous-frame clock. Never restart between batches.
use std::env;
use std::io::{BufRead, BufReader};
use std::process::{Command, Stdio};

const CASES: usize = 200_000;
const BATCH: usize = 250;

fn probe() -> Command {
    let mut cmd = Command::new("timeout");
    cmd.args(["-k", "10"])
        .arg(env::var_os("HW_TIMEOUT").unwrap())
        .arg(env::var_os("HW_PROBE").unwrap());
    cmd
}

#[test]
fn replay() {
    let part = env::var("HW_PART").unwrap();
    let fixture = match part.as_str() {
        "h4a" => include_str!("fixtures/h4a.txt"),
        "h4b" => include_str!("fixtures/h4b.txt"),
        "h4c" => include_str!("fixtures/h4c.txt"),
        _ => panic!("unknown slice: {part}"),
    };
    assert_eq!(fixture.lines().count(), CASES / BATCH);
    // Only the separate mutation entrypoints can request a shorter prefix.
    let cases = env::var("HW_MUTANT_CASES").map_or(CASES, |s| s.parse().unwrap());
    assert!((1..=CASES).contains(&cases) && cases % BATCH == 0);
    let mut child = probe().arg(cases.to_string()).stdout(Stdio::piped()).spawn().unwrap();
    let mut lines = BufReader::new(child.stdout.take().unwrap()).lines();
    let mut seen = 0;
    for expected in fixture.lines().take(cases / BATCH) {
        assert!(expected.starts_with(&format!("batch {} ", seen + BATCH)));
        let Some(line) = lines.next() else { break };
        let actual = line.unwrap();
        if actual != expected {
            // Closing the pipe stops a mutant at the next flush. Reap the
            // driver even on failure, but don't call an early EOF a kill.
            drop(lines);
            child.wait().unwrap();
            panic!("MISMATCH {part} cases {seen}..{}: expected {expected}, got {actual}", seen + BATCH);
        }
        seen += BATCH;
    }
    let extra = lines.next();
    drop(lines);
    let status = child.wait().unwrap();
    assert!(status.success(), "{part} driver exited {status}");
    assert_eq!(seen, cases);
    assert!(extra.is_none(), "unexpected record: {extra:?}");
}

#[test]
fn properties() {
    // These grids are separate from the oracle and exercise the shipping
    // archive, not a second implementation of the server.
    let output = probe().arg("properties").stderr(Stdio::inherit()).output().unwrap();
    assert!(output.status.success(), "property probe: {}", output.status);
    let text = std::str::from_utf8(&output.stdout).unwrap();
    let mut rows = text.lines();
    match env::var("HW_PART").unwrap().as_str() {
        "h4a" => {
            // The password flags are independent. A clean pair leaves the
            // old key untouched; zero removes it rather than writing '0'.
            let passwords = ["-", "none", "NONE", "None", "none-", "x"];
            for player in passwords {
                for spectator in passwords {
                    for mask in 0..4 {
                        let enabled = |s: &str| u8::from(!matches!(s, "-" | "none"));
                        let bits = enabled(player) | (enabled(spectator) << 1);
                        let mut info = String::from(r"\name\host");
                        if mask == 0 {
                            info.push_str(r"\needpass\9");
                        } else if bits != 0 {
                            info.push_str(&format!(r"\needpass\{bits}"));
                        }
                        let row = format!("{player} {spectator} {mask} 1 1 {info}");
                        assert_eq!(rows.next(), Some(row.as_str()));
                    }
                }
            }
        }
        "h4b" => {
            // Protocol advertisements are case-sensitive. A forced protocol
            // beats both extensions, and A supersedes c in either order.
            let mut id = 0;
            for cap in ["-", "a", "C", "c", "A", "Ac", "cxA"] {
                for forced in 0..2 {
                    let protocol = match (forced, cap.contains('A'), cap.contains('c')) {
                        (1, _, _) => 42,
                        (_, true, _) => 100,
                        (_, _, true) => 26,
                        _ => 25,
                    };
                    for spectator in 0..2 {
                        id += 1;
                        let row = format!("{cap} {forced} {spectator} 1 {protocol} {spectator} {id}");
                        assert_eq!(rows.next(), Some(row.as_str()));
                    }
                }
            }
        }
        "h4c" => {
            // Add elapsed time before latching. Only the exact frame
            // boundary resets stats; overflow wraps without latching.
            let mut previous_end = 0.0;
            for before in [-1_i32, 0, 98, 99, 100, 101, i32::MAX] {
                let count = before.wrapping_add(1);
                let idle = 2.0 + (3.25 - previous_end);
                previous_end = 3.75;
                let row = if count == 100 {
                    format!("{before} 0 0 7 0.00 0.00 1.50 {idle:.2}")
                } else {
                    format!("{before} {count} 7 0 1.50 {idle:.2} 0.00 0.00")
                };
                assert_eq!(rows.next(), Some(row.as_str()));
            }
        }
        _ => unreachable!(),
    }
    assert_eq!(rows.next(), None);
}
