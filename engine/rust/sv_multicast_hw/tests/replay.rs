// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Hexenwail contributors.
#[path = "../../sv_user_hw/tests/native/mod.rs"]
mod native;

#[test]
fn frozen() {
    let output = native::replay(include_str!("fixtures/records.txt"));
    let mut rows = output.lines();
    assert!(rows.next().unwrap().starts_with("rows 65 12 "));
    let mut sends = 0;
    let mut fatal = 0;
    let mut stages = rows.filter(|row| match row.split_once(' ').unwrap().0 {
        "stage" => true,
        "send" => { sends += 1; false }
        "fatal" => { fatal += 1; false }
        kind => panic!("unexpected record {kind}"),
    });
    // Every possible stage limit from the largest atomic write through
    // exact fit. Require the full sequence for each packet type.
    let mut cases = 0;
    for (name, length) in [
        ("STOP", 5), ("UPDATE", 11), ("BOTH", 14), ("PARTICLE", 14),
        ("PARTICLE2", 37), ("PARTICLE3", 16), ("PARTICLE4", 14),
    ] {
        let first = if name == "PARTICLE2" { 4 } else { 2 };
        for size in first..=length {
            let row = stages.next().unwrap();
            assert!(row.starts_with(&format!("stage {name} {size} ")), "{row}");
            cases += 1;
        }
    }
    assert!(stages.next().is_none());
    assert_eq!((sends, fatal, cases), (60, 12, 102));
    println!("{sends} sends, {fatal} fatal children, {cases} stage boundaries");
}

#[test]
fn recipients() {
    // One visible leaf on a 65-leaf map. In each window of 32 players
    // exactly one slot should receive the payload, or none if out of range.
    let output = native::probe();
    let mut rows = output.lines();
    for reliable in [false, true] {
        for leaf in 0..65 {
            for start in [0, 32, 64] {
                let slot = (leaf + 65 - start) % 65;
                let mask = 1u32.checked_shl(slot).unwrap_or(0);
                let expected = if reliable { [mask, 0, mask] } else { [mask, mask, 0] };
                let row = rows.next().unwrap();
                assert!(row.split_ascii_whitespace().map(|x| x.parse::<u32>().unwrap()).eq(expected),
                        "leaf {leaf} start {start} reliable {reliable}: {row}");
            }
        }
    }
    assert!(rows.next().is_none());
}

#[test]
fn cpu_budget() {
    native::budget(2); // 2 x 60,000 mixed sends per implementation
}
