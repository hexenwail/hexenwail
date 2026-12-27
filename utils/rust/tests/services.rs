// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Hexenwail contributors.
use hexen_tools::{default_extension, parse};
use std::{fs, path::PathBuf, process::Command};

#[test]
fn token_boundaries() {
    let cases: &[(&[u8], &[&[u8]])] = &[
        (
            b"\r\n // skip\n/* also */  /**/\tprogs.dat\n\"a b.hc\" // tail",
            &[b"progs.dat", b"a b.hc"],
        ),
        (
            b"{key:'value'(a:b)} \"\"\"//literal /*x*/\n{}\"end",
            &[
                b"{",
                b"key",
                b":",
                b"'",
                b"value",
                b"'",
                b"(",
                b"a",
                b":",
                b"b",
                b")",
                b"}",
                b"",
                b"//literal /*x*/\n{}",
                b"end",
            ],
        ),
        (
            b"a//b c/**/d mid\"quote / /*unterminated*",
            &[b"a//b", b"c/**/d", b"mid\"quote", b"/"],
        ),
        (
            b"\"\xc0\xfe\" \"unterminated\0tail",
            &[b"\xc0\xfe", b"unterminated"],
        ),
    ];
    for &(mut bytes, words) in cases {
        for &word in words {
            let before = bytes.len();
            assert_eq!(parse(&mut bytes).unwrap(), Some(word));
            assert!(bytes.len() < before);
        }
        assert_eq!(parse(&mut bytes).unwrap(), None);
    }
    for quote in ["", "\""] {
        for n in [1023, 1024] {
            let token = "x".repeat(n);
            let line = format!("{quote}{token}{quote}:tail");
            let mut bytes = line.as_bytes();
            if n == 1023 {
                assert_eq!(parse(&mut bytes).unwrap(), Some(token.as_bytes()));
                assert_eq!(bytes, b":tail");
            } else {
                assert_eq!(parse(&mut bytes).unwrap_err(), "COM_Parse: token too large");
            }
        }
    }
}

#[test]
fn extensions() {
    for (name, want) in [
        ("", ""),
        (".", "..map"),
        ("..", ".."),
        (".foo", ".foo.map"),
        ("x/.foo", "x/.foo"),
        ("x.y/z", "x.y/z.map"),
        ("dir.v1/test.multi.hc", "dir.v1/test.multi.hc"),
        ("a.", "a."),
        ("/abs/x.map", "/abs/x.map"),
    ] {
        let mut path = PathBuf::from(name);
        default_extension(&mut path, ".map");
        assert_eq!(path.as_os_str(), want);
    }
}

#[test]
#[cfg(unix)]
fn archive_and_directory_walk() {
    struct Work(PathBuf);
    impl Drop for Work {
        fn drop(&mut self) {
            let _ = fs::remove_dir_all(&self.0);
        }
    }
    let path = std::env::temp_dir().join(format!("hexen-services-{}", std::process::id()));
    fs::create_dir(&path).unwrap();
    let root = Work(path);
    let game = root.0.join("h2mp/data1/H2Mp/portals");
    let deep = game.join("m".repeat(140)).join("n".repeat(135));
    fs::create_dir_all(&deep).unwrap();
    fs::write(
        deep.join("door.map"),
        b"{\n\"classname\" \"info_null\"\n\"targetname\" \"needle\"\n\"origin\" \"1 2 3\"\n}\n",
    )
    .unwrap();
    let found = Command::new(env!("CARGO_BIN_EXE_mapsearch"))
        .current_dir(&game)
        .args(["info_null", "targetname"])
        .output()
        .unwrap();
    let text = String::from_utf8_lossy(&found.stdout);
    assert!(
        found.status.success() && text.contains("needle") && text.contains("1 file matched"),
        "{text}"
    );
    let pack = || {
        Command::new(env!("CARGO_BIN_EXE_qfiles"))
            .current_dir(&deep)
            .args(["-pak", "1"])
            .output()
            .unwrap()
    };
    fs::write(
        deep.join("files.dat"),
        b"0\n0\n3\n1 skip\n0x2 source.dat\n03 tail\n",
    )
    .unwrap();
    let absent = pack();
    assert!(!absent.status.success());
    assert!(String::from_utf8_lossy(&absent.stdout).contains("source.dat"));
    let bytes: Vec<_> = (0..8193).map(|n| n as u8).collect();
    fs::write(game.join("source.dat"), &bytes).unwrap();
    fs::write(game.join("tail"), b"\xff\0").unwrap();
    assert!(pack().status.success());
    let mut expected = b"PACK".to_vec();
    expected.extend(8207u32.to_le_bytes());
    expected.extend(128u32.to_le_bytes());
    expected.extend(bytes);
    expected.extend([255, 0]);
    for (name, start, len) in [("source.dat", 12u32, 8193u32), ("tail", 8205, 2)] {
        let mut field = [0; 56];
        field[..name.len()].copy_from_slice(name.as_bytes());
        expected.extend(field);
        expected.extend(start.to_le_bytes());
        expected.extend(len.to_le_bytes());
    }
    assert_eq!(fs::read(game.join("pak1.pak")).unwrap(), expected);
}
