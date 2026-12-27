// SPDX-License-Identifier: GPL-2.0-or-later
// Function and builtin signature recovery from utils/dcc/dcc.c.
// Copyright (C) 1996-1997 Id Software, Inc.
// Copyright (C) 1997 Eric Hobbs <elhobbs@comcast.net>
// Copyright (C) 2005-2012 O.Sezer <sezero@users.sourceforge.net>
// Copyright (C) 2026 Hexenwail contributors.

use super::*;

enum Producer {
    Call(usize),
    Value(u16),
}

impl Decompiler {
    pub(super) fn header(&mut self, log: &mut dyn Write, id: usize) -> io::Result<()> {
        if !self.headers[id].is_empty() {
            return Ok(());
        }
        let f = self.p.functions[id];
        if f.first_statement < 0 {
            return self.builtin(log, id);
        }
        let ret = self.return_type(id)?;
        let mut text = Vec::new();
        put(
            &mut text,
            &[
                TYPE_NAMES.get(ret as usize).copied().unwrap_or(b"void"),
                b"  (",
            ],
        )?;
        let mut start = f.parm_start;
        for (i, &size) in parms(&f).iter().enumerate() {
            if i != 0 {
                text.push(b',');
            }
            if let Some(d) = self.def(start) {
                if let Some(typ) = TYPE_NAMES.get(d.typ as usize) {
                    put(&mut text, &[typ, b" "])?;
                }
                text.extend_from_slice(self.p.string(d.s_name));
            } else {
                text.clear();
                text.extend_from_slice(b"void unknown ");
            }
            start += i32::from(size);
        }
        text.push(b')');
        self.headers[id] = text;
        Ok(())
    }

