// SPDX-License-Identifier: GPL-2.0-or-later
// From utils/hcc/pr_comp.c.
// Copyright (C) 1996-1997 Id Software, Inc.
// Copyright (C) 1997-1998 Raven Software Corp.
// Copyright (C) 2026 Hexenwail contributors.
use super::*;

fn jump_operand(op: u16) -> usize {
    match op {
        OP_GOTO => 0,
        OP_IF | OP_IFNOT | OP_CASE | OP_SWITCH_F..=OP_SWITCH_FNC => 1,
        OP_CASERANGE => 2,
        _ => 3,
    }
}
fn relocate(code: &mut [Statement], start: usize, map: &[i32]) {
    for s in code {
        let jump = jump_operand(s.op);
        for (i, o) in [&mut s.a, &mut s.b, &mut s.c].into_iter().enumerate() {
            if i != jump {
                if let Some(&new) = map.get((*o as usize).wrapping_sub(start)) {
                    *o = new;
                }
            }
        }
    }
}

// A pool slot can only be reused if the first instruction writes all its
// words without reading it. Old engines do not write all of MULSTOREP_V.
fn writes_temp(s: Statement, ofs: i32, n: usize) -> bool {
    match s.op {
        OP_STORE_F..=OP_STORE_FNC => {
            s.b == ofs && s.a != ofs && n == if s.op == OP_STORE_V { 3 } else { 1 }
        }
        OP_MUL_F..=OP_ADDRESS
        | OP_NOT_F..=OP_NOT_FNC
        | OP_AND..=OP_BITOR
        | OP_FETCH_GBL_F..=OP_FETCH_GBL_FNC
        | OP_MULSTOREP_F
        | OP_DIVSTOREP_F
        | OP_ADDSTOREP_F
        | OP_ADDSTOREP_V
        | OP_SUBSTOREP_F
        | OP_SUBSTOREP_V => {
            s.c == ofs && s.a != ofs && s.b != ofs && n == size(HCC_OPS[s.op as usize].type_c as Ty)
        }
        _ => false,
    }
}

#[derive(Clone, Copy)]
struct Span {
    lo: usize,
    hi: usize,
    in_loop: bool,
}
impl Span {
    const EMPTY: Self = Self {
        lo: usize::MAX,
        hi: 0,
        in_loop: false,
    };
    fn merge(self, rhs: Self) -> Self {
        Self {
            lo: self.lo.min(rhs.lo),
            hi: self.hi.max(rhs.hi),
            in_loop: self.in_loop || rhs.in_loop,
        }
    }
}
#[derive(Default, Clone, Copy)]
struct Counts {
    calls: usize,
    jumps: usize,
    barriers: usize,
    targets: usize,
}

// Prefix counts let us test the open interval between a temporary's
// first and last references, excluding a jump offset from the operands.
struct Flow {
    counts: Vec<Counts>,
    refs: Vec<Span>,
}
impl Flow {
    fn analyze(code: &[Statement], start: usize, words: usize) -> Self {
        let mut counts = vec![Counts::default(); code.len() + 1];
        let mut loops = vec![0i32; code.len() + 1];
        for (i, s) in code.iter().enumerate() {
            let jump = jump_operand(s.op);
            let call = matches!(s.op, OP_CALL0..=OP_CALL8);
            counts[i + 1].calls = counts[i].calls + usize::from(call);
            counts[i + 1].jumps = counts[i].jumps + usize::from(jump != 3);
            counts[i + 1].barriers = counts[i].barriers
                + usize::from(call || jump != 3 || matches!(s.op, OP_DONE | OP_RETURN));
            if jump != 3 {
                let target =
                    (i as i32 + [s.a, s.b, s.c][jump]).clamp(0, code.len() as i32) as usize;
                counts[target].targets = 1;
                if target <= i && counts[i + 1].calls != counts[target].calls {
                    loops[target] += 1;
                    loops[i + 1] -= 1;
                }
            }
        }
        let mut refs = vec![Span::EMPTY; words];
        let mut depth = 0;
        for (i, s) in code.iter().enumerate() {
            depth += loops[i];
            counts[i + 1].targets += counts[i].targets;
            let jump = jump_operand(s.op);
            for (j, ofs) in [s.a, s.b, s.c].into_iter().enumerate() {
                if j == jump {
                    continue;
                }
                if let Some(r) = refs.get_mut((ofs as usize).wrapping_sub(start)) {
                    r.lo = r.lo.min(i);
                    r.hi = i;
                    r.in_loop |= depth > 0;
                }
            }
        }
        Self { counts, refs }
    }
    fn span(&self, w: usize, n: usize) -> Span {
        self.refs[w..w + n]
            .iter()
            .copied()
            .fold(Span::EMPTY, Span::merge)
    }
    fn poolable(&self, span: Span) -> bool {
        let Span { lo, hi, .. } = span;
        (hi <= lo + 1 || self.counts[hi].barriers == self.counts[lo + 1].barriers)
            && self.counts[hi].targets == self.counts[lo].targets
    }
    fn held(&self, span: Span) -> bool {
        let Span { lo, hi, in_loop } = span;
        lo <= hi
            && ((hi > lo + 1 && self.counts[hi].calls != self.counts[lo + 1].calls)
                || (in_loop
                    && (self.counts[hi].jumps != self.counts[lo].jumps
                        || self.counts[hi].targets != self.counts[lo].targets)))
    }
}

