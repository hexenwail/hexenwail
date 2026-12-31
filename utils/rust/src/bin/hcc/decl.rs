// SPDX-License-Identifier: GPL-2.0-or-later
// From utils/hcc/{pr_comp,pr_lex,crchash}.c.
// Copyright (C) 1996-1997 Id Software, Inc.
// Copyright (C) 1997-1998 Raven Software Corp.
// Copyright (C) 2026 Hexenwail contributors.
use super::*;

// Named symbols and literals historically share a table. The bucket order
// matters: a hit takes precedence over -oi's first-in-source-order match.
fn hash(key: &[u8]) -> usize {
    let mut data = [0; 20];
    let n = key.len().min(data.len());
    for (i, b) in data[..n].iter_mut().enumerate() {
        *b = key[if i % 2 == 0 {
            i / 2
        } else {
            key.len() - 1 - i / 2
        }];
    }
    crc16(&data[..n]) as usize % 9973
}

#[test]
fn hcc_symbol_buckets() {
    // Frozen from utils/hcc/crchash.c, lengths 0..=23 and 257. Includes
    // non-ASCII bytes, the odd centre and both sides of the 20-byte cap.
    let buckets = [
        5697, 2067, 5360, 2705, 6949, 2295, 7656, 2993, 367, 1001, 731, 3953, 1695, 7630,
        4458, 290, 5207, 3188, 9923, 5511, 6925, 3196, 7243, 3498, 3419,
    ];
    for (len, expected) in (0..=23).chain([257]).zip(buckets) {
        let key: Vec<u8> = (0..len).map(|i| (1 + i * 97 % 255) as u8).collect();
        let got = hash(&key);
        assert_eq!(got, expected, "symbol length {len}");
    }
}

