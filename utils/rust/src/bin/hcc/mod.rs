// SPDX-License-Identifier: GPL-2.0-or-later
// HexenC compiler, from utils/hcc.
// Copyright (C) 1996-1997 Id Software, Inc.
// Copyright (C) 1997-1998 Raven Software Corp.
// Copyright (C) 2005-2012 O.Sezer <sezero@users.sourceforge.net>
// Copyright (C) 2026 Hexenwail contributors.
#![forbid(unsafe_code)]

use hexen_tools::progs::*;
use hexen_tools::{atoi, crc16, fatal_bytes, open_error, parse, run};
use std::collections::HashMap;
use std::ffi::{OsStr, OsString};
use std::fs;
use std::io::Write;
use std::time::Instant;

use crate::{FROZEN_HW, JS_RELEASE};
mod codegen;
mod decl;
mod expr;
mod lex;
mod output;
mod stmt;
use lex::{Lexer, Token};
type Result<T, E = String> = std::result::Result<T, E>;

const RESERVED: usize = 28;
const MAX_REGS: usize = 262144;
const MAX_STATEMENTS: usize = 524288;
const MAX_GLOBALS: usize = 524288;
const MAX_FIELDS: usize = 2048;
const MAX_FUNCTIONS: usize = 8192;
const MAX_STRINGS: usize = 1048576;
const MAX_FILES: usize = 2048;
const IMMEDIATE: &str = "I+";

// The first eight type IDs double as the VM type numbers. Field and
// function signatures are interned so arguments can compare exact types.
type Ty = usize;
const VOID: Ty = 0;
const STRING: Ty = 1;
const FLOAT: Ty = 2;
const VECTOR: Ty = 3;
const ENTITY: Ty = 4;
const FIELD: Ty = 5;
const FUNCTION: Ty = 6;
const POINTER: Ty = 7;
const UNION: Ty = 8;
const FLOAT_FIELD: Ty = 9;

#[derive(Clone, Copy, PartialEq, Eq)]
struct Type {
    kind: Ty,
    aux: Ty,
    count: i32,
    params: [Ty; 8],
}
impl Type {
    fn new(kind: Ty, aux: Ty) -> Self {
        Self {
            kind,
            aux,
            count: 0,
            params: [VOID; 8],
        }
    }
}
fn size(kind: Ty) -> usize {
    if kind == VECTOR {
        3
    } else {
        1
    }
}

struct Symbol {
    name: Box<str>,
    ty: Ty,
    ofs: usize,
    scope: Option<usize>,
    initialized: bool,
    referenced: bool,
    parent: Option<usize>,
}

// Expressions carry the type at the point of evaluation. In particular,
// the next call changes the VM's return register but not this snapshot.
#[derive(Default, Clone, Copy)]
struct Value {
    ty: Ty,
    ofs: i32,
    symbol: Option<usize>,
    assigned: bool,
}
impl Value {
    fn new(ty: Ty, ofs: i32) -> Self {
        Self {
            ty,
            ofs,
            ..Self::default()
        }
    }
    fn returned(ty: Ty) -> Self {
        Self::new(ty, 1)
    }
}

struct Options {
    strings: bool,
    names: bool,
    immediates: bool,
    share: bool,
    aliases: bool,
    warnings: bool,
    unreferenced: bool,
    precache_file: bool,
    save_strings: bool,
    quiet: bool,
}

struct Compiler {
    opt: Options,
    program: Program,
    lex: Lexer,
    file: i32,
    frame: i32,
    scope: Option<usize>,
    types: Vec<Type>,
    params: [String; 8],
    symbols: Vec<Symbol>,
    buckets: Vec<Vec<usize>>,
    constants: HashMap<(Ty, [i32; 3]), usize>,
    strings: HashMap<Vec<u8>, i32>,
    global_symbols: Vec<Option<usize>>,
    lines: Vec<usize>,
    aliases: Vec<(i32, usize, usize)>,
    precache: [Vec<(u8, Vec<u8>)>; 3],
    return_ty: Ty,
    returned: bool,
    locals_end: usize,
    temps: Vec<(usize, usize)>,
    segment_start: usize,
    live_targets: Vec<bool>,
    pool_size: usize,
    pooled: usize,
    own: usize,
}

