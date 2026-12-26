// SPDX-License-Identifier: GPL-2.0-or-later
// Source declaration reconstruction from utils/dcc/dcc.c.
// Copyright (C) 1996-1997 Id Software, Inc.
// Copyright (C) 1997 Eric Hobbs <elhobbs@comcast.net>
// Copyright (C) 2005-2012 O.Sezer <sezero@users.sourceforge.net>
// Copyright (C) 2026 Hexenwail contributors.

use super::*;

fn parm_words(f: &Function) -> i32 {
    parms(f).iter().map(|&n| i32::from(n)).sum()
}

impl Decompiler {
    pub(super) fn function(&mut self, out: &mut Output, id: usize) -> io::Result<()> {
        let f = self.p.functions[id];
        put(
            &mut out.log,
            &[b"Statements for ", self.p.string(f.s_name), b":\n"],
        )?;
        self.temps.clear();
        self.globals(out, id)?;
        self.header(&mut out.log, id)?;
        let source = out.source();
        put(
            source,
            &[b"\n", &self.headers[id], self.p.string(f.s_name), b" = "],
        )?;
        if f.first_statement < 0 {
            return writeln!(source, "#{};", -i64::from(f.first_statement));
        }
        let start = f.first_statement as usize;
        let first = self
            .p
            .statements
            .get(start)
            .ok_or_else(|| Error::other("Invalid first statement"))?;
        if first.op == OP_STATE {
            let op = DHCC_OPS[OP_STATE as usize];
            let frame = self.value(op.type_a as u16, first.a, true)?;
            let next = self.arg(first.b, op.type_b)?;
            put(
                source,
                &[
                    b" [",
                    &frame,
                    b", ",
                    next.as_deref().unwrap_or(b"(null)"),
                    b"]",
                ],
            )?;
        }
        source.write_all(b" {\n")?;
        let end = self.analyze_flow(start)?;
        self.locals(source, &f)?;
        self.indent = 1;
        for i in start..=end {
            self.statement(source, i)?;
        }
        Ok(())
    }

    fn locals(&self, out: &mut dyn Write, f: &Function) -> io::Result<()> {
        let mut j = f.parm_start + parm_words(f);
        while j < f.parm_start + f.locals {
            self.tabs(out)?;
            let def = self.def(j);
            j += 1;
            let Some(d) = def else { continue };
            let name = self.p.string(d.s_name);
            if matches!(d.typ, VOID | FIELD | FUNCTION | POINTER) || name == IMMEDIATE {
                continue;
            }
            let typ = TYPE_NAMES.get(d.typ as usize).copied().unwrap_or_default();
            put(out, &[b"local ", typ, b" ", name])?;
            if d.typ == VECTOR {
                j += 2;
            }
            if matches!(d.typ, FLOAT | VECTOR) {
                put(out, &[b" = ", &self.value(d.typ, d.ofs, false)?])?;
            }
            out.write_all(b";\n")?;
        }
        Ok(())
    }

    fn globals(&mut self, out: &mut Output, id: usize) -> io::Result<()> {
        out.log.write_all(b"finding declared globals:.")?;
        let f = self.p.functions[id];
        let prev = self.p.functions[id - 1];
        let mut j = prev.parm_start + prev.locals + parm_words(&prev);
        if prev.first_statement < 0 && f.first_statement > 0 {
            j -= 1;
        }
        if j == 0 {
            j = 1;
        }
        while j < f.parm_start {
            if j % 16 == 0 {
                out.log.write_all(b".")?;
            }
            let index = self.def_index(j);
            j += 1;
            let Some(index) = index else { continue };
            self.p.globaldefs[index].typ &= !SAVEGLOBAL;
            let d = self.p.globaldefs[index];
            let name = self.p.string(d.s_name);
            if name == IMMEDIATE {
                continue;
            }
            match d.typ {
                FUNCTION => {
                    if name == self.p.string(f.s_name) {
                        continue;
                    }
                    let i = self.function_id(name).unwrap_or(0);
                    self.header(&mut out.log, i)?;
                    put(
                        out.source(),
                        &[
                            &self.headers[i],
                            self.p.string(self.p.functions[i].s_name),
                            b";\n",
                        ],
                    )?;
                }
                POINTER => (),
                FIELD => {
                    let index = self.field(name)?;
                    let field = self.p.fielddefs[index];
                    let typ = field.typ & !SAVEGLOBAL;
                    if typ == VECTOR {
                        j += 3;
                    }
                    if typ == FUNCTION {
                        let header = self.field_header(&mut out.log, field.s_name)?;
                        put(out.source(), &[b".", header, b" "])?;
                        put(out.source(), &[self.p.string(field.s_name), b";\n"])?;
                    } else {
                        let first = self
                            .p
                            .fielddefs
                            .iter()
                            .enumerate()
                            .skip(1)
                            .find(|(_, d)| d.ofs == field.ofs);
                        let typ = TYPE_NAMES
                            .get(typ as usize)
                            .ok_or_else(|| Error::other("Bad field type"))?;
                        put(out.source(), &[b".", typ, b" ", name])?;
                        if let Some((i, alias)) = first {
                            if i != index && !(i + 1 == index && alias.typ == VECTOR) {
                                put(out.source(), &[b" alias ", self.p.string(alias.s_name)])?;
                            }
                        }
                        out.source().write_all(b";\n")?;
                    }
                }
                typ => {
                    let typename = TYPE_NAMES
                        .get(typ as usize)
                        .ok_or_else(|| Error::other("Bad global type"))?;
                    if typ == VECTOR {
                        j += 2;
                    }
                    put(out.source(), &[typename, b" ", name])?;
                    if matches!(typ, ENTITY | VOID) {
                        if name == b"end_sys_fields" {
                            self.print_assign = true;
                        }
                    } else if self.dump || self.print_assign || name == b"string_null" {
                        let count = self.array_size(d, f.parm_start);
                        if count > 1 {
                            write!(out.source(), " [{count}]")?;
                        }
                        out.source().write_all(b"   = ")?;
                        self.initializer(out.source(), d, count)?;
                        continue;
                    }
                    out.source().write_all(b";\n")?;
                }
            }
        }
        writeln!(out.log)
    }

    fn array_size(&self, d: Def, end: i32) -> i32 {
        // Array storage is preceded by its maximum subscript. Reject a
        // candidate if it runs into the next named global or parameter.
        let next = (d.ofs + 1..end)
            .find(|&j| {
                self.def(j)
                    .is_some_and(|next| self.p.string(next.s_name) != IMMEDIATE)
            })
            .unwrap_or(end);
        let room = (next - d.ofs) / if d.typ == VECTOR { 3 } else { 1 };
        if d.ofs == 0 || room == 1 {
            return 1;
        }
        let max = self.p.globals[d.ofs as usize - 1];
        if max < room {
            max + 1
        } else {
            1
        }
    }

    fn initializer(&self, out: &mut dyn Write, d: Def, count: i32) -> io::Result<()> {
        let value = self.value(d.typ, d.ofs, false)?;
        if count <= 1 {
            return put(out, &[b" ", &value, b";\n"]);
        }
        put(out, &[b"{ ", &value, b",\n"])?;
        let stride = if d.typ == VECTOR { 3 } else { 1 };
        for j in 1..count {
            self.tabs(out)?;
            put(
                out,
                &[b"    ", &self.value(d.typ, d.ofs + j * stride, false)?],
            )?;
            if j < count - 1 {
                out.write_all(if j % 4 == 0 { b",\n" } else { b"," })?;
            }
        }
        out.write_all(b"};\n")
    }
}