fn as_float(bits: i32) -> f32 {
    f32::from_bits(bits as u32)
}
fn numeric_key(ty: Ty, words: &[i32]) -> (Ty, [i32; 3]) {
    let mut key = [0; 3];
    for (to, &word) in key.iter_mut().zip(words) {
        if as_float(word) != 0.0 {
            *to = word;
        }
    }
    (ty, key)
}
impl Compiler {
    pub(super) fn intern(&mut self, t: Type) -> Ty {
        // void() is predeclared for state functions. Variadic declarations
        // never match a previous signature in the original type search.
        if t == self.types[FUNCTION] {
            return FUNCTION;
        }
        if t.count >= 0 {
            if let Some(index) = self.types[FLOAT_FIELD + 1..]
                .iter()
                .position(|&other| other == t)
            {
                return FLOAT_FIELD + 1 + index;
            }
        }
        self.types.push(t);
        self.types.len() - 1
    }
    fn parse_type(&mut self) -> Result<Ty> {
        if self.lex.eat(".")? {
            if self.lex.keyword("union")? {
                return Ok(UNION);
            }
            let base = self.parse_type()?;
            return Ok(self.intern(Type::new(FIELD, base)));
        }
        let base = match self.lex.text.as_str() {
            "float" => FLOAT,
            "vector" => VECTOR,
            "entity" => ENTITY,
            "string" => STRING,
            "void" => VOID,
            s => return Err(format!("\"{s}\" is not a type")),
        };
        self.lex.fetch()?;
        if self.lex.eat("(")? {
            self.signature(base, false)
        } else {
            Ok(base)
        }
    }
    fn signature(&mut self, result: Ty, c_style: bool) -> Result<Ty> {
        let mut t = Type::new(FUNCTION, result);
        if !self.lex.eat(")")? {
            if self.lex.eat("...")? {
                t.count = -1;
            } else if !c_style || !self.lex.keyword("void")? {
                loop {
                    let i = t.count as usize;
                    if i == 8 {
                        return Err("more than 8 parameters".into());
                    }
                    t.params[i] = self.parse_type()?;
                    self.params[i] = self.lex.name()?;
                    t.count += 1;
                    if !self.lex.eat(",")? {
                        break;
                    }
                }
            }
            self.lex.require(")")?;
        }
        Ok(self.intern(t))
    }
    fn local_hash(&self, name: &str, scope: usize) -> usize {
        let mut key = [0; 130];
        let function = self.symbols[scope].name.as_bytes();
        let len = name.len();
        key[..len].copy_from_slice(name.as_bytes());
        key[len] = b':';
        key[len + 1..][..function.len()].copy_from_slice(function);
        hash(&key[..len + 1 + function.len()])
    }
    pub(super) fn lookup(
        &self,
        name: &str,
        scope: Option<usize>,
        hide_global: bool,
    ) -> Option<usize> {
        let search = |bucket: usize| {
            self.buckets[bucket].iter().rev().copied().find(|&id| {
                let s = &self.symbols[id];
                &*s.name == name && (s.scope == scope || (!hide_global && s.scope.is_none()))
            })
        };
        scope
            .and_then(|id| search(self.local_hash(name, id)))
            .or_else(|| search(hash(name.as_bytes())))
    }
    fn add_symbol(&mut self, name: &str, ty: Ty, scope: Option<usize>, bucket: usize) -> usize {
        let id = self.symbols.len();
        self.symbols.push(Symbol {
            name: name.into(),
            ty,
            scope,
            ofs: self.program.globals.len(),
            initialized: false,
            referenced: false,
            parent: None,
        });
        self.buckets[bucket].push(id);
        id
    }
    fn define(&mut self, name: &str, ty: Ty, scope: Option<usize>) -> Result<usize> {
        let kind = self.kind(ty);
        let hidden = scope.is_some() && kind == FIELD;
        if let Some(id) = self.lookup(name, scope, hidden) {
            if self.symbols[id].ty != ty {
                return Err(format!("type mismatch on redeclaration of {name}"));
            }
            return Ok(id);
        }
        let vector_field = kind == FIELD && self.kind(self.types[ty].aux) == VECTOR;
        if hidden && vector_field && self.lookup(&format!("{name}_x"), None, false).is_some() {
            return Err(format!("'{name}' : a .vector parameter or local cannot share its name with {name}_x, whose components would still name the global"));
        }
        let components = kind == VECTOR || (vector_field && !hidden);
        let elements = components.then(|| ["x", "y", "z"].map(|axis| format!("{name}_{axis}")));
        if let Some(names) = &elements {
            for component in names {
                if self.lookup(component, scope, false).is_some() {
                    return Err(format!("'{name}' : {component} is already declared, so the vector's components would not be its own"));
                }
            }
        }
        // Ordinary local defs go into the unqualified bucket after the
        // global lookup; arrays, below, go in the qualified bucket.
        let id = self.add_symbol(name, ty, scope, hash(name.as_bytes()));
        if kind != VECTOR {
            let ofs = self.alloc(1, Some(id));
            if kind == FIELD && !hidden {
                self.program.globals[ofs] = self.program.entityfields;
                if !vector_field {
                    self.program.entityfields += self.words(self.types[ty].aux) as i32;
                }
            }
        }
        if let Some(names) = elements {
            for component in names {
                if kind == VECTOR {
                    let child = self.define(&component, FLOAT, scope)?;
                    self.symbols[child].parent = Some(id);
                } else {
                    self.define(&component, FLOAT_FIELD, None)?;
                }
            }
        }
        Ok(id)
    }
    fn initialize_array(&mut self, id: usize) {
        // The first element of an array is not an alias for a literal.
        if JS_RELEASE {
            self.symbols[id].initialized = true;
        } else {
            self.initialize(id);
        }
    }
    fn initialize(&mut self, id: usize) {
        let s = &mut self.symbols[id];
        s.initialized = true;
        if JS_RELEASE && (s.scope.is_some() || s.parent.is_some()) {
            return;
        }
        if self.opt.immediates && matches!(s.ty, FLOAT | VECTOR) {
            let key = numeric_key(s.ty, &self.program.globals[s.ofs..s.ofs + size(s.ty)]);
            self.constants
                .entry(key)
                .and_modify(|old| *old = (*old).min(id))
                .or_insert(id);
        }
    }
    fn store_literal(&mut self, ofs: usize) {
        if self.lex.ty == STRING {
            self.program.globals[ofs] = copy_string(
                &mut self.program.strings,
                &mut self.strings,
                self.opt.strings,
                &self.lex.string,
            );
        } else {
            let n = size(self.lex.ty);
            self.program.globals[ofs..ofs + n].copy_from_slice(&self.lex.numbers[..n]);
        }
    }
    pub(super) fn literal(&mut self) -> Value {
        let ty = self.lex.ty;
        let bucket = if ty == STRING {
            hash(&self.lex.string)
        } else {
            use std::io::{Cursor, Write};
            // Up to three signed f32 values (39 integer digits each).
            let mut text = Cursor::new([0u8; 140]);
            let [x, y, z] = self.lex.numbers.map(as_float);
            if ty == VECTOR {
                write!(text, "{x:.4},{y:.4},{z:.4}").unwrap();
            } else {
                write!(text, "{x:.4}").unwrap();
            }
            hash(&text.get_ref()[..text.position() as usize])
        };
        let n = size(ty);
        let words = &self.lex.numbers[..n];
        let found = self.buckets[bucket].iter().rev().copied().find(|&id| {
            let s = &self.symbols[id];
            if !s.initialized || s.ty != ty {
                return false;
            }
            if ty == STRING {
                return &*s.name == IMMEDIATE
                    && self.program.string(self.program.globals[s.ofs]) == self.lex.string;
            }
            self.program.globals[s.ofs..s.ofs + n]
                .iter()
                .zip(words)
                .all(|(&a, &b)| as_float(a) == as_float(b))
        });
        let id = if let Some(id) = found {
            id
        } else if let Some(&id) = self.constants.get(&numeric_key(ty, words)) {
            self.buckets[bucket].push(id);
            id
        } else {
            let id = self.add_symbol(IMMEDIATE, ty, None, bucket);
            let ofs = self.alloc(n, None);
            self.global_symbols[ofs] = Some(id);
            self.store_literal(ofs);
            self.initialize(id);
            id
        };
        if self.opt.aliases && &*self.symbols[id].name != IMMEDIATE {
            self.aliases.push((self.file, self.lex.line, id));
        }
        self.value(id)
    }
    fn warn_global(&self, id: usize, what: &str) {
        let name = &self.symbols[id].name;
        let function = &self.symbols[self.scope.unwrap()].name;
        self.warn(format_args!(
            "{what} '{name}' of {function} is the global {name}, not a {what} of its own"
        ));
    }
    pub(super) fn declarations(&mut self) -> Result<()> {
        let ty = self.parse_type()?;
        if ty == UNION {
            if self.scope.is_some() {
                return Err("unions must be global".into());
            }
            return self.union();
        }
        let kind = self.kind(ty);
        if self.scope.is_some() && kind == FUNCTION {
            return Err("functions must be global".into());
        }
        loop {
            let name = self.lex.name()?;
            if self.lex.eat("(")? {
                let signature = self.signature(ty, true)?;
                let id = self.define(&name, signature, self.scope)?;
                if self.symbols[id].initialized {
                    let count = self.types[signature].count;
                    let last = if count > 0 {
                        &self.params[count as usize - 1]
                    } else {
                        &name
                    };
                    return Err(format!("{last} redeclared"));
                }
                let builtin = self.lex.is(":");
                if builtin || self.lex.is("{") || self.lex.is("[") {
                    self.function(id)?;
                    if !builtin {
                        return Ok(());
                    }
                }
                return self.lex.require(";");
            }
            let (id, count) = if self.lex.eat("[")? {
                self.array(&name, ty)?
            } else {
                let id = self.define(&name, ty, self.scope)?;
                if self.scope.is_some() && self.symbols[id].scope.is_none() {
                    self.warn_global(id, "local");
                }
                (id, 0)
            };
            if self.lex.eat("=")? {
                if self.symbols[id].initialized {
                    return Err(format!("'{name}' : redefinition"));
                }
                if kind == FIELD {
                    return Err("fields cannot be initialized".into());
                }
                let ofs = self.symbols[id].ofs;
                if count > 0 {
                    self.lex.require("{")?;
                    let mut i = 0;
                    loop {
                        if i == count {
                            return Err("element count mismatch in array initialization".into());
                        }
                        if self.lex.token != Token::Immediate {
                            return Err(format!("immediate type required for {name}"));
                        }
                        if self.lex.ty != kind {
                            return Err(format!("wrong immediate type for {name}"));
                        }
                        self.store_literal(ofs + i * size(kind));
                        i += 1;
                        self.lex.fetch()?;
                        if !self.lex.eat(",")? {
                            break;
                        }
                    }
                    self.lex.require("}")?;
                    if i != count {
                        return Err("element count mismatch in array initialization".into());
                    }
                    self.initialize_array(id);
                } else if kind == FUNCTION {
                    self.function(id)?;
                } else {
                    if self.lex.ty != ty {
                        return Err(format!("wrong immediate type for {name}"));
                    }
                    self.store_literal(ofs);
                    self.initialize(id);
                    self.lex.fetch()?;
                }
            } else if count > 0 && kind != FIELD {
                self.initialize_array(id);
            }
            if !self.lex.eat(",")? {
                break;
            }
        }
        self.lex.require(";")
    }
    fn array(&mut self, name: &str, ty: Ty) -> Result<(usize, usize)> {
        let field = self.kind(ty) == FIELD;
        if self.scope.is_some() && field {
            return Err("field arrays must be global".into());
        }
        let base = if field { self.types[ty].aux } else { ty };
        if !matches!(self.kind(base), FLOAT | VECTOR | STRING | ENTITY | FUNCTION) {
            return Err("bad array type".into());
        }
        if let Some(id) = self.lookup(name, self.scope, false) {
            if self.symbols[id].ty != ty {
                return Err(format!("type mismatch on redeclaration of {name}"));
            }
            return Err("array redefinition".into());
        }
        let count = self.lex.int().ok_or("subscript is not integral")?;
        if !(1..=1024).contains(&count) {
            return Err(format!("bad subscript: {count}"));
        }
        self.lex.fetch()?;
        self.lex.require("]")?;
        let bucket = self.scope.map_or_else(
            || hash(name.as_bytes()),
            |scope| self.local_hash(name, scope),
        );
        let id = self.add_symbol(name, ty, self.scope, bucket);
        let count = count as usize;
        let words = count * self.words(base);
        if field {
            let ofs = self.alloc(1, Some(id));
            self.program.globals[ofs] = self.program.entityfields;
            self.program.entityfields += words as i32;
        } else {
            let bound = self.alloc(1, None);
            self.program.globals[bound] = count as i32 - 1;
            self.symbols[id].ofs = self.alloc(words, Some(id));
        }
        Ok((id, count))
    }
    fn union(&mut self) -> Result<()> {
        self.lex.require("{")?;
        let start = self.program.entityfields;
        let mut high = start;
        loop {
            let structure = self.lex.keyword("struct")?;
            if structure {
                self.program.entityfields = start;
                self.lex.require("{")?;
            }
            loop {
                let base = self.parse_type()?;
                if self.kind(base) == FIELD {
                    return Err("union field types are implicit".into());
                }
                let ty = self.intern(Type::new(FIELD, base));
                loop {
                    let name = self.lex.name()?;
                    if !structure {
                        self.program.entityfields = start;
                    }
                    self.define(&name, ty, None)?;
                    high = high.max(self.program.entityfields);
                    if !self.lex.eat(",")? {
                        break;
                    }
                }
                self.lex.require(";")?;
                if !structure || self.lex.is("}") {
                    break;
                }
            }
            if structure {
                self.lex.require("}")?;
                self.lex.require(";")?;
            }
            if self.lex.is("}") {
                break;
            }
        }
        self.lex.require("}")?;
        self.lex.require(";")?;
        self.program.entityfields = high;
        Ok(())
    }
    fn function(&mut self, id: usize) -> Result<()> {
        let start = self.program.globals.len();
        self.locals_end = start;
        let signature = self.types[self.symbols[id].ty];
        let mut f = Function {
            parm_start: start as i32,
            numparms: signature.count,
            s_file: self.file,
            ..Function::default()
        };
        let params = &signature.params[..signature.count.max(0) as usize];
        for (slot, &ty) in f.parm_size.iter_mut().zip(params) {
            *slot = self.words(ty) as u8;
        }
        self.scope = Some(id);
        self.temps.clear();
        if self.lex.eat(":")? || self.lex.eat("#")? {
            let builtin = self
                .lex
                .int()
                .filter(|&n| n >= 1)
                .ok_or("bad builtin immediate")?;
            f.first_statement = -builtin;
            self.symbols[id].referenced = true;
            self.lex.fetch()?;
        } else {
            let first_def = self.symbols.len();
            let mut previous = 0;
            for (i, &ty) in params.iter().enumerate() {
                let name = std::mem::take(&mut self.params[i]);
                let param = self.define(&name, ty, self.scope)?;
                self.params[i] = name;
                // The audited compiler reused a matching global without
                // reserving a parameter slot, shifting the following locals.
                let ofs = if !FROZEN_HW && self.symbols[param].scope.is_none() {
                    self.warn_global(param, "parameter");
                    self.alloc(self.words(ty), None)
                } else {
                    self.symbols[param].ofs
                };
                if ofs < previous {
                    return Err("bad parm order".into());
                }
                previous = ofs;
            }
            let first = self.pc();
            if JS_RELEASE {
                self.locals_end = self.program.globals.len();
                self.segment_start = first;
            }
            f.first_statement = first as i32;
            if self.lex.eat("[")? {
                self.state()?;
            }
            self.return_ty = signature.aux;
            self.returned = false;
            let body = self.lex.eat("{")?;
            if body {
                let locals = self.symbols.len();
                while !self.lex.is("}") {
                    self.statement()?;
                }
                for s in &self.symbols[locals..] {
                    if s.scope == Some(id) && !s.referenced && s.parent.is_none() {
                        self.warn(format_args!("unreferenced local variable '{}'", s.name));
                    }
                }
            }
            if self.kind(signature.aux) != VOID && !self.returned {
                return Err("missing return".into());
            }
            if body {
                self.lex.fetch()?;
            }
            self.emit(OP_DONE, 0, 0);
            self.layout(first, start, first_def, &f.parm_size[..params.len()]);
            f.locals = (self.locals_end - start) as i32;
        }
        self.scope = None;
        if self.program.functions.len() >= MAX_FUNCTIONS {
            fatal_bytes(&[b"too many functions (maximum 8191)"]);
        }
        let s = &mut self.symbols[id];
        s.initialized = true;
        self.program.globals[s.ofs] = self.program.functions.len() as i32;
        f.s_name = copy_string(
            &mut self.program.strings,
            &mut self.strings,
            self.opt.strings,
            s.name.as_bytes(),
        );
        self.program.functions.push(f);
        Ok(())
    }
    fn frame_number(&mut self) -> Result<(i32, i32)> {
        let frame = self.lex.float().ok_or("state frame must be a number")? as i32;
        let value = self.literal();
        self.lex.fetch()?;
        Ok((frame, value.ofs))
    }
    fn state(&mut self) -> Result<()> {
        if self.lex.is("++") || self.lex.is("--") {
            let up = self.lex.is("++");
            self.lex.fetch()?;
            let weapon = self.lex.eat("(")?;
            if weapon {
                if !self.lex.keyword("w")? {
                    self.lex.require("W")?;
                }
                self.lex.require(")")?;
            }
            let (first, a) = self.frame_number()?;
            self.lex.require("..")?;
            let (last, b) = self.frame_number()?;
            if (up && first > last) || (!up && first < last) {
                return Err("bad frame order in state cycle".into());
            }
            self.lex.require("]")?;
            self.emit(if weapon { OP_CWSTATE } else { OP_CSTATE }, a, b);
        } else {
            let a = if self.lex.token == Token::Name {
                self.frame += 1;
                self.lex.ty = FLOAT;
                self.lex.numbers[0] = (self.frame as f32).to_bits() as i32;
                self.literal().ofs
            } else {
                let (frame, a) = self.frame_number()?;
                self.frame = frame;
                self.lex.eat(",")?;
                a
            };
            let name = self.lex.name()?;
            let next = self.define(&name, FUNCTION, None)?;
            self.lex.require("]")?;
            self.emit(OP_STATE, a, self.value(next).ofs);
        }
        Ok(())
    }
}
