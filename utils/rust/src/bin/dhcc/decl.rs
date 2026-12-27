// SPDX-License-Identifier: GPL-2.0-or-later
// Declarations and function bodies from utils/dcc/{pr_comp,pr_lex}.c.
// Copyright (C) 1996-1997 Id Software, Inc.
// Copyright (C) 1997 Eric Hobbs <elhobbs@comcast.net>
// Copyright (C) 2005-2012 O.Sezer <sezero@users.sourceforge.net>
// Copyright (C) 2026 Hexenwail contributors.

use super::*;

impl Compiler {
    pub(super) fn compile_file(&mut self, name: &[u8], source: Vec<u8>) -> bool {
        self.file = self.intern(name);
        self.lex.start(source);
        let mut errors = 0;
        let mut result = self.lex.next();
        loop {
            if let Err(msg) = result {
                println!(
                    "{}({}) : {msg}",
                    String::from_utf8_lossy(name),
                    self.lex.line
                );
                errors += 1;
                if errors > 10 {
                    return false;
                }
                result = self.lex.recover();
                continue;
            }
            if self.lex.eof() {
                return errors == 0;
            }
            self.scope = None;
            self.locals.clear();
            result = self.declarations();
        }
    }

    fn parse_type(&mut self, depth: usize) -> Result<TypeId, String> {
        if depth > 512 {
            return Err("type nesting too deep".into());
        }
        if self.lex.check(".")? {
            let aux = self.parse_type(depth + 1)?;
            return Ok(self.type_id(Type {
                kind: FIELD,
                aux,
                ..Type::default()
            }));
        }
        let aux = match self.lex.text() {
            "float" => FLOAT,
            "vector" => VECTOR,
            "entity" => ENTITY,
            "string" => STRING,
            "void" => VOID,
            name => return Err(format!("\"{name}\" is not a type")),
        };
        self.lex.next()?;
        if !self.lex.check("(")? {
            return Ok(aux);
        }
        let mut ty = Type {
            kind: FUNCTION,
            aux,
            ..Type::default()
        };
        if !self.lex.check(")")? {
            if self.lex.check("...")? {
                ty.count = -1;
            } else {
                loop {
                    let i = ty.count as usize;
                    if i == 8 {
                        return Err("more than 8 parameters".into());
                    }
                    ty.params[i] = self.parse_type(depth + 1)?;
                    self.param_names[i] = self.lex.name()?;
                    ty.count += 1;
                    if !self.lex.check(",")? {
                        break;
                    }
                }
            }
            self.lex.expect(")")?;
        }
        Ok(self.type_id(ty))
    }

    pub(super) fn lookup(&self, name: &str) -> Option<Id> {
        self.locals
            .get(name)
            .or_else(|| self.globals.get(name))
            .copied()
    }

    fn checked(&self, id: Id, ty: TypeId) -> Result<Id, String> {
        let old = &self.symbols[id];
        if old.ty != ty {
            return Err(format!("Type mismatch on redeclaration of {}", old.name));
        }
        Ok(id)
    }

    fn add_symbol(&mut self, name: Rc<str>, ty: TypeId, local: bool, ofs: i32, alias: bool) -> Id {
        let id = self.symbols.len();
        if local {
            self.locals.insert(name.clone(), id);
        } else {
            self.globals.insert(name.clone(), id);
        }
        self.symbols.push(Symbol {
            name,
            ty,
            ofs,
            local,
            initialized: false,
            alias,
        });
        if !alias {
            self.by_ofs[ofs as usize] = Some(id);
        }
        id
    }

    fn component(&self, ty: TypeId) -> Option<TypeId> {
        match self.kind(ty) {
            VECTOR => Some(FLOAT),
            FIELD if self.ty(ty).aux == VECTOR => Some(FLOAT_FIELD),
            _ => None,
        }
    }

