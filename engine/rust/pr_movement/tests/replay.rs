// SPDX-License-Identifier: GPL-2.0-or-later
use std::{path::Path, process::Command};

include!(concat!(env!("OUT_DIR"), "/shared_abi.rs"));

#[path = "../../src/c_cast.rs"]
mod c_cast;
#[path = "../../src/pr_movement.rs"]
mod movement;

#[test]
fn movement_and_callbacks() {
    for (host, expected, snapshots, pursuits, cancelled) in [
        ("h2", include_str!("fixtures/h2.txt"), 38, 3, 0),
        ("h2-checked", include_str!("fixtures/h2-checked.txt"), 40, 4, 2),
        ("hw", include_str!("fixtures/hw.txt"), 21, 0, 0),
    ] {
        for (kind, count) in [
            ("trace ", 2), ("step ", 2), ("pvs ", 12), ("check ", 12),
            ("words 64 ", snapshots), ("Parm 0 not a client", 2), ("lookup ", 3),
            ("pursue ", pursuits), ("callback 1", cancelled),
        ] {
            assert_eq!(expected.lines().filter(|s| s.starts_with(kind)).count(), count, "{host} {kind}");
        }
        let out = Command::new(Path::new(env!("OUT_DIR")).join(host)).output().unwrap();
        assert!(out.status.success(), "{host}: {} {}", out.status, String::from_utf8_lossy(&out.stderr));
        let mut lines = std::str::from_utf8(&out.stdout).unwrap().split_inclusive('\n');
        for (index, line) in expected.split_inclusive('\n').enumerate() {
            assert_eq!(lines.next(), Some(line), "{host} line {}", index + 1);
        }
        assert_eq!(lines.next(), None, "{host} extra output");
    }
}

// Exercise each bit independently. Leaf zero is solid; valid leaves are
// one-based. Cache writes copy complete bytes and leave all other bytes alone.
#[test]
fn visibility_and_cache_bounds() {
    // Returning the right fallback is not enough if it reads past the row.
    for leaf in [None, Some(0), Some(66), Some(usize::MAX)] {
        assert_eq!(pvs::leaf(leaf, 65, |_| panic!("read for leaf {leaf:?}")), None);
    }

    const BYTES: usize = 17;
    for hot in 1..=BYTES * 8 {
        let mut source = [0_u8; BYTES];
        source[(hot - 1) / 8] = 1 << ((hot - 1) % 8);
        for leaves in 0..=BYTES * 8 {
            for capacity in [0, 1, 8, BYTES] {
                let mut dest = [0xa5; BYTES + 2];
                let mut expected = dest;
                for bit in (0..leaves.min(capacity * 8)).step_by(8) {
                    expected[1 + bit / 8] = source[bit / 8];
                }
                unsafe {
                    movement::VM_CachePVS(dest[1..].as_mut_ptr(), capacity, source.as_ptr(), leaves as i32);
                }
                assert_eq!(dest, expected, "leaf count {leaves}, capacity {capacity}");
            }
            for leaf in -1..=BYTES as i32 * 8 + 1 {
                let visible = unsafe { movement::VM_CheckVisible(source.as_ptr(), leaf, leaves as i32) };
                assert_eq!(visible, i32::from(leaf == hot as i32 && hot <= leaves));
            }
        }
    }
}
