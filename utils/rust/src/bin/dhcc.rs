// SPDX-License-Identifier: GPL-2.0-or-later
// HCode compiler from utils/dcc/hcc.c and qcc.h.
// Copyright (C) 1996-1997 Id Software, Inc.
// Copyright (C) 1997 Eric Hobbs <elhobbs@comcast.net>
// Copyright (C) 2005-2012 O.Sezer <sezero@users.sourceforge.net>
// Copyright (C) 2026 Hexenwail contributors.
#![forbid(unsafe_code)]

use hexen_tools::progs::*;
use hexen_tools::{atoi, fatal_bytes, open_error, parse, run};
use std::{collections::HashMap, fs, rc::Rc, time::Instant};

#[path = "dhcc/decl.rs"]
mod decl;
#[path = "dhcc/decompile.rs"]
mod decompile;
#[path = "dhcc/expr.rs"]
mod expr;
#[path = "dhcc/lex.rs"]
mod lex;
#[path = "dhcc/output.rs"]
mod output;
#[path = "dhcc/temps.rs"]
mod temps;

const HELP: &str = " Compiles progs.dat using progs.src in the current directory
 -noot            : Give every temporary a global of its own
 -src <directory> : Specify source directory
 -name <source>   : Specify the name of the .src file
 -version <n>     : Output progs as version n (either 6 or 7)
 -v6              : Output progs as version 6
 -v7              : Output progs as version 7
 -dcc (or -dec)   : decompile progs.dat in current directory
 -dcc -name <progsname> : specify name of progs to decompile
 -dcc -info : only print brief info about the progs and exit
 -dcc -fix : fixes mangled names during decompile
 -dcc -fields     : dumps all fielddefs to stdout
 -dcc -functions  : dumps all functions to stdout
 -dcc -globaldefs : dumps all globaldefs to stdout
 -dcc -prglobals  : dumps all pr_globals to stdout
 -dcc -statements : dumps all statements to stdout
 -dcc -strings    : dumps all pr_strings to stdout
 -dcc -asm <functionname> : decompile filename to the console
 -dcc -dump -asm <functionname> : same as above but will show
\t\tinstructions (opcodes and parms) as well";

const MAX_REGS: usize = 262144;
const MAX_STRINGS: usize = 1048576;
const MAX_GLOBALS: usize = 524288;
const MAX_FIELDS: usize = 2048;
const MAX_STATEMENTS: usize = 524288;
const MAX_FUNCTIONS: usize = 8192;
const MAX_FILES: usize = 2048;
const RESERVED: usize = 28;
const RETURN: i32 = 1;
const PARM0: i32 = 4;
const IMMEDIATE: &str = "I+";

// Primitive type IDs equal their VM codes. Function, field and pointer
// signatures are interned so compatibility is also an ID comparison.
type TypeId = i32;
const VOID: TypeId = 0;
const STRING: TypeId = 1;
const FLOAT: TypeId = 2;
const VECTOR: TypeId = 3;
const ENTITY: TypeId = 4;
const FIELD: TypeId = 5;
const FUNCTION: TypeId = 6;
const POINTER: TypeId = 7;
// Synthetic components of a .vector have a distinct type in dhcc.
const FLOAT_FIELD: TypeId = 8;

fn width(kind: i32) -> usize {
    if kind == VECTOR {
        3
    } else {
        1
    }
}

#[derive(Default, Clone, Copy, PartialEq, Eq)]
struct Type {
    kind: i32,
    aux: TypeId,
    count: i32,
    params: [TypeId; 8],
}

struct Symbol {
    name: Rc<str>,
    ty: TypeId,
    ofs: i32,
    local: bool,
    initialized: bool,
    alias: bool,
}

type Id = usize;

#[derive(Default)]
struct Compiler {
    program: Program,
    strings: HashMap<Box<[u8]>, i32>,
    types: Vec<Type>,
    symbols: Vec<Symbol>,
    globals: HashMap<Rc<str>, Id>,
    locals: HashMap<Rc<str>, Id>,
    by_ofs: Vec<Option<Id>>,
    lines: Vec<usize>,
    scope: Option<Id>,
    file: i32,
    param_names: [Rc<str>; 8],
    local_end: usize,
    return_type: TypeId,
    lex: lex::Lexer,
    temps: temps::Temps,
    precache: [Vec<(u8, i32)>; 3],
}

impl Compiler {
    fn new(share: bool) -> Self {
        let mut c = Self::default();
        c.program.strings.push(0);
        c.program.statements.push(Statement::default());
        c.lines.push(0);
        c.program.functions.push(Function::default());
        c.program.globaldefs.push(Def::default());
        c.program.fielddefs.push(Def::default());
        c.reserve(RESERVED);
        c.types.extend((VOID..=POINTER).map(|kind| Type {
            kind,
            ..Type::default()
        }));
        c.types.push(Type {
            kind: FIELD,
            aux: FLOAT,
            ..Type::default()
        });
        c.temps.share = share;
        c
    }