    fn define(
        &mut self,
        name: Rc<str>,
        ty: TypeId,
        local: bool,
        array: Option<usize>,
    ) -> Result<Id, String> {
        let kind = self.kind(ty);
        let hide_global = local && kind == FIELD && array.is_none();
        let existing = if !local {
            self.globals.get(&name).copied()
        } else if hide_global {
            self.locals.get(&name).copied()
        } else {
            self.lookup(&name)
        };
        if let Some(id) = existing {
            return self.checked(id, ty);
        }
        if hide_global
            && self.ty(ty).aux == VECTOR
            && self.globals.contains_key(format!("{name}_x").as_str())
        {
            return Err(format!("'{name}' : a .vector parameter or local cannot share its name with {name}_x, whose components would still name the global"));
        }
        let count = array.unwrap_or(1);
        let parts = self.component(ty).filter(|_| count == 1 && !hide_global);
        if parts.is_some() && array.is_none() {
            for axis in ['x', 'y', 'z'] {
                let element = format!("{name}_{axis}");
                if self.lookup(&element).is_some() {
                    return Err(format!("'{name}' : {element} is already declared, so the vector's components would not be its own"));
                }
            }
        }
        // Arrays of two or more elements have a preceding upper-bound word.
        if count > 1 {
            let bound = self.reserve(1);
            self.program.globals[bound as usize] = count as i32 - 1;
        }
        let ofs = self.reserve(count * width(kind));
        let id = self.add_symbol(name.clone(), ty, local, ofs, false);
        if kind == FIELD && !local {
            self.program.globals[ofs as usize] = self.program.entityfields;
            if parts.is_none() {
                self.program.entityfields += (count * width(self.ty(ty).aux)) as i32;
            }
        }
        if let Some(part) = parts {
            let mut next = ofs;
            for axis in ['x', 'y', 'z'] {
                let element: Rc<str> = format!("{name}_{axis}").into();
                if part == FLOAT_FIELD {
                    self.define(element, part, false, None)?;
                } else if let Some(old) = self.lookup(&element) {
                    self.checked(old, part)?;
                } else {
                    self.add_symbol(element, part, local, next, false);
                    next += 1;
                }
            }
            // Unlike ordinary vectors, vector[1] permits a pre-existing
            // component. Only newly allocated components consume words.
            if part == FLOAT && next < ofs + 3 {
                self.program.globals.truncate(next as usize);
                self.by_ofs.truncate(next as usize);
            }
        }
        Ok(id)
    }

    fn alias(&mut self, name: Rc<str>, ty: TypeId) -> Result<(), String> {
        let local = self.scope.is_some();
        let part = self.component(ty);
        let check = |s: &str| {
            if self
                .lookup(s)
                .is_some_and(|id| self.symbols[id].local == local)
            {
                Err(format!("{s} redeclared"))
            } else {
                Ok(())
            }
        };
        check(&name)?;
        if part.is_some() {
            for axis in ['x', 'y', 'z'] {
                check(&format!("{name}_{axis}"))?;
            }
        }
        let other = self.lex.name()?;
        let missing = |s: &str| format!("can not alias {name} to {other}: {s} is undeclared");
        let target = self.lookup(&other).ok_or_else(|| missing(&other))?;
        self.checked(target, ty)?;
        self.add_symbol(name.clone(), ty, local, self.symbols[target].ofs, true);
        if let Some(part) = part {
            for axis in ['x', 'y', 'z'] {
                let element = format!("{other}_{axis}");
                let target = self.lookup(&element).ok_or_else(|| missing(&element))?;
                self.checked(target, part)?;
                self.add_symbol(
                    format!("{name}_{axis}").into(),
                    part,
                    local,
                    self.symbols[target].ofs,
                    true,
                );
            }
        }
        Ok(())
    }

    fn warn_global(&self, id: Id, what: &str) {
        let name = &self.symbols[id].name;
        println!("{}({}) : warning : {what} '{name}' of {} is the global {name}, not a {what} of its own",
            String::from_utf8_lossy(self.program.string(self.file)), self.lex.line, self.symbols[self.scope.unwrap()].name);
    }

    fn literal_words(&mut self) -> [i32; 3] {
        if self.lex.literal == STRING {
            let text = std::mem::take(&mut self.lex.string);
            self.lex.words[0] = self.intern(&text);
            self.lex.string = text;
        }
        self.lex.words
    }

    pub(super) fn immediate(&mut self) -> Result<Id, String> {
        let ty = self.lex.literal;
        let size = width(ty);
        let words = self.literal_words();
        // Floats and vectors can share named initializers; a named string
        // can be reassigned and must never stand in for a string literal.
        let found = self.symbols.iter().position(|sym| {
            if sym.ty != ty || !sym.initialized {
                return false;
            }
            let ofs = sym.ofs as usize;
            if ty == STRING {
                return &*sym.name == IMMEDIATE && self.program.globals[ofs] == words[0];
            }
            (0..size).all(|i| self.global_float(ofs + i) == f32::from_bits(words[i] as u32))
        });
        let id = found.unwrap_or_else(|| {
            let ofs = self.reserve(size);
            let id = self.add_symbol(IMMEDIATE.into(), ty, false, ofs, false);
            self.symbols[id].initialized = true;
            self.program.globals[ofs as usize..][..size].copy_from_slice(&words[..size]);
            id
        });
        self.lex.next()?;
        Ok(id)
    }

