// SPDX-License-Identifier: GPL-2.0-or-later
// Copyright (C) 2026 uHexen2 developers
// Copyright (C) 2026 Hexenwail contributors.

//! Inky's configuration dialect: lists can contain lines, text leaves or
//! self-closing names, and settings may be attributes or text elements.

use super::{prefix, terminated};

pub(super) const LETTERS: &[u8] = b"lnpdib";

#[derive(Default)]
pub(super) struct Options {
    pub log: bool,
    pub by_line: bool,
    pub pts: bool,
    pub developer: bool,
    pub ignore_case: bool,
    pub compiled: bool,
}

impl Options {
    pub fn switches(&mut self, token: &[u8]) {
        let mut on = true;
        for &c in token {
            match c {
                b'+' => on = true,
                b'-' => on = false,
                b'l' => self.log = on,
                b'n' => self.by_line = on,
                b'p' => self.pts = on,
                b'd' => self.developer = on,
                b'i' => self.ignore_case = on,
                b'b' => self.compiled = on,
                _ => unreachable!(),
            }
        }
    }
}

pub(super) struct Settings {
    pub options: Options,
    pub search: Vec<Vec<u8>>,
    pub exclude: Vec<Vec<u8>>,
    pub flags: Vec<Vec<u8>>,
    pub logfile: Vec<u8>,
    pub pts_dir: Vec<u8>,
}

fn named(name: &[u8], choices: &[&[u8]]) -> bool {
    choices.iter().any(|choice| name.eq_ignore_ascii_case(choice))
}

fn boolean(text: &[u8], dest: &mut bool) -> bool {
    if named(text, &[b"true", b"yes", b"on", b"1"]) {
        *dest = true;
    } else if named(text, &[b"false", b"no", b"off", b"0"]) {
        *dest = false;
    } else {
        return false;
    }
    true
}

fn blank(c: u8) -> bool {
    matches!(c, b' ' | b'\t' | b'\r' | b'\n')
}

fn horizontal(c: u8) -> bool {
    matches!(c, b' ' | b'\t')
}

fn take_while<'a>(input: &mut &'a [u8], test: impl Fn(u8) -> bool) -> &'a [u8] {
    let len = input.iter().take_while(|&&c| test(c)).count();
    let (part, rest) = input.split_at(len);
    *input = rest;
    part
}

fn decode(mut text: &[u8]) -> Vec<u8> {
    const ENTITIES: &[(&[u8], u8)] = &[
        (b"&amp;", b'&'),
        (b"&lt;", b'<'),
        (b"&gt;", b'>'),
        (b"&quot;", b'"'),
        (b"&apos;", b'\''),
    ];
    take_while(&mut text, blank);
    while text.last().is_some_and(|&c| blank(c)) {
        text = &text[..text.len() - 1];
    }
    let mut result = Vec::with_capacity(text.len());
    while let Some((&c, rest)) = text.split_first() {
        if c == b'&' {
            if let Some(&(name, literal)) = ENTITIES.iter().find(|(s, _)| text.starts_with(s)) {
                result.push(literal);
                text = &text[name.len()..];
                continue;
            }
        }
        result.push(c);
        text = rest;
    }
    result
}

fn attribute<'a>(tag: &mut &'a [u8]) -> Option<(&'a [u8], &'a [u8])> {
    take_while(tag, blank);
    let name = take_while(tag, |c| !horizontal(c) && !matches!(c, b'=' | b'/'));
    if name.is_empty() {
        return None;
    }
    take_while(tag, horizontal);
    let mut value: &[u8] = b"";
    if let Some(rest) = tag.strip_prefix(b"=") {
        *tag = rest;
        take_while(tag, horizontal);
        if let Some((&quote @ (b'"' | b'\''), rest)) = tag.split_first() {
            *tag = rest;
            value = take_while(tag, |c| c != quote);
            if !tag.is_empty() {
                *tag = &tag[1..];
            }
        } else {
            value = take_while(tag, |c| !horizontal(c) && c != b'/');
        }
    }
    Some((prefix(name, 63), prefix(value, 511)))
}

impl Settings {
    pub fn load(input: &[u8]) -> (Self, Option<Vec<u8>>) {
        let mut settings = Self {
            options: Options { ignore_case: true, ..Options::default() },
            search: Vec::new(),
            exclude: Vec::new(),
            flags: Vec::new(),
            logfile: b"mapsearch.log".to_vec(),
            pts_dir: Vec::new(),
        };
        let warning = settings.parse(terminated(input));
        // Only a nonempty list replaces the corresponding defaults.
        if settings.search.is_empty() {
            settings.search.push(b".".to_vec());
        }
        if settings.flags.is_empty() {
            let defaults: &[&[u8]] = &[
                b"spawnflags", b"flags", b"flags2", b"effects", b"items", b"items2",
                b"drawflags", b"artifact_flags",
            ];
            settings.flags.extend(defaults.iter().map(|s| s.to_vec()));
        }
        (settings, warning)
    }

