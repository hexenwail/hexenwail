// SPDX-License-Identifier: GPL-2.0-or-later
// Temporary sharing and recursive-call saves from utils/dcc/pr_comp.c.
// Copyright (C) 1996-1997 Id Software, Inc.
// Copyright (C) 1997 Eric Hobbs <elhobbs@comcast.net>
// Copyright (C) 2005-2012 O.Sezer <sezero@users.sourceforge.net>
// Copyright (C) 2026 Hexenwail contributors.

use super::*;
use std::ops::Range;

#[derive(Default)]
pub(super) struct Temps {
    pub share: bool,
    slots: Vec<Range<usize>>,
    busy: Vec<usize>,
    pooled: usize,
    own: usize,
}

impl Temps {
    pub fn begin(&mut self) {
        self.slots.clear();
    }
}

// A jump distance is not a register, even if it falls in the same range.
fn jump(op: u16) -> usize {
    match op {
        OP_GOTO => 0,
        OP_IF | OP_IFNOT | OP_SWITCH_F..=OP_CASE => 1,
        OP_CASERANGE => 2,
        _ => 3,
    }
}

fn remap(code: &mut [Statement], start: usize, map: &[i32]) {
    for s in code {
        for (n, operand) in [&mut s.a, &mut s.b, &mut s.c].into_iter().enumerate() {
            if jump(s.op) != n && *operand >= start as i32 {
                if let Some(&ofs) = map.get(*operand as usize - start) {
                    *operand = ofs;
                }
            }
        }
    }
}

// Does this statement fully define the temporary without reading it?
// In particular ADDRESS writes one word even in a former LOAD_V slot.
fn writes(s: Statement, temp: &Range<usize>) -> bool {
    let ofs = temp.start as i32;
    let size = match s.op {
        OP_STORE_F..=OP_STORE_FNC => {
            return s.b == ofs && s.a != ofs && temp.len() == if s.op == OP_STORE_V { 3 } else { 1 }
        }
        OP_MUL_FV | OP_MUL_VF | OP_ADD_V | OP_SUB_V | OP_LOAD_V | OP_FETCH_GBL_V
        | OP_ADDSTOREP_V | OP_SUBSTOREP_V => 3,
        OP_MUL_F
        | OP_MUL_V
        | OP_DIV_F
        | OP_ADD_F
        | OP_SUB_F
        | OP_EQ_F..=OP_LOAD_F
        | OP_LOAD_S..=OP_ADDRESS
        | OP_NOT_F..=OP_NOT_FNC
        | OP_AND..=OP_BITOR
        | OP_FETCH_GBL_F
        | OP_FETCH_GBL_S..=OP_FETCH_GBL_FNC
        | OP_MULSTOREP_F
        | OP_DIVSTOREP_F
        | OP_ADDSTOREP_F
        | OP_SUBSTOREP_F => 1,
        _ => return false,
    };
    temp.len() == size && s.c == ofs && s.a != ofs && s.b != ofs
}

// Prefix counts make tests over a temporary's lifetime constant time.
#[derive(Default, Clone, Copy)]
struct Flow {
    calls: usize,
    jumps: usize,
    barriers: usize,
    targets: usize,
}

#[derive(Clone, Copy)]
struct Lifetime {
    lo: usize,
    hi: usize,
    in_call_loop: bool,
}

impl Lifetime {
    const UNUSED: Self = Self {
        lo: usize::MAX,
        hi: 0,
        in_call_loop: false,
    };
    fn merge(mut self, other: &Self) -> Self {
        self.lo = self.lo.min(other.lo);
        self.hi = self.hi.max(other.hi);
        self.in_call_loop |= other.in_call_loop;
        self
    }
    fn poolable(self, flow: &[Flow]) -> bool {
        (self.hi <= self.lo + 1 || flow[self.hi].barriers == flow[self.lo + 1].barriers)
            && flow[self.hi + 1].targets == flow[self.lo + 1].targets
    }
    fn held(self, flow: &[Flow]) -> bool {
        self.lo != usize::MAX
            && ((self.hi > self.lo + 1 && flow[self.hi].calls != flow[self.lo + 1].calls)
                || (self.in_call_loop
                    && (flow[self.hi].jumps != flow[self.lo].jumps
                        || flow[self.hi + 1].targets != flow[self.lo + 1].targets)))
    }
}