impl Compiler {
    // jsHexen2-hcc 1.0.7, PR_COMP.C (KoMiKoZa, c4ff14f): declarations
    // end a segment. Each segment adds its saved cells before its literals
    // and private cells after them. The shared pool spans all functions.
    pub(super) fn flush_segment(&mut self) {
        let first = self.segment_start;
        self.segment_start = self.pc();
        if self.temps.is_empty() {
            return;
        }
        let start = self.locals_end;
        let code = &mut self.program.statements[first..];
        let words = self.program.globals.len() - start;
        let flow = Flow::analyze(code, start, words);
        let mut map = vec![0; words];
        let mut shared = Vec::new();
        let mut saved = Vec::new();
        let mut private = 0;
        for (ofs, width) in self.temps.drain(..) {
            let w = ofs - start;
            let span = flow.span(w, width);
            let across = span.hi > span.lo.saturating_add(1);
            let call = across && flow.counts[span.hi].calls != flow.counts[span.lo + 1].calls;
            let own = span.lo > span.hi || code[span.lo].op == OP_MULSTOREP_V
                || (across && flow.counts[span.hi].jumps != flow.counts[span.lo + 1].jumps);
            if !own && span.hi > span.lo {
                let last = first + span.hi;
                if self.live_targets.len() <= last {
                    self.live_targets.resize(last + 1, false);
                }
                self.live_targets[first + span.lo + 1..=last].fill(true);
            }
            let base = if call {
                let cell = if own {
                    let cell = saved.len();
                    saved.resize(cell + width, usize::MAX);
                    cell
                } else {
                    pool_slot(&mut saved, span, width)
                };
                start + cell
            } else if own {
                private += width;
                map[w..w + width].fill(-1);
                continue;
            } else {
                self.pooled += 1;
                MAX_REGS + pool_slot(&mut shared, span, width)
            };
            for j in 0..width {
                map[w + j] = (base + j) as i32;
            }
        }
        self.pool_size = self.pool_size.max(shared.len());
        self.locals_end += saved.len();
        // Compact literals first; moving them right before compaction could
        // overwrite a later literal that has not yet been read.
        let mut end = start;
        for (w, dest) in map.iter_mut().enumerate() {
            if *dest == 0 {
                self.program.globals[end] = self.program.globals[start + w];
                self.global_symbols[end] = self.global_symbols[start + w];
                *dest = (end + saved.len()) as i32;
                end += 1;
            }
        }
        self.program.globals.copy_within(start..end, self.locals_end);
        self.global_symbols.copy_within(start..end, self.locals_end);
        self.program.globals[start..self.locals_end].fill(0);
        self.global_symbols[start..self.locals_end].fill(None);
        end += saved.len();
        for ofs in &mut map {
            if *ofs == -1 {
                *ofs = end as i32;
                end += 1;
            }
        }
        self.program.globals.truncate(end);
        self.global_symbols.truncate(end);
        self.program.globals[end - private..].fill(0);
        self.global_symbols[end - private..].fill(None);
        for s in self.symbols.iter_mut().rev().take_while(|s| s.ofs >= start) {
            s.ofs = map[s.ofs - start] as usize;
        }
        relocate(code, start, &map);
    }
}

