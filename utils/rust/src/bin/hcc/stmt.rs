// SPDX-License-Identifier: GPL-2.0-or-later
// From utils/hcc/stmt.c.
// Copyright (C) 1996-1997 Id Software, Inc.
// Copyright (C) 1997-1998 Raven Software Corp.
// Copyright (C) 2026 Hexenwail contributors.
use super::*;

#[derive(Clone, Copy)]
struct Case {
    at: usize,
    values: Option<(Value, Option<Value>)>,
}
#[derive(Default)]
struct Context {
    cases: Vec<Case>,
    breaks: Vec<usize>,
    continues: Vec<usize>,
    loops: usize,
    switches: usize,
}
impl Context {
    fn add_case(&mut self, at: usize, values: Option<(Value, Option<Value>)>) -> Result<()> {
        if self.cases.len() == 256 {
            return Err("case overflow".into());
        }
        self.cases.push(Case { at, values });
        Ok(())
    }
}
fn distance(from: usize, to: usize) -> i32 {
    to as i32 - from as i32
}

impl Compiler {
    pub(super) fn statement(&mut self) -> Result<()> {
        self.parse_statement(&mut Context::default(), 0, false)?;
        Ok(())
    }
    // Only a final unconditional break or continue guarantees that the
    // switch body cannot fall through into its dispatch table.
    fn parse_statement(
        &mut self,
        ctx: &mut Context,
        depth: usize,
        in_switch: bool,
    ) -> Result<bool> {
        if depth == 64 {
            return Err("statement overflow".into());
        }
        let depth = depth + 1;
        if self.lex.eat("{")? {
            loop {
                let jump = self.parse_statement(ctx, depth, in_switch)?;
                if self.lex.eat("}")? {
                    return Ok(jump);
                }
            }
        }
        if self.lex.eat(";")? {
            return Ok(false);
        }
        match self.lex.text.as_str() {
            "return" => {
                self.lex.fetch()?;
                if self.lex.is(";") {
                    if self.kind(self.return_ty) != VOID {
                        return Err("missing return value".into());
                    }
                    self.emit(OP_RETURN, 0, 0);
                    self.lex.fetch()?;
                } else {
                    let e = self.expression()?;
                    if e.ty != self.return_ty {
                        return Err("return type mismatch".into());
                    }
                    self.lex.require(";")?;
                    self.emit(OP_RETURN, e.ofs, 0);
                    self.returned = true;
                }
            }
            "loop" | "do" | "while" | "until" => self.parse_loop(ctx, depth)?,
            "switch" => self.parse_switch(ctx, depth)?,
            "case" => {
                self.lex.fetch()?;
                if !in_switch {
                    return Err("misplaced case".into());
                }
                loop {
                    let a = self.expression()?;
                    let b = if self.lex.eat("..")? {
                        let b = self.expression()?;
                        if self.kind(a.ty) != FLOAT || self.kind(b.ty) != FLOAT {
                            return Err("type mismatch for case range".into());
                        }
                        Some(b)
                    } else {
                        None
                    };
                    ctx.add_case(self.pc(), Some((a, b)))?;
                    if !self.lex.eat(",")? {
                        break;
                    }
                }
                self.lex.require(":")?;
            }
            "default" => {
                self.lex.fetch()?;
                if !in_switch {
                    return Err("misplaced default".into());
                }
                self.lex.require(":")?;
                ctx.add_case(self.pc(), None)?;
            }
            "break" => {
                self.lex.fetch()?;
                if ctx.loops + ctx.switches == 0 {
                    return Err("misplaced break".into());
                }
                self.lex.require(";")?;
                if ctx.breaks.len() == 256 {
                    return Err("break overflow".into());
                }
                ctx.breaks.push(self.emit(OP_GOTO, 0, 0));
                return Ok(true);
            }
            "continue" => {
                self.lex.fetch()?;
                if ctx.loops == 0 {
                    return Err("misplaced continue".into());
                }
                self.lex.require(";")?;
                if ctx.continues.len() == 128 {
                    return Err("continue overflow".into());
                }
                ctx.continues.push(self.emit(OP_GOTO, 0, 0));
                return Ok(true);
            }
            "thinktime" => {
                self.lex.fetch()?;
                let entity = self.expression()?;
                self.lex.require(":")?;
                let end = self.pc();
                let time = self.expression()?;
                let entity = self.keep(entity, end);
                if self.kind(entity.ty) != ENTITY || self.kind(time.ty) != FLOAT {
                    return Err("type mismatch for thinktime".into());
                }
                self.lex.require(";")?;
                self.emit(OP_THINKTIME, entity.ofs, time.ofs);
            }
            "local" | "float" | "vector" | "entity" | "string" | "void" => {
                self.lex.keyword("local")?;
                if JS_RELEASE {
                    self.flush_segment();
                }
                self.declarations()?;
                self.locals_end = self.program.globals.len();
            }
            "if" => {
                self.lex.fetch()?;
                let op = if self.lex.keyword("not")? {
                    OP_IF
                } else {
                    OP_IFNOT
                };
                let test = self.condition()?;
                let branch = self.emit(op, test.ofs, 0);
                self.parse_statement(ctx, depth, false)?;
                if self.lex.keyword("else")? {
                    let jump = self.emit(OP_GOTO, 0, 0);
                    self.program.statements[branch].b = distance(branch, self.pc());
                    self.parse_statement(ctx, depth, false)?;
                    self.program.statements[jump].a = distance(jump, self.pc());
                } else {
                    self.program.statements[branch].b = distance(branch, self.pc());
                }
            }
            _ => {
                self.expression()?;
                self.lex.require(";")?;
            }
        }
        Ok(false)
    }
    fn condition(&mut self) -> Result<Value> {
        self.lex.require("(")?;
        let e = self.expression()?;
        self.lex.require(")")?;
        Ok(e)
    }
    fn fix_breaks(&mut self, ctx: &mut Context, first: usize) {
        let exit = self.pc();
        for at in ctx.breaks.drain(first..) {
            self.program.statements[at].a = distance(at, exit);
        }
    }
    fn parse_loop(&mut self, ctx: &mut Context, depth: usize) -> Result<()> {
        let post_test = self.lex.text == "do";
        let pre_test = match self.lex.text.as_str() {
            "while" => Some(OP_IFNOT),
            "until" => Some(OP_IF),
            _ => None,
        };
        self.lex.fetch()?;
        let first = self.pc();
        let mut repeat = first;
        let branch = if let Some(op) = pre_test {
            let e = self.condition()?;
            self.lex.keyword("do")?;
            Some(self.emit(op, e.ofs, 0))
        } else {
            None
        };
        let breaks = ctx.breaks.len();
        let continues = ctx.continues.len();
        ctx.loops += 1;
        self.parse_statement(ctx, depth, false)?;
        ctx.loops -= 1;
        if post_test {
            let op = if self.lex.keyword("until")? {
                OP_IFNOT
            } else {
                self.lex.require("while")?;
                OP_IF
            };
            repeat = self.pc();
            let e = self.condition()?;
            self.lex.require(";")?;
            self.emit(op, e.ofs, distance(self.pc(), first));
        } else {
            self.emit(OP_GOTO, distance(self.pc(), first), 0);
            if let Some(at) = branch {
                self.program.statements[at].b = distance(at, self.pc());
            }
        }
        for at in ctx.continues.drain(continues..) {
            self.program.statements[at].a = distance(at, repeat);
        }
        self.fix_breaks(ctx, breaks);
        Ok(())
    }
    fn parse_switch(&mut self, ctx: &mut Context, depth: usize) -> Result<()> {
        self.lex.fetch()?;
        let e = self.condition()?;
        let kind = self.kind(e.ty);
        let op = match kind {
            FLOAT => OP_SWITCH_F,
            STRING => OP_SWITCH_S,
            VECTOR => OP_SWITCH_V,
            ENTITY => OP_SWITCH_E,
            FUNCTION => OP_SWITCH_FNC,
            _ => return Err("bad type for switch".into()),
        };
        let dispatch = self.emit(op, e.ofs, 0);
        let cases = ctx.cases.len();
        let breaks = ctx.breaks.len();
        ctx.switches += 1;
        let jump = self.parse_statement(ctx, depth, true)?;
        ctx.switches -= 1;
        let implicit = (!jump).then(|| self.emit(OP_GOTO, 0, 0));
        self.program.statements[dispatch].b = distance(dispatch, self.pc());
        if ctx.cases.len() == cases {
            return Err("switch has no case".into());
        }
        let mut default = None;
        for case in ctx.cases.drain(cases..) {
            if let Some((a, b)) = case.values {
                if self.kind(a.ty) != kind {
                    return Err("type mismatch within switch".into());
                }
                let off = distance(self.pc(), case.at);
                if let Some(b) = b {
                    self.direct(OP_CASERANGE, a.ofs, b.ofs, off);
                } else {
                    self.direct(OP_CASE, a.ofs, off, 0);
                }
            } else if default.replace(case.at).is_some() {
                return Err("duplicate default".into());
            }
        }
        if let Some(at) = default {
            self.emit(OP_GOTO, distance(self.pc(), at), 0);
        }
        if let Some(at) = implicit {
            self.program.statements[at].a = distance(at, self.pc());
        }
        self.fix_breaks(ctx, breaks);
        Ok(())
    }
}
