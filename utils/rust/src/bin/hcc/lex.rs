// SPDX-License-Identifier: GPL-2.0-or-later
// From utils/hcc/pr_lex.c.
// Copyright (C) 1996-1997 Id Software, Inc.
// Copyright (C) 1997-1998 Raven Software Corp.
// Copyright (C) 2026 Hexenwail contributors.
use super::*;
use std::fmt::Write;

#[derive(Clone, Copy, PartialEq, Eq, Default)]
pub(super) enum Token {
    #[default]
    Eof,
    Name,
    Punct,
    Immediate,
}

#[derive(Default)]
pub(super) struct Lexer {
    source: Vec<u8>,
    pos: usize,
    braces: i32,
    pub line: usize,
    pub text: String,
    pub token: Token,
    pub ty: Ty,
    pub numbers: [i32; 3],
    pub string: Vec<u8>,
    frames: HashMap<String, (usize, i32)>,
    frame_count: usize,
    next_frame: i32,
    marks: [i32; 26],
}

impl Lexer {
    pub fn new_file(&mut self, source: Vec<u8>) {
        self.source = source;
        self.pos = 0;
        self.line = 1;
        self.frames.clear();
        self.frame_count = 0;
        self.next_frame = 0;
        self.marks.fill(-1);
    }
    pub fn is(&self, s: &str) -> bool {
        self.token == Token::Punct && self.text == s
    }
    pub fn eat(&mut self, s: &str) -> Result<bool> {
        if !self.is(s) {
            return Ok(false);
        }
        self.fetch()?;
        Ok(true)
    }
    pub fn keyword(&mut self, s: &str) -> Result<bool> {
        if self.text != s {
            return Ok(false);
        }
        self.fetch()?;
        Ok(true)
    }
    pub fn require(&mut self, s: &str) -> Result<()> {
        if self.text != s {
            return Err(format!("expected {s}, found {}", self.text));
        }
        self.fetch()
    }
    pub fn check_name(&self) -> Result<()> {
        if self.token != Token::Name {
            return Err("not a name".into());
        }
        if self.text.len() >= 63 {
            return Err("name too long".into());
        }
        Ok(())
    }
    pub fn name(&mut self) -> Result<String> {
        self.check_name()?;
        let name = self.text.clone();
        self.fetch()?;
        Ok(name)
    }
    pub fn float(&self) -> Option<f32> {
        (self.token == Token::Immediate && self.ty == FLOAT)
            .then(|| f32::from_bits(self.numbers[0] as u32))
    }
    pub fn int(&self) -> Option<i32> {
        let f = self.float()?;
        (f.fract() == 0.0 && (f as f64) <= i32::MAX as f64 && f >= i32::MIN as f32)
            .then_some(f as i32)
    }
    pub fn recover(&mut self) -> Result<()> {
        loop {
            if self.braces == 0 {
                if self.eat(";")? {
                    return Ok(());
                }
                if self.eat("}")? {
                    self.eat(";")?;
                    return Ok(());
                }
            }
            self.fetch()?;
            if self.token == Token::Eof {
                return Ok(());
            }
        }
    }
    fn peek(&self, n: usize) -> u8 {
        self.source.get(self.pos + n).copied().unwrap_or(0)
    }
    fn take(&mut self) -> u8 {
        let c = self.peek(0);
        if c != 0 {
            self.pos += 1;
        }
        c
    }
    fn whitespace(&mut self) -> Result<()> {
        loop {
            match (self.peek(0), self.peek(1)) {
                (0, _) => return Ok(()),
                (b'\n', _) => {
                    self.line += 1;
                    self.pos += 1;
                }
                (c, _) if c as i8 <= 32 => self.pos += 1,
                (b'/', b'/') => {
                    while !matches!(self.peek(0), 0 | b'\n') {
                        self.pos += 1;
                    }
                    self.take();
                    self.line += 1;
                }
                (b'/', b'*') => {
                    self.pos += 2;
                    loop {
                        if self.peek(0) == b'\n' {
                            self.line += 1;
                        }
                        if self.peek(0) == 0 || self.peek(1) == 0 {
                            return Err("EOF inside comment".into());
                        }
                        if self.take() == b'*' && self.peek(0) == b'/' {
                            self.pos += 1;
                            break;
                        }
                    }
                }
                _ => return Ok(()),
            }
        }
    }
    fn quoted(&mut self) -> Result<()> {
        self.pos += 1;
        self.string.clear();
        loop {
            let c = match self.take() {
                0 => return Err("EOF inside quote".into()),
                b'\n' => return Err("newline inside quote".into()),
                b'"' => break,
                b'\\' => match self.take() {
                    0 => return Err("EOF inside quote".into()),
                    b'n' => b'\n',
                    c @ (b'"' | b'\\') => c,
                    _ => return Err("unknown escape char".into()),
                },
                c => c,
            };
            if self.string.len() >= 2047 {
                return Err("string literal too long".into());
            }
            self.string.push(c);
        }
        self.text.push_str(&String::from_utf8_lossy(&self.string));
        self.ty = STRING;
        self.token = Token::Immediate;
        Ok(())
    }
    fn digits(&mut self, radix: u32, mut value: i32) -> i32 {
        while let Some(d) = (self.peek(0) as char).to_digit(radix) {
            self.pos += 1;
            value = value.wrapping_mul(radix as i32).wrapping_add(d as i32);
        }
        value
    }
    fn number(&mut self) -> Result<i32> {
        let start = self.pos;
        let c = self.take();
        let mut fraction = c == b'.';
        let mut value = 0;
        if c == b'0' && matches!(self.peek(0), b'x' | b'X') {
            self.pos += 1;
            value = self.digits(16, 0);
        } else if !fraction {
            let negative = c == b'-';
            value = self.digits(10, if negative { 0 } else { c as i32 - 48 });
            if self.peek(0) == b'_' {
                self.pos += 1;
                if !(2..=36).contains(&value) {
                    return Err(format!("bad radix in integer constant ({value})"));
                }
                value = self.digits(value as u32, 0);
            } else if self.peek(0) == b'.' && self.peek(1) != b'.' {
                self.pos += 1;
                fraction = true;
            }
            if negative {
                value = value.wrapping_neg();
            }
        }
        if fraction {
            while self.peek(0).is_ascii_digit() {
                self.pos += 1;
            }
        }
        self.text.clear();
        if c == b'.' {
            self.text.push('0');
        }
        self.text
            .push_str(&String::from_utf8_lossy(&self.source[start..self.pos]));
        let number = if fraction {
            hexen_tools::atof(&self.text) as f32
        } else {
            value as f32
        };
        Ok(number.to_bits() as i32)
    }
    fn simple(&mut self) -> bool {
        while self.peek(0) as i8 <= 32 {
            if matches!(self.peek(0), 0 | b'\n') {
                return false;
            }
            self.pos += 1;
        }
        self.text.clear();
        while self.peek(0) as i8 > 32 && !b",;.()[]".contains(&self.peek(0)) {
            let c = self.take();
            self.text.push(c.to_ascii_lowercase() as char);
        }
        true
    }
    // Directives consume input but only a frame reference yields a token.
    fn directive(&mut self) -> Result<bool> {
        self.pos += 1;
        if !self.simple() {
            return Err("hanging $".into());
        }
        match self.text.as_str() {
            "frame" => {
                while self.simple() {
                    if !(0..256).contains(&self.next_frame) {
                        return Err(format!(
                            "bad frame value, {} = {}",
                            self.text, self.next_frame
                        ));
                    }
                    self.frames
                        .entry(self.text.clone())
                        .or_insert((self.frame_count, self.next_frame));
                    self.frame_count += 1;
                    self.next_frame += 1;
                }
            }
            "framevalue" => {
                self.fetch()?;
                self.next_frame = self.int().ok_or("$framevalue : bad frame immediate")?;
            }
            "framesave" | "framerestore" => {
                let save = self.text == "framesave";
                let name = if save { "framesave" } else { "framerestore" };
                if !self.simple() {
                    return Err(format!("${name} : no bookmark"));
                }
                if self.text.len() != 1 || !self.text.as_bytes()[0].is_ascii_lowercase() {
                    return Err(format!("${name} : bad bookmark"));
                }
                let mark = &mut self.marks[(self.text.as_bytes()[0] - b'a') as usize];
                if save {
                    *mark = self.next_frame;
                } else if *mark == -1 {
                    return Err("$framerestore : uninitialized bookmark".into());
                } else {
                    self.next_frame = *mark;
                }
            }
            "cd" | "origin" | "base" | "flags" | "scale" | "skin" => {
                while !matches!(self.peek(0), 0 | b'\n') {
                    self.pos += 1;
                }
            }
            _ => {
                let &(index, value) = self
                    .frames
                    .get(&self.text)
                    .ok_or_else(|| format!("unknown frame macro ${}", self.text))?;
                self.text.clear();
                write!(self.text, "{index}").unwrap();
                self.ty = FLOAT;
                self.token = Token::Immediate;
                self.numbers[0] = (value as f32).to_bits() as i32;
                return Ok(true);
            }
        }
        Ok(false)
    }
    pub fn fetch(&mut self) -> Result<()> {
        loop {
            self.text.clear();
            self.token = Token::Eof;
            self.whitespace()?;
            let start = self.pos;
            let c = self.peek(0);
            let d = self.peek(1);
            match c {
                0 => (),
                b'a'..=b'z' | b'A'..=b'Z' | b'_' => {
                    while self.peek(0).is_ascii_alphanumeric() || self.peek(0) == b'_' {
                        self.pos += 1;
                    }
                    self.text
                        .push_str(std::str::from_utf8(&self.source[start..self.pos]).unwrap());
                    self.token = Token::Name;
                }
                b'"' => self.quoted()?,
                b'\'' => {
                    self.pos += 1;
                    self.token = Token::Immediate;
                    self.ty = VECTOR;
                    for i in 0..3 {
                        self.whitespace()?;
                        self.numbers[i] = self.number()?;
                    }
                    self.whitespace()?;
                    if self.peek(0) != b'\'' {
                        return Err("bad vector".into());
                    }
                    self.pos += 1;
                }
                b'$' => {
                    if !self.directive()? {
                        continue;
                    }
                }
                _ if c.is_ascii_digit() || (matches!(c, b'-' | b'.') && d.is_ascii_digit()) => {
                    self.token = Token::Immediate;
                    self.ty = FLOAT;
                    self.numbers[0] = self.number()?;
                }
                _ => {
                    self.token = Token::Punct;
                    self.pos += 1;
                    match (c, d, self.peek(1)) {
                        (b'(', b'+' | b'-', b')') | (b'.', b'.', b'.') => self.pos += 2,
                        (b'+' | b'-' | b'*' | b'/' | b'=' | b'!' | b'<' | b'>', b'=', _) => {
                            self.pos += 1
                        }
                        (b'+' | b'-' | b'&' | b'|' | b'.', _, _) if c == d => self.pos += 1,
                        (b'{', _, _) => self.braces += 1,
                        (b'}', _, _) => self.braces -= 1,
                        _ if b";(),+*/[]:#=&|!><.-".contains(&c) => (),
                        _ => return Err("unknown punctuation".into()),
                    }
                    self.text
                        .push_str(std::str::from_utf8(&self.source[start..self.pos]).unwrap());
                }
            }
            return Ok(());
        }
    }
}
