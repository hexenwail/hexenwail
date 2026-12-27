// SPDX-License-Identifier: GPL-2.0-or-later
// Control flow and statement reconstruction from utils/dcc/dcc.c.
// Copyright (C) 1996-1997 Id Software, Inc.
// Copyright (C) 1997 Eric Hobbs <elhobbs@comcast.net>
// Copyright (C) 2005-2012 O.Sezer <sezero@users.sourceforge.net>
// Copyright (C) 2026 Hexenwail contributors.

use super::*;

impl Decompiler {
    pub(super) fn analyze_flow(&mut self, start: usize) -> io::Result<usize> {
        for i in start..self.p.statements.len() {
            let s = self.p.statements[i];
            let delta = match s.op {
                OP_DONE => return Ok(i),
                OP_GOTO if self.signed(s.a) > 0 => self.signed(s.a),
                OP_IF | OP_IFNOT => self.signed(s.b),
                _ => continue,
            };
            if s.op == OP_IFNOT && delta < 1 {
                return Err(Error::other("Found a negative IFNOT jump."));
            }
            let target = i
                .checked_add_signed(delta as isize)
                .filter(|&j| j < self.flow.len())
                .ok_or_else(|| Error::other("Invalid jump target"))?;
            if s.op == OP_IF && delta < 0 {
                self.flow[target].start_do += 1;
                continue;
            }
            if s.op == OP_IFNOT {
                // A forward goto just before the target starts the else arm.
                // A back edge over straight-line condition code forms a while.
                let last = self.p.statements[target - 1];
                if last.op == OP_GOTO {
                    let jump = self.signed(last.a);
                    if jump > 0 {
                        continue;
                    }
                    if let Some(test) = (target - 1).checked_add_signed(jump as isize) {
                        if test <= i
                            && !self.p.statements[test..i]
                                .iter()
                                .any(|s| matches!(s.op, OP_GOTO | OP_IF | OP_IFNOT))
                        {
                            self.flow[i].is_while = true;
                            continue;
                        }
                    }
                    if jump == 0 {
                        continue;
                    }
                }
            }
            self.flow[target].close += 1;
        }
        Err(Error::other("Unterminated function"))
    }

    pub(super) fn tabs(&self, out: &mut dyn Write) -> io::Result<()> {
        for _ in 0..self.indent {
            out.write_all(b"   ")?;
        }
        Ok(())
    }

    fn line(&self, out: &mut dyn Write, parts: &[&[u8]]) -> io::Result<()> {
        self.tabs(out)?;
        put(out, parts)?;
        writeln!(out)
    }

    fn close(&mut self, out: &mut dyn Write) -> io::Result<()> {
        writeln!(out)?;
        self.indent = self.indent.saturating_sub(1);
        self.line(out, &[b"}"])
    }

    fn temp(&mut self, ofs: i32, mut text: Vec<u8>) {
        if (ofs as usize) < self.p.globals.len() {
            text.truncate(2047);
            self.temps.insert(ofs, text);
        }
    }

    fn dump_statement(&self, out: &mut dyn Write, s: Statement, unknown: bool) -> io::Result<()> {
        let op = DHCC_OPS.get(s.op as usize);
        let offsets = [s.a, s.b, s.c];
        let types = op.map_or([0; 3], |op| [op.type_a, op.type_b, op.type_c]);
        let mut args = [None, None, None];
        for i in 0..3 {
            args[i] = if unknown {
                self.arg(offsets[i], 0)?
            } else {
                self.global(offsets[i], types[i])?
            };
        }
        // PR_PrintGlobal returned all literal values in a shared buffer, so
        // dumps with multiple immediates display the last one in each slot.
        let literal = args.iter().rev().find_map(|arg| match arg {
            Some(Cow::Owned(s)) => Some(s.as_slice()),
            _ => None,
        });
        if unknown {
            write!(out, "\n/* ERROR: UNKNOWN COMMAND */\n OP: {}  ", s.op)?;
        } else {
            write!(out, "\n{}({}): ", op.map_or("(null)", |op| op.opname), s.op)?;
        }
        for (i, arg) in args.iter().enumerate() {
            if i > 0 {
                out.write_all(b" ")?;
            }
            let ofs = if unknown {
                write!(out, "{}: ", (b'a' + i as u8) as char)?;
                self.signed(offsets[i])
            } else {
                offsets[i]
            };
            let text = match arg {
                Some(Cow::Owned(_)) => literal.unwrap(),
                Some(Cow::Borrowed(s)) => s,
                None => b"(null)".as_slice(),
            };
            out.write_all(text)?;
            write!(out, "({ofs})")?;
        }
        out.write_all(if unknown { b"\n" } else { b":\n" })
    }

