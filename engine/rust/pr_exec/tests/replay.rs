// SPDX-License-Identifier: GPL-2.0-or-later
use std::{env, process::Command};

fn run(target: &str, args: &[&str]) -> String {
    let output =
        Command::new(std::path::PathBuf::from(env::var_os("VM_BIN").unwrap()).join(target))
            .args(args)
            .output()
            .unwrap();
    assert!(
        output.status.success(),
        "{target}: {}: {}",
        output.status,
        String::from_utf8_lossy(&output.stderr)
    );
    String::from_utf8(output.stdout).unwrap()
}

fn check<'a>(name: &str, actual: impl Iterator<Item = &'a str>, expected: &str, count: usize) {
    let mut actual = actual;
    assert_eq!(expected.lines().count(), count, "{name}");
    for (i, want) in expected.lines().enumerate() {
        assert_eq!(actual.next(), Some(want), "{name}: record {}", i + 1);
    }
    assert_eq!(actual.next(), None, "{name}");
}

#[test]
fn frozen() {
    for (target, records, n, images, checkpoints) in [
        (
            "h2",
            include_str!("fixtures/h2.txt"),
            332,
            include_str!("fixtures/h2-images.txt"),
            36,
        ),
        (
            "hw",
            include_str!("fixtures/hw.txt"),
            329,
            include_str!("fixtures/hw-images.txt"),
            52,
        ),
    ] {
        let output = run(target, &[]);
        check(
            target,
            output.lines().filter(|s| {
                matches!(
                    s.split_whitespace().next(),
                    Some("flow" | "frame" | "ops" | "entity" | "random")
                )
            }),
            records,
            n,
        );
        if env::var_os("VM_GAMECODE").is_some_and(|v| !v.is_empty()) {
            check(
                target,
                output
                    .lines()
                    .filter(|s| s.starts_with("image ") || s.starts_with("program ")),
                images,
                checkpoints,
            );
        }
        for line in output
            .lines()
            .filter(|s| s.starts_with(target) || s.starts_with("program "))
        {
            println!("{line}");
        }
    }
}

#[test]
fn branch_tests_bits_not_float_equality() {
    for target in ["h2", "hw"] {
        let mut seen = [[false; 33]; 2];
        for row in run(target, &["--truth"]).lines() {
            let [positive, bits, pc]: [u32; 3] = row
                .split_whitespace()
                .map(|word| word.parse().unwrap())
                .collect::<Vec<_>>()
                .try_into()
                .unwrap();
            assert!(bits == 0 || bits.is_power_of_two());
            assert_eq!(
                pc,
                2 + u32::from((bits != 0) == (positive == 1)),
                "{target} {row}"
            );
            let visited = &mut seen[positive as usize][bits.trailing_zeros() as usize];
            assert!(!*visited);
            *visited = true;
        }
        assert_eq!(seen, [[true; 33]; 2]);
    }
}
