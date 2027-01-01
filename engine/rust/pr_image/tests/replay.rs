// SPDX-License-Identifier: GPL-2.0-or-later
// Copyright (C) 2026 Hexenwail contributors.
include!(concat!(env!("OUT_DIR"), "/shared_abi.rs"));

#[path = "../../src"]
pub mod production {
    pub mod c_cast;
    pub mod pr_exec;
    pub mod pr_records;
    pub mod pr_image;
    pub mod pr_animation;
}
use production::*;
use pr_animation::*;
use pr_exec::{Function, Program, Statement};
use pr_image::*;
use std::ptr;

const RECORDS: &str = include_str!("fixtures/image.txt");
const BASIS: u64 = 0xcbf29ce484222325;

fn feed(hash: &mut u64, word: u32) {
    for b in word.to_le_bytes() {
        *hash = (*hash ^ u64::from(b)).wrapping_mul(0x100000001b3);
    }
}

fn conversions(lines: &mut std::str::Lines, offset: usize) {
    const COUNT: usize = 65536;
    let mut defs = vec![0xa5; COUNT * 8 + 8];
    let mut code = defs.clone();
    for i in 0..COUNT {
        let n = i as u16;
        let at = offset + 8*i;
        defs[at..at+2].copy_from_slice(&(n ^ 0x8000).to_le_bytes());
        defs[at+2..at+4].copy_from_slice(&n.to_le_bytes());
        defs[at+4..at+8].copy_from_slice(&(i as i32 * 12345).to_le_bytes());
        for (j, word) in [n, n, !n, n ^ 0xaaaa].into_iter().enumerate() {
            code[at+2*j..at+2*j+2].copy_from_slice(&word.to_le_bytes());
        }
    }
    let before = (defs.clone(), code.clone());
    let mut fields: Vec<_> = (0..COUNT+2).map(|_| Definition { pad: 1, kind: 2, ofs: 3, name: 4 }).collect();
    let mut stmts: Vec<_> = (0..COUNT+2).map(|_| Statement { pad: 5, op: 6, a: 7, b: 8, c: 9 }).collect();
    unsafe {
        VM_DecodeDefs(defs.as_ptr().add(offset), fields.as_mut_ptr().add(1), COUNT as i32);
        VM_DecodeStatements(code.as_ptr().add(offset), stmts.as_mut_ptr().add(1), COUNT as i32);
    }
    assert_eq!((defs, code), before);
    for i in [0, COUNT+1] {
        let (d, s) = (&fields[i], &stmts[i]);
        assert_eq!((d.pad, d.kind, d.ofs, d.name), (1, 2, 3, 4));
        assert_eq!((s.pad, s.op, s.a, s.b, s.c), (5, 6, 7, 8, 9));
    }
    for block in 0..16 {
        let mut hash = BASIS;
        for i in block*4096..(block+1)*4096 {
            let (d, s) = (&fields[i+1], &stmts[i+1]);
            let n = i as i32;
            let row = [d.pad as i32, d.kind as i32, d.ofs, d.name, s.pad as i32, s.op as i32, s.a, s.b, s.c];
            // All operand bits survive expansion, including v6 branch deltas.
            assert_eq!(row, [0, n ^ 0x8000, n, n * 12345, 0, n, n, 65535 - n, n ^ 0xaaaa]);
            for value in row { feed(&mut hash, value as u32); }
        }
        assert_eq!(lines.next().unwrap(), format!("v6 {block} 4096 {hash:016x}"));
    }
}

// pr_image.h. Binding's fields are private; use the caller's ABI, including
// a short CRC and gaps between objects which neither transfer may touch.
#[repr(C)]
struct Slot {
    live: *mut u8,
    offset: usize,
    bytes: usize,
}

fn transfer(record: &str) {
    let mut words = record.split_ascii_whitespace();
    assert_eq!(words.next(), Some("state"));
    let [size, globals, offset] = std::array::from_fn(|_| words.next().unwrap().parse::<usize>().unwrap());
    assert_eq!(words.next(), None);
    assert_eq!(offset, 32);
    assert_eq!(size, globals + 136);
    let mut snapshot = vec![0xa5; size + 2];
    let mut storage = vec![0x5a; size + 2];
    let mut expected = snapshot.clone();
    let mut map = Vec::new();
    let mut at = 0;
    for bytes in [8, 8, 8, 8, globals, 4, 4, 2, 8, 4, 8, 4, 4, 8, 8, 8, 4, 8, 4, 4, 4] {
        let align = bytes.min(8);
        at = (at + align - 1) & !(align - 1);
        for i in at+1..at+1+bytes {
            storage[i] = (i % 251) as u8;
            expected[i] = storage[i];
        }
        map.push(Slot { live: storage.as_mut_ptr().wrapping_add(at+1), offset: at, bytes });
        at += bytes;
    }
    assert_eq!((at+7) & !7, size);
    let original = storage.clone();
    unsafe { VM_TransferImage(snapshot.as_mut_ptr().add(1), map.as_ptr().cast(), map.len(), 0) };
    assert_eq!(snapshot, expected);
    assert_eq!(storage, original);
    storage.fill(0x5a);
    unsafe { VM_TransferImage(snapshot.as_mut_ptr().add(1), map.as_ptr().cast(), map.len(), 1) };
    assert_eq!(storage, original);
    assert_eq!(snapshot, expected);
}

