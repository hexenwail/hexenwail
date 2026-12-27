// SPDX-License-Identifier: GPL-2.0-or-later
// Eric Hobbs' HCode decompiler, from utils/dcc/dcc.c.
// Copyright (C) 1996-1997 Id Software, Inc.
// Copyright (C) 1997 Eric Hobbs <elhobbs@comcast.net>
// Copyright (C) 2005-2012 O.Sezer <sezero@users.sourceforge.net>
// Copyright (C) 2026 Hexenwail contributors.

#[path = "decompile/declarations.rs"]
mod declarations;
#[path = "decompile/statements.rs"]
mod statements;
#[path = "decompile/types.rs"]
mod types;

use hexen_tools::progs::*;
use hexen_tools::{atoi, open_error, os_error};
use std::borrow::Cow;
use std::collections::{HashMap, HashSet};
use std::fs::{self, File, OpenOptions};
use std::io::{self, BufWriter, Error, Write};
use std::path::Path;
use std::time::Instant;

const VOID: u16 = 0;
const STRING: u16 = 1;
const FLOAT: u16 = 2;
const VECTOR: u16 = 3;
const ENTITY: u16 = 4;
const FIELD: u16 = 5;
const FUNCTION: u16 = 6;
const POINTER: u16 = 7;
const SAVEGLOBAL: u16 = 1 << 15;
const IMMEDIATE: &[u8] = b"I+";
const RETURN: i32 = 1;
const PARM0: i32 = 4;
const TYPE_NAMES: [&[u8]; 8] = [
    b"void",
    b"string",
    b"float",
    b"vector",
    b"entity",
    b"ev_field",
    b"void()",
    b"ev_pointer",
];

fn parms(f: &Function) -> &[u8] {
    &f.parm_size[..f.numparms.clamp(0, 8) as usize]
}

fn put(out: &mut dyn Write, parts: &[&[u8]]) -> io::Result<()> {
    for part in parts {
        out.write_all(part)?;
    }
    Ok(())
}

struct TextFile(File);

impl Write for TextFile {
    fn write(&mut self, bytes: &[u8]) -> io::Result<usize> {
        self.0.write_all(&hexen_tools::text_bytes(bytes))?;
        Ok(bytes.len())
    }

    fn flush(&mut self) -> io::Result<()> {
        self.0.flush()
    }
}

// Status messages and generated source interleave on stdout in -asm mode.
struct Output {
    log: BufWriter<io::StdoutLock<'static>>,
    file: Option<BufWriter<TextFile>>,
}

impl Output {
    fn source(&mut self) -> &mut dyn Write {
        match &mut self.file {
            Some(file) => file,
            None => &mut self.log,
        }
    }
}