    // A field can be assigned a function directly, or copied from another
    // entity's field. Follow those copies with the original 64-hop limit.
    pub(super) fn field_header(&mut self, log: &mut dyn Write, mut name: i32) -> io::Result<&[u8]> {
        'chain: for _ in 0..64 {
            for i in 1..self.p.statements.len() {
                let address = self.p.statements[i];
                if address.op != OP_ADDRESS
                    || self
                        .global(address.b, DHCC_OPS[OP_ADDRESS as usize].type_b)?
                        .as_deref()
                        != Some(self.p.string(name))
                {
                    continue;
                }
                let mut next = i + 1;
                if let Some(store) = self
                    .p
                    .statements
                    .get(next)
                    .filter(|s| s.op == OP_STOREP_FNC)
                {
                    let Some(value) =
                        self.global(store.a, DHCC_OPS[OP_STOREP_FNC as usize].type_a)?
                    else {
                        continue;
                    };
                    let id = self.function_id(&value).unwrap_or(0);
                    self.header(log, id)?;
                    if self.headers[id] != b"void  ()" {
                        return Ok(&self.headers[id]);
                    }
                    next += 1;
                }
                if let [load, store, ..] = &self.p.statements[next..] {
                    if load.op == OP_LOAD_FNC && store.op == OP_STOREP_FNC {
                        if let Some(field) = self.def(load.b) {
                            if self.p.string(field.s_name) != self.p.string(name) {
                                name = field.s_name;
                                continue 'chain;
                            }
                        }
                    }
                }
            }
            break;
        }
        Ok(b"void  ()")
    }

    fn back_type(&self, start: usize, end: usize, ofs: i32) -> u16 {
        for s in self.p.statements[start..end].iter().rev() {
            let Some(op) = DHCC_OPS.get(s.op as usize) else {
                continue;
            };
            if s.a == ofs {
                return self.def(s.b).map_or(op.type_a as u16, |d| d.typ);
            }
            if s.b == ofs {
                return self.def(s.a).map_or(op.type_b as u16, |d| d.typ);
            }
            if s.c == ofs {
                return op.type_c as u16;
            }
        }
        VOID
    }

    fn producer(
        &self,
        start: usize,
        end: usize,
        mut trace: Option<&mut dyn Write>,
    ) -> io::Result<Producer> {
        for s in self.p.statements[start..end].iter().rev() {
            if let Some(log) = &mut trace {
                writeln!(log, " op {} a: {} b: {} c: {}", s.op, s.a, s.b, s.c)?;
            }
            match s.op {
                OP_CALL0..=OP_CALL8 => {
                    let name = self
                        .arg(s.a, DHCC_OPS[s.op as usize].type_a)?
                        .ok_or_else(|| Error::other("function name not found!!!\n"))?;
                    return Ok(Producer::Call(self.function_id(&name).unwrap_or(0)));
                }
                OP_RAND0..=OP_RAND2 => return Ok(Producer::Value(FLOAT)),
                OP_RANDV0..=OP_RANDV2 => return Ok(Producer::Value(VECTOR)),
                _ => (),
            }
        }
        Ok(Producer::Value(VOID))
    }

    fn return_type(&self, mut id: usize) -> io::Result<u16> {
        // GetReturnType selects the first return that isn't a self-call.
        // Bound indirect cycles without recursing on the Rust stack.
        'chain: for _ in 0..self.p.functions.len() {
            if id == 0 {
                break;
            }
            let f = self.p.functions[id];
            let start = f.first_statement as usize;
            for (i, s) in self.body(f) {
                if s.op != OP_RETURN {
                    continue;
                }
                match s.a {
                    0 => return Ok(VOID),
                    RETURN => match self.producer(start, i, None)? {
                        Producer::Call(j) if j == id => continue,
                        Producer::Call(j) => {
                            id = j;
                            continue 'chain;
                        }
                        Producer::Value(typ) => return Ok(typ),
                    },
                    ofs => {
                        if let Some(d) = self.def(ofs) {
                            return Ok(d.typ);
                        }
                        let typ = DHCC_OPS[OP_RETURN as usize].type_a as u16;
                        return Ok(if typ == POINTER {
                            self.back_type(start, i, ofs)
                        } else {
                            typ
                        });
                    }
                }
            }
            break;
        }
        Ok(VOID)
    }

    fn global_type(&mut self, ofs: i32) -> io::Result<u16> {
        let Some(i) = self.def_index(ofs) else {
            return Ok(POINTER);
        };
        self.p.globaldefs[i].typ &= !SAVEGLOBAL;
        let d = self.p.globaldefs[i];
        if d.typ == FIELD {
            let field = self.field(self.p.string(d.s_name))?;
            Ok(self.p.fielddefs[field].typ | SAVEGLOBAL)
        } else {
            Ok(d.typ)
        }
    }

    fn call_type(
        &mut self,
        log: &mut dyn Write,
        caller: usize,
        call: usize,
        ofs: i32,
    ) -> io::Result<u16> {
        if ofs != RETURN {
            return self.global_type(ofs);
        }
        writeln!(log, "looking for last return type")?;
        let start = self.p.functions[caller].first_statement as usize;
        match self.producer(start, call, Some(log))? {
            Producer::Call(id) if id != 0 && id != caller => {
                let typ = self.return_type(id)?;
                log.write_all(self.p.string(self.p.functions[id].s_name))?;
                writeln!(log, " {typ} is found")?;
                Ok(typ)
            }
            Producer::Call(_) => Ok(VOID),
            Producer::Value(typ) => Ok(typ),
        }
    }

    fn first_call(&self, log: &mut dyn Write, name: &[u8]) -> io::Result<Option<(usize, usize)>> {
        for (i, &f) in self.p.functions.iter().enumerate().skip(1) {
            if i % 16 == 0 {
                log.write_all(b".")?;
            }
            for (j, s) in self.body(f) {
                if matches!(s.op, OP_CALL0..=OP_CALL8) && self.arg(s.a, 0)?.as_deref() == Some(name)
                {
                    return Ok(Some((i, j)));
                }
            }
        }
        Ok(None)
    }

    fn builtin_result(&self, start: usize, call: usize) -> u16 {
        for (i, s) in self.p.statements.iter().enumerate().skip(call + 1) {
            if matches!(s.op, OP_DONE | OP_CALL0..=OP_CALL8 | OP_RAND0..) {
                break;
            }
            let op = DHCC_OPS[s.op as usize];
            let (ofs, typ) = if s.a == RETURN && s.c != 0 {
                (s.c, op.type_c as u16)
            } else if s.a == RETURN || s.b == RETURN {
                (s.b, op.type_b as u16)
            } else if s.c == RETURN {
                (s.c, op.type_c as u16)
            } else {
                continue;
            };
            return if typ == POINTER {
                self.back_type(start, i, ofs)
            } else {
                typ
            };
        }
        VOID
    }

    fn register_type(&mut self, start: usize, call: usize, reg: i32) -> io::Result<u16> {
        for i in (start..=call).rev() {
            let s = self.p.statements[i];
            let (typ, ofs) = if s.a == reg {
                (self.global_type(s.a)?, s.a)
            } else if s.b == reg {
                let ofs = if DHCC_OPS
                    .get(s.op as usize)
                    .is_some_and(|op| op.right_associative)
                {
                    s.a
                } else {
                    s.c
                };
                (self.global_type(ofs)?, ofs)
            } else if s.c == reg {
                (self.global_type(s.a)?, s.c)
            } else {
                continue;
            };
            return Ok(if typ == POINTER || (typ == FIELD && s.b == reg) {
                self.back_type(start, i, ofs)
            } else {
                typ
            });
        }
        Ok(VOID)
    }

    pub(super) fn builtin(&mut self, log: &mut dyn Write, id: usize) -> io::Result<()> {
        let f = self
            .p
            .functions
            .get(id)
            .copied()
            .ok_or_else(|| Error::other("No builtin function"))?;
        let name = self.p.string(f.s_name);
        put(log, &[b"looking for builtin ", name, b"...: "])?;
        let Some((caller, call)) = self.first_call(log, name)? else {
            writeln!(log, "NOT found!!\nsetting parameters to void")?;
            self.headers[id] = b"void ()".to_vec();
            return Ok(());
        };
        writeln!(log, "\nfound!!\ndetermining parameters")?;
        let parent = self.p.functions[caller];
        let start = parent.first_statement as usize;
        let s = self.p.statements[call];
        let n = (s.op - OP_CALL0) as usize;
        let ret = self.builtin_result(start, call);
        let mut args = [VOID; 8];
        args[0] = self.call_type(log, caller, call, s.b)?;
        if args[0] == POINTER {
            args[0] = self.back_type(start, call, s.b);
        }
        args[1] = self.call_type(log, caller, call, s.c)?;
        writeln!(log, "type b {} {}", args[0], self.signed(s.b))?;
        writeln!(log, "type c {} {}", args[1], self.signed(s.c))?;
        if args[1] == POINTER {
            args[1] = self.back_type(start, call, s.c);
        }
        for (i, typ) in args.iter_mut().enumerate().take(n).skip(2) {
            *typ = self.register_type(start, call, PARM0 + 3 * i as i32)?;
        }
        let text = &mut self.headers[id];
        if ret & SAVEGLOBAL != 0 {
            text.push(b'.');
        }
        put(
            text,
            &[
                TYPE_NAMES
                    .get((ret & !SAVEGLOBAL) as usize)
                    .copied()
                    .unwrap_or(b"unknown"),
                b" (",
            ],
        )?;
        if f.numparms < 0 {
            text.extend_from_slice(b"...");
        } else {
            for (i, &typ) in args.iter().take(n).enumerate() {
                if i > 0 {
                    text.extend_from_slice(b", ");
                }
                if typ & SAVEGLOBAL != 0 {
                    text.push(b'.');
                }
                let typ = typ & !SAVEGLOBAL;
                if let Some(name) = TYPE_NAMES.get(typ as usize) {
                    put(text, &[name, b" "])?;
                } else {
                    write!(text, "unknown{typ}")?;
                }
                text.push(b'a' + i as u8);
            }
        }
        text.push(b')');
        put(
            log,
            &[
                text,
                self.p.string(f.s_name),
                b"\nin ",
                self.p.string(parent.s_name),
                b" in file ",
                self.p.string(parent.s_file),
                b"\n",
            ],
        )
    }
}
