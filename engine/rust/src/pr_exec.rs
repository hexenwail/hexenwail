// SPDX-License-Identifier: GPL-2.0-or-later
// Derived from engine/h2shared/pr_exec.c and common/pr_comp.h.
// Copyright (C) 1996-1997  Id Software, Inc.
// Copyright (C) 1997-1998  Raven Software Corp.
// Copyright (C) 2026 Hexenwail contributors.

//! Dispatch validated QuakeC/HexenC statements until a host action or return.
//! Reentrant work and all nonlocal errors belong to the C driver, between polls.

use core::ffi::c_char;
#[cfg(not(feature = "pr_exec_live"))]
use core::slice;

mod arrays;
mod entities;
mod frames;
pub(crate) use crate::pr_records::{Function, Program};
pub(crate) use frames::OFS_PARM0;
mod random;

extern "C" {
    #[cfg(feature = "pr_exec_coverage")]
    fn VM_Observed(op: u16);
    #[cfg_attr(feature = "pr_exec_live", link_name = "VM_TryString")]
    #[cfg_attr(not(feature = "pr_exec_live"), link_name = "PR_GetString")]
    fn lookup_string(n: i32) -> *const c_char;
    fn strcmp(a: *const c_char, b: *const c_char) -> i32;
    fn rand() -> i32;
    fn VM_RandMax() -> i32;
}

const BAD_STRING: i32 = 26;
const STEP_LIMIT: i32 = 100_000;

// Live lookup must not call Host_Error. Let C report the offending handle
// through PR_GetString after VM_PollNative has released the image.
fn string(n: i32) -> Result<*const c_char, (i32, i32)> {
    let text = unsafe { lookup_string(n) };
    if text.is_null() {
        Err((BAD_STRING, n))
    } else {
        Ok(text)
    }
}