    fn list(&mut self, name: &[u8]) -> Option<&mut Vec<Vec<u8>>> {
        if named(name, &[b"SearchIn", b"SearchIns"]) {
            Some(&mut self.search)
        } else if named(name, &[b"Exclude", b"Excludes"]) {
            Some(&mut self.exclude)
        } else if named(name, &[b"FlagsProperties", b"FlagsProperty"]) {
            Some(&mut self.flags)
        } else {
            None
        }
    }

    fn apply(&mut self, name: &[u8], value: &[u8]) -> bool {
        let opts = &mut self.options;
        if named(name, &[b"Log", b"WriteLog", b"LogToFile"]) {
            boolean(value, &mut opts.log)
        } else if named(name, &[b"SortByLine", b"SortByLineNumber"]) {
            boolean(value, &mut opts.by_line)
        } else if named(name, &[b"Pts", b"WritePts", b"PtsFiles", b"MakePts"]) {
            boolean(value, &mut opts.pts)
        } else if named(name, &[b"IgnoreCase", b"CaseInsensitive"]) {
            boolean(value, &mut opts.ignore_case)
        } else if name.eq_ignore_ascii_case(b"Developer") {
            boolean(value, &mut opts.developer)
        } else if named(name, &[b"CompiledMaps", b"SearchBsp"]) {
            boolean(value, &mut opts.compiled)
        } else if named(name, &[b"LogFile", b"LogFileName"]) {
            self.logfile = prefix(value, 1023).to_vec();
            true
        } else if named(name, &[b"PtsOutputDirectory", b"PtsDirectory"]) {
            self.pts_dir = prefix(value, 1023).to_vec();
            true
        } else {
            false
        }
    }

    fn parse(&mut self, mut input: &[u8]) -> Option<Vec<u8>> {
        let mut stack: Vec<&[u8]> = Vec::new();
        let mut text = Vec::new();
        let mut warning = None;
        while !input.is_empty() {
            text.extend_from_slice(take_while(&mut input, |c| c != b'<'));
            if let Some(comment) = input.strip_prefix(b"<!--") {
                let Some(end) = comment.windows(3).position(|w| w == b"-->") else { break };
                input = &comment[end + 3..];
                continue;
            }
            let Some(end) = input.iter().position(|&c| c == b'>') else { break };
            let tag = &input[1..end];
            input = &input[end + 1..];
            if matches!(tag.first(), Some(b'?' | b'!')) {
                continue;
            }
            if let Some(mut closing) = tag.strip_prefix(b"/") {
                let name = prefix(take_while(&mut closing, |c| !horizontal(c)), 63);
                stack.pop();
                let section = if self.list(name).is_some() {
                    name
                } else {
                    stack.last().copied().unwrap_or_default()
                };
                if let Some(list) = self.list(section) {
                    for line in text.split(|&c| c == b'\n') {
                        let entry = decode(line);
                        if !entry.is_empty() {
                            list.push(entry);
                        }
                    }
                } else {
                    let value = decode(&text);
                    if !value.is_empty() && !self.apply(name, &value) && warning.is_none() {
                        warning = Some([b"ignoring <", name,
                            b"> (unknown setting, or a value it cannot take)"].concat());
                    }
                }
            } else {
                let name_len = tag.iter().take(63).take_while(|&&c| !horizontal(c) && c != b'/').count();
                let (name, mut attrs) = tag.split_at(name_len);
                let mut exclude = false;
                while let Some((key, value)) = attribute(&mut attrs) {
                    if key.eq_ignore_ascii_case(b"exclude") {
                        boolean(value, &mut exclude);
                    } else {
                        self.apply(key, value);
                    }
                }
                if tag.ends_with(b"/") {
                    if !exclude {
                        if let Some(list) = stack.last().and_then(|name| self.list(name)) {
                            list.push(name.to_vec());
                        }
                    }
                } else if stack.len() == 32 {
                    warning.get_or_insert_with(|| [b"nesting is too deep, giving up at <", name, b">"].concat());
                    break;
                } else {
                    stack.push(name);
                }
            }
            text.clear();
        }
        warning
    }
}
