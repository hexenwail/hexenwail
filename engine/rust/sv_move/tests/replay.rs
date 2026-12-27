// SPDX-License-Identifier: GPL-2.0-or-later
use std::env;
use std::process::Command;

#[test]
fn monster_movement() {
    let (fixture, pursuit) = match env::var("VARIANT").unwrap().as_str() {
        "h2" => (include_str!("fixtures/h2.txt"), 12),
        "hw" => (include_str!("fixtures/hw.txt"), 0),
        _ => panic!("unknown movement variant"),
    };
    let output = Command::new("timeout")
        .args(["-k", "10"])
        .arg(env::var("HARNESS_TIMEOUT").unwrap_or_else(|_| "600".into()))
        .arg(env::var_os("MOVEMENT_DRIVER").unwrap())
        .output()
        .unwrap();
    eprint!("{}", String::from_utf8_lossy(&output.stderr));
    let text = String::from_utf8(output.stdout).unwrap();
    let mut actual = text.lines();
    let mut expected = fixture.lines();
    let mut cases = 0;
    let mut check = |prefix: String| {
        let line = actual.next().expect("truncated movement replay");
        assert_eq!(Some(line), expected.next(), "MISMATCH {prefix}");
        let hash = line.strip_prefix(&prefix).expect("unexpected movement record");
        assert_eq!(hash.len(), 16);
        u64::from_str_radix(hash, 16).unwrap();
    };
    for top in [0, 18, 19, 24] {
        check(format!("board {top} {} ", i32::from(top <= 18)));
        cases += 1;
    }
    for worlds in (20..=3000).step_by(20) {
        cases += 20 * 60;
        check(format!("worlds {worlds} {cases} "));
    }
    for (index, success) in [0, 1, 0, 1].iter().enumerate() {
        check(format!("flight {index} {success} "));
    }
    for (nested, order) in [45, 4675].iter().enumerate() {
        check(format!("walk {nested} {order} "));
    }
    assert!(expected.next().is_none());
    // No C analogue: pursuit checks, cancelled step and two aborted walks.
    assert_eq!(actual.next().unwrap(), format!("properties {pursuit} 3"));
    assert!(actual.next().is_none());
    assert!(output.status.success(), "movement driver: {}", output.status);
    println!("sv_move replay: PASS ({cases} cases)");
}
