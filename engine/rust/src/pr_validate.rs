// SPDX-License-Identifier: GPL-2.0-or-later
// Derived from engine/h2shared/pr_edict.c, engine/h2shared/pr_cross_globals.h
// and common/pr_comp.h.
// Copyright (C) 1996-1997  Id Software, Inc.
// Copyright (C) 1997-1998  Raven Software Corp.
// Copyright (C) 2026 Hexenwail contributors.

//! Validate the container before decoding in place, then the normalized tables
//! before exposing them to the interpreter. No loader or error callbacks.

#![deny(unsafe_op_in_unsafe_fn)]

use crate::pr_exec::{Function, Program, Statement};
use crate::pr_image::{Definition, VM_DecodeHeader};
use core::ffi::{c_char, c_long, CStr};
use core::{ptr, slice};

extern "C" {
    fn q_snprintf(dst: *mut c_char, size: usize, fmt: *const c_char, ...) -> i32;
}

const HEADER_SIZE: i32 = size_of::<Program>() as i32;

// Return the loader's static messages verbatim. Only diagnostics that need
// interpolation use its scratch buffer, never a pointer into the input image.
enum Failure {
    Static(&'static CStr),
    Short(c_long),
    Version(i32),
    Alignment(&'static CStr),
    Overlap(&'static CStr, &'static CStr),
    Type(&'static CStr, i32, i32),
    Offset(&'static CStr, i32, i32, i32),
    Entry(i32, i32, i32),
    Parameters(i32, i32),
    Width(i32, i32, i32),
    Locals(i32, i32, i32, i32),
    Opcode(i32, i32),
    Jump(i32, i32, i32),
    Array(i32, i32, i32),
    Global(i32, i32, i32),
    Fallthrough(i32),
}

/// # Safety
/// `reason` is the loader's separate writable buffer of `cap` bytes.
unsafe fn report(error: Failure, reason: *mut c_char, cap: usize) -> *const c_char {
    use Failure::*;
    macro_rules! message {
        ($fmt:literal, $($val:expr),+) => {{
            // SAFETY: The bounded destination comes from the loader. The
            // literal formats below take int, long or static C strings only.
            unsafe { q_snprintf(reason, cap, $fmt.as_ptr(), $($val),+) };
        }};
    }
    match error {
        Static(text) => return text.as_ptr(),
        Short(len) => message!(c"file is %ld bytes, too short for a %d byte header", len, HEADER_SIZE),
        Version(v) => message!(c"unsupported version (%d, should be %d or %d)", v, 6, 7),
        Alignment(name) => message!(c"%s lump is not 4-byte aligned", name.as_ptr()),
        Overlap(a, b) => message!(c"%s lump overlaps %s lump", a.as_ptr(), b.as_ptr()),
        Type(name, i, kind) => message!(c"%s %d has bad type %d", name.as_ptr(), i, kind),
        Offset(name, i, ofs, limit) => message!(c"%s %d offset %d is outside its %d words", name.as_ptr(), i, ofs, limit),
        Entry(i, first, n) => message!(c"function %d starts at statement %d of %d", i, first, n),
        Parameters(i, n) => message!(c"function %d takes %d parameters", i, n),
        Width(i, j, n) => message!(c"function %d parameter %d is %d words wide", i, j, n),
        Locals(i, n, start, limit) => message!(c"function %d has %d locals at global %d of %d", i, n, start, limit),
        Opcode(i, op) => message!(c"statement %d has opcode %d", i, op),
        Jump(i, target, n) => message!(c"statement %d jumps to %d of %d", i, target, n),
        Array(i, ofs, n) => message!(c"statement %d indexes an array at global %d of %d", i, ofs, n),
        Global(i, ofs, n) => message!(c"statement %d reaches global %d of %d", i, ofs, n),
        Fallthrough(op) => message!(c"last statement is opcode %d, which falls off the end of the code", op),
    }
    reason
}

/// # Safety
/// `raw` is readable for `filelen` bytes if at least a header is present.
/// Here and below `reason` is a separate writable buffer of `cap` bytes.
#[no_mangle]
pub(crate) unsafe extern "C" fn VM_CheckProgsExtents(
    raw: *const u8,
    filelen: c_long,
    reason: *mut c_char,
    cap: usize,
) -> *const c_char {
    let result = if filelen < HEADER_SIZE as c_long {
        Err(Failure::Short(filelen))
    } else {
        // SAFETY: The host supplies a contiguous image of this length, and
        // the length check covers a complete, possibly unaligned header.
        let bytes = unsafe { slice::from_raw_parts(raw, filelen as usize) };
        let mut h = unsafe { bytes.as_ptr().cast::<Program>().read_unaligned() };
        // SAFETY: Decode only the complete local copy, never a candidate bundle.
        unsafe { VM_DecodeHeader((&raw mut h).cast()) };
        validation::extents(&h, bytes)
    };
    if let Err(error) = result {
        // SAFETY: Only the separate caller-provided diagnostic buffer is written.
        return unsafe { report(error, reason, cap) };
    }
    ptr::null()
}

/// # Safety
/// Each nonempty table is readable for its declared count of decoded defs.
/// `widths` points to the engine's eight type sizes in words. `reason` is
/// separate writable storage of `cap` bytes.
#[no_mangle]
pub(crate) unsafe extern "C" fn VM_ValidateDefs(
    globaldefs: *const Definition,
    num_globaldefs: i32,
    fielddefs: *const Definition,
    num_fielddefs: i32,
    globals: i32,
    fields: i32,
    widths: *const [i32; 8],
    reason: *mut c_char,
    cap: usize,
) -> *const c_char {
    for (name, defs, count, limit) in [
        (c"globaldef", globaldefs, num_globaldefs, globals),
        (c"fielddef", fielddefs, num_fielddefs, fields),
    ] {
        if count <= 0 { continue; } // Empty tables may have a null base.
        // SAFETY: Both tables have been decoded and sized by the loader.
        let defs = unsafe { slice::from_raw_parts(defs, count as usize) };
        // SAFETY: The engine's immutable width table contains eight entries.
        let widths = unsafe { &*widths };
        if let Err(error) = validation::definitions(name, defs, limit, widths) {
            // SAFETY: The loader keeps the reason buffer separate from both tables.
            return unsafe { report(error, reason, cap) };
        }
    }
    ptr::null()
}

const DONE: u16 = 0;
const RETURN: u16 = 43;
const CALL0: u16 = 51;
const CALL1: u16 = 52;
const CALL8: u16 = 59;
const GOTO: u16 = 61;

#[derive(Clone, Copy)]
enum Role {
    Unused,
    Global,
    Vector,
    Jump,
    Array,
}

// Indexed by opcode in common/pr_comp.h. These are actual memory accesses,
// not QC types: RETURN, DONE and CALL copy three words even for scalars.
use Role::{Array as A, Global as G, Jump as J, Unused as U, Vector as V};
const ROLES: [[Role; 3]; 105] = [
    [V, U, U], // DONE
    [G, G, G], // MUL_F
    [V, V, G], // MUL_V
    [G, V, V], // MUL_FV
    [V, G, V], // MUL_VF
    [G, G, G], // DIV_F
    [G, G, G], // ADD_F
    [V, V, V], // ADD_V
    [G, G, G], // SUB_F
    [V, V, V], // SUB_V
    [G, G, G], // EQ_F
    [V, V, G], // EQ_V
    [G, G, G], // EQ_S
    [G, G, G], // EQ_E
    [G, G, G], // EQ_FNC
    [G, G, G], // NE_F
    [V, V, G], // NE_V
    [G, G, G], // NE_S
    [G, G, G], // NE_E
    [G, G, G], // NE_FNC
    [G, G, G], // LE
    [G, G, G], // GE
    [G, G, G], // LT
    [G, G, G], // GT
    [G, G, G], // LOAD_F
    [G, G, V], // LOAD_V
    [G, G, G], // LOAD_S
    [G, G, G], // LOAD_ENT
    [G, G, G], // LOAD_FLD
    [G, G, G], // LOAD_FNC
    [G, G, G], // ADDRESS
    [G, G, U], // STORE_F
    [V, V, U], // STORE_V
    [G, G, U], // STORE_S
    [G, G, U], // STORE_ENT
    [G, G, U], // STORE_FLD
    [G, G, U], // STORE_FNC
    [G, G, U], // STOREP_F
    [V, G, U], // STOREP_V
    [G, G, U], // STOREP_S
    [G, G, U], // STOREP_ENT
    [G, G, U], // STOREP_FLD
    [G, G, U], // STOREP_FNC
    [V, U, U], // RETURN
    [G, U, G], // NOT_F
    [V, U, G], // NOT_V
    [G, U, G], // NOT_S
    [G, U, G], // NOT_ENT
    [G, U, G], // NOT_FNC
    [G, J, U], // IF
    [G, J, U], // IFNOT
    [G, U, U], // CALL0
    [G, V, U], // CALL1
    [G, V, V], // CALL2
    [G, V, V], // CALL3
    [G, V, V], // CALL4
    [G, V, V], // CALL5
    [G, V, V], // CALL6
    [G, V, V], // CALL7
    [G, V, V], // CALL8
    [G, G, U], // STATE
    [J, U, U], // GOTO
    [G, G, G], // AND
    [G, G, G], // OR
    [G, G, G], // BITAND
    [G, G, G], // BITOR
    [G, G, U], // MULSTORE_F
    [G, V, U], // MULSTORE_V
    [G, G, G], // MULSTOREP_F
    [G, G, V], // MULSTOREP_V
    [G, G, U], // DIVSTORE_F
    [G, G, G], // DIVSTOREP_F
    [G, G, U], // ADDSTORE_F
    [V, V, U], // ADDSTORE_V
    [G, G, G], // ADDSTOREP_F
    [V, G, V], // ADDSTOREP_V
    [G, G, U], // SUBSTORE_F
    [V, V, U], // SUBSTORE_V
    [G, G, G], // SUBSTOREP_F
    [V, G, V], // SUBSTOREP_V
    [A, G, G], // FETCH_GBL_F
    [A, G, V], // FETCH_GBL_V
    [A, G, G], // FETCH_GBL_S
    [A, G, G], // FETCH_GBL_E
    [A, G, G], // FETCH_GBL_FNC
    [G, G, U], // CSTATE
    [G, G, U], // CWSTATE
    [G, G, U], // THINKTIME
    [G, G, U], // BITSET
    [G, G, U], // BITSETP
    [G, G, U], // BITCLR
    [G, G, U], // BITCLRP
    [U, U, U], // RAND0
    [G, U, U], // RAND1
    [G, G, U], // RAND2
    [U, U, U], // RANDV0
    [V, U, U], // RANDV1
    [V, V, U], // RANDV2
    [G, J, U], // SWITCH_F
    [U, U, U], // SWITCH_V..FNC raise a runtime error before touching operands
    [U, U, U], // SWITCH_S
    [U, U, U], // SWITCH_E
    [U, U, U], // SWITCH_FNC
    [G, J, U], // CASE
    [G, G, J], // CASERANGE
];

/// Relocate the validated Quake statements into the combined globals block.
/// Return the first failing statement or -1; C delivers the host diagnostic.
///
/// # Safety
/// `statements` exclusively holds `count` validated statements, `remap` has
/// `words` entries and `invalid` is a separate writable int. The loader has
/// already checked that `base + words` fits in an int.
#[no_mangle]
pub(crate) unsafe extern "C" fn VM_CrossOperands(
    statements: *mut Statement,
    count: i32,
    remap: *const i32,
    words: i32,
    base: i32,
    invalid: *mut i32,
) -> i32 {
    if count <= 0 { return -1; }
    // SAFETY: The loader owns the decoded statements exclusively and the
    // remapping table is a separate, immutable array of `words` entries.
    let code = unsafe { slice::from_raw_parts_mut(statements, count as usize) };
    let map = unsafe { slice::from_raw_parts(remap, words as usize) };
    if let Err((i, ofs)) = validation::relocate(code, map, base) {
        // SAFETY: `invalid` is a separate output; leave it untouched on success.
        unsafe { *invalid = ofs; }
        return i;
    }
    -1
}

/// # Safety
/// When both counts are positive, `statements` and `functions` point to the
/// corresponding decoded tables. `needs_copy_tail` is null or a writable,
/// nonaliasing qboolean. `reason` has the same contract as for extents.
#[no_mangle]
pub(crate) unsafe extern "C" fn VM_ValidateBytecode(
    statements: *const Statement,
    num_statements: i32,
    functions: *const Function,
    num_functions: i32,
    globals: i32,
    v6: i32,
    tail_slack: i32,
    needs_copy_tail: *mut i32,
    reason: *mut c_char,
    cap: usize,
) -> *const c_char {
    if !needs_copy_tail.is_null() {
        // SAFETY: Initialize the separate output even on an empty image.
        unsafe { *needs_copy_tail = 0; }
    }
    if num_statements <= 0 || num_functions <= 0 {
        return c"image has no code".as_ptr();
    }
    // SAFETY: Both counts are positive and the decoded arrays are read-only.
    let code = unsafe { slice::from_raw_parts(statements, num_statements as usize) };
    let functions = unsafe { slice::from_raw_parts(functions, num_functions as usize) };
    // SAFETY: Any present output is now initialized and disjoint from the image.
    let tail = unsafe { needs_copy_tail.as_mut() };
    if let Err(error) = validation::bytecode(code, functions, globals, v6, tail_slack, tail) {
        // SAFETY: The loader supplies a separate writable reason buffer.
        return unsafe { report(error, reason, cap) };
    }
    ptr::null()
}

mod validation {
    #![forbid(unsafe_code)]
    use super::{CStr, Definition, Failure, Function, Program, Statement, ROLES,
                A, G, J, U, V, CALL0, CALL1, CALL8, DONE, GOTO, RETURN};

    // Start and count come from untrusted i32s. Even count * sizeof(dfunction_t)
    // plus start fits in i64; don't narrow until the extent has been vetted.
    struct Lump {
        name: &'static CStr,
        start: i64,
        end: i64,
    }

    impl Lump {
        fn new(name: &'static CStr, ofs: i32, count: i32, size: usize) -> Self {
            let start = i64::from(ofs);
            let end = start + i64::from(count) * size as i64;
            Self { name, start, end }
        }

        fn fits(&self, len: i64) -> bool {
            self.start >= 0 && self.end >= self.start && self.end <= len
        }
    }

    pub(super) fn extents(h: &Program, bytes: &[u8]) -> Result<(), Failure> {
        let (stmt_size, def_size) = match h.version {
            6 => (8, 8),
            7 => (size_of::<Statement>(), size_of::<Definition>()),
            v => return Err(Failure::Version(v)),
        };
        let header = Lump::new(c"header", 0, 1, size_of::<Program>());
        let statements = Lump::new(c"statements", h.statement_offset, h.statements, stmt_size);
        let globaldefs = Lump::new(c"globaldefs", h.globaldef_offset, h.globaldefs, def_size);
        let fielddefs = Lump::new(c"fielddefs", h.fielddef_offset, h.fielddefs, def_size);
        let functions = Lump::new(c"functions", h.function_offset, h.functions, size_of::<Function>());
        let strings = Lump::new(c"strings", h.string_offset, h.strings, 1);
        let globals = Lump::new(c"globals", h.global_offset, h.globals, size_of::<i32>());

        // Preserve first-failure order. Strings must stop *before* EOF, and
        // their final NUL bounds scans from every offset in the pool.
        let len = bytes.len() as i64;
        for (lump, message) in [
            (&statements, c"statements go past end of file"),
            (&globaldefs, c"globaldefs go past end of file"),
            (&fielddefs, c"fielddefs go past end of file"),
            (&functions, c"functions go past end of file"),
            (&globals, c"globals go past end of file"),
        ] {
            if !lump.fits(len) { return Err(Failure::Static(message)); }
        }
        if !strings.fits(len) || strings.end == len {
            return Err(Failure::Static(c"strings go past end of file"));
        }
        if strings.end > strings.start && bytes[strings.end as usize - 1] != 0 {
            return Err(Failure::Static(c"string pool is not null-terminated"));
        }

        // Writable globals must not overlap validated code or header counts.
        let lumps = [&header, &statements, &globaldefs, &fielddefs, &functions, &strings, &globals];
        for (i, lump) in lumps.iter().copied().enumerate() {
            if lump.start == lump.end { continue; }
            if !core::ptr::eq(lump, &strings) && lump.start & 3 != 0 {
                return Err(Failure::Alignment(lump.name));
            }
            for other in &lumps[i + 1..] {
                if other.start != other.end && lump.start < other.end && other.start < lump.end {
                    return Err(Failure::Overlap(lump.name, other.name));
                }
            }
        }
        Ok(())
    }

    pub(super) fn definitions(
        name: &'static CStr, defs: &[Definition], limit: i32, widths: &[i32; 8],
    ) -> Result<(), Failure> {
        const DEF_SAVEGLOBAL: u16 = 1 << 15;
        for (i, d) in defs.iter().enumerate() {
            let Some(&width) = widths.get((d.kind & !DEF_SAVEGLOBAL) as usize) else {
                return Err(Failure::Type(name, i as i32, i32::from(d.kind)));
            };
            if d.ofs < 0 || i64::from(d.ofs) + i64::from(width) > i64::from(limit) {
                return Err(Failure::Offset(name, i as i32, d.ofs, limit));
            }
        }
        Ok(())
    }

    pub(super) fn relocate(code: &mut [Statement], remap: &[i32], base: i32) -> Result<(), (i32, i32)> {
        let words = remap.len() as i32;
        for (i, st) in code.iter_mut().enumerate() {
            // Quake passes all arguments in reserved globals, never in b or c.
            let roles = &ROLES[st.op as usize];
            let n = if matches!(st.op, CALL0..=CALL8) { 1 } else { 3 };
            for (&role, operand) in roles[..n].iter().zip([&mut st.a, &mut st.b, &mut st.c]) {
                let width = match role {
                    U | J => continue,
                    V => 3,
                    G | A => 1,
                };
                let ofs = *operand;
                if let Some(&dst) = remap.get(ofs as usize) {
                    if dst <= base + words - width {
                        *operand = dst;
                        continue;
                    }
                }
                return Err((i as i32, ofs));
            }
        }
        Ok(())
    }

    pub(super) fn bytecode(
        code: &[Statement], functions: &[Function], globals: i32, v6: i32,
        tail_slack: i32, mut tail: Option<&mut i32>,
    ) -> Result<(), Failure> {
        let num_statements = code.len() as i32;
        for (index, f) in functions.iter().enumerate() {
            let i = index as i32;
            // Builtin numbers are negated by the interpreter.
            if f.first >= num_statements || f.first == i32::MIN {
                return Err(Failure::Entry(i, f.first, num_statements));
            }
            if f.num_params > f.widths.len() as i32 {
                return Err(Failure::Parameters(i, f.num_params));
            }
            // HCC writes -1 for variadic builtins; a negative count copies nothing.
            let mut words = 0;
            for j in 0..f.num_params {
                let width = i32::from(f.widths[j as usize]);
                if width > 3 {
                    return Err(Failure::Width(i, j, width));
                }
                words += width;
            }
            if f.first < 0 {
                continue; // Builtins never save locals or read parm_start.
            }
            if f.start < 0 || f.locals < 0 || f.start > globals || f.locals.max(words) > globals - f.start {
                return Err(Failure::Locals(i, f.locals, f.start, globals));
            }
        }

        // Only subsequent words may extend into guaranteed zero padding.
        let scalar_last = globals.saturating_sub(1).saturating_add(tail_slack.min(0));
        let vector_last = globals.saturating_sub(3).saturating_add(tail_slack.min(2));
        for (index, st) in code.iter().enumerate() {
            let i = index as i32;
            let Some(roles) = ROLES.get(st.op as usize) else {
                return Err(Failure::Opcode(i, i32::from(st.op)));
            };
            for (&role, ofs) in roles.iter().zip([st.a, st.b, st.c]) {
                let last = match role {
                    U => continue,
                    J => {
                        // Only branches sign-extend v6 operands. Preserve the C
                        // diagnostic's int-sized target even for extreme offsets.
                        let delta = if v6 != 0 { ofs as i16 as i32 } else { ofs };
                        let target = i.wrapping_add(delta);
                        if target < 0 || target >= num_statements {
                            return Err(Failure::Jump(i, target, num_statements));
                        }
                        continue;
                    }
                    A => {
                        // The array length is read from the global below the base.
                        if ofs < 1 || ofs >= globals {
                            return Err(Failure::Array(i, ofs, globals));
                        }
                        continue;
                    }
                    V => vector_last,
                    G => scalar_last,
                };
                if ofs < 0 || ofs > last {
                    // Only legacy call/return copies can request a padded globals
                    // copy. Keep the flag even on a later error.
                    if matches!(role, V) && (0..globals).contains(&ofs)
                        && matches!(st.op, DONE | RETURN | CALL1..=CALL8)
                    {
                        if let Some(needs_copy_tail) = tail.as_deref_mut() {
                            *needs_copy_tail = 1;
                            continue;
                        }
                    }
                    return Err(Failure::Global(i, ofs, globals));
                }
            }
        }
        let last = code[code.len() - 1].op;
        if !matches!(last, DONE | RETURN | GOTO) {
            return Err(Failure::Fallthrough(i32::from(last)));
        }
        Ok(())
    }
}
