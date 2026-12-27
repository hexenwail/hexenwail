// SPDX-License-Identifier: GPL-2.0-or-later
// Copyright (C) 2026 Hexenwail contributors.
use std::env;
use std::io::{BufRead, BufReader};
use std::process::{Command, Stdio};

const BATCH: usize = 500;
const CASES: usize = 200_000;

// The replay driver also exposes the first batch's fields for checks that
// don't depend on either the digest or the original encoder.
fn packed(p: &[i32]) {
    let &[missiles, ravens, second, twice, size] = p else { panic!("bad packed probe") };
    let missile_bytes = if missiles > 0 { 2 + 5 * missiles.min(32) } else { 0 };
    let raven_bytes = if ravens + second > 0 { 3 + 6 * (ravens.min(32) + second.min(32)) } else { 0 };
    assert_eq!(size, (1 + twice) * (missile_bytes + raven_bytes), "MISMATCH packed wire length");
}

fn alpha(p: &[i32]) {
    // Each pair is (name relative to "alpha", offset); -1 denotes a missing def.
    let fields = p[2..].chunks_exact(2).take(p[1].max(0) as usize);
    let first = fields.filter(|f| f[0] == 0).map(|f| f[1]).next();
    assert_eq!(p[0], first.unwrap_or(-1), "MISMATCH first declared alpha field");
}

fn inventory(p: &[i32]) {
    let &[fatal, send_all, current, unchanged, edict_untouched] = p else { panic!("bad inventory probe") };
    assert_eq!(edict_untouched, 1, "MISMATCH inventory modified source edict");
    assert_eq!(send_all, 0, "MISMATCH send_all_v not consumed");
    assert_eq!(if fatal != 0 { unchanged } else { current }, 1, "MISMATCH old_v commit");
}

fn frame(p: &[i32]) {
    let numbers = &p[2..];
    assert_eq!(numbers.len(), p[1] as usize, "MISMATCH frame length");
    assert!(numbers.len() <= 64 && numbers.iter().all(|&n| (33..p[0]).contains(&n)),
            "MISMATCH non-packet entity in frame");
    assert!(numbers.windows(2).all(|w| w[0] < w[1]), "MISMATCH frame ordering");
}

fn replay(slice: &str, fixture: &str, directed: usize, property: fn(&[i32])) {
    let count: usize = env::var("REPLAY_CASES").unwrap().parse().unwrap();
    assert!((BATCH..=CASES).contains(&count) && count % BATCH == 0);
    let mut records = fixture.lines();
    for end in (BATCH..=CASES).step_by(BATCH) {
        let record = records.next().unwrap();
        assert!(record.starts_with(&format!("batch {end} ")), "missing frozen batch {end}");
    }
    if directed != 0 {
        assert!(records.next().unwrap().starts_with(&format!("directed {directed} ")));
    }
    let outcomes = records.next().unwrap();
    assert!(outcomes.starts_with("outcomes: ") && records.next().is_none());

    // The release staticlib has its own panic handler. Run it in a child,
    // linked only to hwsv's targets and the case generator, never c_ref_*.
    let mut child = Command::new("timeout")
        .args(["-k", "10", &env::var("LIMIT").unwrap()])
        .arg(format!("{}/{slice}", env::var("OUT").unwrap()))
        .arg(count.to_string())
        .stdout(Stdio::piped())
        .spawn().unwrap();
    let mut output = BufReader::new(child.stdout.take().unwrap());
    let mut line = String::new();
    let mut probes = 0;
    let mut values = Vec::new();
    let mut observed = fixture.lines().take(count / BATCH);
    let mut tail = fixture.lines().skip(CASES / BATCH);
    let mut checked = 0;
    let mut finished = false;
    loop {
        line.clear();
        if output.read_line(&mut line).unwrap() == 0 { break; }
        let actual = line.trim_end();
        if let Some(data) = actual.strip_prefix("probe ") {
            assert_eq!(checked, 0);
            values.clear();
            values.extend(data.split_ascii_whitespace().map(|s| s.parse::<i32>().unwrap()));
            property(&values);
            probes += 1;
            continue;
        }
        assert!(!finished, "extra output: {actual}");
        let want = observed.next().or_else(|| tail.next()).expect("extra record");
        finished = want == outcomes;
        // The mutation runner can request a prefix. Its aggregate counts aren't
        // those of the full corpus, but each batch and directed record still is.
        if finished && count < CASES {
            assert!(actual.starts_with("outcomes: "), "unexpected summary: {actual}");
        } else if actual != want {
            drop(output);
            let _ = child.wait();
            panic!("MISMATCH {slice}: expected {want}, got {actual}");
        }
        checked += 1;
    }
    assert!(child.wait().unwrap().success(), "{slice} driver failed");
    assert!(finished && checked == count / BATCH + usize::from(directed != 0) + 1);
    assert!((200..=BATCH).contains(&probes), "missing independent checks: {probes}");
    if count == CASES { println!("{outcomes}"); }
    println!("{slice}: {probes} independent checks");
    println!("sv_ents_hw replay: PASS ({count} cases)");
}

#[test]
fn replay_g1() { replay("g1", include_str!("fixtures/g1.txt"), 4, packed); }
#[test]
fn replay_g2() { replay("g2", include_str!("fixtures/g2.txt"), 0, alpha); }
#[test]
fn replay_g3() { replay("g3", include_str!("fixtures/g3.txt"), 0, inventory); }
#[test]
fn replay_g4() { replay("g4", include_str!("fixtures/g4.txt"), 1, frame); }
