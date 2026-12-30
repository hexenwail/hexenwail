// SPDX-License-Identifier: GPL-2.0-or-later
// Derived from engine/h2shared/pr_edict.c, engine/h2shared/pr_cmds.c
// and common/pr_comp.h.
// Copyright (C) 1996-1997  Id Software, Inc.
// Copyright (C) 1997-1998  Raven Software Corp.
// Copyright (C) 2026 Hexenwail contributors.

//! In-place image decoding after extent validation. The host owns both the
//! loaded hunk and the two expanded v6 arrays. No allocation or callbacks.

#![deny(unsafe_op_in_unsafe_fn)]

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

mod decode {
    #![forbid(unsafe_code)]
    use super::{Definition, Function, Statement};
    use crate::pr_exec::{OFS_PARM0, OP_RETURN, OP_STORE_S, OP_STORE_V};

    pub(super) fn statement(words: [u16; 4]) -> Statement {
        let [op, a, b, c] = words.map(u16::from_le);
        Statement { pad: 0, op, a: a.into(), b: b.into(), c: c.into() }
    }

    pub(super) fn swap_function(row: &mut Function) {
        row.first = row.first.swap_bytes();
        row.start = row.start.swap_bytes();
        row.locals = row.locals.swap_bytes();
        // Profile is a runtime counter, widths are individual bytes.
        row.name = row.name.swap_bytes();
        row.file = row.file.swap_bytes();
        row.num_params = row.num_params.swap_bytes();
    }

    pub(super) fn swap_statement(row: &mut Statement) {
        row.op = row.op.swap_bytes();
        row.a = row.a.swap_bytes();
        row.b = row.b.swap_bytes();
        row.c = row.c.swap_bytes();
    }

    pub(super) fn swap_def(row: &mut Definition) {
        row.kind = row.kind.swap_bytes();
        row.ofs = row.ofs.swap_bytes();
        row.name = row.name.swap_bytes();
    }

    pub(super) fn precache(
        code: &[Statement],
        functions: &[Function],
        global: impl Fn(i32) -> i32,
        builtins: i32,
        next: &mut i32,
    ) -> Option<(i32, i32)> {
        const CALL1: u16 = 52;
        while *next > 0 && *next < code.len() as i32 - 1 {
            let store = &code[*next as usize];
            if matches!(store.op, 0 | OP_RETURN) {
                break;
            }
            *next += 1;
            let call = &code[*next as usize];
            if !matches!(store.op, OP_STORE_S | OP_STORE_V)
                || store.b != OFS_PARM0 as i32
                || call.op != CALL1
            {
                continue;
            }
            let Some(f) = functions.get(global(call.a) as usize) else { continue };
            let first = f.first;
            if first < 0 && first > -builtins {
                return Some((-first, global(store.a)));
            }
        }
        None
    }
}

/// # Safety
/// `rows` covers `count` initialized, exclusively writable T records. The
/// image format can place these at byte offsets with no natural alignment.
unsafe fn swap<T>(rows: *mut T, count: i32, convert: impl Fn(&mut T)) {
    for i in 0..count as usize {
        let p = rows.wrapping_add(i);
        // SAFETY: i is in the validated lump. Work on an aligned local.
        let mut row = unsafe { p.read_unaligned() };
        convert(&mut row);
        // SAFETY: replace that same record without dropping its old bits.
        unsafe { p.write_unaligned(row) };
    }
}

fn swap_word(word: &mut i32) {
    *word = word.swap_bytes();
}

/// # Safety
/// `header` points to one writable dprograms_t, not necessarily aligned.
#[no_mangle]
pub unsafe extern "C" fn VM_DecodeHeader(header: *mut i32) {
    if cfg!(target_endian = "big") {
        // SAFETY: dprograms_t is exactly fifteen writable 32-bit words.
        unsafe { swap(header, 15, swap_word) };
    }
}