fn analyze(code: &[Statement], start: usize, end: usize) -> (Vec<Flow>, Vec<Lifetime>) {
    let mut flow = vec![Flow::default(); code.len() + 1];
    let mut loops = vec![false; code.len()];
    let mut totals = Flow::default();
    for (i, s) in code.iter().enumerate() {
        let call = matches!(s.op, OP_CALL0..=OP_CALL8);
        let j = jump(s.op);
        totals.calls += call as usize;
        totals.jumps += (j < 3) as usize;
        totals.barriers += (call || j < 3 || matches!(s.op, OP_RETURN | OP_DONE)) as usize;
        if j < 3 {
            let target = (i as i32 + [s.a, s.b, s.c][j]).clamp(0, code.len() as i32) as usize;
            if target <= i && flow[target].calls < totals.calls {
                loops[target..=i].fill(true);
            }
            if target < code.len() {
                flow[target + 1].targets = 1;
            }
        }
        flow[i + 1] = Flow {
            targets: flow[i + 1].targets,
            ..totals
        };
    }
    let mut refs = vec![Lifetime::UNUSED; end - start];
    for (i, s) in code.iter().enumerate() {
        flow[i + 1].targets += flow[i].targets;
        for (n, ofs) in [s.a, s.b, s.c].into_iter().enumerate() {
            let ofs = ofs as usize;
            if n == jump(s.op) || !(start..end).contains(&ofs) {
                continue;
            }
            let r = &mut refs[ofs - start];
            r.lo = r.lo.min(i);
            r.hi = i;
            r.in_call_loop |= loops[i];
        }
    }
    (flow, refs)
}

impl Compiler {
    pub(super) fn temporary(&mut self, ty: TypeId) -> i32 {
        let size = width(self.kind(ty));
        let ofs = self.reserve(size) as usize;
        self.temps.slots.push(ofs..ofs + size);
        ofs as i32
    }

    // Pool only straight-line, fully written temporaries. Their lifetimes
    // include both endpoints: an operator may read while writing a vector.
    fn share(
        &mut self,
        first: usize,
        start: usize,
        first_symbol: usize,
        flow: &[Flow],
        lives: &[Lifetime],
    ) {
        let t = &mut self.temps;
        let mut order: Vec<_> = (0..t.slots.len()).collect();
        order.sort_unstable_by_key(|&i| (lives[i].lo, i));
        let mut map = vec![0; self.program.globals.len() - start];
        t.busy.fill(0);
        for i in order {
            let slot = &t.slots[i];
            let life = lives[i];
            let words = &mut map[slot.start - start..slot.end - start];
            if life.lo == usize::MAX {
                words.fill(-1);
                continue;
            }
            if !writes(self.program.statements[first + life.lo], slot) || !life.poolable(flow) {
                t.own += 1;
                continue;
            }
            // First fit, recording the first statement where a cell is free.
            let mut cell = 0;
            while let Some(j) = t.busy[cell..]
                .iter()
                .take(slot.len())
                .position(|&free| free > life.lo)
            {
                cell += j + 1;
            }
            let end = cell + slot.len();
            if end > t.busy.len() {
                t.busy.resize(end, 0);
            }
            t.busy[cell..end].fill(life.hi + 1);
            for (j, w) in words.iter_mut().enumerate() {
                *w = (MAX_REGS + cell + j) as i32;
            }
            t.pooled += 1;
        }
        // Close gaps in allocation order, including locals and immediates
        // embedded in the function. Pool addresses are resolved at EOF.
        let mut kept = start;
        let mut local_end = start;
        for (i, dest) in map.iter_mut().enumerate() {
            if *dest != 0 {
                continue;
            }
            let old = i + start;
            *dest = kept as i32;
            self.program.globals[kept] = self.program.globals[old];
            self.by_ofs[kept] = self.by_ofs[old];
            kept += 1;
            if old < self.local_end {
                local_end = kept;
            }
        }
        self.local_end = local_end;
        self.program.globals.truncate(kept);
        self.by_ofs.truncate(kept);
        remap(&mut self.program.statements[first..], start, &map);
        for sym in &mut self.symbols[first_symbol..] {
            if (start..start + map.len()).contains(&(sym.ofs as usize)) {
                sym.ofs = map[sym.ofs as usize - start];
                if !(0..MAX_REGS as i32).contains(&sym.ofs) {
                    fatal_bytes(&[
                        b"PR_ShareTemps: ",
                        sym.name.as_bytes(),
                        b" is in a temporary",
                    ]);
                }
            }
        }
        for slot in &mut t.slots {
            let ofs = map[slot.start - start] as usize;
            *slot = if ofs >= MAX_REGS {
                0..0
            } else {
                ofs..ofs + slot.len()
            };
        }
    }

