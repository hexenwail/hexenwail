// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Hexenwail contributors.
use hexen_tools::progs::*;

#[test]
fn v6_limits_and_raw_operands() {
    let mut p = Program {
        statements: vec![Statement {
            op: OP_IFNOT,
            a: 65535,
            b: -32768,
            c: 0,
        }],
        version: 6,
        ..Program::default()
    };
    assert_eq!(p.select_version(-1), Ok(6));
    let data = p.encode().unwrap();
    assert_eq!(&data[60..], &[50, 0, 255, 255, 0, 128, 0, 0]);
    assert_eq!(Program::decode(&data).unwrap().statements[0].b, 32768);
    p.statements[0].b = -32769;
    assert_eq!(p.select_version(-1), Ok(7));
    assert!(p.select_version(6).is_err());
    assert!(p.encode().is_err());
    p.version = 7;
    let data = p.encode().unwrap();
    assert_eq!(&data[60..64], &[0, 0, 50, 0]);
    assert_eq!(Program::decode(&data).unwrap(), p);
    for end in 0..data.len() {
        assert!(Program::decode(&data[..end]).is_err());
    }
}

#[test]
fn trailing_builtin_and_global_count() {
    let mut p = Program {
        globals: vec![0; 65530],
        functions: vec![
            Function::default(),
            Function {
                first_statement: -1,
                parm_start: 65530,
                numparms: 2,
                parm_size: [3, 3, 0, 0, 0, 0, 0, 0],
                ..Function::default()
            },
        ],
        ..Program::default()
    };
    p.reserve_global_tail().unwrap();
    assert_eq!(p.globals.len(), 65536);
    assert_eq!(p.select_version(-1), Ok(7));
    assert!(p.select_version(6).is_err());
    p.globals.resize(262143, 0);
    assert!(p.reserve_global_tail().is_err());
}

#[test]
fn directory_checks_before_slicing() {
    let mut data = [0u8; 60];
    data[0] = 7;
    for index in 2..14 {
        data[index * 4..index * 4 + 4].fill(255);
        assert!(Program::decode(&data).is_err());
        data[index * 4..index * 4 + 4].fill(0);
    }
}