    fn array(&mut self, name: Rc<str>, ty: TypeId) -> Result<(), String> {
        let local = self.scope.is_some();
        if local && self.kind(ty) == FIELD {
            return Err("Field arrays must be global".into());
        }
        if !self.lex.immediate()
            || self.lex.literal != FLOAT
            || !(1.0..=MAX_REGS as f32).contains(&self.lex.float())
        {
            return Err(format!("bad array size for {name}"));
        }
        let count = self.lex.float() as usize;
        self.lex.next()?;
        let id = self.define(name.clone(), ty, local, Some(count))?;
        self.symbols[id].initialized = true;
        self.lex.expect("]")?;
        if !self.lex.check("=")? {
            return Ok(());
        }
        println!("initializing array");
        let mut ofs = self.symbols[id].ofs as usize;
        let size = width(self.kind(ty));
        if count > (self.program.globals.len() - ofs) / size {
            return Err("array initializer exceeds allocated globals".into());
        }
        self.lex.expect("{")?;
        let mut i = 0;
        while i < count {
            self.lex.next()?;
            if self.lex.literal != self.kind(ty) {
                return Err(format!("Type mismatch on redeclaration of {name}"));
            }
            let words = self.literal_words();
            self.program.globals[ofs..ofs + size].copy_from_slice(&words[..size]);
            ofs += size;
            if !self.lex.check(",")? {
                break;
            }
            if self.lex.check("}")? {
                return Ok(());
            }
            i += 1;
        }
        self.lex.expect("}")?;
        println!("successfully read in {} array values", i + 1);
        Ok(())
    }

    pub(super) fn declarations(&mut self) -> Result<(), String> {
        let ty = self.parse_type(0)?;
        let local = self.scope.is_some();
        if local && self.kind(ty) == FUNCTION {
            return Err("Functions must be global".into());
        }
        loop {
            let name = self.lex.name()?;
            if self.lex.check("alias")? {
                self.alias(name, ty)?;
                break;
            }
            if self.lex.check("[")? {
                self.array(name, ty)?;
                break;
            }
            let id = self.define(name.clone(), ty, local, None)?;
            let sym = &self.symbols[id];
            if sym.alias && sym.local == local {
                return Err(format!("{name} redeclared: it is an alias"));
            }
            if local && !sym.local {
                self.warn_global(id, "local");
            }
            if self.lex.check("=")? {
                if sym.initialized {
                    return Err(format!("{name} redeclared"));
                }
                if self.kind(ty) == FUNCTION {
                    self.function(id)?;
                } else {
                    if self.lex.literal != ty {
                        return Err(format!("wrong immediate type for {name}"));
                    }
                    let ofs = sym.ofs as usize;
                    self.symbols[id].initialized = true;
                    let words = self.literal_words();
                    self.lex.next()?;
                    self.program.globals[ofs..ofs + width(ty)].copy_from_slice(&words[..width(ty)]);
                }
            }
            if !self.lex.check(",")? {
                break;
            }
        }
        self.lex.expect(";")
    }

    fn function(&mut self, id: Id) -> Result<(), String> {
        let start = self.program.globals.len();
        self.local_end = start;
        self.scope = Some(id);
        self.temps.begin();
        let ty = self.ty(self.symbols[id].ty);
        let mut f = Function {
            parm_start: start as i32,
            s_file: self.file,
            numparms: ty.count,
            ..Function::default()
        };
        let n = ty.count.max(0) as usize;
        for i in 0..n {
            f.parm_size[i] = width(self.kind(ty.params[i])) as u8;
        }
        if self.lex.check("#")? {
            let num = self.lex.float();
            if !self.lex.immediate()
                || self.lex.literal != FLOAT
                || num.fract() != 0.0
                || num < 1.0
                || num >= 2147483648.0
            {
                return Err("Bad builtin immediate".into());
            }
            f.first_statement = -(num as i32);
            self.lex.next()?;
        } else {
            let first_symbol = self.symbols.len();
            let mut previous = 0;
            for i in 0..n {
                let param = self.define(self.param_names[i].clone(), ty.params[i], true, None)?;
                let ofs = if self.symbols[param].local {
                    self.symbols[param].ofs
                } else {
                    self.warn_global(param, "parameter");
                    self.reserve(f.parm_size[i] as usize)
                };
                if ofs < previous {
                    fatal_bytes(&[b"bad parm order"]);
                }
                previous = ofs;
            }
            let first = self.program.statements.len();
            f.first_statement = first as i32;
            if self.lex.check("[")? {
                if !self.lex.immediate() || self.lex.literal != FLOAT {
                    return Err("state frame must be a number".into());
                }
                let frame = self.immediate()?;
                self.lex.expect(",")?;
                let name = self.lex.name()?;
                let think = self.define(name, FUNCTION, false, None)?;
                self.lex.expect("]")?;
                self.emit(
                    OP_STATE,
                    self.symbols[frame].ofs,
                    self.symbols[think].ofs,
                    0,
                );
            }
            self.lex.expect("{")?;
            while !self.lex.check("}")? {
                self.statement(0)?;
            }
            self.emit(OP_DONE, 0, 0, 0);
            self.layout(first, start, first_symbol, &f.parm_size[..n]);
        }
        self.scope = None;
        self.locals.clear();
        if self.program.functions.len() >= MAX_FUNCTIONS {
            fatal_bytes(&[b"too many functions (maximum 8191)"]);
        }
        self.symbols[id].initialized = true;
        self.program.globals[self.symbols[id].ofs as usize] = self.program.functions.len() as i32;
        f.locals = (self.local_end - start) as i32;
        f.s_name = self.intern(self.symbols[id].name.clone().as_bytes());
        self.program.functions.push(f);
        Ok(())
    }
}