pub fn run(args: &[String]) -> Result<(), String> {
    let start = Instant::now();
    let option = |flag: &str| {
        args.iter()
            .enumerate()
            .skip(1)
            .find(|(_, s)| s.eq_ignore_ascii_case(flag))
            .map(|(i, _)| &args[i + 1..])
    };
    let name = match option("-name") {
        Some([]) => return Err("No input filename specified with -name".into()),
        Some([name, ..]) => name.as_str(),
        None => "progs.dat",
    };
    let data = fs::read(name).map_err(|e| open_error(name, &e))?;
    // -info prints the raw header even for versions DCC cannot decode.
    let word = |i: usize| -> i32 {
        let mut bytes = [0; 4];
        for (dst, src) in bytes.iter_mut().zip(data.iter().skip(4 * i)) {
            *dst = *src;
        }
        i32::from_le_bytes(bytes)
    };
    let version = word(0);
    println!("read data from {name}:");
    println!(
        "{:10} bytes, version {version}, crc: {}",
        data.len(),
        word(1)
    );
    for (index, label) in [
        (11, "strofs"),
        (3, "numstatements"),
        (9, "numfunctions"),
        (5, "numglobaldefs"),
        (7, "numfielddefs"),
        (13, "numpr_globals"),
    ] {
        println!("{:10} {label}", word(index));
    }
    println!("----------------------------------------");
    if option("-info").is_some() {
        return Ok(());
    }
    if !matches!(version, 6 | 7) {
        return Err(format!(
            "{name} is of unsupported version ({version}, should be 6 or 7)"
        ));
    }
    let p = Program::decode(&data)?;
    drop(data);
    let mut out = Output {
        log: BufWriter::new(io::stdout().lock()),
        file: None,
    };
    for flag in [
        "-fields",
        "-functions",
        "-globaldefs",
        "-prglobals",
        "-statements",
        "-strings",
    ] {
        if option(flag).is_some() {
            return listing(&mut out.log, &p, flag)
                .and_then(|_| out.log.flush())
                .map_err(|e| os_error(&e));
        }
    }
    let mut dcc = Decompiler::new(p, option("-dump").is_some());
    let result = (|| -> io::Result<()> {
        if option("-bbb").is_some() {
            dcc.builtin(&mut out.log, 1)?;
        } else if let Some(values) = option("-ddd") {
            for value in values.iter().take_while(|s| !s.starts_with('-')) {
                if let Some(i) = dcc.find_opcode(atoi(value) as u16) {
                    dcc.function(&mut out, i)?;
                }
            }
        } else if let Some(names) = option("-asm") {
            for name in names.iter().take_while(|s| !s.starts_with('-')) {
                let i = dcc
                    .function_id(name.as_bytes())
                    .ok_or_else(|| Error::other(format!("No function names \"{name}\"")))?;
                dcc.function(&mut out, i)?;
            }
        } else {
            dcc.files(&mut out, option("-fix").is_some())?;
            writeln!(out.log, "\n{} seconds elapsed.", start.elapsed().as_secs())?;
        }
        out.log.flush()
    })();
    result.map_err(|e| os_error(&e))
}

fn listing(out: &mut dyn Write, p: &Program, flag: &str) -> io::Result<()> {
    match flag {
        "-fields" | "-globaldefs" => {
            let fields = flag == "-fields";
            let defs = if fields {
                writeln!(out, "\nFIELDS =========================")?;
                &p.fielddefs
            } else {
                writeln!(out, "\nGLOBALDEFS =====================")?;
                &p.globaldefs
            };
            for (i, d) in defs.iter().enumerate() {
                if fields {
                    write!(out, "{i:5} ")?;
                }
                write!(out, "{:5} : ({}) ", d.ofs, d.typ)?;
                put(out, &[p.string(d.s_name), b"\n"])?;
            }
        }
        "-functions" => {
            writeln!(out, "\nFUNCTIONS ======================")?;
            for f in &p.functions {
                put(out, &[p.string(f.s_file), b" : ", p.string(f.s_name)])?;
                write!(out, " : {} {} (", f.first_statement, f.parm_start)?;
                for size in parms(f) {
                    write!(out, "{size} ")?;
                }
                writeln!(out, ")")?;
            }
        }
        "-prglobals" => {
            writeln!(out, "\nPR_GLOBALS =====================")?;
            for (i, &word) in p.globals.iter().enumerate() {
                write!(out, "{i:5} ")?;
                number(out, word, false)?;
                writeln!(out, " {word:5}")?;
            }
        }
        "-statements" => {
            writeln!(out, "\nSTATEMENTS =====================")?;
            for (i, s) in p.statements.iter().enumerate() {
                writeln!(
                    out,
                    "{i:5} op: {:2} a: {:5} b: {:5} c: {:5}",
                    s.op, s.a, s.b, s.c
                )?;
            }
        }
        "-strings" => {
            writeln!(out, "\nSTRINGS ========================")?;
            let mut i = 0;
            while i < p.strings.len() {
                let text = p.string(i as i32);
                write!(out, "{i:5} : ")?;
                for (n, part) in text.split(|&b| b == b'\n').enumerate() {
                    if n > 0 {
                        out.write_all(b"\\n")?;
                    }
                    out.write_all(part)?;
                }
                writeln!(out)?;
                i += text.len() + 1;
            }
        }
        _ => unreachable!(),
    }
    Ok(())
}

