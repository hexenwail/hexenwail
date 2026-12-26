// SPDX-License-Identifier: GPL-2.0-or-later
// Derived from engine/h2shared/pr_edict.c, engine/h2shared/pr_cmds.c
// and common/pr_comp.h.
// Copyright (C) 1996-1997  Id Software, Inc.
// Copyright (C) 1997-1998  Raven Software Corp.
// Copyright (C) 2026 Hexenwail contributors.

//! In-place image decoding after extent validation. The host owns both the
//! loaded hunk and the two expanded v6 arrays. No allocation or callbacks.

use crate::pr_exec::{Function, Program, Statement};
use core::{mem::size_of, ptr, slice};

#[repr(C)]
pub struct Definition {
    pub(crate) pad: u16,
    pub(crate) kind: u16,
    pub(crate) ofs: i32,
    pub(crate) name: i32,
}

const _: () = {
    assert!(size_of::<Program>() == 60);
    assert!(size_of::<Function>() == 36);
    assert!(size_of::<Definition>() == 12);
    assert!(size_of::<Statement>() == 16);
};

/// # Safety
/// `header` points to one writable dprograms_t, not necessarily aligned.
#[no_mangle]
pub unsafe extern "C" fn VM_DecodeHeader(header: *mut i32) {
    if cfg!(target_endian = "big") {
        for n in 0..15 {
            let w = header.add(n);
            w.write_unaligned(i32::from_le(w.read_unaligned()));
        }
    }
}

/// # Safety
/// `src` holds `count` 8-byte v6 definitions. `out` is a separate hunk
/// allocation for that many v7 records. Input offsets need not be aligned.
#[no_mangle]
pub unsafe extern "C" fn VM_DecodeDefs(src: *const u8, out: *mut Definition, count: i32) {
    for i in 0..count as usize {
        let p = src.add(i * 8);
        out.add(i).write(Definition {
            pad: 0,
            kind: u16::from_le(p.cast::<u16>().read_unaligned()),
            ofs: u16::from_le(p.add(2).cast::<u16>().read_unaligned()).into(),
            name: i32::from_le(p.add(4).cast::<i32>().read_unaligned()),
        });
    }
}

/// # Safety
/// As VM_DecodeDefs for statements. Branches interpret their displacement
/// as signed at execution, not here: other users need all 16 address bits.
#[no_mangle]
pub unsafe extern "C" fn VM_DecodeStatements(src: *const u8, out: *mut Statement, count: i32) {
    for i in 0..count as usize {
        let words = src.add(i * 8).cast::<[u16; 4]>().read_unaligned();
        let [op, a, b, c] = words.map(u16::from_le);
        out.add(i).write(Statement { pad: 0, op, a: a.into(), b: b.into(), c: c.into() });
    }
}

/// # Safety
/// `p` has a host-order header and validated writable little-endian lumps.
/// `globals` points to the actual words (CSQC uses a separate padded copy).
#[no_mangle]
pub unsafe extern "C" fn VM_DecodeTables(p: *mut Program, globals: *mut i32) {
    if cfg!(target_endian = "little") {
        return;
    }
    let base = p.cast::<u8>();
    let h = p.read();
    let functions = base.add(h.function_offset as usize).cast::<Function>();
    for i in 0..h.functions as usize {
        let f = functions.add(i);
        let mut row = f.read_unaligned();
        row.first = row.first.swap_bytes();
        row.start = row.start.swap_bytes();
        row.locals = row.locals.swap_bytes();
        // Profile is a runtime counter, widths are individual bytes.
        row.name = row.name.swap_bytes();
        row.file = row.file.swap_bytes();
        row.num_params = row.num_params.swap_bytes();
        f.write_unaligned(row);
    }
    if h.version == 7 {
        let code = base.add(h.statement_offset as usize).cast::<Statement>();
        for i in 0..h.statements as usize {
            let s = code.add(i);
            let mut row = s.read_unaligned();
            row.op = row.op.swap_bytes();
            row.a = row.a.swap_bytes();
            row.b = row.b.swap_bytes();
            row.c = row.c.swap_bytes();
            s.write_unaligned(row);
        }
        for (offset, count) in [(h.globaldef_offset, h.globaldefs), (h.fielddef_offset, h.fielddefs)] {
            let defs = base.add(offset as usize).cast::<Definition>();
            for i in 0..count as usize {
                let d = defs.add(i);
                let mut row = d.read_unaligned();
                row.kind = row.kind.swap_bytes();
                row.ofs = row.ofs.swap_bytes();
                row.name = row.name.swap_bytes();
                d.write_unaligned(row);
            }
        }
    }
    for i in 0..h.globals as usize {
        let w = globals.add(i);
        w.write_unaligned(w.read_unaligned().swap_bytes());
    }
}

// The host has three layouts for the live bindings. In particular the
// sv_globals pointer table differs; never guess its size from the target CPU.
#[repr(C)]
pub struct Binding {
    live: *mut u8,
    offset: usize,
    bytes: usize,
}

/// # Safety
/// `map` describes `count` disjoint live objects and their exact ranges in
/// the independent snapshot. This is a shallow transfer: string tables and
/// image pointers retain their identity. Never read struct padding as values.
#[no_mangle]
pub unsafe extern "C" fn VM_TransferImage(state: *mut u8, map: *const Binding, count: usize, restore: i32) {
    for field in slice::from_raw_parts(map, count) {
        let saved = state.add(field.offset);
        if restore != 0 {
            ptr::copy_nonoverlapping(saved, field.live, field.bytes);
        } else {
            ptr::copy_nonoverlapping(field.live, saved, field.bytes);
        }
    }
}

/// Find the next literal argument passed to a builtin by Quake worldspawn.
/// Yield before fetching the string: precaching and bad handles belong to C.
///
/// # Safety
/// The image is validated and relocated. `next` starts at worldspawn's first
/// statement. The host supplies the corresponding arrays and two out words.
#[no_mangle]
pub unsafe extern "C" fn VM_NextPrecache(
    program: &Program,
    code: *const Statement,
    functions: *const Function,
    globals: *const i32,
    builtins: i32,
    next: &mut i32,
    arg: &mut i32,
) -> i32 {
    use crate::pr_exec::{OFS_PARM0, OP_RETURN, OP_STORE_S, OP_STORE_V};
    const CALL1: u16 = 52;
    while *next > 0 && *next < program.statements - 1 {
        let pair = code.add(*next as usize);
        let store = &*pair;
        if matches!(store.op, 0 | OP_RETURN) {
            break;
        }
        *next += 1;
        let call = &*pair.add(1);
        if !matches!(store.op, OP_STORE_S | OP_STORE_V)
            || store.b != OFS_PARM0 as i32
            || call.op != CALL1
        {
            continue;
        }
        let id = *globals.add(call.a as usize);
        if !(0..program.functions).contains(&id) {
            continue;
        }
        let first = (*functions.add(id as usize)).first;
        if first < 0 && first > -builtins {
            *arg = *globals.add(store.a as usize);
            return -first;
        }
    }
    0
}
