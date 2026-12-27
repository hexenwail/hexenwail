// SPDX-License-Identifier: GPL-2.0-or-later
// A separate native process keeps the engine globals, forked fatal probes and
// VM host disposition checks out of the multithreaded Cargo test process.
use std::env;
use std::io::{BufRead, BufReader};
use std::process::{Command, Stdio};

#[test]
fn movement() {
    let port = env::var("PORT").unwrap();
    let variant = env::var("VARIANT").unwrap();
    let vm = env::var("VM_CALLBACKS").unwrap() == "1";
    let fixture = match (port.as_str(), variant.as_str(), vm) {
        ("walk", "h2", _) => include_str!("fixtures/walk_h2.txt"),
        ("walk", "hw", _) => include_str!("fixtures/walk_hw.txt"),
        ("move", "h2", true) => include_str!("fixtures/move_h2.txt"),
        ("move", "hw", true) => include_str!("fixtures/move_hw.txt"),
        ("move", "h2", false) => include_str!("fixtures/move_h2_plain.txt"),
        ("move", "hw", false) => include_str!("fixtures/move_hw_plain.txt"),
        _ => panic!("unknown movement slice"),
    };
    // Route records drive injection before a frame runs. The unmodified
    // successful frame must independently emit the very same records.
    let routes = fixture.lines().filter(|s| s.starts_with("route "));
    let expected_routes = match (port.as_str(), variant.as_str(), vm) {
        ("move", "h2", true) => 8,
        ("move", "hw", true) => 6,
        _ => 0,
    };
    assert_eq!(routes.clone().count(), expected_routes);
    let mut child = Command::new(env::var_os("MOVEMENT_DRIVER").unwrap())
        .args(routes)
        .stdout(Stdio::piped())
        .spawn()
        .unwrap();
    let mut output = BufReader::new(child.stdout.take().unwrap());
    let mut line = String::new();
    let mut cases = 0;
    let mut total = None;
    for (i, expected) in fixture.split_inclusive('\n').enumerate() {
        line.clear();
        if output.read_line(&mut line).unwrap() == 0 {
            let status = child.wait().unwrap();
            panic!("driver ended early at line {}: {status}", i + 1);
        }
        if line != expected {
            let _ = child.kill();
            child.wait().unwrap();
            panic!("MISMATCH {variant}/{port} line {}: expected {expected:?}, got {line:?}", i + 1);
        }
        if let Some(batch) = line.strip_prefix("batch ") {
            cases += 200;
            let (end, hash) = batch.trim_end().split_once(' ').unwrap();
            assert_eq!(end.parse::<usize>().unwrap(), cases);
            u64::from_str_radix(hash, 16).unwrap();
        } else if let Some(counts) = line.strip_prefix("total ") {
            let mut counts = counts.split_whitespace().map(|s| s.parse::<usize>().unwrap());
            total = counts.next();
            let forks = counts.next().unwrap();
            let fatals = counts.next().unwrap();
            assert!(forks > fatals && forks < cases);
            if port == "move" || variant == "h2" {
                assert!(fatals >= if port == "move" { 200 } else { 300 });
            }
        } else if !line.starts_with("route ") {
            print!("{line}");
        }
    }
    assert_eq!(output.read_line(&mut line).unwrap(), 0, "unexpected extra records");
    assert!(child.wait().unwrap().success());
    assert_eq!(total, Some(cases));
    assert_eq!(cases, if port == "walk" { 120_000 } else { 60_000 });
    println!("sv_phys_{port} replay: PASS ({cases} cases)");
}