fn number(out: &mut dyn Write, word: i32, frame: bool) -> io::Result<()> {
    let value = f32::from_bits(word as u32);
    if value.is_nan() {
        write!(
            out,
            "{:>5}",
            if value.is_sign_negative() {
                "-nan"
            } else {
                "nan"
            }
        )
    } else if frame {
        write!(out, "{value:5.1}")
    } else {
        write!(out, "{value:5.5}")
    }
}

#[derive(Default, Clone, Copy)]
struct Flow {
    close: usize,
    start_do: usize,
    is_while: bool,
}

struct Decompiler {
    p: Program,
    // Several definitions may share storage (notably a vector and its x component).
    // Resolve the first definition just as a scan in declaration order would.
    by_offset: Vec<Option<usize>>,
    headers: Vec<Vec<u8>>,
    temps: HashMap<i32, Vec<u8>>,
    flow: Vec<Flow>,
    indent: usize,
    dump: bool,
    print_assign: bool,
}

impl Decompiler {
    fn new(p: Program, dump: bool) -> Self {
        let mut by_offset = vec![None; p.globals.len()];
        for (i, d) in p.globaldefs.iter().enumerate() {
            if let Some(slot) = by_offset.get_mut(d.ofs as usize) {
                slot.get_or_insert(i);
            }
        }
        Self {
            by_offset,
            headers: vec![Vec::new(); p.functions.len()],
            temps: HashMap::new(),
            flow: vec![Flow::default(); p.statements.len()],
            indent: 0,
            dump,
            print_assign: false,
            p,
        }
    }

    fn signed(&self, operand: i32) -> i32 {
        if self.p.version == 6 {
            operand as i16 as i32
        } else {
            operand
        }
    }

    fn function_id(&self, name: &[u8]) -> Option<usize> {
        self.p
            .functions
            .iter()
            .enumerate()
            .skip(1)
            .find(|(_, f)| self.p.string(f.s_name) == name)
            .map(|(i, _)| i)
    }

    fn def_index(&self, ofs: i32) -> Option<usize> {
        self.by_offset.get(ofs as usize).copied().flatten()
    }

    fn def(&self, ofs: i32) -> Option<Def> {
        self.def_index(ofs).map(|i| self.p.globaldefs[i])
    }

    fn field(&self, name: &[u8]) -> io::Result<usize> {
        self.p
            .fielddefs
            .iter()
            .enumerate()
            .skip(1)
            .find(|(_, f)| self.p.string(f.s_name) == name)
            .map(|(i, _)| i)
            .ok_or_else(|| {
                Error::other(format!(
                    "Could not locate a field named \"{}\"",
                    String::from_utf8_lossy(name)
                ))
            })
    }

    fn value(&self, typ: u16, ofs: i32, frame: bool) -> io::Result<Vec<u8>> {
        let mut text = Vec::new();
        let word = |i: usize| {
            self.p
                .globals
                .get((ofs as usize).wrapping_add(i))
                .copied()
                .unwrap_or_default()
        };
        match typ {
            VOID => text.extend_from_slice(b"void"),
            STRING => {
                text.push(b'"');
                for &b in self.p.string(word(0)) {
                    match b {
                        b'\n' => text.extend_from_slice(b"\\n"),
                        b'"' | b'\\' => text.extend_from_slice(&[b'\\', b]),
                        _ => text.push(b),
                    }
                    if text.len() > 60 {
                        text.extend_from_slice(b"...");
                        break;
                    }
                }
                text.push(b'"');
            }
            FLOAT => number(&mut text, word(0), frame)?,
            VECTOR => {
                text.push(b'\'');
                for i in 0..3 {
                    if i != 0 {
                        text.push(b' ');
                    }
                    number(&mut text, word(i), frame)?;
                }
                text.push(b'\'');
            }
            ENTITY => write!(text, "entity {}", word(0))?,
            // DCC looks these up in the compiler's (empty) definition list.
            FIELD => {
                return Err(Error::other(format!(
                    "PR_DefForFieldOfs: couldn't find {}",
                    word(0)
                )))
            }
            FUNCTION => match self.p.functions.get(word(0) as usize) {
                Some(f) => put(&mut text, &[self.p.string(f.s_name), b"()"])?,
                None => text.extend_from_slice(b"undefined function"),
            },
            POINTER => text.extend_from_slice(b"pointer"),
            _ => write!(text, "bad type {typ}")?,
        }
        Ok(text)
    }

