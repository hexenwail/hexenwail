// SPDX-License-Identifier: GPL-2.0-or-later
// Assembly listings, program header and file tables from utils/dcc/hcc.c.
// Copyright (C) 1996-1997 Id Software, Inc.
// Copyright (C) 1997 Eric Hobbs <elhobbs@comcast.net>
// Copyright (C) 2005-2012 O.Sezer <sezero@users.sourceforge.net>
// Copyright (C) 2026 Hexenwail contributors.

use super::*;
use hexen_tools::{crc16, text_bytes};
use std::io::{self, Write};

fn quote(out: &mut Vec<u8>, text: &[u8]) {
    let start = out.len();
    out.push(b'"');
    for &b in text {
        match b {
            b'\n' => out.extend_from_slice(b"\\n"),
            b'"' | b'\\' => out.extend_from_slice(&[b'\\', b]),
            _ => out.push(b),
        }
        if out.len() - start > 60 {
            out.extend_from_slice(b"...");
            break;
        }
    }
    out.push(b'"');
}

impl Compiler {
    fn operand(&self, out: &mut Vec<u8>, ofs: i32, contents: bool) -> Result<(), String> {
        let start = out.len();
        write!(out, "{ofs}(").unwrap();
        let index = ofs as usize;
        if index < RESERVED {
            out.extend_from_slice(b"temp");
        } else if let Some(id) = self.by_ofs.get(index).copied().flatten() {
            let sym = &self.symbols[id];
            let kind = self.kind(sym.ty);
            if !contents || !sym.initialized || kind == FUNCTION {
                out.extend_from_slice(sym.name.as_bytes());
            } else {
                let raw = self.program.globals[index];
                let float = |i| self.global_float(i);
                match kind {
                    STRING => quote(out, self.program.string(raw)),
                    FLOAT => write!(out, "{:5.1}", float(index)).unwrap(),
                    VECTOR => write!(
                        out,
                        "'{:5.1} {:5.1} {:5.1}'",
                        float(index),
                        float(index + 1),
                        float(index + 2)
                    )
                    .unwrap(),
                    ENTITY => write!(out, "entity {raw}").unwrap(),
                    FIELD => {
                        let field = self
                            .symbols
                            .iter()
                            .find(|s| {
                                !s.local
                                    && self.kind(s.ty) == FIELD
                                    && self.program.globals[s.ofs as usize] == raw
                            })
                            .ok_or_else(|| format!("PR_DefForFieldOfs: couldn't find {raw}"))?;
                        write!(out, ".{}", field.name).unwrap();
                    }
                    VOID => out.extend_from_slice(b"void"),
                    POINTER => out.extend_from_slice(b"pointer"),
                    _ => write!(out, "bad type {kind}").unwrap(),
                }
            }
        } else {
            out.push(b'?');
        }
        out.push(b')');
        out.resize(out.len().max(start + 16) + 1, b' ');
        Ok(())
    }

    pub(super) fn print_function(&self, name: &str) -> Result<(), String> {
        let f = self
            .program
            .functions
            .iter()
            .find(|f| self.program.string(f.s_name) == name.as_bytes())
            .ok_or_else(|| format!("No function names \"{name}\""))?;
        println!("Statements for {name}:");
        let mut line = Vec::new();
        let mut out = io::stdout().lock();
        let mut pc = f.first_statement;
        loop {
            // Builtins have negative statement numbers and no body.
            let s = self
                .program
                .statements
                .get(pc as usize)
                .copied()
                .unwrap_or_default();
            let src = self.lines.get(pc as usize).copied().unwrap_or_default();
            line.clear();
            write!(
                line,
                "{pc:4} : {src:4} : {:10} ",
                DHCC_OPS[s.op as usize].opname
            )
            .unwrap();
            match s.op {
                OP_IF | OP_IFNOT => {
                    self.operand(&mut line, s.a, true)?;
                    write!(line, "branch {}", s.b).unwrap();
                }
                OP_GOTO => write!(line, "branch {}", s.a).unwrap(),
                OP_STORE_F..=OP_STORE_FNC => {
                    self.operand(&mut line, s.a, true)?;
                    self.operand(&mut line, s.b, false)?;
                }
                _ => {
                    if s.a != 0 {
                        self.operand(&mut line, s.a, true)?;
                    }
                    if s.b != 0 {
                        self.operand(&mut line, s.b, true)?;
                    }
                    if s.c != 0 {
                        self.operand(&mut line, s.c, false)?;
                    }
                }
            }
            line.push(b'\n');
            out.write_all(&line)
                .map_err(|e| hexen_tools::os_error(&e))?;
            if s.op == OP_DONE {
                break;
            }
            pc += 1;
        }
        Ok(())
    }

