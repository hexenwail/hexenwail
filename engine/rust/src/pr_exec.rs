// SPDX-License-Identifier: GPL-2.0-or-later
// Derived from engine/h2shared/pr_exec.c and common/pr_comp.h.
// Copyright (C) 1996-1997  Id Software, Inc.
// Copyright (C) 1997-1998  Raven Software Corp.
// Copyright (C) 2026 Hexenwail contributors.

//! Straight-line operations on an already decoded, validated program image.
//! Harness only: no host callbacks, function frames or production entry point.

use core::slice;

// Both disk formats are expanded to dstatement_v7_t before execution.
#[repr(C)]
pub struct Statement {
    pad: u16,
    op: u16,
    a: i32,
    b: i32,
    c: i32,
}

// common/pr_comp.h. Keep op an integer: the harness must reject other opcodes.
const OP_MUL_F: u16 = 1;
const OP_MUL_V: u16 = 2;
const OP_MUL_FV: u16 = 3;
const OP_MUL_VF: u16 = 4;
const OP_DIV_F: u16 = 5;
const OP_ADD_F: u16 = 6;
const OP_ADD_V: u16 = 7;
const OP_SUB_F: u16 = 8;
const OP_SUB_V: u16 = 9;
const OP_STORE_F: u16 = 31;
const OP_STORE_V: u16 = 32;
const OP_STORE_S: u16 = 33;
const OP_STORE_ENT: u16 = 34;
const OP_STORE_FLD: u16 = 35;
const OP_STORE_FNC: u16 = 36;

fn execute(g: &mut [f32], st: &Statement) -> bool {
    let (a, b, c) = (st.a as usize, st.b as usize, st.c as usize);
    match st.op {
        OP_MUL_F => g[c] = g[a] * g[b],
        OP_DIV_F => g[c] = g[a] / g[b],
        OP_ADD_F => g[c] = g[a] + g[b],
        OP_SUB_F => g[c] = g[a] - g[b],
        OP_MUL_V => g[c] = g[a] * g[b] + g[a + 1] * g[b + 1] + g[a + 2] * g[b + 2],
        // Write each lane before reading the next. Even a scalar multiplier
        // can alias the destination, so it must be read again on every lane.
        OP_MUL_FV | OP_MUL_VF => {
            let (scalar, vector) = if st.op == OP_MUL_FV { (a, b) } else { (b, a) };
            for i in 0..3 {
                g[c + i] = g[scalar] * g[vector + i];
            }
        }
        OP_ADD_V | OP_SUB_V => {
            for i in 0..3 {
                g[c + i] = if st.op == OP_ADD_V {
                    g[a + i] + g[b + i]
                } else {
                    g[a + i] - g[b + i]
                };
            }
        }
        OP_STORE_F | OP_STORE_S | OP_STORE_ENT | OP_STORE_FLD | OP_STORE_FNC => g[b] = g[a],
        OP_STORE_V => {
            for i in 0..3 {
                g[b + i] = g[a + i];
            }
        }
        _ => return false,
    }
    true
}

/// Execute the supported prefix, returning 1 only if all statements ran.
///
/// # Safety
/// `globals` and `code` must denote disjoint, initialized arrays of `count`
/// words and `len` loaded statements respectively, with exclusive access to
/// globals and validated operand offsets for the duration of the call.
#[no_mangle]
pub unsafe extern "C" fn VM_RunOps(
    globals: *mut f32,
    count: usize,
    code: *const Statement,
    len: usize,
) -> i32 {
    let words = unsafe { slice::from_raw_parts_mut(globals, count) };
    let statements = unsafe { slice::from_raw_parts(code, len) };
    statements.iter().all(|st| execute(words, st)) as i32
}