// Both disk formats are expanded to dstatement_v7_t before execution.
#[repr(C)]
pub struct Statement {
    pub(crate) pad: u16,
    pub(crate) op: u16,
    pub(crate) a: i32,
    pub(crate) b: i32,
    pub(crate) c: i32,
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
const OP_EQ_F: u16 = 10;
const OP_EQ_V: u16 = 11;
const OP_EQ_S: u16 = 12;
const OP_EQ_E: u16 = 13;
const OP_EQ_FNC: u16 = 14;
const OP_NE_F: u16 = 15;
const OP_NE_V: u16 = 16;
const OP_NE_S: u16 = 17;
const OP_NE_E: u16 = 18;
const OP_NE_FNC: u16 = 19;
const OP_LE: u16 = 20;
const OP_GE: u16 = 21;
const OP_LT: u16 = 22;
const OP_GT: u16 = 23;
const OP_STORE_F: u16 = 31;
pub(crate) const OP_STORE_V: u16 = 32;
pub(crate) const OP_STORE_S: u16 = 33;
const OP_STORE_ENT: u16 = 34;
const OP_STORE_FLD: u16 = 35;
const OP_STORE_FNC: u16 = 36;
pub(crate) const OP_RETURN: u16 = 43;
const OP_NOT_F: u16 = 44;
const OP_NOT_V: u16 = 45;
const OP_NOT_S: u16 = 46;
const OP_NOT_ENT: u16 = 47;
const OP_NOT_FNC: u16 = 48;
const OP_IF: u16 = 49;
const OP_IFNOT: u16 = 50;
const OP_GOTO: u16 = 61;
const OP_AND: u16 = 62;
const OP_OR: u16 = 63;
const OP_SWITCH_F: u16 = 98;
const OP_SWITCH_V: u16 = 99;
const OP_SWITCH_FNC: u16 = 102;
const OP_CASE: u16 = 103;
const OP_CASERANGE: u16 = 104;

fn truth(value: bool) -> f32 {
    value as u8 as f32
}

#[repr(C)]
pub struct Outcome {
    pc: i32,
    steps: i32,
    status: i32,
    detail: i32,
}

#[inline(always)]
unsafe fn run(
    g: &mut [f32],
    code: &[Statement],
    v6: bool,
    inv: &mut frames::Invocation,
    mut image: Option<&mut impl frames::Context>,
) -> Outcome {
    let base = code.as_ptr();
    let mut cursor = base.wrapping_offset(inv.pc as isize);
    let (mut steps, limit) = inv.budget();
    let num_globals = image
        .as_deref_mut()
        .map_or(g.len(), |ctx| ctx.with_frame(|vm| vm.num_globals as usize));
    // Only relative branches reinterpret zero-extended v6 operands as signed.
    let offset = |n: i32| if v6 { n as i16 as i32 } else { n };
    // A resumed CALL commonly starts with a store of the return value.
    // Dispatch the copy directly from the refreshed image, with no assumption
    // about the source slot (a nested call can replace all three words).
    if steps != 0 && steps < limit {
        let st = &code[inv.pc as usize];
        if matches!(
            st.op,
            OP_STORE_F | OP_STORE_S | OP_STORE_ENT | OP_STORE_FLD | OP_STORE_FNC
        ) {
            #[cfg(feature = "pr_exec_coverage")]
            unsafe {
                VM_Observed(st.op)
            };
            g[st.b as usize] = g[st.a as usize];
            steps += 1;
            cursor = cursor.wrapping_add(1);
        }
    }
    loop {
        // Use a statement pointer on the hot path; only materialize the
        // instruction number when publishing a checkpoint or diagnostic.
        let pc = || unsafe { cursor.offset_from(base) as i32 };
        assert!(code.as_ptr_range().contains(&cursor));
        let st = unsafe { &*cursor };
        steps += 1;
        let stop = |status, detail| Outcome {
            pc: pc(),
            steps,
            status,
            detail,
        };
        if steps > limit {
            #[cfg(feature = "pr_exec_live")]
            if steps <= STEP_LIMIT {
                // Trace is before execution, after the runaway check. Do not
                // charge the instruction or advance the profile checkpoint.
                inv.trace(pc(), steps - 1);
                return stop(frames::TRACE, pc());
            }
            return stop(1, 0);
        }
        #[cfg(feature = "pr_exec_coverage")]
        unsafe {
            VM_Observed(st.op)
        };
        let (a, b, c) = (st.a as usize, st.b as usize, st.c as usize);
        let mut following = cursor.wrapping_add(1);
        // PR_ValidateBytecode checks fixed operand spans. Only use this for
        // those direct words, never for computed indices or relative jumps.
        macro_rules! word {
            ($index:ident) => {
                *unsafe { g.get_unchecked_mut($index) }
            };
        }
        macro_rules! compare {
            ($op:tt) => {{
                let result = word!(a) $op word!(b);
                word!(c) = truth(result);
                // Forward the predicate to an adjacent branch, but keep
                // the temporary store and both instruction charges.
                if following < code.as_ptr_range().end {
                    let next = unsafe { &*following };
                    if matches!(next.op, OP_IF | OP_IFNOT) && next.a == st.c && steps < limit {
                        #[cfg(feature = "pr_exec_coverage")]
                        unsafe {
                            VM_Observed(next.op)
                        };
                        steps += 1;
                        following = if result == (next.op == OP_IF) {
                            following.wrapping_offset(offset(next.b) as isize)
                        } else {
                            following.wrapping_add(1)
                        };
                    }
                }
            }};
        }
        macro_rules! arithmetic {
            ($op:tt) => {{
                let result = word!(a) $op word!(b);
                word!(c) = result;
                // HCC emits a STORE of the arithmetic temporary for an
                // assignment. Preserve both writes and charge both ops.
                if following < code.as_ptr_range().end {
                    let next = unsafe { &*following };
                    if next.op == OP_STORE_F && next.a == st.c && steps < limit {
                        #[cfg(feature = "pr_exec_coverage")]
                        unsafe {
                            VM_Observed(next.op)
                        };
                        g[next.b as usize] = result;
                        steps += 1;
                        following = following.wrapping_add(1);
                    }
                }
            }};
        }
        match st.op {
            OP_MUL_F => arithmetic!(*),
            OP_DIV_F => arithmetic!(/),
            OP_ADD_F => arithmetic!(+),
            OP_SUB_F => arithmetic!(-),
            OP_STORE_F | OP_STORE_S | OP_STORE_ENT | OP_STORE_FLD | OP_STORE_FNC => {
                word!(b) = word!(a)
            }
            OP_EQ_F => compare!(==),
            OP_NE_F => compare!(!=),
            OP_LE => compare!(<=),
            OP_GE => compare!(>=),
            OP_LT => compare!(<),
            OP_GT => compare!(>),
            0 | OP_RETURN => {
                let Some(vm) = image.as_deref_mut() else {
                    return stop(0, 0);
                };
                let (resume, finished) = vm.with_frame(|frame| {
                    frame.checkpoint(inv, pc(), steps);
                    let resume = frame.leave(g, a);
                    (resume, inv.finished(frame))
                });
                if finished {
                    return stop(0, 0);
                }
                cursor = base.wrapping_offset(resume as isize);
                continue;
            }
            51..=59 => {
                let Some(vm) = image.as_deref_mut() else {
                    return stop(2, st.op as i32);
                };
                match vm.with_frame(|frame| {
                    frame.checkpoint(inv, pc(), steps);
                    frame.call(g, st)
                }) {
                    Ok(frames::Call::Leaf(leaf)) => {
                        unsafe { leaf(g.as_mut_ptr()) };
                    }
                    Ok(frames::Call::Enter(next)) => {
                        cursor = base.wrapping_offset(next as isize);
                        continue;
                    }
                    Err((status, detail)) => {
                        if status == frames::BUILTIN || status == frames::CALL_HOOK {
                            inv.pc = pc() + 1;
                        }
                        return stop(status, detail);
                    }
                }
            }
            OP_IF | OP_IFNOT => {
                // Branch truth is the whole word; -0.0 is nonzero here.
                if (word!(a).to_bits() != 0) == (st.op == OP_IF) {
                    following = cursor.wrapping_offset(offset(st.b) as isize);
                }
            }
            OP_GOTO => following = cursor.wrapping_offset(offset(st.a) as isize),
            OP_SWITCH_F => {
                inv.switch = g[a];
                inv.switching = 1;
                following = cursor.wrapping_offset(offset(st.b) as isize);
            }
            OP_SWITCH_V..=OP_SWITCH_FNC => return stop(3, st.op as i32),
            OP_CASE | OP_CASERANGE => {
                if inv.switching == 0 {
                    return stop(4, st.op as i32);
                }
                let value = inv.switch;
                if st.op == OP_CASE {
                    if value == g[a] {
                        following = cursor.wrapping_offset(offset(st.b) as isize);
                    }
                } else if value >= g[a] && value <= g[b] {
                    following = cursor.wrapping_offset(offset(st.c) as isize);
                }
            }
            entities::OP_LOAD_F..=entities::OP_ADDRESS
            | entities::OP_STOREP_F..=entities::OP_STOREP_FNC
            | entities::OP_STATE
            | entities::OP_MULSTOREP_F..=entities::OP_MULSTOREP_V
            | entities::OP_DIVSTOREP_F
            | entities::OP_ADDSTOREP_F..=entities::OP_ADDSTOREP_V
            | entities::OP_SUBSTOREP_F..=entities::OP_SUBSTOREP_V
            | entities::OP_CSTATE..=entities::OP_THINKTIME
            | entities::OP_BITSETP
            | entities::OP_BITCLRP => {
                let Some(vm) = image.as_deref_mut() else {
                    return stop(2, st.op as i32);
                };
                if let Err(status) = vm.with_frame(|frame| frame.entity(g, st)) {
                    return stop(status, st.op as i32);
                }
            }
            arrays::OP_MULSTORE_F => word!(b) *= word!(a),
            arrays::OP_DIVSTORE_F => word!(b) /= word!(a),
            arrays::OP_ADDSTORE_F => word!(b) += word!(a),
            arrays::OP_SUBSTORE_F => word!(b) -= word!(a),
            arrays::OP_BITAND
            | arrays::OP_BITOR
            | arrays::OP_MULSTORE_V
            | arrays::OP_ADDSTORE_V
            | arrays::OP_SUBSTORE_V
            | arrays::OP_FETCH_GBL_F..=arrays::OP_FETCH_GBL_FNC
            | arrays::OP_BITSET
            | arrays::OP_BITCLR => {
                if let Err(index) = arrays::execute(g, st, num_globals) {
                    return stop(5, index);
                }
            }
            random::OP_RAND0..=random::OP_RANDV2 => {
                random::execute(g, st, || unsafe { rand() }, unsafe { VM_RandMax() })
            }
            _ => {
                if let Err((status, detail)) = value_op(g, st) {
                    return stop(status, detail);
                }
            }
        }
        cursor = following;
    }
}

// Share the vector, logical and string handlers between the flow,
// native and image dispatchers rather than inlining three copies.
#[inline(never)]
fn value_op(g: &mut [f32], st: &Statement) -> Result<(), (i32, i32)> {
    let (a, b, c) = (st.a as usize, st.b as usize, st.c as usize);
    match st.op {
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
        OP_STORE_V => {
            for i in 0..3 {
                g[b + i] = g[a + i];
            }
        }
        OP_EQ_V => g[c] = truth(g[a..a + 3] == g[b..b + 3]),
        OP_NE_V => g[c] = truth(g[a..a + 3] != g[b..b + 3]),
        OP_EQ_E | OP_EQ_FNC => g[c] = truth(g[a].to_bits() == g[b].to_bits()),
        OP_NE_E | OP_NE_FNC => g[c] = truth(g[a].to_bits() != g[b].to_bits()),
        OP_NOT_F => g[c] = truth(g[a] == 0.0),
        OP_NOT_V => g[c] = truth(g[a..a + 3] == [0.0; 3]),
        OP_NOT_ENT | OP_NOT_FNC => g[c] = truth(g[a].to_bits() == 0),
        OP_AND => g[c] = truth(g[a] != 0.0 && g[b] != 0.0),
        OP_OR => g[c] = truth(g[a] != 0.0 || g[b] != 0.0),
        OP_EQ_S | OP_NE_S => {
            // NE_S returns libc's actual comparison, not a boolean.
            let left = string(g[a].to_bits() as i32)?;
            let right = string(g[b].to_bits() as i32)?;
            let diff = unsafe { strcmp(left, right) };
            g[c] = if st.op == OP_EQ_S {
                truth(diff == 0)
            } else {
                diff as f32
            };
        }
        OP_NOT_S => {
            let n = g[a].to_bits() as i32;
            g[c] = truth(n == 0 || unsafe { *string(n)? == 0 });
        }
        _ => return Err((2, st.op as i32)),
    }
    Ok(())
}

/// Stop at the first return, before the function-frame epilogue.
///
/// # Safety
/// `globals` and `code` must denote disjoint, initialized arrays of `count`
/// words and `len` loaded statements respectively, with exclusive access to
/// globals, valid string handles and validated indices and control flow.
/// Harness string and RNG helpers cannot reenter or access the globals.
#[cfg(not(feature = "pr_exec_live"))]
#[no_mangle]
pub unsafe extern "C" fn VM_RunFlow(
    globals: *mut f32,
    count: usize,
    code: *const Statement,
    len: usize,
    v6: i32,
) -> Outcome {
    let words = unsafe { slice::from_raw_parts_mut(globals, count) };
    let statements = unsafe { slice::from_raw_parts(code, len) };
    let mut inv = frames::Invocation::default();
    inv.pc = 1;
    unsafe {
        run(
            words,
            statements,
            v6 != 0,
            &mut inv,
            None::<&mut frames::Image>,
        )
    }
}