/// # Safety
/// `src` holds `count` 8-byte v6 definitions. `out` is a separate hunk
/// allocation for that many v7 records. Input offsets need not be aligned.
#[no_mangle]
pub unsafe extern "C" fn VM_DecodeDefs(src: *const u8, out: *mut Definition, count: i32) {
    for i in 0..count as usize {
        let p = src.wrapping_add(i * 8);
        // SAFETY: the three unaligned reads partition the validated 8-byte row.
        let row = unsafe { Definition {
            pad: 0,
            kind: u16::from_le(p.cast::<u16>().read_unaligned()),
            ofs: u16::from_le(p.add(2).cast::<u16>().read_unaligned()).into(),
            name: i32::from_le(p.add(4).cast::<i32>().read_unaligned()),
        } };
        // SAFETY: the separate, aligned output has one slot per input row.
        unsafe { out.add(i).write(row) };
    }
}

/// # Safety
/// As VM_DecodeDefs for statements. Branches interpret their displacement
/// as signed at execution, not here: other users need all 16 address bits.
#[no_mangle]
pub unsafe extern "C" fn VM_DecodeStatements(src: *const u8, out: *mut Statement, count: i32) {
    for i in 0..count as usize {
        // SAFETY: each 8-byte source row is readable but may be unaligned.
        let words = unsafe { src.add(i * 8).cast::<[u16; 4]>().read_unaligned() };
        let row = decode::statement(words);
        // SAFETY: the aligned output has count slots disjoint from src.
        unsafe { out.add(i).write(row) };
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
    // SAFETY: the decoded header is initialized and its lump ranges have
    // been checked against the image before any table conversion.
    let h = unsafe { p.read() };
    let functions = base.wrapping_add(h.function_offset as usize).cast();
    // SAFETY: dfunction_t has the same width in both image versions.
    unsafe { swap(functions, h.functions, decode::swap_function) };
    if h.version == 7 {
        let code = base.wrapping_add(h.statement_offset as usize).cast();
        // SAFETY: v7 statements use the validated 16-byte layout.
        unsafe { swap(code, h.statements, decode::swap_statement) };
        for (offset, count) in [(h.globaldef_offset, h.globaldefs), (h.fielddef_offset, h.fielddefs)] {
            let defs = base.wrapping_add(offset as usize).cast();
            // SAFETY: both validated v7 definition lumps use 12-byte rows.
            unsafe { swap(defs, count, decode::swap_def) };
        }
    }
    // SAFETY: globals points at the actual writable lump, including for CSQC.
    unsafe { swap(globals, h.globals, swap_word) };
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
    // SAFETY: the descriptor array is initialized and separate from both images.
    for field in unsafe { slice::from_raw_parts(map, count) } {
        let saved = state.wrapping_add(field.offset);
        if restore != 0 {
            // SAFETY: the saved range covers this disjoint live object, padding included.
            unsafe { ptr::copy_nonoverlapping(saved, field.live, field.bytes) };
        } else {
            // SAFETY: the live range and its matching snapshot slot do not overlap.
            unsafe { ptr::copy_nonoverlapping(field.live, saved, field.bytes) };
        }
    }
}

/// Find the next literal argument passed to a builtin by Quake worldspawn.
/// Yield before fetching the string: precaching and bad handles belong to C.
///
/// # Safety
/// The image is validated and relocated. `next` starts at worldspawn's first
/// statement. The host supplies the corresponding arrays and a separate
/// writable `arg` slot, which need not be initialized.
#[no_mangle]
pub unsafe extern "C" fn VM_NextPrecache(
    program: &Program,
    code: *const Statement,
    functions: *const Function,
    globals: *const i32,
    builtins: i32,
    next: &mut i32,
    arg: *mut i32,
) -> i32 {
    // SAFETY: the two immutable relocated tables have the header's extents.
    let code = unsafe { slice::from_raw_parts(code, program.statements as usize) };
    let functions = unsafe { slice::from_raw_parts(functions, program.functions as usize) };
    // SAFETY: only the validated A operands of CALL1 and STORE_S/V are read.
    // The function number stored in such a slot is checked separately.
    let global = |index: i32| unsafe { *globals.add(index as usize) };
    let Some((slot, value)) = decode::precache(code, functions, global, builtins, next) else {
        return 0;
    };
    // SAFETY: C supplies a separate output, initialized only on a hit.
    unsafe { arg.write(value) };
    slot
}
