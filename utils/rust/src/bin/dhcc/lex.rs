// SPDX-License-Identifier: GPL-2.0-or-later
// From utils/dcc/pr_lex.c.
// Copyright (C) 1996-1997 Id Software, Inc.
// Copyright (C) 1997 Eric Hobbs <elhobbs@comcast.net>
// Copyright (C) 2005-2012 O.Sezer <sezero@users.sourceforge.net>
// Copyright (C) 2026 Hexenwail contributors.

use super::*;
use hexen_tools::atof;

#[derive(PartialEq, Default)]
enum Token {
    #[default]
    End,
    Name,
    Punct,
    Literal,
}

// Declaration initializers (in particular arrays) read the last literal
// even after advancing past its punctuation. Keep it separate from token.
#[derive(Default)]
pub(super) struct Lexer {
    data: Vec<u8>,
    pos: usize,
    token: Vec<u8>,
    kind: Token,
    braces: i32,
    frames: Vec<Box<[u8]>>,
    pub line: usize,
    pub literal: TypeId,
    pub words: [i32; 3],
    pub string: Vec<u8>,
}

impl Lexer {
    pub fn start(&mut self, source: Vec<u8>) {
        self.data = source;
        self.pos = 0;
        self.line = 1;
        self.frames.clear();
    }
    pub fn eof(&self) -> bool {
        self.kind == Token::End
    }
    pub fn immediate(&self) -> bool {
        self.kind == Token::Literal
    }
    pub fn float(&self) -> f32 {
        f32::from_bits(self.words[0] as u32)
    }
    fn bytes(&self) -> &[u8] {
        if self.immediate() && self.literal == STRING {
            &self.string
        } else {
            &self.token
        }
    }
    pub fn text(&self) -> &str {
        std::str::from_utf8(self.bytes()).unwrap_or("\u{fffd}")
    }
    fn peek(&self) -> u8 {
        self.data.get(self.pos).copied().unwrap_or(0)
    }
    fn whitespace(&mut self) -> Result<(), String> {
        loop {
            match self.peek() {
                0 => return Ok(()),
                b'\n' => {
                    self.line += 1;
                    self.pos += 1;
                }
                b if (b as i8) <= 32 => self.pos += 1,
                b'/' if self.data[self.pos..].starts_with(b"//") => {
                    while !matches!(self.peek(), b'\n' | 0) {
                        self.pos += 1;
                    }
                    self.line += 1;
                    if self.peek() != 0 {
                        self.pos += 1;
                    }
                }
                b'/' if self.data[self.pos..].starts_with(b"/*") => {
                    self.pos += 2;
                    while !self.data[self.pos..].starts_with(b"*/") {
                        if self.peek() == b'\n' {
                            self.line += 1;
                        }
                        if self.peek() == 0
                            || self.data.get(self.pos + 1).copied().unwrap_or(0) == 0
                        {
                            return Err("EOF inside comment".into());
                        }
                        self.pos += 1;
                    }
                    self.pos += 2;
                }
                _ => return Ok(()),
            }
        }
    }
    fn quote(&mut self) -> Result<(), String> {
        self.pos += 1;
        self.string.clear();
        loop {
            let c = self.peek();
            if c == 0 {
                return Err("EOF inside quote".into());
            }
            self.pos += 1;
            let b = match c {
                b'\n' => return Err("newline inside quote".into()),
                b'"' => break,
                b'\\' => {
                    let escaped = self.peek();
                    if escaped == 0 {
                        return Err("EOF inside quote".into());
                    }
                    self.pos += 1;
                    match escaped {
                        b'n' => b'\n',
                        b'"' | b'\\' => escaped,
                        _ => return Err("Unknown escape char".into()),
                    }
                }
                _ => c,
            };
            if self.string.len() >= 2047 {
                return Err("string literal too long".into());
            }
            self.string.push(b);
        }
        self.kind = Token::Literal;
        self.literal = STRING;
        Ok(())
    }
    fn number(&mut self) -> i32 {
        let start = self.pos;
        if self.peek() != 0 {
            self.pos += 1;
        }
        while matches!(self.peek(), b'0'..=b'9' | b'.') {
            self.pos += 1;
        }
        self.token.clear();
        self.token.extend_from_slice(&self.data[start..self.pos]);
        (atof(&self.token) as f32).to_bits() as i32
    }
    fn simple(&mut self) -> bool {
        while (self.peek() as i8) <= 32 {
            if matches!(self.peek(), 0 | b'\n') {
                return false;
            }
            self.pos += 1;
        }
        let start = self.pos;
        while (self.peek() as i8) > 32 && !matches!(self.peek(), b',' | b';') {
            self.pos += 1;
        }
        self.token.clear();
        self.token.extend_from_slice(&self.data[start..self.pos]);
        self.pos != start
    }
    fn grab(&mut self) -> Result<bool, String> {
        self.pos += 1;
        if !self.simple() {
            return Err("hanging $".into());
        }
        match self.text() {
            "frame" => {
                while self.simple() {
                    self.frames.push(self.token.as_slice().into());
                }
            }
            "cd" | "origin" | "base" | "flags" | "scale" | "skin" => while self.simple() {},
            name => {
                let i = self
                    .frames
                    .iter()
                    .position(|frame| frame.as_ref() == self.token)
                    .ok_or_else(|| format!("Unknown frame macro ${name}"))?;
                self.token = i.to_string().into_bytes();
                self.kind = Token::Literal;
                self.literal = FLOAT;
                self.words[0] = (i as f32).to_bits() as i32;
                return Ok(true);
            }
        }
        Ok(false)
    }
    pub fn next(&mut self) -> Result<(), String> {
        loop {
            self.token.clear();
            self.kind = Token::Punct;
            self.whitespace()?;
            match self.peek() {
                0 => self.kind = Token::End,
                b'"' => return self.quote(),
                b'\'' => {
                    self.pos += 1;
                    self.kind = Token::Literal;
                    self.literal = VECTOR;
                    for i in 0..3 {
                        self.words[i] = self.number();
                        self.whitespace()?;
                    }
                    if self.peek() != b'\'' {
                        return Err("Bad vector".into());
                    }
                    self.pos += 1;
                }
                c if c.is_ascii_digit()
                    || (c == b'-'
                        && self.data.get(self.pos + 1).is_some_and(u8::is_ascii_digit)) =>
                {
                    self.kind = Token::Literal;
                    self.literal = FLOAT;
                    self.words[0] = self.number();
                }
                c if c.is_ascii_alphabetic() || c == b'_' => {
                    let start = self.pos;
                    while self.peek().is_ascii_alphanumeric() || self.peek() == b'_' {
                        self.pos += 1;
                    }
                    self.token.extend_from_slice(&self.data[start..self.pos]);
                    self.kind = Token::Name;
                }
                b'$' => {
                    if !self.grab()? {
                        continue;
                    }
                }
                _ => {
                    let data = &self.data[self.pos..];
                    let n = match data {
                        [b'.', b'.', b'.', ..] => 3,
                        [b'&', b'&', ..]
                        | [b'|', b'|', ..]
                        | [b'-', b'>', ..]
                        | [b'<' | b'>' | b'=' | b'!' | b'*' | b'/' | b'-' | b'+' | b'|' | b'^', b'=', ..] => {
                            2
                        }
                        [c, ..] if b";,!*/()-+=[]{}.<>#&|:".contains(c) => 1,
                        _ => return Err("Unknown punctuation".into()),
                    };
                    match data[0] {
                        b'{' => self.braces += 1,
                        b'}' => self.braces -= 1,
                        _ => (),
                    }
                    self.token.extend_from_slice(&data[..n]);
                    self.pos += n;
                }
            }
            return Ok(());
        }
    }
    pub fn check(&mut self, token: &str) -> Result<bool, String> {
        if self.bytes() != token.as_bytes() {
            return Ok(false);
        }
        self.next()?;
        Ok(true)
    }
    pub fn expect(&mut self, token: &str) -> Result<(), String> {
        if !self.check(token)? {
            return Err(format!("expected {token}, found {}", self.text()));
        }
        Ok(())
    }
    pub fn identifier(&self) -> Result<&str, String> {
        if self.kind != Token::Name {
            return Err(format!("not a name {}", self.text()));
        }
        if self.token.len() >= 63 {
            return Err("name too long".into());
        }
        Ok(self.text())
    }
    pub fn name(&mut self) -> Result<Rc<str>, String> {
        let name = Rc::from(self.identifier()?);
        self.next()?;
        Ok(name)
    }
    pub fn recover(&mut self) -> Result<(), String> {
        loop {
            if self.braces == 0 && self.check(";")? {
                return Ok(());
            }
            self.next()?;
            if self.bytes().is_empty() {
                return Ok(());
            }
        }
    }
}
