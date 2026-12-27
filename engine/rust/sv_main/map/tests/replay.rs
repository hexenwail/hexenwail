// SPDX-License-Identifier: GPL-2.0-or-later
use std::{
    env, fs,
    io::{BufRead, BufReader},
    path::{Path, PathBuf},
    process::{Command, Stdio},
};

fn root() -> PathBuf {
    PathBuf::from(env::var_os("OUT").unwrap())
}
fn count(name: &str, default: usize) -> usize {
    env::var(name)
        .map(|v| v.parse().unwrap())
        .unwrap_or(default)
}

// Read the real production driver incrementally: a mutation often changes
// the first record, before thousands of later forked cases are needed.
fn replay(part: &str, config: &str) -> usize {
    let dir = root().join(if part == "spawn" { config } else { "opt" });
    let file = Path::new("tests/fixtures").join(format!("{config}.txt"));
    let records = fs::read_to_string(file).unwrap();
    let mut expected = records.lines();
    let mut command = Command::new("timeout");
    command.args(["-k", "10"]);
    if part == "inv" {
        command.args(["-s", "USR2"]);
    }
    command
        .arg(env::var("HARNESS_TIMEOUT").unwrap_or_else(|_| "900".into()))
        .arg(format!("./{part}_harness"))
        .current_dir(&dir)
        .env("TMPDIR", &dir);
    let (cases, rows) = match part {
        "inv" => {
            let n = count("HARNESS_CASES", 36000);
            assert!(n <= 36000);
            command.arg(n.to_string());
            (190 + n, 190 + n)
        }
        "init" => {
            let n = count("HARNESS_CASES", 100000);
            assert!(n > 0 && n <= 100000 && n % 100 == 0);
            command.arg(n.to_string());
            (n, 1 + n / 100)
        }
        "spawn" => {
            let n = count("HARNESS_SPAWN", 4000);
            assert!((1..=4000).contains(&n));
            (n + 80170, n + 969)
        }
        _ => unreachable!(),
    };
    let mut child = command.stdout(Stdio::piped()).spawn().unwrap();
    let mut seen = 0;
    let mut passed = false;
    let mut arms = false;
    let mut null_pages = false;
    for line in BufReader::new(child.stdout.take().unwrap()).lines() {
        let line = line.unwrap();
        if line.starts_with("record ") {
            if part == "spawn" && line.starts_with("record check 100 ") {
                for _ in seen..4000 {
                    assert!(expected.next().unwrap().starts_with("record spawn "));
                }
            }
            let want = expected.next().expect("unexpected extra record");
            if line != want {
                // Killing timeout alone would strand its child. Stop reading: the next
                // line write closes the producer through SIGPIPE, then reap timeout.

                eprintln!(
                    "MISMATCH {config} at row {}: expected {want}, got {line}",
                    seen + 1
                );
                break;
            }
            seen += 1;
        } else if let Some(text) = line.trim().strip_prefix("arms (taken/not):") {
            let mut fields = text.split_whitespace();
            while let Some(name) = fields.next() {
                let (taken, missed) = fields.next().unwrap().split_once('/').unwrap();
                assert!(
                    taken.parse::<usize>().unwrap() > 0 && missed.parse::<usize>().unwrap() > 0,
                    "{name}"
                );
                arms = true;
            }
        } else if line.starts_with("null pages:") {
            null_pages = true;
        } else if line.starts_with("MISMATCH") || line.starts_with("FAIL:") {
            eprintln!("{line}");
        } else if line.contains(": PASS (") {
            passed = line.contains(&format!("({cases} cases"));
        } else if line.starts_with("outcomes:") {
            println!("{line}");
        }
    }
    let status = child.wait().unwrap();
    assert!(status.success() && passed, "{config}: {status}");
    assert_eq!(seen, rows, "{config}");
    if part == "spawn" {
        assert!(arms && expected.next().is_none());
    }
    if part == "inv" {
        assert!(null_pages);
    }
    if env::var_os("MAP_MUTATION").is_none() && env::var_os("MAP_SMOKE").is_none() {
        assert!(expected.next().is_none());
    }
    cases
}

#[test]
fn frozen() {
    let part = env::var("MAP_PART").unwrap();
    let cases = if part == "spawn" {
        ["serveronly", "glquake", "websoft"]
            .into_iter()
            .map(|cfg| replay(&part, cfg))
            .sum()
    } else {
        replay(&part, &part)
    };
    println!("sv_main_{part} replay: PASS ({cases} cases)");
}

#[test]
fn threshold_partition() {
    for config in ["serveronly", "glquake", "websoft"] {
        let result = Command::new(root().join(config).join("spawn_harness"))
            .arg("--threshold")
            .output()
            .unwrap();
        assert!(result.status.success());
        let text = String::from_utf8(result.stdout).unwrap();
        let mut rows = text.lines();
        for current in -2..=32 {
            for target in -2..=32 {
                let expected = if current <= 0 {
                    "failed"
                } else if current < target {
                    "partial"
                } else {
                    "ok"
                };
                assert_eq!(rows.next(), Some(expected), "{config}: {current}/{target}");
            }
        }
        assert!(rows.next().is_none());
    }
}
