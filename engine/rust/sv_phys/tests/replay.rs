// SPDX-License-Identifier: GPL-2.0-or-later
use std::env;
use std::io::{BufRead, BufReader};
use std::process::{Command, Stdio};

#[test]
fn physics() {
    let port = env::var("PORT").unwrap();
    let variant = env::var("VARIANT").unwrap();
    let (records, per_world) = match (port.as_str(), variant.as_str()) {
        ("sv_phys", "h2") => (include_str!("fixtures/base_h2.txt"), 60),
        ("sv_phys", "hw") => (include_str!("fixtures/base_hw.txt"), 60),
        ("sv_phys_push", "h2") => (include_str!("fixtures/push_h2.txt"), 40),
        ("sv_phys_push", "hw") => (include_str!("fixtures/push_hw.txt"), 40),
        _ => panic!("unknown configuration: {port} {variant}"),
    };
    let mut child = Command::new("timeout")
        .args(["-k", "10"])
        .arg(env::var("HARNESS_TIMEOUT").unwrap_or_else(|_| "600".into()))
        .arg(env::var_os("PHYS_DRIVER").unwrap())
        .stdout(Stdio::piped())
        .spawn()
        .unwrap();
    let mut output = BufReader::new(child.stdout.take().unwrap());
    let mut line = String::new();
    let mut expected = records.lines();
    let mut cases = 0;
    let mut calls = 0;
    for worlds in (25..=3000).step_by(25) {
        line.clear();
        assert!(output.read_line(&mut line).unwrap() > 0, "missing physics group");
        let want = expected.next().expect("truncated fixture");
        if line.trim_end() != want {
            // Stop consuming on the first bad group; the next write gets
            // SIGPIPE. Reap the driver before failing the test.
            drop(output);
            child.wait().unwrap();
            panic!("MISMATCH {variant} {port} through world {worlds}: expected {want}, got {line}");
        }
        let mut fields = line.split_ascii_whitespace();
        assert_eq!(fields.next(), Some("group"));
        assert_eq!(fields.next().unwrap().parse::<usize>().unwrap(), worlds);
        cases = fields.next().unwrap().parse::<usize>().unwrap();
        assert_eq!(cases, worlds * per_world);
        let n = fields.next().unwrap().parse::<usize>().unwrap();
        assert!((calls..=cases).contains(&n));
        calls = n;
        assert_eq!(fields.next().unwrap().len(), 16);
        assert_eq!(fields.next(), None);
    }
    if port == "sv_phys" {
        assert_eq!(calls, cases);
    } else {
        // A generated pusher scenario need not have a surviving brush.
        assert!(calls >= 80_000);
        println!("generated: {cases} scenarios, {calls} pusher calls");
    }
    // The original outcome histograms are part of the fixture too.
    for want in expected {
        line.clear();
        assert!(output.read_line(&mut line).unwrap() > 0, "missing physics outcomes");
        assert_eq!(line.trim_end(), want, "MISMATCH {variant} {port} outcomes");
        print!("{line}");
    }
    line.clear();
    output.read_line(&mut line).unwrap();
    assert_eq!(line, "directed: VM cancellation passed\n");
    assert_eq!(output.read_line(&mut line).unwrap(), 0);
    let status = child.wait().unwrap();
    assert!(status.success(), "physics driver: {status}");
    println!("{port} replay: PASS ({cases} cases)");
}