// A statement can read a vector while writing its result: only reuse cells
// whose last reader is strictly earlier than the next writer.
fn pool_slot(busy: &mut Vec<usize>, span: Span, width: usize) -> usize {
    let mut cell = 0;
    while cell < busy.len() {
        let Some(blocked) = busy[cell..].iter().take(width).position(|&end| end >= span.lo) else {
            break;
        };
        cell += blocked + 1;
    }
    if cell + width > busy.len() {
        busy.resize(cell + width, span.hi);
    }
    busy[cell..cell + width].fill(span.hi);
    cell
}

impl Compiler {
    pub(super) fn temp(&mut self, ty: Ty) -> Value {
        let n = self.words(ty);
        let ofs = self.alloc(n, None);
        if !FROZEN_HW {
            self.temps.push((ofs, n));
        }
        Value::new(ty, ofs as i32)
    }
    fn append(&mut self, s: Statement, who: &str) -> usize {
        let at = self.pc();
        if at >= MAX_STATEMENTS {
            fatal_bytes(&[who.as_bytes(), b": MAX_STATEMENTS"]);
        }
        self.program.statements.push(s);
        self.lines.push(self.lex.line);
        at
    }
    pub(super) fn emit(&mut self, op: u16, a: i32, b: i32) -> usize {
        self.append(Statement { op, a, b, c: 0 }, "CO_GenCode")
    }
    pub(super) fn direct(&mut self, op: u16, a: i32, b: i32, c: i32) {
        self.append(Statement { op, a, b, c }, "CO_GenCodeDirect");
    }
    pub(super) fn generate(&mut self, op: u16, a: Value, b: Value) -> Value {
        let at = self.emit(op, a.ofs, b.ofs);
        let info = HCC_OPS[op as usize];
        if info.right_associative {
            if info.token < 500 {
                return a;
            }
            if info.type_a as Ty != POINTER {
                return b;
            }
        }
        let out = self.temp(info.type_c as Ty);
        self.program.statements[at].c = out.ofs;
        out
    }
    // Only assignment values and OFS_RETURN need snapshots. A plain
    // variable is deliberately read at the use site, not where parsed.
    pub(super) fn keep(&mut self, e: Value, at: usize) -> Value {
        // #706 predates snapshots of OFS_RETURN and assignment results.
        if FROZEN_HW {
            return e;
        }
        let code = &self.program.statements[at..];
        let save = if e.assigned {
            let end = e.ofs + self.words(e.ty) as i32;
            code.iter().any(|s| {
                let op = HCC_OPS[s.op as usize];
                matches!(s.op, OP_CALL0..=OP_CALL8)
                    || (op.right_associative
                        && op.type_a as Ty != POINTER
                        && s.b < end
                        && e.ofs < s.b + size(op.type_c as Ty) as i32)
            })
        } else {
            e.ofs == 1
                && self.kind(e.ty) != VOID
                && code
                    .iter()
                    .any(|s| matches!(s.op,OP_CALL0..=OP_CALL8|OP_RAND0..=OP_RANDV2))
        };
        if !save {
            return e;
        }
        if self.pc() >= MAX_STATEMENTS {
            fatal_bytes(&[b"InsertCopy: MAX_STATEMENTS"]);
        }
        let op = match self.kind(e.ty) {
            STRING => OP_STORE_S,
            VECTOR => OP_STORE_V,
            ENTITY | POINTER => OP_STORE_ENT,
            FIELD => OP_STORE_FLD,
            FUNCTION => OP_STORE_FNC,
            _ => OP_STORE_F,
        };
        let temp = self.temp(e.ty);
        self.program.statements.insert(
            at,
            Statement {
                op,
                a: e.ofs,
                b: temp.ofs,
                c: 0,
            },
        );
        self.lines.insert(at, self.lines[at - 1]);
        temp
    }

