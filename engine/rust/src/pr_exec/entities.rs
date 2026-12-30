// SPDX-License-Identifier: GPL-2.0-or-later
// Derived from engine/h2shared/pr_exec.c and common/pr_comp.h.
// Copyright (C) 1996-1997  Id Software, Inc.
// Copyright (C) 1997-1998  Raven Software Corp.
// Copyright (C) 2026 Hexenwail contributors.

#![deny(unsafe_op_in_unsafe_fn)]

use crate::c_cast::cvt_c;
use core::{mem::size_of, slice};

pub(super) const OP_LOAD_F: u16 = 24;
pub(super) const OP_LOAD_V: u16 = 25;
pub(super) const OP_LOAD_S: u16 = 26;
pub(super) const OP_LOAD_ENT: u16 = 27;
pub(super) const OP_LOAD_FLD: u16 = 28;
pub(super) const OP_LOAD_FNC: u16 = 29;
pub(super) const OP_ADDRESS: u16 = 30;
pub(super) const OP_STOREP_F: u16 = 37;
pub(super) const OP_STOREP_V: u16 = 38;
pub(super) const OP_STOREP_S: u16 = 39;
pub(super) const OP_STOREP_ENT: u16 = 40;
pub(super) const OP_STOREP_FLD: u16 = 41;
pub(super) const OP_STOREP_FNC: u16 = 42;
pub(super) const OP_STATE: u16 = 60;
pub(super) const OP_MULSTOREP_F: u16 = 68;
pub(super) const OP_MULSTOREP_V: u16 = 69;
pub(super) const OP_DIVSTOREP_F: u16 = 71;
pub(super) const OP_ADDSTOREP_F: u16 = 74;
pub(super) const OP_ADDSTOREP_V: u16 = 75;
pub(super) const OP_SUBSTOREP_F: u16 = 78;
pub(super) const OP_SUBSTOREP_V: u16 = 79;
pub(super) const OP_CSTATE: u16 = 85;
pub(super) const OP_CWSTATE: u16 = 86;
pub(super) const OP_THINKTIME: u16 = 87;
pub(super) const OP_BITSETP: u16 = 89;
pub(super) const OP_BITCLRP: u16 = 91;

const WORLD_WRITE: i32 = 20;
const CLIENT_STATE: i32 = 21;
const CLIENT_CSTATE: i32 = 22;
const CLIENT_CWSTATE: i32 = 23;
const CLIENT_THINKTIME: i32 = 24;
const BAD_EDICT: i32 = 25;

#[cfg(feature = "pr_exec_live")]
extern "C" {
    static mut pr_edict_size: i32;
}

// The target C translation unit supplies offsets in words from the edict
// base. Missing global bindings use -1; never borrow globals a second time.
#[repr(C)]
pub struct Edicts {
    words: *mut f32,
    len: usize,
    vars: usize,
    frame: usize,
    weaponframe: usize,
    think: usize,
    nextthink: usize,
    self_idx: i32,
    time_idx: i32,
    cycle_idx: i32,
    active: i32,
    frame_time: f64,
    // Pure Quake binds this Hexen-only global outside the globals lump.
    #[cfg(feature = "pr_exec_live")]
    cycle_external: *mut f32,
}

// Never borrow an entire native edict as floats. It also holds host pointers
// and padding. Handles and STOREP destinations are writable byte offsets:
// validate them before forming a reference, including on the empty CSQC VM.
struct Arena {
    words: *mut f32,
    len: usize,
    vars: usize,
    #[cfg(feature = "pr_exec_live")]
    stride: usize,
    #[cfg(feature = "pr_exec_live")]
    fields: usize,
}

impl Arena {
    fn new(ed: &Edicts, #[cfg(feature = "pr_exec_live")] fields: usize) -> Self {
        Self {
            words: ed.words,
            len: ed.len,
            vars: ed.vars,
            // SAFETY: a live poll owns the active binding. Its stride is
            // stable and word-aligned until control returns to the driver.
            #[cfg(feature = "pr_exec_live")]
            stride: unsafe { pr_edict_size as usize } / size_of::<f32>(),
            #[cfg(feature = "pr_exec_live")]
            fields,
        }
    }

