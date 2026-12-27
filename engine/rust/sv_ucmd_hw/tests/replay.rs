// SPDX-License-Identifier: GPL-3.0-or-later
use std::{
    env, fs,
    io::{BufRead, BufReader},
    process::{Command, Stdio},
};

const FIXTURE: &str = include_str!("fixtures/hwsv.txt");
const SEEDS: usize = 6000;

fn driver(arg: &str) -> Command {
    let limit = env::var("HARNESS_TIMEOUT").unwrap_or_else(|_| {
        if env::var_os("CI").is_some() { "900" } else { "600" }.into()
    });
    let mut cmd = Command::new("timeout");
    cmd.current_dir(env!("OUT_DIR"))
        .args(["-k", "10", &limit, "./ucmd", arg]);
    if let Some(host) = option_env!("VM_HOST_CHECK") {
        cmd.env("VM_HOST_CHECK", host);
    }
    cmd
}

fn output(arg: &str) -> String {
    let out = driver(arg).stderr(Stdio::inherit()).output().unwrap();
    assert!(out.status.success(), "{arg}: {}", out.status);
    String::from_utf8(out.stdout).unwrap()
}

// Require the entire case schedule even when running a private mutant prefix.
fn check_fixture() {
    let mut counts = [0; 3];
    let mut fatal = [0; 3];
    for (index, row) in FIXTURE.lines().enumerate() {
        let (status, digest) = row.split_once(' ').unwrap();
        assert_eq!(status.len(), 3);
        assert_eq!(digest.len(), 16);
        assert!(digest.bytes().all(|b| b.is_ascii_hexdigit()));
        let scheduled = [true, index % 2 == 0, index % 50 == 0];
        for (kind, outcome) in status.bytes().enumerate() {
            assert_eq!(outcome != b'.', scheduled[kind]);
            match outcome {
                b'.' => continue,
                b'0' => (),
                b'3' | b'4' | b'!' => fatal[kind] += 1,
                _ => panic!("invalid status at seed {}", index + 1),
            }
            counts[kind] += 1;
        }
    }
    assert_eq!(counts, [SEEDS, 3000, 120]);
    assert_eq!(fatal, [52, 15, 0]);
}

#[test]
fn commands_and_messages() {
    check_fixture();
    let n = env::var("UCMD_SEEDS").map_or(SEEDS, |s| s.parse().unwrap());
    assert!((1..=SEEDS).contains(&n));
    let mut process = driver(&n.to_string()).stdout(Stdio::piped()).spawn().unwrap();
    let mut actual = BufReader::new(process.stdout.take().unwrap());
    let mut row = String::new();
    for (index, expected) in FIXTURE.lines().take(n).enumerate() {
        row.clear();
        if actual.read_line(&mut row).unwrap() == 0 {
            panic!("driver stopped at seed {}: {}", index + 1, process.wait().unwrap());
        }
        if row.strip_suffix('\n') != Some(expected) {
            // Closing the pipe stops the native writer at the next seed.
            drop(actual);
            process.wait().unwrap();
            panic!("ucmd fixture mismatch at seed {}: {row:?} != {expected}", index + 1);
        }
    }
    assert_eq!(actual.read_line(&mut row).unwrap(), 0, "extra records");
    assert!(process.wait().unwrap().success(), "driver failed its path floors");

    // Only the audited entry point supplies C CPU measurements.
    if let Some(path) = env::var_os("CPU_FILE") {
        let times = fs::read_to_string(path).unwrap();
        let mut values = times.lines().map(|s| s.parse::<f64>().unwrap());
        let c = values.next().unwrap();
        let fast = values.next().unwrap();
        let rust: f64 = output("--bench").trim().parse().unwrap();
        eprintln!("CPU C {c:.3}s Rust {rust:.3}s ({:.3}x), fast C {fast:.3}s ({:.3}x)", rust / c, rust / fast);
        assert!(c > 0.0 && rust > 0.0 && rust <= 2.0 * c);
    }
}

// The command must consume exactly its string, clamp the rate and leave the
// two independent unsigned payload bytes intact, including 0 and 255.
#[test]
fn rate_and_payload() {
    let data = output("--properties");
    let mut lines = data.lines();
    for delta in 0..=255 {
        let mut fields = lines.next().unwrap().split_ascii_whitespace();
        let actual: [f64; 4] = std::array::from_fn(|_| fields.next().unwrap().parse().unwrap());
        let rate = (delta * 50 - 500).clamp(500, 10_000);
        assert_eq!(actual, [1.0 / rate as f64, delta as f64, (255 - delta) as f64, 0.0]);
        assert!(fields.next().is_none());
    }
    assert!(lines.next().is_none());
}
