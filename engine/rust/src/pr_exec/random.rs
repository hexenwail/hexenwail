// SPDX-License-Identifier: GPL-2.0-or-later
// Derived from engine/h2shared/pr_exec.c and common/pr_comp.h.
// Copyright (C) 1996-1997  Id Software, Inc.
// Copyright (C) 1997-1998  Raven Software Corp.
// Copyright (C) 2026 Hexenwail contributors.

#![forbid(unsafe_code)]

use crate::shared_consts::OFS_RETURN;
pub(super) const OP_RAND0: u16 = 92;
const OP_RAND1: u16 = 93;
const OP_RAND2: u16 = 94;
const OP_RANDV0: u16 = 95;
const OP_RANDV1: u16 = 96;
pub(super) const OP_RANDV2: u16 = 97;

pub(super) fn execute(
    g: &mut [f32],
    st: &super::Statement,
    mut draw: impl FnMut() -> i32,
    maximum: i32,
) {
    // C's 1.0 promotes the scaling and interpolation to double, but the
    // difference of the two bounds is still computed in single precision.
    let scale = 1.0 / f64::from(maximum);
    let mut unit = || f64::from(draw()) * scale;
    let lanes = if st.op >= OP_RANDV0 { 3 } else { 1 };
    for i in 0..lanes {
        // Each return word may be an input to the next lane.
        g[OFS_RETURN + i] = match st.op {
            OP_RAND0 | OP_RANDV0 => unit(),
            OP_RAND1 | OP_RANDV1 => unit() * f64::from(g[st.a as usize + i]),
            OP_RAND2 | OP_RANDV2 => {
                let (a, b) = (g[st.a as usize + i], g[st.b as usize + i]);
                let (low, high) = if a < b { (a, b) } else { (b, a) };
                f64::from(low) + unit() * f64::from(high - low)
            }
            _ => unreachable!(),
        } as f32;
    }
}
