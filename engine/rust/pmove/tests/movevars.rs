// SPDX-License-Identifier: GPL-2.0-or-later
// Copyright (C) 2026 Hexenwail contributors.
use std::{env, path::PathBuf, process::Command};

fn output(host: &str) -> Vec<u8> {
    let path = PathBuf::from(env::var_os("OUT").unwrap()).join(host);
    let result = Command::new(path).output().unwrap();
    assert!(
        result.status.success(),
        "{}",
        String::from_utf8_lossy(&result.stderr)
    );
    result.stdout
}

#[test]
fn map_spawn_copies_cvar_bits_and_resets_player_gravity() {
    let data = output("snapshot");
    assert_eq!(data.len(), 4096 * 40);
    let mut seed = 0x4d564152u32;
    for (n, vars) in data.chunks_exact(40).enumerate() {
        for (field, bytes) in vars.chunks_exact(4).enumerate() {
            let expected = if field == 9 {
                1.0f32.to_bits()
            } else {
                seed = seed.wrapping_mul(1664525).wrapping_add(1013904223);
                if n == 0 {
                    (-0.0f32).to_bits()
                } else {
                    seed
                }
            };
            assert_eq!(bytes, expected.to_ne_bytes(), "spawn {n}, field {field}");
        }
    }
}

#[test]
fn signon_at_every_prefix() {
    let expected = include_str!("fixtures/serverdata.txt");
    let actual = String::from_utf8(output("serverdata")).unwrap();
    let mut rows = actual.lines();
    assert!(rows.next().unwrap().starts_with("25 -1 1 "));
    for protocol in [100, 24, 25, 26, 23, 27, 99, 101] {
        // Two longs, two NULs, a slot, ten floats and a trailing byte.
        for (case, strings) in [7, 0, 1086, 65, 1026, 2050].iter().enumerate() {
            let prefix = format!("{protocol} {case} {} ", 53 + strings);
            assert!(rows.next().unwrap().starts_with(&prefix), "{prefix}");
        }
    }
    assert!(rows.next().is_none());
    assert_eq!(actual, expected);
}
