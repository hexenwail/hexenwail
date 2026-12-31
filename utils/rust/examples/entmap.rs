// SPDX-License-Identifier: GPL-2.0-or-later
// From utils/qbsp/entmap.c.
// Copyright (C) 1996-1997 Id Software, Inc.
// Copyright (C) 1997-1998 Raven Software Corp.
// Copyright (C) 2026 Hexenwail contributors.
//! Convert old texture flags to rotation and scale, keeping the original as .old.
#![forbid(unsafe_code)]

use hexen_tools::atoi;
use std::io::{self, BufWriter, Write};
use std::path::Path;
use std::{env, fs};

struct Tokens<'a>(&'a [u8]);

impl<'a> Tokens<'a> {
    // Unlike COM_Parse, punctuation is not a delimiter and a face must
    // fit on one line. A quoted entity value may contain whitespace.
    fn next(&mut self, cross_line: bool) -> io::Result<Option<&'a [u8]>> {
        loop {
            while let Some((&c, rest)) = self.0.split_first() {
                if c > 32 {
                    break;
                }
                if c == b'\n' && !cross_line {
                    return Err(io::Error::other("Incomplete line"));
                }
                self.0 = rest;
            }
            if !self.0.starts_with(b"//") {
                break;
            }
            let end = self.0.iter().position(|&b| b == b'\n').unwrap_or(self.0.len());
            self.0 = &self.0[end..];
        }
        if self.0.is_empty() {
            return Ok(None);
        }
        let token;
        if let Some(body) = self.0.strip_prefix(b"\"") {
            let end = body.iter().position(|&b| b == b'"')
                .ok_or_else(|| io::Error::other("EOF inside quoted token"))?;
            token = &body[..end];
            self.0 = &body[end + 1..];
        } else {
            let end = self.0.iter().position(|&b| b <= 32).unwrap_or(self.0.len());
            (token, self.0) = self.0.split_at(end);
        }
        if token.len() >= 128 {
            return Err(io::Error::other("Token too large"));
        }
        Ok(Some(token))
    }

    fn required(&mut self, cross_line: bool) -> io::Result<&'a [u8]> {
        self.next(cross_line)?.ok_or_else(|| io::Error::other("Unexpected EOF"))
    }

    fn brush(&mut self, out: &mut impl Write) -> io::Result<()> {
        writeln!(out, "{{")?;
        loop {
            let first = self.required(true)?;
            if first == b"}" {
                break;
            }
            for i in 0..3 {
                let open = if i == 0 { first } else { self.required(false)? };
                if open != b"(" {
                    return Err(io::Error::other("Expected ("));
                }
                write!(out, "( ")?;
                for _ in 0..3 {
                    write!(out, "{} ", atoi(self.required(false)?))?;
                }
                if self.required(false)? != b")" {
                    return Err(io::Error::other("Expected )"));
                }
                write!(out, ") ")?;
            }
            out.write_all(self.required(false)?)?;
            let s = atoi(self.required(false)?);
            let t = atoi(self.required(false)?);
            let flags = atoi(self.required(false)?);
            let flip_s = flags & 2 != 0;
            let flip_t = flags & 4 != 0;
            let sign = |flip| if flip { -1 } else { 1 };
            let (angle, x, y) = if flags & 1 != 0 {
                (90, sign(!flip_t), sign(flip_s))
            } else {
                (0, sign(flip_s), sign(flip_t))
            };
            writeln!(out, " {s} {t} {angle} {x} {y}")?;
        }
        writeln!(out, "}}")
    }

    fn convert(&mut self, out: &mut impl Write) -> io::Result<usize> {
        let mut count = 0;
        let mut pairs = Vec::new();
        while let Some(start) = self.next(true)? {
            if start != b"{" {
                return Err(io::Error::other("Expected entity opening brace"));
            }
            writeln!(out, "{{")?;
            loop {
                match self.required(true)? {
                    b"}" => break,
                    b"{" => self.brush(out)?,
                    key => pairs.push((key, self.required(false)?)),
                }
            }
            // The original prepended pairs and emitted them after all brushes.
            for (key, value) in pairs.drain(..).rev() {
                out.write_all(b"\"")?;
                out.write_all(key)?;
                out.write_all(b"\" \"")?;
                out.write_all(value)?;
                out.write_all(b"\"\n")?;
            }
            writeln!(out, "}}")?;
            count += 1;
        }
        Ok(count)
    }
}

fn remap(path: &Path) -> io::Result<usize> {
    let data = fs::read(path)?;
    if data.contains(&0) {
        return Err(io::Error::other("NUL in map input"));
    }
    let tmp = path.with_extension("tmp");
    let backup = path.with_extension("old");
    let file = fs::File::create_new(&tmp)?;
    let result = (|| {
        let mut out = BufWriter::new(file);
        let count = Tokens(&data).convert(&mut out)?;
        out.flush()?;
        drop(out);
        // Never overwrite an earlier backup or remove the input before commit.
        fs::hard_link(path, backup)?;
        fs::rename(&tmp, path)?;
        Ok(count)
    })();
    if result.is_err() {
        let _ = fs::remove_file(tmp);
    }
    result
}

fn main() {
    hexen_tools::run(|| {
        let files = env::args_os().skip(1);
        if files.len() == 0 {
            return Err("USAGE: entmap [mapfile]\nConverts old brush flags and saves the original as .old".into());
        }
        for name in files {
            let path = Path::new(&name);
            println!("--------------\n{}", path.display());
            let count = remap(path).map_err(|e| format!("{}: {e}", path.display()))?;
            println!("{count:5} entities");
        }
        Ok(())
    });
}
