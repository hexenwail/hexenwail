// SPDX-License-Identifier: GPL-3.0-or-later
// The child links the shipping archive, including its own panic handler.
use std::{env, fs, process::Command};

fn run(driver: &str, args: &[&str]) -> String {
    let mut command = Command::new("timeout");
    command.arg("30").arg(format!("{}/{driver}", env!("OUT_DIR"))).args(args);
    if let Some(host) = option_env!("VM_HOST_CHECK") {
        command.env("VM_HOST_CHECK", host);
    }
    let child = command.output().expect("launch production replay");
    assert!(child.status.success(), "{driver}: {}\n{}", child.status,
            String::from_utf8_lossy(&child.stderr));
    String::from_utf8(child.stdout).unwrap()
}

// Only replay.sh requests the timing gate. No clock values in the fixtures.
fn timing() {
    if let Some(path) = env::var_os("CPU_FILE") {
        let c: f64 = fs::read_to_string(path).unwrap().trim().parse().unwrap();
        let rust: f64 = run("input", &["--bench"]).trim().parse().unwrap();
        eprintln!("CPU C {c:.6}s Rust {rust:.6}s ({:.3}x)", rust / c);
        assert!(c > 0.0 && rust > 0.0 && rust <= 2.0 * c);
    }
}

#[test]
fn input() {
    let fixture = include_str!(concat!("fixtures/", env!("VARIANT"), ".txt"));
    let output = run("input", &[]);
    let mut expected = fixture.lines();
    let mut actual = output.lines();
    let mut cases = 0;
    let mut group = |kind: &str, records: usize, width: usize| {
        for _ in 0..records {
            cases += width;
            let row = expected.next().expect("truncated fixture");
            let mut fields = row.split_ascii_whitespace();
            assert_eq!(fields.next(), Some(kind));
            assert_eq!(fields.next().unwrap().parse::<usize>().unwrap(), cases);
            let got = actual.next().expect("truncated replay");
            if got != row {
                panic!("fixture mismatch: {kind}, case {cases}\n{got} != {row}");
            }
        }
    };
    group("init", 4, 1);
    group("policy", 41, 1);
    group("long", 4, 1);
    for js in [false, true] {
        group("buttons", 8, 1);
        for protocol in [18, 19, 20, 21, 100] {
            group("cut", 1, if js && protocol == 19 { 39 } else { 30 });
        }
        group("opcode", 16, 32);
        group("stream", 1, if js { 61 } else { 43 });
        group("disconnect", 2, 1);
        group("mismatch", 2, 1);
    }
    group("angle", 21, 1);
    group("schedule", 19, 1);
    assert!(expected.next().is_none() && actual.next().is_none());
    eprintln!("{cases} exact input, state and ordered callback cases");
    timing();
}

// Independent wire property: high button bits must not leak into flags or
// clobber neighboring signed movement fields in either protocol 19 dialect.
#[test]
fn buttons() {
    let output = run("input", &["--buttons"]);
    let mut rows = output.lines();
    for wide in 0..=1 {
        for bits in 0..=255 {
            let mut fields = rows.next().unwrap().split_ascii_whitespace();
            let actual: [i32; 9] = std::array::from_fn(|_| {
                fields.next().unwrap().parse().unwrap()
            });
            assert_eq!(actual, [wide, bits, bits & 1, (bits >> 1) & 1, (bits >> 2) & 1,
                                if bits == 0 { 77 } else { bits }, bits - 128, -32768, 32767]);
        }
    }
    assert!(rows.next().is_none());
}