    // An array declaration can reuse vector components that already
    // existed. Until allocated, the remaining words read as zero.
    fn global_float(&self, ofs: usize) -> f32 {
        f32::from_bits(self.program.globals.get(ofs).copied().unwrap_or(0) as u32)
    }

    fn intern(&mut self, text: &[u8]) -> i32 {
        if text.is_empty() {
            return 0;
        }
        if let Some(&ofs) = self.strings.get(text) {
            return ofs;
        }
        let bytes = &mut self.program.strings;
        if text.len() >= MAX_STRINGS - bytes.len() {
            fatal_bytes(&[format!("string heap exceeds {MAX_STRINGS} bytes").as_bytes()]);
        }
        let ofs = bytes.len() as i32;
        bytes.extend_from_slice(text);
        bytes.push(0);
        self.strings.insert(text.into(), ofs);
        ofs
    }

    fn reserve(&mut self, words: usize) -> i32 {
        let start = self.program.globals.len();
        if words > MAX_REGS - start {
            fatal_bytes(&[format!("too many global registers (maximum {MAX_REGS})").as_bytes()]);
        }
        self.program.globals.resize(start + words, 0);
        self.by_ofs.resize(start + words, None);
        start as i32
    }

    fn ty(&self, id: TypeId) -> Type {
        self.types[id as usize]
    }
    fn kind(&self, id: TypeId) -> i32 {
        self.types[id as usize].kind
    }
    fn type_id(&mut self, ty: Type) -> TypeId {
        // The original signature list starts with void(), not the synthetic
        // component type. Variadic prototypes never match fixed parameters.
        if ty == self.ty(FUNCTION) {
            return FUNCTION;
        }
        if ty.count >= 0 {
            if let Some(i) = self
                .types
                .iter()
                .enumerate()
                .skip(FLOAT_FIELD as usize + 1)
                .find_map(|(i, t)| (*t == ty).then_some(i))
            {
                return i as TypeId;
            }
        }
        let id = self.types.len() as TypeId;
        self.types.push(ty);
        id
    }
}

fn load(path: &str) -> Result<Vec<u8>, String> {
    fs::read(path).map_err(|e| open_error(path, &e))
}

fn driver() -> Result<(), String> {
    let args: Vec<_> = std::env::args().collect();
    let flag = |name: &str| {
        args.iter()
            .enumerate()
            .skip(1)
            .find_map(|(i, arg)| arg.eq_ignore_ascii_case(name).then_some(i))
    };
    let has = |name| flag(name).is_some();
    if ["-?", "-h", "-help", "--help"].into_iter().any(has) {
        println!("{HELP}");
        return Ok(());
    }
    if has("-dcc") || has("-dec") {
        return decompile::run(&args);
    }
    let start = Instant::now();
    let mut version = -1;
    if let Some(i) = flag("-version") {
        version = atoi(args.get(i + 1).ok_or("No num specified for -version")?);
        if !matches!(version, 6 | 7) {
            return Err("Version must be either 6 or 7".into());
        }
    }
    if has("-v6") {
        version = 6;
    }
    if has("-v7") {
        version = 7;
    }
    let mut dir = String::new();
    if let Some(i) = flag("-src") {
        dir.push_str(
            args.get(i + 1)
                .ok_or("No source dirname specified with -src")?,
        );
        if !dir.is_empty() && !dir.ends_with(std::path::is_separator) {
            dir.push(std::path::MAIN_SEPARATOR);
        }
        println!("Source directory: {dir}");
    }
    let name = if let Some(i) = flag("-name") {
        let name = args
            .get(i + 1)
            .ok_or("No input filename specified with -name")?;
        println!("Input file: {name}");
        name.as_str()
    } else {
        "progs.src"
    };
    let list = load(&format!("{dir}{name}"))?;
    let mut input = list.as_slice();
    let out = parse(&mut input)?.ok_or("No destination filename. dhcc -help for info.")?;
    let dest = format!("{dir}{}", String::from_utf8_lossy(out));
    println!("outputfile: {dest}");
    let mut compiler = Compiler::new(!has("-noot"));
    while let Some(file) = parse(&mut input)? {
        let name = String::from_utf8_lossy(file);
        println!("compiling {name}");
        let source = load(&format!("{dir}{name}"))?;
        if !compiler.compile_file(file, source) {
            std::process::exit(1);
        }
    }
    compiler.place_pool()?;
    let mut errors = false;
    for sym in &compiler.symbols {
        if compiler.kind(sym.ty) == FUNCTION && !sym.local && !sym.initialized {
            println!("function '{}' was not defined", sym.name);
            errors = true;
        }
    }
    if errors {
        return Err("compilation errors".into());
    }
    if let Some(i) = flag("-asm") {
        for name in args[i + 1..].iter().take_while(|arg| !arg.starts_with('-')) {
            compiler.print_function(name)?;
        }
    }
    compiler.write_outputs(&dir, &dest, version)?;
    println!("\n{} seconds elapsed.", start.elapsed().as_secs());
    Ok(())
}

fn main() {
    run(driver);
}