    fn word(&self, offset: f32) -> Result<usize, i32> {
        let bytes = offset.to_bits() as usize;
        let index = bytes / size_of::<f32>();
        if index >= self.len || bytes % size_of::<f32>() != 0 {
            return Err(BAD_EDICT);
        }
        Ok(index)
    }

    fn entity(&mut self, handle: f32) -> Result<&mut [f32], i32> {
        let base = self.word(handle)?;
        #[cfg(feature = "pr_exec_live")]
        let count = {
            if base % self.stride != 0 {
                return Err(BAD_EDICT);
            }
            self.fields
        };
        // The oracle supplies a flat initialized word image, not a stride.
        #[cfg(not(feature = "pr_exec_live"))]
        let count = (self.len - base).checked_sub(self.vars).ok_or(BAD_EDICT)?;
        // SAFETY: the poll supplies complete edicts with initialized variable
        // fields. The aligned base check (or flat-image subtraction) excludes
        // the empty arena, and the borrow prevents overlapping field views.
        Ok(unsafe { slice::from_raw_parts_mut(self.words.add(base + self.vars), count) })
    }

    fn destination(&mut self, offset: f32, width: usize) -> Result<&mut [f32], i32> {
        let p = self.word(offset)?;
        if width > self.len - p {
            return Err(BAD_EDICT);
        }
        #[cfg(feature = "pr_exec_live")]
        {
            let within = p % self.stride;
            if within < self.vars || within + width > self.vars + self.fields {
                return Err(BAD_EDICT);
            }
        }
        // SAFETY: the checked span is entirely in initialized variable
        // words, never host metadata or padding. Only one view is live.
        Ok(unsafe { slice::from_raw_parts_mut(self.words.add(p), width) })
    }
}

impl Edicts {
    fn set_cycle(&self, g: &mut [f32], wrapped: f32) {
        if self.cycle_idx >= 0 {
            g[self.cycle_idx as usize] = wrapped;
        } else {
            // SAFETY: for a server cycle without an in-image binding the host
            // supplies an exclusive float distinct from globals and fields.
            #[cfg(feature = "pr_exec_live")]
            unsafe { *self.cycle_external = wrapped };
        }
    }
}

#[forbid(unsafe_code)]
fn cycle(frame: &mut f32, start: f32, end: f32, wrapped: &mut f32) {
    let up = start <= end;
    let (low, high) = if up { (start, end) } else { (end, start) };
    if *frame < low || *frame > high {
        *frame = start;
    } else {
        *frame += if up { 1.0 } else { -1.0 };
        if *frame < low || *frame > high {
            *wrapped = 1.0;
            *frame = start;
        }
    }
}

