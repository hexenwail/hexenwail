// SPDX-License-Identifier: GPL-2.0-or-later
// Expression and statement generation from utils/dcc/pr_comp.c.
// Copyright (C) 1996-1997 Id Software, Inc.
// Copyright (C) 1997 Eric Hobbs <elhobbs@comcast.net>
// Copyright (C) 2005-2012 O.Sezer <sezero@users.sourceforge.net>
// Copyright (C) 2026 Hexenwail contributors.

use super::*;

#[derive(Default, Clone, Copy)]
struct Value {
    ty: TypeId,
    ofs: i32,
    symbol: Option<Id>,
    assigned: bool,
}

impl Value {
    fn at(ty: TypeId, ofs: i32) -> Self {
        Self {
            ty,
            ofs,
            ..Self::default()
        }
    }
}

#[derive(Default, Clone, Copy)]
struct Arg {
    value: Value,
    end: usize,
    store: u16,
    saved: i32,
}

fn call(op: u16) -> bool {
    matches!(op, OP_CALL0..=OP_CALL8)
}
fn random(op: u16) -> bool {
    matches!(op, OP_RAND0..=OP_RANDV2)
}
fn store(ty: i32) -> u16 {
    match ty {
        STRING => OP_STORE_S,
        VECTOR => OP_STORE_V,
        ENTITY | POINTER => OP_STORE_ENT,
        FIELD => OP_STORE_FLD,
        FUNCTION => OP_STORE_FNC,
        _ => OP_STORE_F,
    }
}

impl Compiler {
    fn returned(&mut self, ty: TypeId) -> Value {
        self.return_type = ty;
        Value::at(ty, RETURN)
    }

    // The dialect has one shared result definition. Unless keep() moved
    // the value, its type too belongs to the most recent call.
    fn current(&self, mut value: Value) -> Value {
        if value.ofs == RETURN {
            value.ty = self.return_type;
        }
        value
    }

    fn pc(&self) -> usize {
        self.program.statements.len()
    }
    fn value(&self, id: Id) -> Value {
        let sym = &self.symbols[id];
        Value {
            ty: sym.ty,
            ofs: sym.ofs,
            symbol: Some(id),
            assigned: false,
        }
    }
    fn name(&self, value: Value) -> &str {
        value.symbol.map_or("(null)", |id| &self.symbols[id].name)
    }
    pub(super) fn emit(&mut self, op: u16, a: i32, b: i32, c: i32) {
        if self.pc() >= MAX_STATEMENTS {
            if call(op) {
                fatal_bytes(&[b"PR_ParseFunctionCall: MAX_STATEMENTS"]);
            }
            fatal_bytes(&[b"PR_Statement: MAX_STATEMENTS"]);
        }
        self.program.statements.push(Statement { op, a, b, c });
        self.lines.push(self.lex.line);
    }

    fn operator(&mut self, op: u16, a: Value, b: Value) -> Value {
        let info = &DHCC_OPS[op as usize];
        let pointer_store = matches!(
            op,
            OP_MULSTOREP_F
                | OP_MULSTOREP_V
                | OP_DIVSTOREP_F
                | OP_ADDSTOREP_F
                | OP_ADDSTOREP_V
                | OP_SUBSTOREP_F
                | OP_SUBSTOREP_V
        );
        let c = if pointer_store || (!info.right_associative && info.type_c != VOID) {
            Value::at(info.type_c, self.temporary(info.type_c))
        } else {
            Value::default()
        };
        self.emit(op, a.ofs, b.ofs, c.ofs);
        if pointer_store || !info.right_associative {
            return c;
        }
        // Plain assignments yield their source; compound arithmetic yields
        // the updated destination. Remember when that value can be clobbered.
        let mut result = if (OP_MULSTORE_F..=OP_SUBSTOREP_V).contains(&op) {
            b
        } else {
            a
        };
        if result.symbol.is_some() && self.name(result) != IMMEDIATE {
            result.assigned = true;
        }
        result
    }