impl Compiler {
    fn new(opt: Options) -> Self {
        let mut types: Vec<_> = (VOID..=POINTER).map(|k| Type::new(k, VOID)).collect();
        types.push(Type::new(VOID, VOID));
        types.push(Type::new(FIELD, FLOAT));
        Self {
            opt,
            program: Program {
                strings: vec![0],
                statements: vec![Statement::default()],
                functions: vec![Function::default()],
                globaldefs: vec![Def::default()],
                fielddefs: vec![Def::default()],
                globals: vec![0; RESERVED],
                ..Program::default()
            },
            lex: Lexer::default(),
            file: 0,
            frame: -1,
            scope: None,
            types,
            params: Default::default(),
            symbols: Vec::new(),
            buckets: vec![Vec::new(); 9973],
            constants: HashMap::new(),
            strings: HashMap::new(),
            global_symbols: vec![None; RESERVED],
            lines: vec![0],
            aliases: Vec::new(),
            precache: Default::default(),
            return_ty: VOID,
            returned: false,
            locals_end: 0,
            temps: Vec::new(),
            segment_start: 0,
            live_targets: Vec::new(),
            pool_size: 0,
            pooled: 0,
            own: 0,
        }
    }
    fn kind(&self, ty: Ty) -> Ty {
        self.types[ty].kind
    }
    fn words(&self, ty: Ty) -> usize {
        size(self.kind(ty))
    }
    fn value(&self, id: usize) -> Value {
        let s = &self.symbols[id];
        Value {
            ty: s.ty,
            ofs: s.ofs as i32,
            symbol: Some(id),
            assigned: false,
        }
    }
    fn pc(&self) -> usize {
        self.program.statements.len()
    }
    fn alloc(&mut self, n: usize, def: Option<usize>) -> usize {
        let start = self.program.globals.len();
        if start + n > MAX_REGS {
            fatal_bytes(&[b"too many global registers (maximum 262144)"]);
        }
        self.program.globals.resize(start + n, 0);
        self.global_symbols.resize(start + n, def);
        start
    }
    fn copy_string(&mut self, s: &[u8]) -> i32 {
        copy_string(
            &mut self.program.strings,
            &mut self.strings,
            self.opt.strings,
            s,
        )
    }
    fn warn(&self, warning: std::fmt::Arguments<'_>) {
        if self.opt.warnings {
            let _ = std::io::stdout().write_all(self.program.string(self.file));
            println!("({}) : warning : {warning}", self.lex.line);
        }
    }
    fn compile(&mut self, source: Vec<u8>, name: &[u8]) {
        self.file = self.copy_string(name);
        self.frame = -1;
        self.lex.new_file(source);
        let mut errors = 0;
        let mut result = self.lex.fetch();
        loop {
            if let Err(message) = result {
                let _ = std::io::stdout().write_all(name);
                println!("({}) : {message}", self.lex.line);
                errors += 1;
                if errors >= 10 {
                    println!("stopped at {errors} errors");
                    std::process::exit(1);
                }
                result = self.lex.recover();
                continue;
            }
            if self.lex.token == Token::Eof {
                break;
            }
            self.scope = None;
            result = self.declarations();
        }
        if errors != 0 {
            std::process::exit(1);
        }
    }
    fn finish(&mut self) -> Result<()> {
        self.place_pool()?;
        let mut errors = false;
        let mut globals_done = false;
        for s in &self.symbols {
            if &*s.name == "end_sys_globals" {
                globals_done = true;
            }
            if self.kind(s.ty) == FUNCTION && s.scope.is_none() {
                if !s.initialized {
                    println!("function '{}' was not defined", s.name);
                    errors = true;
                }
                if self.opt.unreferenced && !s.referenced && globals_done {
                    println!("unreferenced function '{}'", s.name);
                }
            }
        }
        if errors {
            Err("compilation errors".into())
        } else {
            Ok(())
        }
    }
}

fn copy_string(
    heap: &mut Vec<u8>,
    intern: &mut HashMap<Vec<u8>, i32>,
    optimize: bool,
    s: &[u8],
) -> i32 {
    if optimize {
        if s.is_empty() {
            return 0;
        }
        if let Some(&ofs) = intern.get(s) {
            return ofs;
        }
    }
    if heap.len() + s.len() >= MAX_STRINGS {
        fatal_bytes(&[b"string heap exceeds 1048576 bytes"]);
    }
    let ofs = heap.len() as i32;
    heap.extend_from_slice(s);
    heap.push(0);
    if optimize {
        intern.insert(s.to_vec(), ofs);
    }
    ofs
}

const HELP: &str = " -oi              : Optimize Immediates
 -on              : Optimize Name Table
 -os              : Optimize String Heap
 -noot            : Give every temporary a global of its own
 -dumpaliases <f> : List literals -oi gave a named global to file f
 -quiet           : Quiet mode
 -fileinfo        : Show object sizes per file
 -pf              : precache_file() calls go into progs (old HCC compat)
 -sc              : STR_ constants can be saved globals (old HCC compat)
 -old             : Combined -pf and -sc (as above) for old HCC behavior
 -src <directory> : Specify source directory
 -name <source>   : Specify the name of the .src file
 -version <n>     : Output progs as version n (either 6 or 7)
 -v6              : Output progs as version 6
 -v7              : Output progs as version 7";

