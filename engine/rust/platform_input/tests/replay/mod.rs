// SPDX-License-Identifier: GPL-2.0-or-later
// Copyright (C) 2026 Hexenwail contributors.
#[path = "../../../src"]
pub mod engine {
    pub mod cvar;
    pub mod platform_input;
}

extern "C" {
    fn input_trace(buffer: *mut u8, size: usize) -> i32;
}

pub fn check(fixture: &str, web: bool) {
    let mut trace = vec![0; fixture.len() + 1];
    let len = unsafe { input_trace(trace.as_mut_ptr(), trace.len()) };
    assert!(len >= 0, "could not capture input trace");
    let actual = std::str::from_utf8(&trace[..len as usize]).unwrap();
    let mut records = actual.split_inclusive('\n');
    let mut counts = std::collections::BTreeMap::new();
    for (index, line) in fixture.split_inclusive('\n').enumerate() {
        assert_eq!(records.next(), Some(line), "input trace line {}", index + 1);
        *counts.entry(line.split_whitespace().next().unwrap()).or_insert(0) += 1;
    }
    assert_eq!(records.next(), None);
    for (kind, floor) in [
        ("scans", 24), ("poll", 136), ("key", if web { 153 } else { 151 }),
        ("log", 50), ("move", if web { 30 } else { 29 }), ("sample", 2),
        ("stop", if web { 20 } else { 18 }), ("rumble", 4), ("LED", 2),
        ("capture", 5), ("console", 3), ("open", 6), ("close", 7), ("set", 15),
        ("hint", 2), ("unblock", 2), ("virtual", 3), ("detach", 3), ("find", 2),
        ("axis", 1), ("button", 1), ("block", 1), ("clear", 1), ("disconnect", 1),
        ("fullscreen", 1), ("hide", 1), ("quit", 1), ("show", 1), ("shutdown", 1),
        ("text", 1), ("toggle", 1),
    ] {
        assert!(counts[kind] >= floor, "too few {kind} records");
    }
}
