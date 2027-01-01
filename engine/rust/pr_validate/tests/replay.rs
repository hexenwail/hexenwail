// SPDX-License-Identifier: GPL-2.0-or-later
// Copyright (C) 2026 Hexenwail contributors.
include!(concat!(env!("OUT_DIR"), "/shared_abi.rs"));

#[path = "../../src"]
pub mod production {
    pub mod c_cast;
    pub mod pr_exec;
    pub mod pr_records;
    pub mod pr_image;
    pub mod pr_validate;
}
use production::*;
use pr_exec::{Function, Statement};
use pr_image::Definition;
use pr_validate::*;
use std::{ffi::{c_char, c_long, CStr}, mem::size_of_val, ptr};

const RECORDS: &str = include_str!("fixtures/validate.txt");
const WIDTHS: [i32; 8] = [1, 1, 1, 3, 1, 1, 1, 1];
const MIN: i32 = i32::MIN;
const MAX: i32 = i32::MAX;

// Hash each ordered group separately, including error text, acceptance and
// the caller's tail flag even if an earlier operand preceded a failure.
struct Group {
    hash: u64,
    cases: usize,
    accepted: usize,
    padded: usize,
}

impl Group {
    fn new() -> Self {
        Self { hash: 0xcbf29ce484222325, cases: 0, accepted: 0, padded: 0 }
    }

    fn feed(&mut self, bytes: &[u8]) {
        for &b in bytes {
            self.hash = (self.hash ^ u64::from(b)).wrapping_mul(0x100000001b3);
        }
    }

    fn record(&mut self, message: *const c_char, pad: i32) {
        self.cases += 1;
        self.accepted += message.is_null() as usize;
        self.padded += (pad == 1) as usize;
        if !message.is_null() {
            self.feed(unsafe { CStr::from_ptr(message) }.to_bytes());
        }
        self.feed(&[0, pad.try_into().unwrap()]);
    }

    fn check(&self, lines: &mut std::str::Lines, kind: &str, id: i32, count: usize) {
        assert_eq!(self.cases, count);
        let line = format!("{kind} {id} {count} {} {} {:016x}", self.accepted, self.padded, self.hash);
        assert_eq!(lines.next(), Some(line.as_str()), "{kind} {id}");
    }

    fn extent(&mut self, header: [i32; 15], len: c_long, last: u8) {
        let mut bytes = [0u8; 257];
        for (word, n) in bytes[1..].chunks_exact_mut(4).zip(header) {
            word.copy_from_slice(&n.to_le_bytes());
        }
        bytes[184] = last;
        let before = bytes;
        let mut buf = [0; 128];
        let msg = unsafe { VM_CheckProgsExtents(bytes.as_ptr().add(1), len, buf.as_mut_ptr(), buf.len()) };
        assert_eq!(bytes, before);
        self.record(msg, 0);
    }

    fn definitions(&mut self, table: &[[Definition; 2]; 2], count: i32) {
        let snapshot = || table.each_ref().map(|t| t.each_ref().map(|d| (d.pad, d.kind, d.ofs, d.name)));
        let before = snapshot();
        let defs = |i: usize| if count == 0 { ptr::null() } else { table[i].as_ptr() };
        let mut buf = [0; 128];
        let msg = unsafe { VM_ValidateDefs(defs(0), count, defs(1), count, 4*count, 5*count,
                                          &WIDTHS, buf.as_mut_ptr(), buf.len()) };
        assert_eq!(snapshot(), before);
        self.record(msg, 0);
    }

    fn code(&mut self, st: &[Statement], funcs: &[Function], v6: i32, slack: i32, copy: bool) {
        // These repr(C) records have no implicit padding. Compare all bytes,
        // including the unused high half of an opcode and the profile counter.
        let mut code = [0; 3 * 16];
        let mut functions = [0; 2 * 36];
        let bytes = || unsafe {
            (std::slice::from_raw_parts(st.as_ptr().cast::<u8>(), size_of_val(st)),
             std::slice::from_raw_parts(funcs.as_ptr().cast::<u8>(), size_of_val(funcs)))
        };
        let (a, b) = bytes();
        code[..a.len()].copy_from_slice(a);
        functions[..b.len()].copy_from_slice(b);
        let mut buf = [0; 128];
        let mut pad = 1;
        let msg = unsafe { VM_ValidateBytecode(
            if st.is_empty() { ptr::null() } else { st.as_ptr() }, st.len() as i32,
            if funcs.is_empty() { ptr::null() } else { funcs.as_ptr() }, funcs.len() as i32,
            32, v6, slack, if copy { &mut pad } else { ptr::null_mut() }, buf.as_mut_ptr(), buf.len()) };
        let (a, b) = bytes();
        assert_eq!(a, &code[..a.len()]);
        assert_eq!(b, &functions[..b.len()]);
        self.record(msg, pad);
    }
}