#[cfg(unix)]
fn native(bytes: &[u8]) -> Result<&OsStr> {
    use std::os::unix::ffi::OsStrExt;
    Ok(OsStr::from_bytes(bytes))
}
#[cfg(not(unix))]
fn native(bytes: &[u8]) -> Result<&OsStr> {
    std::str::from_utf8(bytes)
        .map(OsStr::new)
        .map_err(|e| e.to_string())
}

fn show_path(label: &str, name: &OsStr) {
    let mut stdout = std::io::stdout().lock();
    let _ = stdout.write_all(label.as_bytes());
    let _ = stdout.write_all(name.as_encoded_bytes());
    let _ = stdout.write_all(b"\n");
}

fn load(path: &OsStr) -> Result<Vec<u8>> {
    fs::read(path).map_err(|e| open_error(path, &e))
}
pub(crate) fn main() {
    run(driver)
}
fn driver() -> Result<()> {
    let args: Vec<_> = std::env::args_os().skip(1).collect();
    let find = |flag: &str| {
        args.iter()
            .position(|s| s.as_encoded_bytes().eq_ignore_ascii_case(flag.as_bytes()))
    };
    let has = |flag: &str| find(flag).is_some();
    let argument = |flag: &str, missing: &str| {
        find(flag)
            .map(|i| {
                args.get(i + 1)
                    .map(OsString::as_os_str)
                    .ok_or_else(|| missing.to_owned())
            })
            .transpose()
    };
    if ["-?", "-h", "-help", "--help"].into_iter().any(has) {
        if JS_RELEASE {
            println!("Rust jsHexen2 release comparison: [-name manifest] [-quiet] [-oi] [-on]");
        } else {
            println!("{HELP}");
        }
        return Ok(());
    }
    if JS_RELEASE {
        let mut options = args.iter();
        while let Some(option) = options.next() {
            match option.as_encoded_bytes() {
                b"-name" => { options.next(); }
                b"-quiet" | b"-oi" | b"-on" => {}
                _ => return Err("Unsupported jsHexen2 release option".into()),
            }
        }
    }
    let time = Instant::now();
    let mut version = -1;
    if let Some(n) = argument("-version", "No num specified for -version")? {
        version = atoi(n.as_encoded_bytes());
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
    let mut dir = OsString::new();
    if let Some(path) = argument("-src", "No source dirname specified with -src")? {
        dir.push(path);
        if dir
            .as_encoded_bytes()
            .last()
            .is_some_and(|&b| !std::path::is_separator(b as char))
        {
            dir.push(std::path::MAIN_SEPARATOR_STR);
        }
        show_path("Source directory: ", &dir);
    }
    let manifest = if let Some(name) = argument("-name", "No input filename specified with -name")?
    {
        show_path("Input file: ", name);
        name
    } else {
        OsStr::new("progs.src")
    };
    // HCC prefixes even absolute-looking names with -src.
    let relative = |name: &OsStr| {
        let mut path = dir.clone();
        path.push(name);
        path
    };
    let data = load(&relative(manifest))?;
    let mut input = data.as_slice();
    let dest = parse(&mut input)?.ok_or("No destination filename. hcc -help for info.")?;
    let dest = relative(native(dest)?);
    let aliases = argument("-dumpaliases", "-dumpaliases needs a file name")?;
    let mut c = Compiler::new(Options {
        strings: has("-os"),
        names: has("-on"),
        immediates: has("-oi"),
        share: !has("-noot"),
        aliases: aliases.is_some(),
        warnings: !has("-nowarnings"),
        unreferenced: has("-urfunc"),
        precache_file: has("-pf") || has("-old"),
        save_strings: has("-sc") || has("-old"),
        quiet: has("-quiet"),
    });
    let info = has("-fileinfo") && !c.opt.quiet;
    while let Some(name) = parse(&mut input)? {
        let path = native(name)?;
        if !c.opt.quiet {
            show_path("compiling ", path);
        }
        let old = c.counts();
        c.compile(load(&relative(path))?, name);
        if info {
            c.file_info(old);
        }
    }
    c.finish()?;
    if let Some(i) = find("-asm") {
        for name in args[i + 1..]
            .iter()
            .take_while(|s| !s.as_encoded_bytes().starts_with(b"-"))
        {
            c.assembly(&name.to_string_lossy())?;
        }
    }
    if let Some(path) = aliases {
        c.write_aliases(path)?;
    }
    c.progdefs(&relative(OsStr::new("progdefs.h")))?;
    c.write_data(&dest, version)?;
    c.write_files(&relative(OsStr::new("files.dat")))?;
    println!("\n{} seconds elapsed.", time.elapsed().as_secs());
    Ok(())
}
