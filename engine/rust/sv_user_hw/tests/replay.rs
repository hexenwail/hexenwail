// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Hexenwail contributors.
mod native;

#[test]
fn frozen() {
    let full = include_str!("fixtures/records.txt");
    let (regular, _) = full.split_once("fault ").unwrap();
    let checked = std::env::var("VM_CALLBACKS").as_deref() == Ok("1");
    let output = native::replay(if checked { full } else { regular });
    let mut rows = output.lines();
    let mut events = 0;
    let mut packets = 0;
    let mut scenario = |name: &str, count: usize| {
        let mut fields = rows.next().unwrap().split_ascii_whitespace();
        assert_eq!(fields.next(), Some(name));
        assert_eq!(fields.next().unwrap().parse::<usize>().unwrap(), count);
        packets += count;
        let callbacks = fields.next().unwrap().parse::<usize>().unwrap();
        assert!(callbacks >= count);
        events += callbacks;
        fields.next().unwrap(); // state digest, already checked byte for byte
        fields
    };
    for ms in [0, 1, 49, 50, 51, 100, 101, 120, 255] {
        for drops in [-1, 0, 1, 2, 3, 19, 20, 21] {
            let fields = scenario("recovery", 1);
            assert!(fields.map(|x| x.parse::<i32>().unwrap()).eq([ms, drops]));
        }
    }
    for (name, count) in [
        ("area_order", 3), ("area_limit", 1), ("contacts", 2), ("buttons", 8),
        ("changed_by_qc", 1), ("spectator", 2), ("timers", 4), ("turning", 2),
        ("dead_player", 1), ("walk", 64),
    ] {
        assert_eq!(scenario(name, count).next(), None);
    }
    if checked {
        for index in 0..8 {
            assert!(rows.next().unwrap().starts_with(&format!("fault {index} ")));
        }
    }
    assert!(rows.next().is_none());
    assert_eq!(packets, 160);
    println!("{packets} packets, {events} events; checked VM callbacks: {checked}");
}

#[test]
fn subdivision() {
    // Truncated halves permit 101 ms in two steps and 203 ms in four.
    // Only the first pre-think consumes the impulse, only one post-think
    // and missile pass run for the entire packet.
    let trace = native::probe();
    let mut rows = trace.lines();
    for ms in 0..=255 {
        let parts = match ms {
            0..=50 => 1,
            51..=101 => 2,
            102..=203 => 4,
            _ => 8,
        };
        let mut ops = rows.next().unwrap().split_ascii_whitespace();
        for step in 0..parts {
            let pre = format!("1:{}:{}", ms / parts, if step == 0 { 31 } else { 0 });
            assert_eq!(ops.next(), Some(pre.as_str()), "{ms} ms, step {step}");
            assert_eq!([ops.next(), ops.next()], [Some("2"), Some("3")]);
        }
        assert!(ops.eq(["6", "7", "9"]), "{ms} ms");
    }
    assert!(rows.next().is_none());
}

#[test]
fn cpu_budget() {
    native::budget(4); // 4 x 256 passes of 64 packets per implementation
}
