// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Hexenwail contributors.
use hexen_tools::{bsp::Bsp, parse, parse_float};

#[test]
fn tokens_and_vector_cursor() {
    let mut text = b"// ignore\n { /**/ \"\" \"a b\" xyz:' }\0stale".as_slice();
    for expected in ["{", "", "a b", "xyz", ":", "'", "}"] {
        assert_eq!(parse(&mut text).unwrap(), Some(expected.as_bytes()));
    }
    assert!(parse(&mut text).unwrap().is_none());
    assert!(parse(&mut &[b'a'; 1024][..]).is_err());
    let mut numbers = b" 1.25e2 -.5 2e+z".as_slice();
    for expected in [125.0, -0.5, 2.0] {
        assert_eq!(parse_float(&mut numbers), Some(expected));
    }
    assert_eq!(numbers, b"e+z");
}

#[test]
fn checked_directory_and_limits() {
    let mut header = [0; 124];
    header[0] = 29;
    for n in [0, 3, 123] {
        assert!(Bsp::decode(&header[..n], "room")
            .unwrap_err()
            .contains("incomplete"));
    }
    header[4..8].copy_from_slice(&(-1i32).to_le_bytes());
    assert!(Bsp::decode(&header, "room")
        .unwrap_err()
        .contains("lump 0 outside"));
    header[4..8].fill(0);
    header[16] = 1;
    assert_eq!(
        Bsp::decode(&header, "room").unwrap_err(),
        "CopyLump: odd lump size"
    );
    let mut image = vec![0; 81921];
    image[0] = 29;
    image[8..12].copy_from_slice(&81921i32.to_le_bytes());
    assert!(Bsp::decode(&image, "room")
        .unwrap_err()
        .contains("entdatasize = 81921"));
}

#[test]
fn signed_children_unsigned_faces_and_lump_alignment() {
    for wide in [false, true] {
        let mut bytes = vec![0; 124];
        bytes[..4].copy_from_slice(if wide { b"BSP2" } else { &[29, 0, 0, 0] });
        let len = if wide { 44u8 } else { 24 };
        for i in [1, 10, 3, 5, 6, 7, 9, 11, 13, 12, 14, 8, 4, 0, 2] {
            bytes[4 + 8 * i] = bytes.len() as u8;
            if i == 5 {
                bytes[8 + 8 * i] = len;
                bytes.resize(124 + len as usize, 0);
                let n = if wide { 4 } else { 2 };
                bytes[128..128 + n].copy_from_slice(&(-123i32).to_le_bytes()[..n]);
                let pos = bytes.len() - 2 * n;
                bytes[pos..pos + n].copy_from_slice(&65534u32.to_le_bytes()[..n]);
            }
            if i == 11 {
                bytes[8 + 8 * i] = if wide { 4 } else { 2 };
                bytes.extend_from_slice(&65533u32.to_le_bytes());
            }
        }
        let bsp = Bsp::decode(&bytes, "test").unwrap();
        assert_eq!(bsp.nodes[0].children[0], -123);
        assert_eq!(bsp.nodes[0].firstface, 65534);
        assert_eq!(bsp.marksurfaces, [65533]);
        assert_eq!(bsp.encode().unwrap(), bytes);
    }
}
