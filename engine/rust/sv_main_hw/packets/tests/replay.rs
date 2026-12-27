// SPDX-License-Identifier: GPL-2.0-or-later
// The no_std archive and its server globals live in an isolated child.
use std::env;
use std::io::{BufRead, BufReader};
use std::process::{Command, Stdio};

const CASES: usize = 200_000;

fn suite() -> (&'static str, &'static [(&'static str, usize)]) {
    match env::var("PACKET_PART").unwrap().as_str() {
        "h1" => (
            include_str!("fixtures/h1.txt"),
            &[
                ("name_missing", 3100),
                ("name_empty", 6600),
                ("lead", 17000),
                ("trail", 17000),
                ("all_spaces", 5100),
                ("renamed", 33000),
                ("long80", 4900),
                ("refused64", 5700),
                ("console", 3400),
                ("unnamed", 650),
                ("dup", 67000),
                ("dup_chain", 44000),
                ("strip3", 46000),
                ("strip4", 3600),
                ("refused_rename", 2100),
                ("length_exceeded", 3800),
                ("quote", 22000),
                ("quote_dup", 8000),
                ("highchars_off", 16000),
                ("name_checked", 62000),
                ("high_name", 570),
                ("rate", 45000),
                ("rate_low", 21000),
                ("rate_high", 5900),
                ("rate_empty", 3900),
                ("class", 55000),
                ("class_paladin", 12000),
                ("class_siege_high", 2300),
                ("class_range0", 7100),
                ("class_demon0", 3600),
                ("class_rewrite", 25000),
                ("class_dead", 29000),
                ("msg", 39000),
                ("update", 73000),
                ("siege", 22000),
                ("siege_noprogs", 15000),
                ("sz_fatal", 6900),
                ("overflowed", 3200),
                ("prefixed", 47000),
                ("self", 17000),
                ("ping_none", 16000),
                ("ping_mean", 56000),
                ("ping_intmin", 15000),
            ],
        ),
        "h2" => (
            include_str!("fixtures/h2.txt"),
            &[
                ("add", 230000),
                ("add_reuse", 125000),
                ("add_append", 100000),
                ("add_full", 550),
                ("add_bad", 27000),
                ("add_stale_mask", 19000),
                ("add_all255", 10000),
                ("remove_found", 60000),
                ("remove_shift", 54000),
                ("remove_missing", 82000),
                ("remove_bad", 11000),
                ("list", 70000),
                ("list_big", 2300),
                ("write", 70000),
                ("write_big", 2000),
                ("write_fail", 10000),
                ("filter_match", 82000),
                ("filter_nomatch", 61000),
                ("filter_ban0", 43000),
                ("filter_ban_odd", 28000),
                ("filter_free_hit", 4400),
                ("sendban", 72000),
                ("sep_other", 84000),
                ("trailing", 17000),
                ("wrap", 59000),
                ("huge", 41000),
                ("group100", 21000),
                ("group127", 11000),
                ("lead0", 64000),
                ("zero", 76000),
                ("from_entry", 82000),
                ("bad_empty", 1500),
                ("bad_start", 13000),
                ("bad_after", 23000),
                ("long_rust", 1000),
            ],
        ),
        "h3" => (
            include_str!("fixtures/h3.txt"),
            &[
                ("checklog", 100000),
                ("cl_swap_high", 9000),
                ("cl_swap_time", 30000),
                ("cl_noswap_empty", 26000),
                ("cl_noswap_recent", 34000),
                ("cl_wrap", 3300),
                ("ping_word", 25000),
                ("ping_char", 18000),
                ("ack", 18000),
                ("echo", 29000),
                ("echo_full", 550),
                ("status", 24000),
                ("status_rows", 320000),
                ("log_nack_seq", 5400),
                ("log_nack_nofile", 6100),
                ("log_sent", 13000),
                ("log_trunc", 300),
                ("log_spill", 500),
                ("log_noarg", 7200),
                ("connect", 25000),
                ("rcon_good", 14000),
                ("rcon_bad", 7000),
                ("rcon_near", 1200),
                ("rcon_nopw", 5300),
                ("rcon_fill", 1200),
                ("rcon_many", 1200),
                ("rcon_stale", 12700),
                ("rcon_stale_full", 6300),
                ("bad", 108000),
                ("bad_empty", 10000),
                ("secondline", 29000),
                ("longline", 5700),
                ("badheader", 21000),
                ("short", 8900),
                ("nul", 14500),
                ("quoted", 20000),
                ("comment", 20000),
                ("scripted", 15000),
                ("script_nl", 3700),
            ],
        ),
        _ => panic!("expected h1, h2 or h3"),
    }
}

fn driver() -> Command {
    let mut command = Command::new("timeout");
    command.args(["-k", "10"]);
    command.arg(env::var_os("PACKET_TIMEOUT").unwrap());
    command.arg(env::var_os("PACKET_DRIVER").unwrap());
    command
}

fn outcome(line: &str, key: &str) -> usize {
    line.split_ascii_whitespace()
        .filter_map(|s| s.split_once('='))
        .find(|&(name, _)| name == key)
        .unwrap_or_else(|| panic!("missing {key}"))
        .1
        .parse()
        .unwrap()
}

#[test]
fn replay() {
    let (fixture, floors) = suite();
    let requested = env::var("PACKET_MUTATION_CASES")
        .map(|s| s.parse().unwrap())
        .unwrap_or(CASES);
    assert!((1..=CASES).contains(&requested));
    // A mutant may ask for a prefix; always complete its last batch.
    let ends = [1, 10, 100].into_iter().chain((1000..=CASES).step_by(1000));
    let count = ends.clone().find(|&n| n >= requested).unwrap();
    let mut expected = fixture.lines();
    let mut child = driver()
        .arg(count.to_string())
        .stdout(Stdio::piped())
        .spawn()
        .unwrap();
    let mut lines = BufReader::new(child.stdout.take().unwrap()).lines();
    let mut next = || lines.next().expect("incomplete driver output").unwrap();
    let layout = next();
    assert!(layout.starts_with("layouts:"), "{layout}");
    println!("{layout}");
    for end in ends.take_while(|&end| end <= count) {
        let want = expected.next().expect("truncated packet fixture");
        assert!(want.starts_with(&format!("batch {end} ")));
        let got = next();
        if got != want {
            // Closing the pipe lets a fail-fast mutation stop on the next flush.
            drop(lines);
            child.wait().unwrap();
            panic!("MISMATCH through case {end}: {want} vs {got}");
        }
    }
    let totals = next();
    assert!(totals.starts_with("outcomes:"));
    assert_eq!(outcome(&totals, "cases"), count);
    if env::var("PACKET_PART").unwrap() == "h1" {
        for name in ["stale", "endless", "quote_refused"] {
            assert_eq!(outcome(&totals, name), 0, "MISMATCH {name}");
        }
    }
    println!("{totals}");
    if count == CASES {
        for &(key, floor) in floors {
            assert!(outcome(&totals, key) >= floor, "MISMATCH {key} below {floor}");
        }
        assert_eq!(expected.next(), Some(totals.as_str()), "MISMATCH outcomes");
        for want in expected {
            assert_eq!(next(), want, "MISMATCH supplementary counts");
        }
        assert!(lines.next().is_none(), "unexpected driver output");
    } else {
        for line in lines {
            line.unwrap();
        }
    }
    assert!(child.wait().unwrap().success(), "driver failed or timed out");
    println!("sv_main_hw replay: PASS ({count} cases)");
}

#[test]
fn properties() {
    let output = driver().arg("--properties").output().unwrap();
    assert!(output.status.success());
    let text = std::str::from_utf8(&output.stdout).unwrap();
    let mut got = text.split_ascii_whitespace().map(|s| s.parse::<i32>().unwrap());
    match env::var("PACKET_PART").unwrap().as_str() {
        "h1" => {
            // Positive frames are 1/64 .. n/64 seconds. The arithmetic
            // progression's mean ignores the remaining negative/zero samples.
            for n in 0..=64 {
                let ping = if n == 0 { 9999 } else { (n + 1) * 1000 / 128 };
                assert_eq!(got.next(), Some(ping), "positive frames: {n}");
            }
        }
        "h2" => {
            // addip 17.0.23.0 must wildcard octets two and four. A match
            // returns the actual ban setting, not a normalized boolean.
            for ban in -1..=2 {
                for octet in [17, 0, 23, 0] {
                    for n in 0..=255 {
                        let hit = octet == 0 || octet == n;
                        let result = if hit { ban } else { i32::from(ban == 0) };
                        assert_eq!(got.next(), Some(result), "octet {octet}, n={n}, ban={ban}");
                    }
                }
            }
        }
        "h3" => {
            // At exactly ten minutes and exactly 4096 bytes no swap is due.
            for size in [0, 1, 4095, 4096, 4097] {
                for age in 599..=601 {
                    let expected = if size == 4097 || (size != 0 && age == 601) {
                        [i32::MIN, 13 + age, 0, size]
                    } else {
                        [i32::MAX, 13, 42, size]
                    };
                    for value in expected {
                        assert_eq!(got.next(), Some(value), "size={size}, age={age}");
                    }
                }
            }
        }
        _ => unreachable!(),
    }
    assert_eq!(got.next(), None);
}
