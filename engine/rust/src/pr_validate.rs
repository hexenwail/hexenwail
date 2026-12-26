// SPDX-License-Identifier: GPL-2.0-or-later
// Derived from engine/h2shared/pr_edict.c, engine/h2shared/pr_cross_globals.h
// and common/pr_comp.h.
// Copyright (C) 1996-1997  Id Software, Inc.
// Copyright (C) 1997-1998  Raven Software Corp.
// Copyright (C) 2026 Hexenwail contributors.

//! Validate the container before decoding in place, then the normalized tables
//! before exposing them to the interpreter. No loader or error callbacks.

use crate::pr_exec::{Function, Program, Statement};
use crate::pr_image::{Definition, VM_DecodeHeader};
use core::ffi::{c_char, c_long, CStr};
use core::{ptr, slice};

extern "C" {
    fn q_snprintf(dst: *mut c_char, size: usize, fmt: *const c_char, ...) -> i32;
}

macro_rules! reject {
    ($buf:ident, $len:ident, $fmt:literal, $($val:expr),+ $(,)?) => {{
        q_snprintf($buf, $len, $fmt.as_ptr(), $($val),+);
        return $buf;
    }};
}

// Start and count come from untrusted i32s. Even count * sizeof(dfunction_t)
// plus start fits in i64; don't narrow to the host's long or usize until vetted.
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
    const HEADER_SIZE: i32 = size_of::<Program>() as i32;
    if filelen < HEADER_SIZE as c_long {
        reject!(reason, cap, c"file is %ld bytes, too short for a %d byte header", filelen, HEADER_SIZE);
    }
    // A candidate bundle may be rejected; never mutate the original bytes.
    let mut h = raw.cast::<Program>().read_unaligned();
    VM_DecodeHeader((&raw mut h).cast());
    let (stmt_size, def_size) = match h.version {
        6 => (8, 8),
        7 => (size_of::<Statement>(), size_of::<Definition>()),
        v => reject!(reason, cap, c"unsupported version (%d, should be %d or %d)", v, 6, 7),
    };
    let header = Lump::new(c"header", 0, 1, size_of::<Program>());
    let statements = Lump::new(c"statements", h.statement_offset, h.statements, stmt_size);
    let globaldefs = Lump::new(c"globaldefs", h.globaldef_offset, h.globaldefs, def_size);
    let fielddefs = Lump::new(c"fielddefs", h.fielddef_offset, h.fielddefs, def_size);
    let functions = Lump::new(c"functions", h.function_offset, h.functions, size_of::<Function>());
    let strings = Lump::new(c"strings", h.string_offset, h.strings, 1);
    let globals = Lump::new(c"globals", h.global_offset, h.globals, size_of::<i32>());

    // Preserve first-failure order and the strict end-of-pool test: strings
    // must stop *before* EOF. Their final NUL bounds scans from every offset.
    let len = filelen as i64;
    if !statements.fits(len) {
        return c"statements go past end of file".as_ptr();
    }
    if !globaldefs.fits(len) {
        return c"globaldefs go past end of file".as_ptr();
    }
    if !fielddefs.fits(len) {
        return c"fielddefs go past end of file".as_ptr();
    }
    if !functions.fits(len) {
        return c"functions go past end of file".as_ptr();
    }
    if !globals.fits(len) {
        return c"globals go past end of file".as_ptr();
    }
    if !strings.fits(len) || strings.end == len {
        return c"strings go past end of file".as_ptr();
    }
    if strings.end > strings.start && *raw.add(strings.end as usize - 1) != 0 {
        return c"string pool is not null-terminated".as_ptr();
    }

    // Globals are writable in place. Overlap could let stores modify an
    // already-validated statement or even the counts in the header.
    let lumps = [&header, &statements, &globaldefs, &fielddefs, &functions, &strings, &globals];
    for (i, lump) in lumps.iter().copied().enumerate() {
        if lump.start == lump.end {
            continue;
        }
        if !ptr::eq(lump, &strings) && lump.start & 3 != 0 {
            reject!(reason, cap, c"%s lump is not 4-byte aligned", lump.name.as_ptr());
        }
        for other in &lumps[i + 1..] {
            if other.start != other.end && lump.start < other.end && other.start < lump.end {
                reject!(reason, cap, c"%s lump overlaps %s lump", lump.name.as_ptr(), other.name.as_ptr());
            }
        }
    }
    ptr::null()
}