    fn header(&self, out: &mut Vec<u8>, fields: bool) {
        let stop = if fields {
            "end_sys_fields"
        } else {
            "end_sys_globals"
        };
        let mut iter = self.symbols.iter();
        while let Some(sym) = iter.next() {
            if &*sym.name == stop {
                break;
            }
            if sym.alias {
                continue;
            }
            let mut kind = self.kind(sym.ty);
            if fields {
                if kind != FIELD || sym.local {
                    continue;
                }
                kind = self.kind(self.ty(sym.ty).aux);
            }
            let ty = match kind {
                FLOAT => "float",
                VECTOR => {
                    iter.nth(2);
                    "vec3_t"
                }
                STRING => "string_t",
                FUNCTION => "func_t",
                _ => "int",
            };
            writeln!(out, "\t{ty}\t{};", sym.name).unwrap();
        }
    }

    fn progdefs(&mut self, path: &str) -> Result<(), String> {
        println!("writing {path}");
        let mut out = Vec::new();
        writeln!(
            out,
            "\n/* generated by hcc, do not modify */\n\ntypedef struct\n{{\tint\tpad[{RESERVED}];"
        )
        .unwrap();
        self.header(&mut out, false);
        out.extend_from_slice(b"} globalvars_t;\n\ntypedef struct\n{\n");
        self.header(&mut out, true);
        out.extend_from_slice(b"} entvars_t;\n\n");
        self.program.crc = crc16(&out) as i32;
        writeln!(out, "#define PROGHEADER_CRC {}", self.program.crc).unwrap();
        fs::write(path, text_bytes(&out)).map_err(|e| open_error(path, &e))
    }

    fn definitions(&mut self) -> Result<(), String> {
        println!("compacting string heap");
        for i in 0..self.symbols.len() {
            let sym = &self.symbols[i];
            let ty = self.ty(sym.ty);
            let field = ty.kind == FIELD && !sym.local;
            if field && self.program.fielddefs.len() >= MAX_FIELDS {
                return Err(format!(
                    "too many field definitions (maximum {})",
                    MAX_FIELDS - 1
                ));
            }
            if self.program.globaldefs.len() >= MAX_GLOBALS {
                return Err(format!(
                    "too many global definitions (maximum {})",
                    MAX_GLOBALS - 1
                ));
            }
            let save = !sym.initialized && !sym.local && !matches!(ty.kind, FUNCTION | FIELD);
            let typ = ty.kind as u16 | if save { 1 << 15 } else { 0 };
            let ofs = sym.ofs;
            let s_name = self.intern(sym.name.clone().as_bytes());
            if field {
                self.program.fielddefs.push(Def {
                    typ: self.kind(ty.aux) as u16,
                    ofs: self.program.globals[ofs as usize],
                    s_name,
                });
            }
            self.program.globaldefs.push(Def { typ, ofs, s_name });
        }
        let strings = &mut self.program.strings;
        strings.resize(strings.len().next_multiple_of(4), 0);
        self.program.reserve_global_tail()
    }

    pub(super) fn write_outputs(
        &mut self,
        dir: &str,
        dest: &str,
        requested: i32,
    ) -> Result<(), String> {
        self.progdefs(&format!("{dir}progdefs.h"))?;
        self.definitions()?;
        let p = &mut self.program;
        println!("object file {dest}");
        for (name, count, max, bytes) in [
            ("registers", p.globals.len(), MAX_REGS, 4),
            ("statements", p.statements.len(), MAX_STATEMENTS, 16),
            ("functions", p.functions.len(), MAX_FUNCTIONS, 36),
            ("global defs", p.globaldefs.len(), MAX_GLOBALS, 12),
            ("field defs", p.fielddefs.len(), MAX_FIELDS, 12),
        ] {
            println!(
                "{name:>15}: {count:10} / {max:10} ({:10} bytes)",
                count * bytes
            );
        }
        println!("    string heap: {:10} / {MAX_STRINGS:10}", p.strings.len());
        println!("  entity fields: {:10}", p.entityfields);
        p.version = p.select_version(requested)?;
        let data = p.encode()?;
        fs::write(dest, &data).map_err(|e| open_error(dest, &e))?;
        println!("     total size: {:10} bytes", data.len());
        println!("  progs version: {:10}", p.version);
        let mut files = Vec::new();
        for list in &self.precache {
            writeln!(files, "{}", list.len()).unwrap();
            for &(block, path) in list {
                files.extend_from_slice(&[b'0' + block, b' ']);
                files.extend_from_slice(p.string(path));
                files.push(b'\n');
            }
        }
        let path = format!("{dir}files.dat");
        fs::write(&path, text_bytes(&files)).map_err(|_| format!("Couldn't open {path}"))?;
        for (name, list) in ["precache_sound", "precache_model", "precache_file"]
            .into_iter()
            .zip(&self.precache)
        {
            println!("{name:>15}: {:10} / {MAX_FILES:10}", list.len());
        }
        Ok(())
    }
}