fn builtins(lines: &mut std::str::Lines, hw: i32) {
    let (x, y, z) = ([1., -2., 3.], [4., 5., -6.], [7., 8., 9.]);
    let draws = [0.25, 0.5, 0.75];
    for i in -4..=6 {
        let mut hash = BASIS;
        for j in -4..=6 {
            for k in -6..=8 {
                let (start, end, f) = (i as f32, j as f32, k as f32 * 0.5);
                for back in 0..=1 {
                    let mut frame = f;
                    let status = unsafe { VM_Frame(&mut frame, start, end, back, hw) };
                    feed(&mut hash, frame.to_bits());
                    feed(&mut hash, status.to_bits());
                }
                let mut weapon = f;
                let status = unsafe { VM_WeaponFrame(&mut weapon, start, end) };
                feed(&mut hash, weapon.to_bits());
                feed(&mut hash, status.to_bits());
                let (a, b) = ([start, f, end], [end, start, f]);
                for mode in 0..3 {
                    let mut out = [0.; 3];
                    unsafe {
                        match mode {
                            0 => VM_ConcatV(&mut out, &a, &b),
                            1 => VM_Factor(&mut out, &a, ptr::null(), ptr::null(), &x, &y, &z),
                            _ => VM_Factor(&mut out, &a, &b, &draws, &x, &y, &z),
                        }
                    }
                    feed(&mut hash, if mode == 2 { 3 } else { 0 });
                    for v in out { feed(&mut hash, v.to_bits()); }
                }
                for sine in [1, 0] {
                    feed(&mut hash, VM_Degrees(k as f32 * 30.01, sine).to_bits());
                }
            }
        }
        assert_eq!(lines.next().unwrap(), format!("builtins {i} 165 {hash:016x}"));
    }
}

#[test]
fn image_and_builtins() {
    let mut lines = RECORDS.lines();
    for (target, hw, offset) in [("h2", 0, 1), ("hw", 1, 3)] {
        assert_eq!(lines.next(), Some(target));
        conversions(&mut lines, offset);
        transfer(lines.next().unwrap());
        builtins(&mut lines, hw);
    }
    assert_eq!(lines.next(), None);
}

#[test]
fn vector_aliases() {
    for i in -4..=4 {
        let mut input = [i as f32, -2., 3.];
        let range = [2., 1., 0.];
        let alias = &raw mut input;
        unsafe { VM_ConcatV(alias, alias, &range) };
        assert_eq!(input, [i.clamp(-2, 2) as f32, -1., 0.]);
        unsafe { VM_Factor(alias, alias, ptr::null(), ptr::null(),
                            &[0., 1., 0.], &[0., 0., 1.], &[1., 0., 0.]) };
        assert_eq!(input, [0., i.clamp(-2, 2) as f32, -1.]);
    }
}

#[test]
fn quake_bindings() {
    let mut angles = [1., -2., 3.];
    unsafe { VM_Slope(&mut angles, 20., &[1., 0., 0.], &[0.25, 0., 0.], &[-1., 0., 0.]) };
    assert_eq!(angles, [5., -2., 15.]);
    for (name, valid) in [(c"effects/crash_2-a.wav", 1), (c"a;b", 0), (c"a\"b", 0)] {
        assert_eq!(unsafe { VM_LocalSample(name.as_ptr()) }, valid);
    }
    #[repr(C)]
    struct Row(*const std::ffi::c_char, i32, Option<unsafe extern "C" fn()>);
    let table = [Row(c"ex_Print".as_ptr(), 0, None), Row(c"stof".as_ptr(), 81, None)];
    let lookup = |first, parm, name| unsafe {
        VM_QuakeEntry(first, parm, 0, name, table.as_ptr().cast(), table.len())
    };
    assert_eq!(lookup(0, 0, c"ex_PRINT".as_ptr()), 0);
    assert_eq!(lookup(0, 1, c"ex_Print".as_ptr()), -1);
    assert_eq!(lookup(-81, 1, ptr::null()), 1);
    assert_eq!(lookup(-79, 0, ptr::null()), -1);

    let mut header: Program = unsafe { std::mem::zeroed() };
    header.statements = 9;
    header.functions = 2;
    let mut functions: [Function; 2] = unsafe { std::mem::zeroed() };
    functions[1].first = -19;
    let code = [(0,0,0), (33,2,4), (52,3,0), (32,2,4), (52,4,0),
                (43,2,0), (33,2,4), (52,4,0), (0,0,0)]
        .map(|(op,a,b)| Statement { pad: 0, op, a, b, c: 0 });
    let globals = [0, 0, 117, -1, 1];
    let scan = |builtins, next: &mut i32, arg: &mut i32| unsafe {
        VM_NextPrecache(&header, code.as_ptr(), functions.as_ptr(), globals.as_ptr(), builtins, next, arg)
    };
    let (mut next, mut arg) = (1, 0);
    assert_eq!(scan(20, &mut next, &mut arg), 19);
    assert_eq!((next, arg), (4, 117));
    assert_eq!(scan(20, &mut next, &mut arg), 0);
    assert_eq!(next, 5);
    next = 1;
    assert_eq!(scan(19, &mut next, &mut arg), 0);
    assert_eq!(next, 5);
}