    // Preserve the operand at the end of its own code, but only if code
    // emitted for a later operand could overwrite it before the read.
    fn keep(&mut self, value: &mut Value, end: usize) -> bool {
        let kind = self.kind(value.ty);
        let later = &self.program.statements[end..];
        let overwritten = if value.assigned {
            later.iter().any(|s| {
                let info = &DHCC_OPS[s.op as usize];
                call(s.op)
                    || (info.right_associative
                        && info.type_a != POINTER
                        && s.b < value.ofs + width(kind) as i32
                        && value.ofs < s.b + width(info.type_c) as i32)
            })
        } else {
            value.ofs == RETURN && kind != VOID && later.iter().any(|s| call(s.op) || random(s.op))
        };
        if !overwritten {
            return false;
        }
        if self.pc() >= MAX_STATEMENTS {
            fatal_bytes(&[b"PR_KeepReturn: MAX_STATEMENTS"]);
        }
        let ofs = self.temporary(value.ty);
        self.program.statements.insert(
            end,
            Statement {
                op: store(kind),
                a: value.ofs,
                b: ofs,
                c: 0,
            },
        );
        self.lines.insert(end, self.lines[end - 1]);
        *value = Value::at(value.ty, ofs);
        true
    }

    fn cache(&mut self, func: Value, arg: Value) {
        if arg.ofs == 0 {
            return;
        }
        let prefixes = ["precache_sound", "precache_model", "precache_file"];
        let Some((i, suffix)) = prefixes.into_iter().enumerate().find_map(|(i, prefix)| {
            self.name(func)
                .strip_prefix(prefix)
                .map(|tail| (i, tail.as_bytes().first().copied()))
        }) else {
            return;
        };
        let block = match suffix {
            Some(d @ b'1'..=b'9') => d - b'0',
            _ => 1,
        };
        let ofs = self.program.globals[arg.ofs as usize];
        let list = &mut self.precache[i];
        if list.iter().any(|&(_, old)| old == ofs) {
            return;
        }
        if list.len() == MAX_FILES {
            fatal_bytes(&[match i {
                0 => b"PrecacheSound: numsounds == MAX_SOUNDS",
                1 => b"PrecacheModel: nummodels == MAX_MODELS",
                _ => b"PrecacheFile: numfiles == MAX_FILES",
            }]);
        }
        list.push((block, ofs));
    }

    fn function_call(&mut self, mut func: Value, depth: usize) -> Result<Value, String> {
        let func_end = self.pc();
        let ty = self.ty(func.ty);
        if ty.kind != FUNCTION {
            return Err("not a function".into());
        }
        let mut args = [Arg::default(); 8];
        let mut n = 0;
        if !self.lex.check(")")? {
            loop {
                if ty.count >= 0 && n >= ty.count as usize {
                    return Err("too many parameters".into());
                }
                if n == 8 {
                    return Err("More than eight parameters".into());
                }
                let start = self.pc();
                let value = self.expr(6, depth + 1)?;
                // The first two arguments are CALL operands. Later arguments
                // use shared registers: redirect their stores before inserting
                // any copies that would shift the stored statement indices.
                if self.program.statements[start..].iter().any(|s| call(s.op)) {
                    for arg in args[..n].iter_mut().skip(2) {
                        if arg.saved == 0 {
                            arg.saved = self.temporary(if arg.store == OP_STORE_V {
                                VECTOR
                            } else {
                                FLOAT
                            });
                            self.program.statements[arg.end].b = arg.saved;
                        }
                    }
                }
                for i in (0..n.min(2)).rev() {
                    let arg = &mut args[i];
                    if self.keep(&mut arg.value, arg.end) {
                        for later in &mut args[i + 1..n] {
                            later.end += 1;
                        }
                    }
                }
                if n == 0 {
                    self.cache(func, value);
                }
                if ty.count >= 0 && value.ty != ty.params[n] {
                    return Err(format!("type mismatch on parm {n}"));
                }
                let op = if value.ty == VECTOR {
                    OP_STORE_V
                } else {
                    OP_STORE_F
                };
                args[n] = Arg {
                    value,
                    end: self.pc(),
                    store: op,
                    saved: 0,
                };
                if n >= 2 {
                    self.emit(op, value.ofs, PARM0 + 3 * n as i32, 0);
                }
                n += 1;
                if !self.lex.check(",")? {
                    break;
                }
            }
            if ty.count >= 0 && n != ty.count as usize {
                return Err("too few parameters".into());
            }
            self.lex.expect(")")?;
        }
        for (i, arg) in args[..n].iter().enumerate().skip(2) {
            if arg.saved != 0 {
                self.emit(arg.store, arg.saved, PARM0 + 3 * i as i32, 0);
            }
        }
        if func.assigned {
            self.keep(&mut func, func_end);
        }
        self.emit(
            OP_CALL0 + n as u16,
            func.ofs,
            args[0].value.ofs,
            args[1].value.ofs,
        );
        Ok(self.returned(ty.aux))
    }