    fn call(&mut self, out: &mut dyn Write, i: usize, s: Statement, op: Opcode) -> io::Result<()> {
        let n = i32::from(s.op - OP_CALL0);
        let func = self.arg(s.a, op.type_a)?.unwrap_or_default();
        let mut text = [&*func, b" ("].concat();
        if let Some(a) = self.arg(s.b, op.type_b)? {
            put(&mut text, &[b" ", &a])?;
        }
        if n > 1 {
            if let Some(b) = self.arg(s.c, op.type_c)? {
                put(&mut text, &[b", ", &b])?;
                if matches!(&*func, b"WriteCoord" | b"WriteAngle")
                    && b.len() >= 2
                    && ![b"_x".as_slice(), b"_y", b"_z", b")"]
                        .iter()
                        .any(|suffix| b.ends_with(suffix))
                {
                    text.extend_from_slice(b"_x");
                }
            }
        }
        for j in 2..n {
            text.extend_from_slice(b", ");
            if let Some(arg) = self.temps.get(&(PARM0 + 3 * j)) {
                text.extend_from_slice(arg);
            }
        }
        text.push(b')');
        // Inline the call only if its return value is consumed before another
        // call or random-number instruction overwrites the return register.
        let mut used = false;
        for next in &self.p.statements[i + 1..] {
            if next.op == OP_DONE || next.op >= OP_RAND0 {
                break;
            }
            if [next.a, next.b, next.c].contains(&RETURN) {
                used = true;
                break;
            }
            if matches!(next.op, OP_CALL0..=OP_CALL8) {
                break;
            }
        }
        if !used {
            self.line(out, &[&text, b";"])?;
        }
        self.temp(RETURN, text);
        Ok(())
    }