fn statement(op: u16, a: i32, b: i32, c: i32) -> Statement {
    Statement { pad: 0, op, a, b, c }
}

fn function() -> Function {
    Function { first: 0, start: 0, locals: 0, profile: 0, name: 0, file: 0, num_params: 0, widths: [0; 8] }
}

fn set(st: &mut Statement, arg: usize, value: i32) {
    *[&mut st.a, &mut st.b, &mut st.c][arg] = value;
}

#[test]
fn validation() {
    let mut lines = RECORDS.lines();
    for version in [6, 7] {
        let mut g = Group::new();
        let mut h = [version, 0, 60, 1, 76, 1, 88, 1, 100, 2, 181, 3, 184, 18, 0];
        g.extent(h, 256, 0);
        g.extent(h, 256, b'x');
        for len in -1..=256 { g.extent(h, len, 0); }
        for word in 2..14 {
            for n in [MIN, -1, 0, 1, 4, 59, 60, 61, 62, 64, 76, 88, 100, 136, 181, 184, 188, 192,
                      220, 252, 255, 256, 257, MAX] {
                let mut test = h;
                test[word] = n;
                g.extent(test, 256, 0);
                if word % 2 == 0 {
                    test[word+1] = 0;
                    g.extent(test, 256, 0);
                }
            }
        }
        h[10] = 253;
        g.extent(h, 256, 0);
        h[12] = 255;
        g.extent(h, 256, 0);
        h[0] = -1;
        g.extent(h, 256, 0);
        g.check(&mut lines, "extents", version, 695);
    }
    let mut g = Group::new();
    let empty = || std::array::from_fn(|_| std::array::from_fn(|_| Definition { pad: 0, kind: 0, ofs: 0, name: 0 }));
    g.definitions(&empty(), 0);
    for table in 0..2 {
        for ty in [0, 1, 2, 3, 4, 5, 6, 7, 8, 0x7fff] {
            for save in [0, 0x8000] {
                for ofs in [MIN, -1, 0, 5, 6, 7, 8, 9, 10, MAX] {
                    let mut defs = empty();
                    defs[table][1].kind = ty | save;
                    defs[table][1].ofs = ofs;
                    if table == 0 { defs[1][0].ofs = -1; }
                    g.definitions(&defs, 2);
                }
            }
        }
    }
    g.check(&mut lines, "definitions", 0, 401);

    let mut g = Group::new();
    let end = || statement(0, 0, 0, 0);
    let st = [end(), end()];
    g.code(&[], &[function(), function()], 0, 0, true);
    g.code(&st, &[], 0, 0, true);
    for n in [MIN, -88, -1, 0, 1, 2, 3, 8, 9, 29, 30, 32, 33, MAX] {
        let mut widths = [0; 8];
        widths[0] = 3;
        for f in [Function { first: n, ..function() },
                  Function { first: -88, start: MAX, locals: -1, num_params: n, ..function() },
                  Function { start: n, num_params: 1, widths, ..function() },
                  Function { start: 2, locals: n, ..function() }] {
            g.code(&st, &[function(), f], 0, 0, true);
        }
    }
    let mut funcs = [function(), Function { num_params: 8, start: 8, widths: [3; 8], ..function() }];
    for j in 0..8 {
        funcs[1].widths[j] = 255;
        g.code(&st, &funcs, 0, 0, true);
        funcs[1].widths[j] = 3;
    }
    g.code(&st, &funcs, 0, 0, true);
    funcs[1].start += 1;
    g.code(&st, &funcs, 0, 0, true);
    g.check(&mut lines, "functions", 0, 68);

    let funcs = [function()];
    for op in 0..=105 {
        let mut g = Group::new();
        let mut st = [end(), statement(op, 1, 1, 1), end()];
        for arg in 0..3 {
            for n in [MIN, -2, -1, 0, 1, 2, 29, 30, 31, 32, 65534, 65535, MAX] {
                set(&mut st[1], arg, n);
                for slack in 0..=3 {
                    for copy in [false, true] {
                        for v6 in [0, 1] {
                            g.code(&st, &funcs, v6, slack, copy);
                        }
                    }
                }
            }
            set(&mut st[1], arg, 1);
        }
        st[1] = statement(op, 1, 0, 0);
        g.code(&st[..2], &funcs, 0, 0, true);
        g.check(&mut lines, "operands", op.into(), 625);
    }
    let mut g = Group::new();
    g.code(&[end(), statement(53, 0, 31, 32), end()], &funcs, 0, 0, true);
    g.code(&[end(), statement(65535, 0, 31, 32), end()], &funcs, 1, 0, true);
    g.check(&mut lines, "invalid", 0, 2);

    let remap: [i32; 32] = std::array::from_fn(|i| if i < 28 { i as i32 } else { 64 + i as i32 });
    let before = remap;
    for op in 0..=104 {
        let mut g = Group::new();
        for arg in 0..3 {
            for ofs in [-1, 0, 1, 28, 29, 30, 31, 32, 65535] {
                let mut st = [statement(43, 28, 0, 0), statement(op, 28, 29, 28), statement(0, 28, 0, 0)];
                set(&mut st[1], arg, ofs);
                let mut bad = 0;
                let result = unsafe { VM_CrossOperands(st.as_mut_ptr(), 3, remap.as_ptr(), 32, 64, &mut bad) };
                assert_eq!(remap, before);
                g.cases += 1;
                g.accepted += (result == -1) as usize;
                g.feed(&result.to_le_bytes());
                g.feed(&bad.to_le_bytes());
                for s in st {
                    g.feed(&s.pad.to_le_bytes());
                    g.feed(&s.op.to_le_bytes());
                    for v in [s.a, s.b, s.c] { g.feed(&v.to_le_bytes()); }
                }
            }
        }
        g.check(&mut lines, "crossover", op.into(), 27);
    }
    assert_eq!(lines.next(), None);
}