    pub(super) fn layout(
        &mut self,
        first: usize,
        start: usize,
        first_symbol: usize,
        params: &[u8],
    ) {
        if self.program.globals.len() == start {
            return;
        }
        let (flow, refs) = analyze(
            &self.program.statements[first..],
            start,
            self.program.globals.len(),
        );
        let lives: Vec<_> = self
            .temps
            .slots
            .iter()
            .map(|slot| {
                refs[slot.start - start..slot.end - start]
                    .iter()
                    .fold(Lifetime::UNUSED, Lifetime::merge)
            })
            .collect();
        if self.temps.share && !lives.is_empty() {
            self.share(first, start, first_symbol, &flow, &lives);
        } else {
            self.temps.own += lives.len();
        }
        if flow.last().unwrap().calls == 0 {
            return;
        }

        // A parameter is live from entry, and a reference to one component
        // keeps the whole vector. A backward jump may carry it over a call.
        let mut pos = 0;
        for &size in params {
            let end = pos + size as usize;
            if refs
                .iter()
                .take(end)
                .skip(pos)
                .any(|r| r.lo != usize::MAX && (r.in_call_loop || flow[r.hi].calls > 0))
            {
                self.local_end = self.local_end.max(start + end);
            }
            pos = end;
        }
        // Recursion preserves only the leading globals of a function. Swap
        // live-across-call temporaries into the first slots of equal width.
        let mut map: Vec<_> = (start as i32..self.program.globals.len() as i32).collect();
        for size in [1, 3] {
            let slots: Vec<_> = self
                .temps
                .slots
                .iter()
                .zip(&lives)
                .filter(|(slot, _)| slot.len() == size)
                .map(|(slot, life)| (slot.start, life.held(&flow)))
                .collect();
            let count = slots.iter().filter(|(_, held)| *held).count();
            if count == 0 {
                continue;
            }
            self.local_end = self.local_end.max(slots[count - 1].0 + size);
            let free = slots[..count].iter().filter(|(_, held)| !held);
            let held = slots[count..].iter().filter(|(_, held)| *held);
            for (&(a, _), &(b, _)) in free.zip(held) {
                for j in 0..size {
                    map.swap(a + j - start, b + j - start);
                }
            }
        }
        remap(&mut self.program.statements[first..], start, &map);
    }

    pub(super) fn place_pool(&mut self) -> Result<(), String> {
        let size = self.temps.busy.len();
        if self.program.globals.len() + size > MAX_REGS {
            return Err(format!(
                "PR_PlacePool: no room for {size} pooled temporaries"
            ));
        }
        if size > 0 {
            let base = self.reserve(size);
            for s in &mut self.program.statements {
                for (n, operand) in [&mut s.a, &mut s.b, &mut s.c].into_iter().enumerate() {
                    if n != jump(s.op) && *operand >= MAX_REGS as i32 {
                        *operand += base - MAX_REGS as i32;
                    }
                }
            }
        }
        println!(
            "    temporaries: {} in {size} shared globals, {} with their own",
            self.temps.pooled, self.temps.own
        );
        Ok(())
    }
}