    pub(super) fn statement(&mut self, out: &mut dyn Write, i: usize) -> io::Result<()> {
        let s = self.p.statements[i];
        let flow = self.flow[i];
        for _ in 0..flow.close {
            self.close(out)?;
        }
        for _ in 0..flow.start_do {
            self.line(out, &[b"do {\n"])?;
            self.indent += 1;
        }
        if self.dump {
            self.dump_statement(out, s, false)?;
        }
        let Some(&op) = DHCC_OPS.get(s.op as usize) else {
            return self.dump_statement(out, s, true);
        };
        match s.op {
            OP_DONE => {
                self.indent = self.indent.saturating_sub(1);
                self.line(out, &[b"};\n"])?;
            }
            OP_STATE => (),
            OP_RETURN => {
                if s.a == 0 {
                    self.line(out, &[b"return ;"])?;
                } else {
                    let a = self.arg(s.a, op.type_a)?;
                    self.line(
                        out,
                        &[b"return ( ", a.as_deref().unwrap_or(b"(null)"), b" );"],
                    )?;
                }
            }
            OP_MUL_F..=OP_GT | OP_AND..=OP_BITOR | OP_LOAD_F..=OP_ADDRESS => {
                let a = self.arg(s.a, op.type_a)?.unwrap_or_default();
                let b = self.arg(s.b, op.type_b)?.unwrap_or_default();
                let field = matches!(s.op, OP_LOAD_F..=OP_ADDRESS);
                let space = if field { b"".as_slice() } else { b" " };
                let token = op.name.as_bytes();
                if let Some(c) = self.global(s.c, op.type_c)? {
                    self.line(out, &[&c, b" = ", &a, space, token, space, &b, b";"])?;
                } else {
                    let text = if field {
                        [&*a, b".", &b].concat()
                    } else {
                        [b"(".as_slice(), &a, space, token, space, &b, b")"].concat()
                    };
                    self.temp(s.c, text);
                }
            }
            OP_STORE_F..=OP_STORE_FNC => {
                let a = self.arg(s.a, op.type_a)?.unwrap_or_default();
                if let Some(b) = self.global(s.b, op.type_b)? {
                    self.line(out, &[&b, b" = ", &a, b";"])?;
                } else {
                    self.temp(s.b, a.into_owned());
                }
            }
            OP_STOREP_F..=OP_STOREP_FNC => {
                let a = self.arg(s.a, op.type_a)?.unwrap_or_default();
                let b = self.arg(s.b, op.type_b)?;
                let x = s.op == OP_STOREP_F && self.def(s.a).is_some_and(|d| d.typ == VECTOR);
                self.line(
                    out,
                    &[
                        b.as_deref().unwrap_or(b"(null)"),
                        b" = ",
                        &a,
                        if x { b"_x;" } else { b";" },
                    ],
                )?;
            }
            OP_NOT_F..=OP_NOT_FNC => {
                let a = self.arg(s.a, op.type_a)?;
                self.temp(
                    s.c,
                    [b"!".as_slice(), a.as_deref().unwrap_or(b"(null)")].concat(),
                );
            }
            OP_CALL0..=OP_CALL8 => self.call(out, i, s, op)?,
            OP_IF | OP_IFNOT => {
                let do_while = s.op == OP_IF && self.signed(s.b) < 0;
                if do_while {
                    self.indent = self.indent.saturating_sub(1);
                }
                let a = self.arg(s.a, op.type_a)?.unwrap_or_default();
                if do_while {
                    self.line(out, &[b"} while ( ", &a, b" );"])?;
                } else {
                    if s.op == OP_IF {
                        self.line(out, &[b"if ( !(", &a, b") ) {\n"])?;
                    } else {
                        self.line(
                            out,
                            &[
                                if flow.is_while { b"while" } else { b"if" },
                                b" ( ",
                                &a,
                                b" ) {\n",
                            ],
                        )?;
                    }
                    self.indent += 1;
                }
            }
            OP_GOTO if self.signed(s.a) > 0 => {
                self.indent = self.indent.saturating_sub(1);
                self.line(out, &[b"} else {\n"])?;
                self.indent += 1;
            }
            OP_GOTO => self.close(out)?,
            OP_MULSTORE_F..=OP_SUBSTOREP_V | OP_BITSET..=OP_BITCLRP => {
                let a = self.arg(s.a, op.type_a)?.unwrap_or_default();
                let b = self.arg(s.b, op.type_b)?;
                self.line(
                    out,
                    &[
                        b.as_deref().unwrap_or(b"(null)"),
                        b" ",
                        op.name.as_bytes(),
                        b" ",
                        &a,
                        b";",
                    ],
                )?;
                if s.c != 0 {
                    self.temp(s.c, b.unwrap_or_default().into_owned());
                }
            }
            OP_FETCH_GBL_F | OP_FETCH_GBL_V => {
                let a = self.arg(s.a, op.type_a)?.unwrap_or_default();
                let b = self.arg(s.b, op.type_b)?.unwrap_or_default();
                if let Some(c) = self.arg(s.c, op.type_c)? {
                    self.line(out, &[&c, b" = ", &b, b"->", &a, b";"])?;
                } else {
                    self.temp(s.c, [b"(".as_slice(), &a, b"->", &b, b")"].concat());
                }
            }
            OP_CSTATE | OP_THINKTIME => {
                let a = self.arg(s.a, op.type_a)?.unwrap_or_default();
                let b = self.arg(s.b, op.type_b)?;
                let b = b.as_deref().unwrap_or(b"(null)");
                if s.op == OP_CSTATE {
                    self.line(out, &[b"AdvanceFrame( ", &a, b", ", b, b");"])?;
                } else {
                    self.line(out, &[b"AdvanceThinkTime(", &a, b",", b, b");"])?;
                }
            }
            OP_RAND0 => self.temp(RETURN, b"random()".to_vec()),
            OP_RANDV0 => self.temp(RETURN, b"random( )".to_vec()),
            OP_RAND1 | OP_RANDV1 | OP_RAND2 | OP_RANDV2 => {
                let a = self.arg(s.a, op.type_a)?.unwrap_or_default();
                let text = if matches!(s.op, OP_RAND1 | OP_RANDV1) {
                    [b"random(".as_slice(), &a, b")"].concat()
                } else {
                    let b = self.arg(s.b, op.type_b)?;
                    [
                        b"random(".as_slice(),
                        &a,
                        b",",
                        b.as_deref().unwrap_or(b"(null)"),
                        b")",
                    ]
                    .concat()
                };
                self.temp(RETURN, text);
            }
            _ => self.dump_statement(out, s, true)?,
        }
        Ok(())
    }
}