    fn global(&self, ofs: i32, typ: i32) -> io::Result<Option<Cow<'_, [u8]>>> {
        let Some(i) = self.def_index(ofs) else {
            return Ok(None);
        };
        let mut d = self.p.globaldefs[i];
        if self.p.string(d.s_name) == IMMEDIATE {
            return self.value(d.typ, ofs, false).map(|s| Some(Cow::Owned(s)));
        }
        if typ == i32::from(FLOAT) && d.typ == VECTOR {
            if let Some(next) = self.p.globaldefs.get(i + 1) {
                d = *next;
            }
        }
        Ok(Some(Cow::Borrowed(self.p.string(d.s_name))))
    }

    fn arg(&self, ofs: i32, typ: i32) -> io::Result<Option<Cow<'_, [u8]>>> {
        Ok(self
            .global(ofs, typ)?
            .or_else(|| self.temps.get(&ofs).map(|s| Cow::Borrowed(s.as_slice()))))
    }

    fn body(&self, f: Function) -> impl Iterator<Item = (usize, &Statement)> {
        self.p
            .statements
            .iter()
            .enumerate()
            .skip(f.first_statement as usize)
            .take_while(|(_, s)| s.op != OP_DONE)
    }

    fn find_opcode(&self, op: u16) -> Option<usize> {
        // DccFunctionOP uses a post-increment: it prints the second hit.
        self.p
            .functions
            .iter()
            .skip(1)
            .flat_map(|&f| self.body(f).map(move |(_, s)| (f.s_name, s.op)))
            .filter(|&(_, code)| code == op)
            .nth(1)
            .and_then(|(name, _)| self.function_id(self.p.string(name)))
    }

    fn files(&mut self, out: &mut Output, fix: bool) -> io::Result<()> {
        let mut manifest = BufWriter::new(TextFile(
            File::create("progs.src").map_err(|_| Error::other("unable to open progs.src!!!\n"))?,
        ));
        manifest.write_all(b"progs.dat\n\n")?;
        let mut seen = HashSet::new();
        for i in 1..self.p.functions.len() {
            let f = self.p.functions[i];
            let name: Vec<u8> = if fix {
                format!("{}.hc", f.s_file).into_bytes()
            } else {
                self.p
                    .string(f.s_file)
                    .iter()
                    .take(1023)
                    .map(|&b| if b == b'\\' { b'/' } else { b })
                    .collect()
            };
            #[cfg(unix)]
            let path = {
                use std::os::unix::ffi::OsStrExt;
                Path::new(std::ffi::OsStr::from_bytes(&name))
            };
            #[cfg(not(unix))]
            let path = Path::new(std::str::from_utf8(&name).map_err(Error::other)?);
            if let Some(parent) = path.parent().filter(|p| !p.as_os_str().is_empty()) {
                if let Err(e) = fs::create_dir_all(parent) {
                    let dir = parent.display();
                    if cfg!(windows) {
                        if e.kind() != io::ErrorKind::AlreadyExists {
                            return Err(Error::other(format!("Unable to create directory {dir}")));
                        }
                    } else {
                        return Err(Error::other(format!(
                            "Unable to create directory {dir}: {}",
                            os_error(&e)
                        )));
                    }
                }
            }
            let first = !seen.contains(&name);
            if first {
                if seen.len() >= 511 {
                    return Err(Error::other("DEC_AlreadySeen: too many source files."));
                }
                put(&mut manifest, &[&name, b"\n"])?;
                put(&mut out.log, &[b"decompiling ", &name, b"\n"])?;
            }
            let file = OpenOptions::new()
                .create(true)
                .append(true)
                .read(true)
                .open(path)
                .map_err(|_| Error::other(format!("unable to open {}\n", path.display())))?;
            if first {
                seen.insert(name);
            }
            out.file = Some(BufWriter::new(TextFile(file)));
            let id = self.function_id(self.p.string(f.s_name)).unwrap_or(i);
            self.function(out, id)?;
            if let Some(mut file) = out.file.take() {
                file.flush()?;
            }
        }
        manifest.flush()
    }
}