    // Move straight-line temporaries into a common pool, then put values
    // held across calls in the earliest remaining slots of the same size.
    // Relocation changes only offsets, so both passes can use one flow scan.
    pub(super) fn layout(&mut self, first: usize, start: usize, first_def: usize, params: &[u8]) {
        // The frozen VM images give every temporary its original global
        // and save only the range ending at the last local declaration.
        if FROZEN_HW {
            return;
        }
        if JS_RELEASE {
            self.flush_segment();
            // Forward branches are patched after intervening declarations.
            // Check the final function, not a partial segment's placeholders.
            for (i, s) in self.program.statements[first..].iter().enumerate() {
                let jump = jump_operand(s.op);
                if jump != 3 {
                    let target = (first + i) as i32 + [s.a, s.b, s.c][jump];
                    if self.live_targets.get(target as usize) == Some(&true) {
                        fatal_bytes(&[b"jump into a temporary's lifetime"]);
                    }
                }
            }
            return;
        }
        let words = self.program.globals.len() - start;
        if words == 0 {
            return;
        }
        let code = &mut self.program.statements[first..];
        let flow = Flow::analyze(code, start, words);
        let mut map = vec![0; words];
        if self.opt.share && !self.temps.is_empty() {
            let mut order: Vec<_> = self
                .temps
                .iter()
                .map(|&(ofs, n)| (flow.span(ofs - start, n), ofs, n))
                .collect();
            order.sort_unstable_by_key(|&(span, ofs, _)| (span.lo, ofs));
            let mut busy = Vec::new();
            for (span, ofs, n) in order {
                let w = ofs - start;
                if span.lo > span.hi {
                    map[w..w + n].fill(-1);
                    continue;
                }
                if !writes_temp(code[span.lo], ofs as i32, n) || !flow.poolable(span) {
                    continue;
                }
                let cell = pool_slot(&mut busy, span, n);
                for j in 0..n {
                    map[w + j] = (MAX_REGS + cell + j) as i32;
                }
                self.pooled += 1;
            }
            self.pool_size = self.pool_size.max(busy.len());
        }
        let mut end = start;
        for (w, ofs) in map.iter_mut().enumerate() {
            if *ofs != 0 {
                continue;
            }
            *ofs = end as i32;
            if end != start + w {
                self.program.globals[end] = self.program.globals[start + w];
                self.global_symbols[end] = self.global_symbols[start + w];
            }
            end += 1;
        }
        if self.locals_end > start {
            self.locals_end = start
                + map[..self.locals_end - start]
                    .iter()
                    .filter(|&&o| (o as usize) < MAX_REGS)
                    .count();
        }
        self.program.globals.truncate(end);
        self.global_symbols.truncate(end);
        for s in &mut self.symbols[first_def..] {
            s.ofs = map[s.ofs - start] as usize;
        }

        // Parameters hold their values from entry. If a single component
        // survives a call the entire parameter must be in the saved range.
        let mut w = 0;
        for &n in params {
            let next = w + n as usize;
            if flow.refs[w.min(words)..next.min(words)]
                .iter()
                .any(|r| r.lo <= r.hi && (r.in_loop || flow.counts[r.hi].calls != 0))
            {
                self.locals_end = self.locals_end.max(start + next);
            }
            w = next;
        }
        for n in [1, 3] {
            let mut slots = Vec::new();
            for &(ofs, width) in &self.temps {
                let w = ofs - start;
                if width == n && (map[w] as usize) < MAX_REGS {
                    slots.push((w, flow.held(flow.span(w, n))));
                }
            }
            self.own += slots.len();
            let held = slots.iter().filter(|s| s.1).count();
            if held == 0 {
                continue;
            }
            self.locals_end = self.locals_end.max(map[slots[held - 1].0] as usize + n);
            let free = slots[..held].iter().filter(|s| !s.1);
            let outside = slots[held..].iter().filter(|s| s.1);
            for (&(left, _), &(right, _)) in free.zip(outside) {
                for j in 0..n {
                    map.swap(left + j, right + j);
                }
            }
        }
        relocate(code, start, &map);
    }
    pub(super) fn place_pool(&mut self) -> Result<()> {
        let base = self.program.globals.len();
        if base + self.pool_size > MAX_REGS {
            return Err(format!(
                "CO_PlacePool: no room for {} pooled temporaries",
                self.pool_size
            ));
        }
        if self.pool_size != 0 {
            for s in &mut self.program.statements {
                let jump = jump_operand(s.op);
                for (i, o) in [&mut s.a, &mut s.b, &mut s.c].into_iter().enumerate() {
                    if i != jump && *o >= MAX_REGS as i32 {
                        *o -= (MAX_REGS - base) as i32;
                    }
                }
            }
            self.alloc(self.pool_size, None);
        }
        if !self.opt.quiet {
            println!(
                "    temporaries: {} in {} shared globals, {} with their own",
                self.pooled, self.pool_size, self.own
            );
        }
        Ok(())
    }
}
