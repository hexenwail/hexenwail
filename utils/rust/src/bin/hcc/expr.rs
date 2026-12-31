// SPDX-License-Identifier: GPL-2.0-or-later
// From utils/hcc/expr.c.
// Copyright (C) 1996-1997 Id Software, Inc.
// Copyright (C) 1997-1998 Raven Software Corp.
// Copyright (C) 2026 Hexenwail contributors.
use super::*;

fn operator(token: &str) -> Option<u16> {
    Some(match token {
        "+" => OP_ADD_F,
        "*" => OP_MUL_F,
        "/" => OP_DIV_F,
        "-" => OP_SUB_F,
        "==" => OP_EQ_F,
        "!=" => OP_NE_F,
        "<" => OP_LT,
        ">" => OP_GT,
        "<=" => OP_LE,
        ">=" => OP_GE,
        "=" => OP_STORE_F,
        "&&" => OP_AND,
        "&" => OP_BITAND,
        "||" => OP_OR,
        "|" => OP_BITOR,
        "." => OP_LOAD_F,
        "*=" => OP_MULSTORE_F,
        "/=" => OP_DIVSTORE_F,
        "+=" => OP_ADDSTORE_F,
        "-=" => OP_SUBSTORE_F,
        "(+)" => OP_BITSET,
        "(-)" => OP_BITCLR,
        _ => return None,
    })
}
fn parm(i: usize) -> i32 {
    4 + 3 * i as i32
}