/// # Safety
/// Each nonempty table is readable for its declared count of decoded defs.
/// `widths` points to the engine's eight type sizes in words.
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
    const DEF_SAVEGLOBAL: u16 = 1 << 15;
    for (name, defs, count, limit) in [
        (c"globaldef", globaldefs, num_globaldefs, globals),
        (c"fielddef", fielddefs, num_fielddefs, fields),
    ] {
        for i in 0..count {
            let d = &*defs.add(i as usize);
            let Some(&width) = (&*widths).get((d.kind & !DEF_SAVEGLOBAL) as usize) else {
                reject!(reason, cap, c"%s %d has bad type %d", name.as_ptr(), i, i32::from(d.kind));
            };
            if d.ofs < 0 || i64::from(d.ofs) + i64::from(width) > i64::from(limit) {
                reject!(reason, cap, c"%s %d offset %d is outside its %d words", name.as_ptr(), i, d.ofs, limit);
            }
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
    let remap = slice::from_raw_parts(remap, words as usize);
    for i in 0..count {
        let st = &mut *statements.add(i as usize);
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
            *invalid = ofs;
            return i;
        }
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
        *needs_copy_tail = 0;
    }
    if num_statements <= 0 || num_functions <= 0 {
        return c"image has no code".as_ptr();
    }
    for i in 0..num_functions {
        let f = &*functions.add(i as usize);
        // Builtin numbers are negated by the interpreter.
        if f.first >= num_statements || f.first == i32::MIN {
            reject!(reason, cap, c"function %d starts at statement %d of %d", i, f.first, num_statements);
        }
        if f.num_params > f.widths.len() as i32 {
            reject!(reason, cap, c"function %d takes %d parameters", i, f.num_params);
        }
        // HCC writes -1 for variadic builtins; a negative count copies nothing.
        let mut words = 0;
        for j in 0..f.num_params {
            let width = i32::from(f.widths[j as usize]);
            if width > 3 {
                reject!(reason, cap, c"function %d parameter %d is %d words wide", i, j, width);
            }
            words += width;
        }
        if f.first < 0 {
            continue; // Builtins never save locals or read parm_start.
        }
        if f.start < 0 || f.locals < 0 || f.start > globals || f.locals.max(words) > globals - f.start {
            reject!(reason, cap, c"function %d has %d locals at global %d of %d", i, f.locals, f.start, globals);
        }
    }

    // The first word must be a declared global; only subsequent words may
    // extend into the caller's guaranteed zero padding.
    let scalar_last = globals.saturating_sub(1).saturating_add(tail_slack.min(0));
    let vector_last = globals.saturating_sub(3).saturating_add(tail_slack.min(2));
    let code = slice::from_raw_parts(statements, num_statements as usize);
    for (index, st) in code.iter().enumerate() {
        let i = index as i32;
        let Some(roles) = ROLES.get(st.op as usize) else {
            reject!(reason, cap, c"statement %d has opcode %d", i, i32::from(st.op));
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
                        reject!(reason, cap, c"statement %d jumps to %d of %d", i, target, num_statements);
                    }
                    continue;
                }
                A => {
                    // The array length is read from the global below the base.
                    if ofs < 1 || ofs >= globals {
                        reject!(reason, cap, c"statement %d indexes an array at global %d of %d", i, ofs, globals);
                    }
                    continue;
                }
                V => vector_last,
                G => scalar_last,
            };
            if ofs < 0 || ofs > last {
                // Legacy call/return copies alone can ask the loader for a
                // padded globals copy. Keep this flag even on a later error.
                if !needs_copy_tail.is_null() && matches!(role, V) && (0..globals).contains(&ofs)
                    && matches!(st.op, DONE | RETURN | CALL1..=CALL8)
                {
                    *needs_copy_tail = 1;
                    continue;
                }
                reject!(reason, cap, c"statement %d reaches global %d of %d", i, ofs, globals);
            }
        }
    }
    let last = code[code.len() - 1].op;
    if !matches!(last, DONE | RETURN | GOTO) {
        reject!(reason, cap, c"last statement is opcode %d, which falls off the end of the code", i32::from(last));
    }
    ptr::null()
}