#[forbid(unsafe_code)]
pub(super) fn execute(
    g: &mut [f32],
    st: &super::Statement,
    ed: &mut Edicts,
    function: i32,
    quake: bool,
    #[cfg(feature = "pr_exec_live")] fields: usize,
) -> Result<(), i32> {
    let mut arena = Arena::new(
        ed,
        #[cfg(feature = "pr_exec_live")]
        fields,
    );
    let (a, b, c) = (st.a as usize, st.b as usize, st.c as usize);
    match st.op {
        OP_LOAD_F | OP_LOAD_V | OP_LOAD_S | OP_LOAD_ENT | OP_LOAD_FLD | OP_LOAD_FNC
        | OP_ADDRESS => {
            let handle = g[a];
            if st.op == OP_ADDRESS && handle.to_bits() == 0 && ed.active != 0 {
                return Err(WORLD_WRITE);
            }
            let vars = arena.entity(handle)?;
            let field = g[b].to_bits() as usize;
            if field >= vars.len() {
                return Err(BAD_EDICT);
            }
            match st.op {
                OP_ADDRESS => {
                    let bytes = (ed.vars + field) * size_of::<f32>();
                    g[c] = f32::from_bits(handle.to_bits() + bytes as u32);
                }
                OP_LOAD_V => {
                    let src = vars.get(field..field + 3).ok_or(BAD_EDICT)?;
                    g[c..c + 3].copy_from_slice(src);
                }
                _ => g[c] = vars[field],
            }
        }
        OP_STOREP_F | OP_STOREP_S | OP_STOREP_ENT | OP_STOREP_FLD | OP_STOREP_FNC => {
            arena.destination(g[b], 1)?[0] = g[a];
        }
        OP_STOREP_V => {
            arena.destination(g[b], 3)?.copy_from_slice(&g[a..a + 3]);
        }
        OP_MULSTOREP_F | OP_DIVSTOREP_F | OP_ADDSTOREP_F | OP_SUBSTOREP_F => {
            let dst = &mut arena.destination(g[b], 1)?[0];
            match st.op {
                OP_MULSTOREP_F => *dst *= g[a],
                OP_DIVSTOREP_F => *dst /= g[a],
                OP_ADDSTOREP_F => *dst += g[a],
                _ => *dst -= g[a],
            }
            g[c] = *dst;
        }
        OP_MULSTOREP_V | OP_ADDSTOREP_V | OP_SUBSTOREP_V => {
            // Capture the pointer once. C may overwrite A before the next lane.
            let dst = arena.destination(g[b], 3)?;
            for i in 0..3 {
                match st.op {
                    OP_MULSTOREP_V => dst[i] *= g[a],
                    OP_ADDSTOREP_V => dst[i] += g[a + i],
                    _ => dst[i] -= g[a + i],
                }
                g[c + i] = dst[i];
            }
        }
        OP_BITSETP | OP_BITCLRP => {
            let dst = &mut arena.destination(g[b], 1)?[0];
            let bits = cvt_c(*dst);
            let mask = cvt_c(g[a]);
            *dst = if st.op == OP_BITSETP {
                bits | mask
            } else {
                bits & !mask
            } as f32;
        }
        OP_STATE | OP_CSTATE | OP_CWSTATE => {
            if ed.self_idx < 0 {
                return Err(match st.op {
                    OP_STATE => CLIENT_STATE,
                    OP_CSTATE => CLIENT_CSTATE,
                    _ => CLIENT_CWSTATE,
                });
            }
            let vars = arena.entity(g[ed.self_idx as usize])?;
            // The C frame interval is a double, including for Hexen cycles.
            let delay = if st.op == OP_STATE && quake {
                0.1
            } else {
                ed.frame_time
            };
            vars[ed.nextthink - ed.vars] = (g[ed.time_idx as usize] as f64 + delay) as f32;
            if st.op == OP_STATE {
                vars[ed.frame - ed.vars] = g[a];
                vars[ed.think - ed.vars] = g[b];
            } else {
                vars[ed.think - ed.vars] = f32::from_bits(function as u32);
                let frame = if st.op == OP_CSTATE {
                    ed.frame
                } else {
                    ed.weaponframe
                };
                // cycle_wrapped may itself be one of the frame operands.
                let mut wrapped = 0.0;
                if ed.cycle_idx >= 0 {
                    g[ed.cycle_idx as usize] = 0.0;
                }
                let start = cvt_c(g[a]) as f32;
                let end = cvt_c(g[b]) as f32;
                cycle(&mut vars[frame - ed.vars], start, end, &mut wrapped);
                ed.set_cycle(g, wrapped);
            }
        }
        OP_THINKTIME => {
            if ed.time_idx < 0 {
                return Err(CLIENT_THINKTIME);
            }
            if g[a].to_bits() == 0 && ed.active != 0 {
                return Err(WORLD_WRITE);
            }
            arena.entity(g[a])?[ed.nextthink - ed.vars] = g[ed.time_idx as usize] + g[b];
        }
        _ => unreachable!(),
    }
    Ok(())
}
