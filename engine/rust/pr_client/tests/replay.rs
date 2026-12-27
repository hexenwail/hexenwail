// SPDX-License-Identifier: GPL-2.0-or-later
use std::{path::Path, process::Command};

const GL: &str = include_str!("fixtures/gl.txt");
const SOFT: &str = include_str!("fixtures/soft.txt");

fn run(renderer: &str, args: &[&str]) -> String {
    let output = Command::new(Path::new(env!("OUT_DIR")).join(renderer))
        .args(args)
        .output()
        .unwrap();
    assert_eq!(
        output.status.code(),
        Some(0),
        "{renderer}: {}",
        String::from_utf8_lossy(&output.stderr)
    );
    String::from_utf8(output.stdout).unwrap()
}

#[test]
fn client_replay() {
    for (renderer, expected) in [("gl", GL), ("soft", SOFT)] {
        for (prefix, count) in [
            ("image ", 11),
            ("hunk ", 7),
            ("state reject ", 7),
            ("enter ", 9),
            ("context ", 9),
            ("#", 61),
            ("error ", 2),
            ("state abort ", 2),
            ("state recovered ", 2),
        ] {
            let records = expected.lines().filter(|s| s.starts_with(prefix)).count();
            assert!(records >= count, "{renderer}: {records} {prefix}records");
        }
        let actual = run(renderer, &[]);
        let mut lines = actual.split_inclusive('\n');
        for (i, line) in expected.split_inclusive('\n').enumerate() {
            assert_eq!(lines.next(), Some(line), "{renderer} line {}", i + 1);
        }
        assert_eq!(lines.next(), None, "{renderer}: trailing output");
    }
}

// Vary every optional entry together with the mandatory HUD. A server-side
// abort must reset the stacks without releasing a loaded client. Model the
// persistent parameter block too: shutdown gets no arguments but can still
// see the previous call's words, including the engine version from init.
#[test]
fn entry_matrix() {
    for renderer in ["gl", "soft"] {
        let trace = run(renderer, &["--matrix"]);
        let mut cases = trace.split("matrix ");
        assert_eq!(cases.next(), Some(""));
        for mask in 0..16 {
            let mut lines = cases.next().unwrap().lines();
            let (id, version) = lines.next().unwrap().split_once(' ').unwrap();
            assert_eq!(id.parse::<i32>().unwrap(), mask);
            let active = mask & 4 != 0;
            let scores = active && mask & 8 != 0;
            let mut words = [0u32; 7];
            let outcome = lines.next_back().unwrap();
            let mut entries = lines.filter(|line| line.starts_with("enter "));
            for (flag, name, function, argc) in [
                (1, "CSQC_Init", 1, 3),
                (4, "CSQC_DrawHud", 5, 2),
                (8, "CSQC_DrawScores", 4, 2),
                (2, "CSQC_Shutdown", 2, 0),
            ] {
                if !active || mask & flag == 0 {
                    continue;
                }
                if flag == 1 {
                    words[3] = (-1i32) as u32;
                    words[6] = u32::from_str_radix(version, 16).unwrap();
                } else if flag == 4 || flag == 8 {
                    words[0] = ((320 + mask) as f32).to_bits();
                    words[1] = ((480 - mask) as f32).to_bits();
                    words[3] = if flag == 8 { 1f32.to_bits() } else { 0 };
                }
                let line = entries.next().unwrap();
                assert!(line.starts_with(&format!("enter {name} fn {function} argc {argc} edict ")));
                let mut args = line.split_whitespace().skip(10);
                for word in words {
                    let actual = u32::from_str_radix(args.next().unwrap(), 16).unwrap();
                    assert_eq!(actual, word, "{renderer} mask {mask} {name}");
                }
                assert_eq!(args.next(), None);
            }
            assert_eq!(entries.next(), None);
            let active = i32::from(active);
            let expected = format!(
                "outcome {active} {active} {active} {} 0 {}",
                i32::from(scores),
                mask + 1
            );
            assert_eq!(outcome, expected, "{renderer} mask {mask}");
        }
        assert_eq!(cases.next(), None);
    }
}
