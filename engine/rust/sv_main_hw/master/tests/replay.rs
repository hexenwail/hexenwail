// SPDX-License-Identifier: GPL-2.0-or-later
// A fresh hwsv host owns the engine globals, callbacks and C ABI. Only
// production Rust is linked for the functions whose records we replay.
use std::env;
use std::fmt::Write;
use std::io::{BufRead, BufReader};
use std::path::PathBuf;
use std::process::{Command, Stdio};

const CASES: usize = 200_000;
const BATCH: usize = 500;
const MASTER: &str = include_str!("fixtures/i1.txt");
const INIT: &str = include_str!("fixtures/i2.txt");

const MASTER_FLOORS: &[(&str, usize)] = &[
    ("heartbeat", 127000), ("hb_due", 83000), ("hb_early", 44000), ("hb_at", 20000),
    ("hb_odd", 2900), ("hb_sent", 186000), ("hb_seq_wrap", 9700), ("hb_odd_state", 77000),
    ("hb_after_init", 20000), ("final", 127000), ("final_null", 12800), ("final_long", 13000),
    ("final_fatal", 12800), ("final_overflowed", 410), ("transmit", 1830000),
    ("transmit_odd", 300000), ("shutdown", 127000), ("sd_sent", 277000), ("sd_log", 24000),
    ("sd_frag", 39000), ("sd_both", 24000), ("initnet", 126000), ("port_arg", 67000),
    ("port_last", 21900), ("port_word", 32500), ("port_twice", 19000), ("port_nulls", 17600),
    ("stub_mutate", 1000000),
];
const INIT_FLOORS: &[(&str, usize)] = &[
    ("proto_none", 47000), ("proto_25", 25000), ("proto_26", 25000), ("proto_100", 25000),
    ("proto_bad", 42000), ("proto_switch", 8900), ("proto_last", 4100), ("proto_twice", 26800),
    ("proto_nulls", 17000), ("dev_on", 90000), ("dev_off", 80000), ("dev_twice", 16800),
    ("fatal", 34000), ("fallback", 37000), ("fallback_spawned", 9300), ("no_fallback", 98000),
    ("sv_error", 27800), ("returned", 107000), ("version_refused", 49000), ("heap_odd", 12200),
    ("callback", 810000), ("callback_set", 170000), ("callback_refused", 640000),
    ("callback_star", 100000), ("broadcast", 780000), ("stub_mutate", 1240000),
];

fn host() -> Command {
    let out = PathBuf::from(env::var_os("OUT").expect("run tests/replay.sh"));
    let mut command = Command::new("timeout");
    command.args(["-k", "10", &env::var("MASTER_LIMIT").unwrap()])
        .arg(out.join("replay_host")).current_dir(out);
    command
}

#[test]
fn frozen() {
    let (fixture, floors) = match env::var("MASTER_PART").unwrap().as_str() {
        "i1" => (MASTER, MASTER_FLOORS),
        "i2" => (INIT, INIT_FLOORS),
        _ => unreachable!(),
    };
    let mut expected = fixture.lines();
    let mut child = host().stdout(Stdio::piped()).spawn().unwrap();
    let mut stream = BufReader::new(child.stdout.take().unwrap());
    let mut line = String::new();
    for first in (0..CASES).step_by(BATCH) {
        let last = first + BATCH - 1;
        let want = expected.next().expect("truncated fixture");
        let key = format!("seeds {first}-{last} ");
        let digest = want.strip_prefix(&key).expect("wrong seed range");
        assert_eq!(digest.len(), 16);
        u64::from_str_radix(digest, 16).unwrap();
        line.clear();
        if stream.read_line(&mut line).unwrap() == 0 {
            panic!("host stopped before {key}: {}", child.wait().unwrap());
        }
        if line.strip_suffix('\n') != Some(want) {
            // Close the pipe and reap the host before reporting the first
            // mismatch. In particular, a timeout or failed build is no kill.
            drop(stream);
            let _ = child.wait();
            let got = line.strip_suffix('\n').unwrap().strip_prefix(&key).unwrap();
            assert_eq!(got.len(), 16);
            u64::from_str_radix(got, 16).unwrap();
            println!("MISMATCH {key}expected {digest}, got {got}");
            panic!("wrong trace");
        }
    }
    let outcomes = expected.next().expect("missing outcomes");
    assert!(expected.next().is_none(), "extra fixture records");
    line.clear();
    stream.read_line(&mut line).unwrap();
    assert_eq!(line.strip_suffix('\n'), Some(outcomes));
    let counts = outcomes.strip_prefix("outcomes: ").unwrap();
    for &(name, min) in floors.iter().chain(&[("cases", CASES)]) {
        let actual: usize = counts.split_ascii_whitespace().find_map(|pair| {
            let (key, value) = pair.split_once('=')?;
            (key == name).then(|| value.parse().unwrap())
        }).unwrap_or_else(|| panic!("missing {name}"));
        assert!(actual >= min, "{name} is {actual}, need >= {min}");
        if name == "cases" {
            assert_eq!(actual, CASES);
        }
    }
    println!("{outcomes}");
    assert_eq!(stream.read_line(&mut line).unwrap(), 0, "extra host records");
    assert!(child.wait().unwrap().success());
}

// An empty master list except the very last address, all populations of
// active users, a sequence near overflow and four clocks: immediately below,
// exactly at, immediately above 300 seconds and NaN (unordered means due).
fn heartbeat(lines: &mut std::str::Lines<'_>) {
    for clock in 0..4 {
        for active in 0..=32 {
            let mut seq = i32::MAX - active;
            let expected = if clock == 0 {
                format!("{clock} {active} {seq} -")
            } else {
                seq = seq.wrapping_add(1);
                let packet = format!("a\n{seq}\n{active}\n");
                let mut msg = format!("{clock} {active} {seq} SEND {} to master 7 0.0.0.0:1 pad 0:", packet.len());
                for byte in packet.bytes() {
                    write!(msg, " {byte:02x}").unwrap();
                }
                msg
            };
            assert_eq!(lines.next(), Some(expected.as_str()));
        }
    }
}

// No startup side effects on a rejected protocol. Both command buffers
// execute for valid requests. Fallback is needed iff neither loaded a map.
fn initialization(lines: &mut std::str::Lines<'_>) {
    for protocol in [24, 25, 26, 27, 100, 101] {
        for developer in 0..=1 {
            for spawn in 0..=3 {
                let expected = if matches!(protocol, 25 | 26 | 100) {
                    let error = if spawn == 0 { 2 } else { 0 };
                    let fallback = u8::from(!matches!(spawn, 1 | 2));
                    format!("{protocol} {error} 1 2 {fallback} {developer} {developer}")
                } else {
                    format!("{protocol} 1 0 0 0 0 0")
                };
                assert_eq!(lines.next(), Some(expected.as_str()));
            }
        }
    }
}

#[test]
fn properties() {
    let output = host().arg("--properties").output().unwrap();
    assert!(output.status.success(), "{}", String::from_utf8_lossy(&output.stderr));
    let mut lines = std::str::from_utf8(&output.stdout).unwrap().lines();
    match env::var("MASTER_PART").unwrap().as_str() {
        "i1" => heartbeat(&mut lines),
        "i2" => initialization(&mut lines),
        _ => unreachable!(),
    }
    assert!(lines.next().is_none());
}
