// SPDX-License-Identifier: GPL-2.0-or-later
// Derived from engine/h2shared/pr_exec.c and common/pr_comp.h.
// Copyright (C) 1996-1997  Id Software, Inc.
// Copyright (C) 1997-1998  Raven Software Corp.
// Copyright (C) 2026 Hexenwail contributors.

use crate::c_cast::cvt_c;

pub(super) const OP_BITAND: u16 = 64;
pub(super) const OP_BITOR: u16 = 65;
pub(super) const OP_MULSTORE_F: u16 = 66;
pub(super) const OP_MULSTORE_V: u16 = 67;
pub(super) const OP_DIVSTORE_F: u16 = 70;
pub(super) const OP_ADDSTORE_F: u16 = 72;
pub(super) const OP_ADDSTORE_V: u16 = 73;
pub(super) const OP_SUBSTORE_F: u16 = 76;
pub(super) const OP_SUBSTORE_V: u16 = 77;
pub(super) const OP_FETCH_GBL_F: u16 = 80;
pub(super) const OP_FETCH_GBL_V: u16 = 81;
pub(super) const OP_FETCH_GBL_S: u16 = 82;
pub(super) const OP_FETCH_GBL_E: u16 = 83;
pub(super) const OP_FETCH_GBL_FNC: u16 = 84;
pub(super) const OP_BITSET: u16 = 88;
pub(super) const OP_BITCLR: u16 = 90;

pub(super) fn execute(g: &mut [f32], st: &super::Statement, num_globals: usize) -> Result<(), i32> {
    let (a, b, c) = (st.a as usize, st.b as usize, st.c as usize);
    match st.op {
        OP_BITAND => g[c] = (cvt_c(g[a]) & cvt_c(g[b])) as f32,
        OP_BITOR => g[c] = (cvt_c(g[a]) | cvt_c(g[b])) as f32,
        OP_BITSET => g[b] = (cvt_c(g[b]) | cvt_c(g[a])) as f32,
        OP_BITCLR => g[b] = (cvt_c(g[b]) & !cvt_c(g[a])) as f32,
        OP_MULSTORE_F => g[b] *= g[a],
        OP_DIVSTORE_F => g[b] /= g[a],
        OP_ADDSTORE_F => g[b] += g[a],
        OP_SUBSTORE_F => g[b] -= g[a],
        // A may overlap B, even when it is a scalar multiplier.
        OP_MULSTORE_V => {
            for i in 0..3 {
                g[b + i] *= g[a];
            }
        }
        OP_ADDSTORE_V => {
            for i in 0..3 {
                g[b + i] += g[a + i];
            }
        }
        OP_SUBSTORE_V => {
            for i in 0..3 {
                g[b + i] -= g[a + i];
            }
        }
        OP_FETCH_GBL_F | OP_FETCH_GBL_V | OP_FETCH_GBL_S | OP_FETCH_GBL_E | OP_FETCH_GBL_FNC => {
            let index = cvt_c(g[b]);
            // The writable word before the base is a signed, inclusive maximum.
            // Count complete elements in the declared lump, not its padding,
            // before multiplying a possibly huge index.
            let max = g[a - 1].to_bits() as i32;
            let width = if st.op == OP_FETCH_GBL_V { 3 } else { 1 };
            if index < 0 || index > max || index as usize >= (num_globals - a) / width {
                return Err(index);
            }
            let src = a + index as usize * width;
            for i in 0..width {
                g[c + i] = g[src + i];
            }
        }
        _ => unreachable!(),
    }
    Ok(())
}