#[test]
fn only_branch_operand_is_signed() {
    let f = function();
    // IF tests global 65535 in both versions. Only v6 can jump back to 0.
    let st = [statement(0, 0, 0, 0), statement(49, 65535, 65535, 0), statement(0, 0, 0, 0)];
    for v6 in [1, -1, 0] {
        let mut buf = [0; 128];
        let msg = unsafe { VM_ValidateBytecode(st.as_ptr(), 3, &f, 1, 65536, v6, 0,
                                                ptr::null_mut(), buf.as_mut_ptr(), buf.len()) };
        if v6 != 0 {
            assert!(msg.is_null());
        } else {
            assert_eq!(msg, buf.as_ptr());
            assert_eq!(unsafe { CStr::from_ptr(msg) }, c"statement 1 jumps to 65536 of 3");
        }
    }
}

// A scalar may occupy the last word. A vector copy must start in globals,
// but may borrow up to two trailing words or ask the loader to supply them.
#[test]
fn return_span() {
    let f = function();
    for words in 3..=64 {
        for start in 0..=words {
            let st = statement(43, start, 0, 0);
            for slack in 0..=3 {
                let mut pad = -1;
                let mut buf = [0; 128];
                let msg = unsafe { VM_ValidateBytecode(&st, 1, &f, 1, words, 0, slack,
                                                       &mut pad, buf.as_mut_ptr(), buf.len()) };
                assert_eq!(msg.is_null(), start < words);
                assert_eq!(pad, (start < words && start + 3 > words + slack) as i32);
            }
        }
    }
}

#[test]
fn first_failure_after_tail_request() {
    let f = function();
    let st = [statement(53, 0, 31, 32), statement(0, 0, 0, 0)];
    let mut buf = [0; 128];
    let mut pad = 0;
    let msg = unsafe { VM_ValidateBytecode(st.as_ptr(), 2, &f, 1, 32, 0, 0, &mut pad,
                                          buf.as_mut_ptr(), buf.len()) };
    assert_eq!(pad, 1);
    assert_eq!(msg, buf.as_ptr());
    assert_eq!(unsafe { CStr::from_ptr(msg) }, c"statement 0 reaches global 32 of 32");
}