impl Compiler {
    pub(super) fn expression(&mut self) -> Result<Value> {
        self.binary(6)
    }
    fn binary(&mut self, priority: i32) -> Result<Value> {
        if priority == 0 {
            return self.term();
        }
        let mut left = self.binary(priority - 1)?;
        while self.lex.token == Token::Punct {
            if priority == 1 && self.lex.eat("(")? {
                return self.call(left);
            }
            let Some(first) = operator(&self.lex.text) else {
                break;
            };
            let op = HCC_OPS[first as usize];
            if op.priority != priority {
                break;
            }
            self.lex.fetch()?;
            let right = if op.right_associative {
                // Only a load that produced this operand is an lvalue.
                let last = self.program.statements.last_mut().unwrap();
                if matches!(last.op, OP_LOAD_F..=OP_LOAD_FNC)
                    && last.c == left.ofs
                    && left.symbol.is_none()
                {
                    last.op = OP_ADDRESS;
                    left.ty = self.intern(Type::new(POINTER, left.ty));
                }
                self.binary(priority)?
            } else {
                let end = self.pc();
                let right = self.binary(priority - 1)?;
                left = self.keep(left, end);
                right
            };
            let (a, b) = (self.kind(left.ty), self.kind(right.ty));
            let field = first == OP_LOAD_F;
            let aux = self.types[right.ty].aux;
            let c = if field { self.kind(aux) } else { VOID };
            let found = HCC_OPS[first as usize..]
                .iter()
                .take_while(|candidate| candidate.token == op.token)
                .position(|candidate| {
                    candidate.type_a as Ty == a
                        && candidate.type_b as Ty == b
                        && (c == VOID || candidate.type_c as Ty == c)
                });
            let Some(index) =
                found.filter(|_| a != POINTER || b == self.kind(self.types[left.ty].aux))
            else {
                return Err(format!("type mismatch for {}", op.name));
            };
            let opcode = first + index as u16;
            if op.right_associative {
                left = self.generate(opcode, right, left);
                left.assigned = left
                    .symbol
                    .is_some_and(|id| &*self.symbols[id].name != IMMEDIATE);
            } else {
                left = self.generate(opcode, left, right);
                if c != VOID {
                    left.ty = aux;
                }
            }
        }
        Ok(left)
    }
    fn term(&mut self) -> Result<Value> {
        if self.lex.eat("!")? {
            let e = self.binary(4)?;
            let op = match self.kind(e.ty) {
                FLOAT => OP_NOT_F,
                STRING => OP_NOT_S,
                ENTITY => OP_NOT_ENT,
                VECTOR => OP_NOT_V,
                FUNCTION => OP_NOT_FNC,
                _ => return Err("type mismatch for !".into()),
            };
            return Ok(self.generate(op, e, Value::default()));
        }
        if self.lex.eat("(")? {
            let e = self.expression()?;
            self.lex.require(")")?;
            return Ok(e);
        }
        if self.lex.token == Token::Immediate {
            let e = self.literal();
            self.lex.fetch()?;
            return Ok(e);
        }
        self.lex.check_name()?;
        if matches!(self.lex.text.as_str(), "random" | "randomv") {
            let vector = self.lex.text == "randomv";
            self.lex.fetch()?;
            return self.random(vector);
        }
        let precache = !self.opt.precache_file && self.lex.text.starts_with("precache_file");
        let id = self.lookup(&self.lex.text, self.scope, false);
        let unknown = id
            .is_none()
            .then(|| format!("unknown value \"{}\"", self.lex.text));
        let suffix = self.lex.text.as_bytes().get(13).copied();
        self.lex.fetch()?;
        if precache {
            self.lex.require("(")?;
            if self.lex.eat(")")? {
                return Ok(Value::returned(VOID));
            }
            if self.lex.token == Token::Immediate {
                if self.lex.ty != STRING {
                    return Err("'precache_file' : parm not a string".into());
                }
                cache(
                    &mut self.precache[2],
                    &self.lex.string,
                    suffix,
                    "PrecacheFileName: numfiles == MAX_FILES",
                );
                self.lex.fetch()?;
                self.lex.require(")")?;
                return Ok(Value::returned(VOID));
            }
        }
        let id = id.ok_or_else(|| unknown.unwrap())?;
        self.symbols[id].referenced = true;
        if let Some(parent) = self.symbols[id].parent {
            self.symbols[parent].referenced = true;
        }
        let d = self.value(id);
        if !self.lex.eat("[")? {
            return Ok(d);
        }
        let index = self.expression()?;
        self.lex.require("]")?;
        if self.lex.eat("=")? {
            // HCC parses the RHS but the VM has no indexed global store.
            let rhs = self.expression()?;
            if self.kind(d.ty) != self.kind(rhs.ty) {
                return Err("type mismatch for =".into());
            }
            return Ok(Value::default());
        }
        let op = match self.kind(d.ty) {
            FLOAT => OP_FETCH_GBL_F,
            VECTOR => OP_FETCH_GBL_V,
            STRING => OP_FETCH_GBL_S,
            ENTITY => OP_FETCH_GBL_E,
            FUNCTION => OP_FETCH_GBL_FNC,
            _ => return Err("type mismatch for []".into()),
        };
        Ok(self.generate(op, d, index))
    }
    fn random(&mut self, vector: bool) -> Result<Value> {
        let (op, ty, name) = if vector {
            (OP_RANDV0, VECTOR, "randomv")
        } else {
            (OP_RAND0, FLOAT, "random")
        };
        self.lex.require("(")?;
        if self.lex.eat(")")? {
            self.emit(op, 0, 0);
        } else {
            let mut a = self.expression()?;
            if self.kind(a.ty) != ty {
                return Err(format!("'{name}' : incompatible parameter type"));
            }
            if self.lex.eat(",")? {
                let end = self.pc();
                let b = self.expression()?;
                a = self.keep(a, end);
                if self.kind(b.ty) != ty {
                    return Err(format!("'{name}' : incompatible parameter type"));
                }
                self.lex.require(")")?;
                self.emit(op + 2, a.ofs, b.ofs);
            } else {
                self.lex.require(")")?;
                self.emit(op + 1, a.ofs, 0);
            }
        }
        Ok(Value::returned(ty))
    }
    fn call(&mut self, mut func: Value) -> Result<Value> {
        let func_end = self.pc();
        let t = self.types[func.ty];
        if t.kind != FUNCTION {
            return Err("not a function".into());
        }
        let mut argc = 0;
        let mut args = [Value::default(); 2];
        // End of expression for arguments 0-1, store index for 2-7.
        let mut positions = [0; 8];
        let mut saved = [None; 8];
        if !self.lex.eat(")")? {
            loop {
                if argc == 8 {
                    return Err("more than eight parameters".into());
                }
                if t.count != -1 && argc >= t.count as usize {
                    return Err("too many parameters".into());
                }
                let start = self.pc();
                let e = self.expression()?;
                // A nested call can clobber OFS_PARMn. Redirect earlier
                // stores before inserting snapshots of the first two args.
                if !FROZEN_HW && argc > 2
                    && self.program.statements[start..]
                        .iter()
                        .any(|s| matches!(s.op, OP_CALL0..=OP_CALL8))
                {
                    for i in 2..argc {
                        if saved[i].is_none() {
                            let at = positions[i];
                            let op = self.program.statements[at].op;
                            let tmp = self.temp(if op == OP_STORE_V { VECTOR } else { FLOAT });
                            self.program.statements[at].b = tmp.ofs;
                            saved[i] = Some((op, tmp.ofs));
                        }
                    }
                }
                for i in (0..argc.min(2)).rev() {
                    let kept = self.keep(args[i], positions[i]);
                    if kept.ofs != args[i].ofs {
                        args[i] = kept;
                        for at in &mut positions[i + 1..argc] {
                            *at += 1;
                        }
                    }
                }
                if argc == 0 {
                    self.precache_call(func, e);
                }
                if t.count != -1 && e.ty != t.params[argc] {
                    return Err(format!("type mismatch on parm {argc}"));
                }
                positions[argc] = self.pc();
                if argc < 2 {
                    args[argc] = e;
                } else {
                    let op = if t.count == -1 || self.kind(t.params[argc]) == VECTOR {
                        OP_STORE_V
                    } else {
                        OP_STORE_F
                    };
                    self.emit(op, e.ofs, parm(argc));
                }
                argc += 1;
                if !self.lex.eat(",")? {
                    break;
                }
            }
            self.lex.require(")")?;
        }
        if t.count != -1 && argc != t.count as usize {
            return Err("too few parameters".into());
        }
        for (i, &item) in saved.iter().enumerate().take(argc).skip(2) {
            if let Some((op, ofs)) = item {
                self.emit(op, ofs, parm(i));
            }
        }
        if func.assigned {
            func = self.keep(func, func_end);
        }
        self.direct(OP_CALL0 + argc as u16, func.ofs, args[0].ofs, args[1].ofs);
        Ok(Value::returned(t.aux))
    }
    fn precache_call(&mut self, func: Value, e: Value) {
        let (Some(id), Some(arg)) = (func.symbol, e.symbol) else {
            return;
        };
        if !self.symbols[arg].initialized {
            return;
        }
        let name = &self.symbols[id].name;
        for (i, (prefix, overflow)) in [
            ("precache_sound", "PrecacheSound: numsounds == MAX_SOUNDS"),
            ("precache_model", "PrecacheModel: nummodels == MAX_MODELS"),
            ("precache_file", "PrecacheFile: numfiles == MAX_FILES"),
        ]
        .into_iter()
        .enumerate()
        {
            if let Some(suffix) = name.strip_prefix(prefix) {
                cache(
                    &mut self.precache[i],
                    self.program.string(self.program.globals[e.ofs as usize]),
                    suffix.bytes().next(),
                    overflow,
                );
                break;
            }
        }
    }
}

fn cache(list: &mut Vec<(u8, Vec<u8>)>, path: &[u8], suffix: Option<u8>, overflow: &str) {
    if list.iter().any(|(_, s)| s == path) {
        return;
    }
    if list.len() == MAX_FILES {
        fatal_bytes(&[overflow.as_bytes()]);
    }
    let block = suffix.filter(|c| (b'1'..=b'9').contains(c)).unwrap_or(b'1') - b'0';
    list.push((block, path.to_vec()));
}