    fn parse_random(&mut self, depth: usize) -> Result<Value, String> {
        self.lex.expect("(")?;
        if self.lex.check(")")? {
            self.operator(OP_RAND0, Value::default(), Value::default());
            return Ok(self.returned(FLOAT));
        }
        let mut a = self.expr(6, depth + 1)?;
        let two = self.lex.check(",")?;
        let mut b = Value::default();
        if two {
            let end = self.pc();
            b = self.expr(6, depth + 1)?;
            self.keep(&mut a, end);
            a = self.current(a);
        }
        self.lex.expect(")")?;
        if two && a.ty != b.ty {
            return Err("type mismatch on random".into());
        }
        match a.ty {
            FLOAT => self.operator(if two { OP_RAND2 } else { OP_RAND1 }, a, b),
            VECTOR => self.operator(if two { OP_RANDV2 } else { OP_RANDV1 }, a, b),
            _ => return Ok(self.returned(a.ty)),
        };
        Ok(self.returned(a.ty))
    }

    fn term(&mut self, depth: usize) -> Result<Value, String> {
        if self.lex.check("!")? {
            let value = self.expr(4, depth + 1)?;
            let op = match self.kind(value.ty) {
                FLOAT => OP_NOT_F,
                VECTOR => OP_NOT_V,
                STRING => OP_NOT_S,
                ENTITY => OP_NOT_ENT,
                FUNCTION => OP_NOT_FNC,
                _ => return Err("type mismatch for !".into()),
            };
            return Ok(self.operator(op, value, Value::default()));
        }
        if self.lex.check("(")? {
            let result = self.expr(6, depth + 1)?;
            self.lex.expect(")")?;
            return Ok(result);
        }
        let id = if self.lex.immediate() {
            self.immediate()?
        } else {
            let name = self.lex.identifier()?;
            let value = self
                .lookup(name)
                .ok_or_else(|| format!("Unknown value \"{name}\""));
            self.lex.next()?;
            value?
        };
        Ok(self.value(id))
    }

    fn address_of(&mut self, value: &mut Value) {
        let last = self.program.statements.last_mut().unwrap();
        if (OP_LOAD_F..=OP_LOAD_FNC).contains(&last.op)
            && value.symbol.is_none()
            && last.c == value.ofs
        {
            last.op = OP_ADDRESS;
            value.ty = self.type_id(Type {
                kind: POINTER,
                aux: value.ty,
                ..Type::default()
            });
        }
    }

    fn binary(&mut self, first: usize, a: Value, b: Value) -> Result<Value, String> {
        let name = DHCC_OPS[first].name;
        let ta = self.kind(a.ty);
        let tb = self.kind(b.ty);
        let aux = self.ty(b.ty).aux;
        let tc = if name != "." {
            VOID
        } else if matches!(tb, FIELD | FUNCTION | POINTER) {
            self.kind(aux)
        } else {
            -1
        };
        // Overloads are consecutive in the dialect's operator table.
        let mut index = first;
        loop {
            let info = &DHCC_OPS[index];
            if ta == info.type_a && tb == info.type_b && (tc == VOID || tc == info.type_c) {
                break;
            }
            if DHCC_OPS.get(index + 1).is_none_or(|op| op.name != name) {
                println!(
                    "op : {name}({index}) a: {} b: {}",
                    self.name(a),
                    self.name(b)
                );
                println!(
                    "a: {ta} {} b: {tb} {} c: {tc} {}",
                    info.type_a, info.type_b, info.type_c
                );
                return Err(format!("type mismatch for {name} here"));
            }
            index += 1;
        }
        if ta == POINTER && tb != self.kind(self.ty(a.ty).aux) {
            return Err(format!("type mismatch for {name}"));
        }
        let mut result = if DHCC_OPS[index].right_associative {
            self.operator(index as u16, b, a)
        } else {
            self.operator(index as u16, a, b)
        };
        if tc != VOID {
            result.ty = aux;
        }
        Ok(result)
    }

    fn expr(&mut self, priority: i32, depth: usize) -> Result<Value, String> {
        if depth > 256 {
            return Err("expression nesting too deep".into());
        }
        if priority == 0 {
            return self.term(depth);
        }
        if priority == 1 && self.lex.check("random")? {
            return self.parse_random(depth);
        }
        let mut left = self.expr(priority - 1, depth)?;
        loop {
            if priority == 1 && self.lex.check("(")? {
                return self.function_call(left, depth);
            }
            let token = self.lex.text();
            let Some(op) = DHCC_OPS
                .iter()
                .position(|info| info.priority == priority && info.name == token)
            else {
                return Ok(left);
            };
            self.lex.next()?;
            let right = if DHCC_OPS[op].right_associative {
                self.address_of(&mut left);
                self.expr(priority, depth + 1)?
            } else {
                let end = self.pc();
                let is_random = random(op as u16);
                let value =
                    self.expr(if is_random { priority } else { priority - 1 }, depth + 1)?;
                self.keep(&mut left, end);
                if is_random {
                    self.operator(op as u16, left, value);
                    return Ok(self.returned(self.current(left).ty));
                }
                value
            };
            left = self.binary(op, self.current(left), right)?;
        }
    }

    fn condition(&mut self) -> Result<Value, String> {
        self.lex.expect("(")?;
        let value = self.expr(6, 0)?;
        self.lex.expect(")")?;
        Ok(value)
    }

    pub(super) fn statement(&mut self, depth: usize) -> Result<(), String> {
        if depth > 512 {
            return Err("statement nesting too deep".into());
        }
        match self.lex.text() {
            "{" => {
                self.lex.next()?;
                loop {
                    self.statement(depth + 1)?;
                    if self.lex.check("}")? {
                        break;
                    }
                }
            }
            "return" => {
                self.lex.next()?;
                if self.lex.check(";")? {
                    self.emit(OP_RETURN, 0, 0, 0);
                } else {
                    let value = self.expr(6, 0)?;
                    let function = &self.symbols[self.scope.unwrap()];
                    let expected = self.kind(self.ty(function.ty).aux);
                    let found = self.kind(value.ty);
                    if expected != found {
                        return Err(format!(
                            "type mismatch on return for {}, expected {expected} found {found}",
                            function.name
                        ));
                    }
                    self.lex.expect(";")?;
                    self.emit(OP_RETURN, value.ofs, 0, 0);
                }
            }
            "while" | "if" => {
                let looping = self.lex.text() == "while";
                self.lex.next()?;
                let start = self.pc();
                let condition = self.condition()?;
                let branch = self.pc();
                self.emit(OP_IFNOT, condition.ofs, 0, 0);
                self.statement(depth + 1)?;
                if looping {
                    self.emit(OP_GOTO, start as i32 - self.pc() as i32, 0, 0);
                } else if self.lex.check("else")? {
                    let skip = self.pc();
                    self.emit(OP_GOTO, 0, 0, 0);
                    self.program.statements[branch].b = (self.pc() - branch) as i32;
                    self.statement(depth + 1)?;
                    self.program.statements[skip].a = (self.pc() - skip) as i32;
                    return Ok(());
                }
                self.program.statements[branch].b = (self.pc() - branch) as i32;
            }
            "do" => {
                self.lex.next()?;
                let start = self.pc();
                self.statement(depth + 1)?;
                self.lex.expect("while")?;
                let condition = self.condition()?;
                self.lex.expect(";")?;
                self.emit(OP_IF, condition.ofs, start as i32 - self.pc() as i32, 0);
            }
            "local" => {
                self.lex.next()?;
                self.declarations()?;
                self.local_end = self.program.globals.len();
            }
            "AdvanceThinkTime" | "AdvanceFrame" => {
                let think = self.lex.text() == "AdvanceThinkTime";
                self.lex.next()?;
                self.lex.expect("(")?;
                let a = self.expr(6, 0)?;
                if self.kind(a.ty) != if think { ENTITY } else { FLOAT } {
                    return Err(format!("type mismatch for {}", self.name(a)));
                }
                self.lex.expect(",")?;
                let b = self.expr(6, 0)?;
                if self.kind(b.ty) != FLOAT {
                    return Err(format!("type mismatch for {}", self.name(b)));
                }
                self.lex.expect(")")?;
                self.lex.expect(";")?;
                self.operator(if think { OP_THINKTIME } else { OP_CSTATE }, a, b);
            }
            _ => {
                self.expr(6, 0)?;
                self.lex.expect(";")?;
            }
        }
        Ok(())
    }
}
