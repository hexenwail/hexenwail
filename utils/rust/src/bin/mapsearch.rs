// SPDX-License-Identifier: GPL-2.0-or-later
// Copyright (C) 2026 uHexen2 developers
// Copyright (C) 2026 Hexenwail contributors.
// Filename handling from utils/common/pathutil.c:
// Copyright (C) 1996-1997 Id Software, Inc.
// Copyright (C) 2005-2012 O.Sezer <sezero@users.sourceforge.net>

//! Entity search for Quake and Hexen II maps. MapSearch is Inky's design,
//! used under his name and with his permission, independently implemented.

#![forbid(unsafe_code)]

#[path = "mapsearch/config.rs"]
mod config;
#[path = "mapsearch/map.rs"]
mod map;
#[path = "mapsearch/number.rs"]
mod number;
#[path = "mapsearch/regex.rs"]
mod regex;

use config::{Options, Settings, LETTERS};
use hexen_tools::os_error;
use map::{Entity, Property};
use number::integer;
use regex::Regex;
use std::borrow::Cow;
use std::cmp::Ordering;
use std::env;
use std::ffi::OsString;
use std::fs::{self, File};
use std::io::{self, BufWriter, Write};
use std::path::Path;
use std::process::ExitCode;

const VERSION: &str = "mapsearch 1.0 (uHexen2 utilities)
MapSearch is Inky's tool; this is his design, under his
name and with his permission.  His original, a Windows
build and his mapping documentation are at
  http://earthday.free.fr/Inkys-Hexen-II-Mapping-Corner/
";

const USAGE: &str = r#"mapsearch 1.0 -- search Quake/Hexen II .map sources for entities.

usage: mapsearch CLASSNAME [PROPERTY] [VALUE] [OPTIONS]

CLASSNAME, PROPERTY and VALUE are regular expressions and must match a
whole name or value, not a part of one -- which is why "func_train.*" is
what also reaches func_train_mp.  Leave one out, or pass "*" or ".*", to
accept anything.  Only CLASSNAME is required.

  Supported syntax: . [abc] [^a-z] \d \D \w \W \s \S | (...) ^ $
                    * + ? {n} {n,} {n,m} and their lazy ? forms

When VALUE is an integer it is also tested against the bits of the flag
properties -- spawnflags and its kin -- so "96" finds any entity with both
the 32 and 64 boxes checked, whatever else is checked alongside them.

OPTIONS is a run of these letters, each switched on by a preceding '+'
(the default) or off by a '-'.  Letters left out keep their config value.
  l  write the results to a log file as well
  n  sort by line number instead of classname, targetname, property
  p  write a TrenchBroom .pts point file beside each matching map
  i  ignore case when matching (on unless the config says otherwise)
  d  report what is being read and skipped, on stderr
  b  also search compiled maps: .bsp files, and maps/*.bsp inside .pak
     files, so Raven's shipped maps can be searched straight from data1

  --config=FILE   read this config instead of looking for one
  --help          this text
  --version       version information

Where to search, what to skip and which properties hold bit flags all come
from mapsearch-config.xml; without one, the current directory is searched
recursively.  See utils/mapsearch/README for the whole story.

Note for Unix shells: quote the '*' shorthand, or the shell will expand it
to the file names in the current directory before mapsearch ever sees it.

examples:
  mapsearch '*' spawnflags 64        entities with the 64 box checked
  mapsearch '*' light 250            any classname whose light value is 250
  mapsearch '*' '*' '.*\.wav'        any property naming a wav file
  mapsearch func_monsterspawner spawnflags 16    spawners set to spiders
  mapsearch monster_fallen_angel_lord classname  one line per angel lord

exit status: 0 if something matched, 1 if nothing did, 2 on error.

MapSearch is Inky's tool and this is his design, under his name and with
his permission.  His original, a Windows build, and the rest of his Hexen II
mapping documentation are at
  http://earthday.free.fr/Inkys-Hexen-II-Mapping-Corner/
"#;

fn space(c: u8) -> bool {
    c.is_ascii_whitespace() || c == 11
}

fn prefix(s: &[u8], max: usize) -> &[u8] {
    &s[..s.len().min(max)]
}

fn terminated(s: &[u8]) -> &[u8] {
    s.split(|&c| c == 0).next().unwrap_or_default()
}

// Keep map text, paths and patterns as bytes (old maps needn't be UTF-8).
#[cfg(unix)]
fn path(bytes: &[u8]) -> Cow<'_, Path> {
    use std::os::unix::ffi::OsStrExt;
    Cow::Borrowed(Path::new(std::ffi::OsStr::from_bytes(bytes)))
}

#[cfg(not(unix))]
fn path(bytes: &[u8]) -> Cow<'_, Path> {
    match String::from_utf8_lossy(bytes) {
        Cow::Borrowed(s) => Cow::Borrowed(Path::new(s)),
        Cow::Owned(s) => Cow::Owned(s.into()),
    }
}

fn separator(c: u8) -> bool {
    c == b'/' || cfg!(windows) && c == b'\\'
}

fn extension(name: &[u8], ext: &[u8]) -> bool {
    name[name.len().saturating_sub(ext.len())..].eq_ignore_ascii_case(ext)
}

fn message(parts: &[&[u8]]) {
    let mut stderr = io::stderr().lock();
    for part in parts {
        let _ = stderr.write_all(part);
    }
    let _ = stderr.write_all(b"\n");
}

fn warning(file: &[u8], reason: &[u8]) {
    message(&[b"mapsearch: ", file, b": ", prefix(reason, 511)]);
}

fn create(name: &[u8]) -> Result<BufWriter<File>, Vec<u8>> {
    File::create(path(name)).map(BufWriter::new).map_err(|e| {
        [b"cannot write ", name, b": ", os_error(&e).as_bytes()].concat()
    })
}

fn load(name: &[u8]) -> Result<Vec<u8>, Vec<u8>> {
    use std::io::Read;
    let file = File::open(path(name))
        .map_err(|e| format!("cannot open: {}", os_error(&e)).into_bytes())?;
    let length = file.metadata().map_err(|_| b"cannot determine the file size".to_vec())?.len();
    // The original reader uses whatever bytes fread obtained, including a
    // short read. Only failure to open or size the file is fatal.
    let mut data = Vec::with_capacity(length as usize);
    let _ = file.take(length).read_to_end(&mut data);
    Ok(data)
}

fn find_config(exe: &[u8]) -> Vec<u8> {
    const FILE: &[u8] = b"mapsearch-config.xml";
    if let Some(env) = env::var_os("MAPSEARCH_CONFIG").filter(|p| !p.is_empty()) {
        return env.into_encoded_bytes();
    }
    if path(FILE).is_file() {
        return FILE.to_vec();
    }
    if let Some(i) = prefix(exe, 1023).iter().rposition(|&c| separator(c)) {
        if i != 0 {
            let candidate = [&exe[..=i], FILE].concat();
            if path(prefix(&candidate, 1023)).is_file() {
                return candidate;
            }
        }
    }
    Vec::new()
}

fn settings(exe: &[u8], config: Option<&[u8]>, switches: &[&[u8]]) -> Result<Settings, Vec<u8>> {
    let mut cli = Options::default();
    for token in switches {
        cli.switches(token);
    }
    let discovered;
    let file = match config {
        Some(file) => file,
        None => {
            discovered = find_config(exe);
            &discovered
        }
    };
    let file = prefix(file, 1023);
    let data = if file.is_empty() {
        Vec::new()
    } else {
        match load(file) {
            Ok(data) => {
                if cli.developer {
                    message(&[b"[dev] config: ", file]);
                }
                data
            }
            Err(err) if config.is_some() => return Err([file, b": ", &err].concat()),
            Err(err) => {
                warning(file, &err);
                Vec::new()
            }
        }
    };
    let (mut settings, warn) = Settings::load(&data);
    if let Some(warn) = warn {
        warning(file, &warn);
    }
    for token in switches {
        settings.options.switches(token);
    }
    if file.is_empty() && settings.options.developer {
        message(&[b"[dev] no config file found; searching \".\" with the built-in defaults"]);
    }
    Ok(settings)
}

fn pattern(raw: &[u8]) -> &[u8] {
    if raw.is_empty() || raw == b"*" { b".*" } else { raw }
}

fn compile(raw: &[u8], ignore_case: bool, kind: &[u8]) -> Result<Regex, Vec<u8>> {
    let expr = pattern(raw);
    Regex::compile(expr, ignore_case).map_err(|reason| {
        [b"bad ", kind, b" pattern \"", expr, b"\": ", reason.as_bytes()].concat()
    })
}

struct Filters {
    class: Regex,
    property: Regex,
    value: Regex,
    bits: Option<i32>,
    exclude: Vec<Regex>,
}

impl Filters {
    fn new(settings: &Settings, [class, property, value]: [&[u8]; 3]) -> Result<Self, Vec<u8>> {
        let fold = settings.options.ignore_case;
        Ok(Self {
            class: compile(class, fold, b"classname")?,
            property: compile(property, fold, b"property")?,
            value: compile(value, fold, b"value")?,
            bits: integer(value),
            exclude: settings.exclude.iter().map(|s| compile(s, true, b"exclude")).collect::<Result<_, _>>()?,
        })
    }

    fn excluded(&mut self, file: &[u8], name: &[u8]) -> bool {
        if self.exclude.is_empty() {
            return false;
        }
        let mut normalized = [0; 1023];
        let normalized = &mut normalized[..file.len()];
        for (out, &c) in normalized.iter_mut().zip(file) {
            *out = if c == b'\\' { b'/' } else { c };
        }
        if self.exclude.iter_mut().any(|r| r.matches(normalized) || r.matches(name)) {
            return true;
        }
        for c in normalized.iter_mut() {
            if *c == b'/' {
                *c = b'\\';
            }
        }
        self.exclude.iter_mut().any(|r| r.matches(normalized))
    }
}

struct Hit<'a> {
    entity: Entity<'a>,
    sequence: usize,
    prop: Property<'a>,
    flags: i32,
}

fn compare(a: &[u8], b: &[u8]) -> Ordering {
    // q_strcasecmp compares folded signed chars, including the terminator.
    fn folded(bytes: &[u8]) -> impl Iterator<Item = i8> + '_ {
        bytes.iter().map(|c| c.to_ascii_lowercase() as i8).chain([0])
    }
    folded(a).cmp(folded(b))
}

fn plural(n: usize) -> &'static str {
    if n == 1 { "" } else { "s" }
}

// C's %.6g chooses notation using the decimal exponent *after* rounding.
fn coordinate(out: &mut Vec<u8>, value: f64) {
    if value.is_sign_negative() {
        out.push(b'-');
    }
    let value = value.abs();
    if value == 0.0 {
        out.push(b'0');
    } else if !value.is_finite() {
        out.extend_from_slice(if value.is_nan() { b"nan" } else { b"inf" });
    } else if value < 1e6 && value.fract() == 0.0 {
        write!(out, "{}", value as u32).unwrap();
    } else {
        let scientific = format!("{value:.5e}");
        let (mantissa, exp) = scientific.split_once('e').unwrap();
        let exp: i32 = exp.parse().unwrap();
        if !(-4..6).contains(&exp) {
            let digits = mantissa.trim_end_matches('0').trim_end_matches('.');
            write!(out, "{digits}e{exp:+03}").unwrap();
        } else {
            let places = (5 - exp) as usize;
            write!(out, "{value:.places$}").unwrap();
            if places > 0 {
                while out.last() == Some(&b'0') {
                    out.pop();
                }
                if out.last() == Some(&b'.') {
                    out.pop();
                }
            }
        }
    }
}

fn field(out: &mut Vec<u8>, parts: &[&[u8]], limit: usize, width: usize) {
    let start = out.len();
    for part in parts {
        out.extend_from_slice(prefix(part, start + limit - out.len()));
    }
    out.resize(out.len().max(start + width), b' ');
    out.push(b' ');
}

impl Hit<'_> {
    fn order(&self, other: &Self, by_line: bool) -> Ordering {
        let line = self.prop.line.cmp(&other.prop.line);
        if by_line {
            return line.then_with(|| self.prop.key.cmp(other.prop.key));
        }
        compare(self.entity.class, other.entity.class)
            .then_with(|| compare(self.entity.target, other.entity.target))
            .then_with(|| compare(self.prop.key, other.prop.key))
            .then(line)
    }

    fn print(&self, out: &mut Vec<u8>) {
        write!(out, "    Line {:6}:  ", self.prop.line).unwrap();
        field(out, &[b"(", self.entity.class, b")"], 127, 24);
        let target = self.entity.target;
        let dot: &[u8] = if target.is_empty() { b"" } else { b"." };
        field(out, &[target, dot, self.prop.key], 511, 30);
        out.extend_from_slice(b"== ");
        out.extend_from_slice(self.prop.value);
        if self.flags > 0 {
            out.push(b' ');
            let mut bits = self.flags;
            while bits != 0 {
                write!(out, "[{}]", bits & -bits).unwrap();
                bits &= bits - 1;
            }
        }
        out.extend_from_slice(b"   at ");
        for c in self.entity.origin {
            out.push(b' ');
            coordinate(out, c);
        }
        if !self.entity.has_origin {
            out.extend_from_slice(b"  [brush]");
        }
        out.push(b'\n');
    }
}

fn write_pts(settings: &Settings, file: &[u8], hits: &[Hit]) {
    let base = file.iter().rposition(|&c| separator(c)).map_or(0, |i| i + 1);
    let mut output = if settings.pts_dir.is_empty() {
        let dot = file[base..].iter().rposition(|&c| c == b'.').map(|i| i + base);
        let end = dot.filter(|&i| i != 0).unwrap_or(file.len());
        file[..end].to_vec()
    } else {
        let stem = file[base..].split(|&c| c == b'.').next().unwrap_or_default();
        [settings.pts_dir.as_slice(), b"/", prefix(stem, 255)].concat()
    };
    output.extend_from_slice(b".pts");
    output.truncate(1023);
    let mut pts = match create(&output) {
        Ok(pts) => pts,
        Err(err) => {
            message(&[b"mapsearch: ", &err]);
            return;
        }
    };
    let mut previous = None;
    let mut count = 0;
    for hit in hits {
        if previous == Some(hit.sequence) {
            continue;
        }
        previous = Some(hit.sequence);
        for (axis, value) in hit.entity.origin.into_iter().enumerate() {
            if axis != 0 {
                let _ = pts.write_all(b" ");
            }
            if value.is_nan() {
                let _ = pts.write_all(if value.is_sign_negative() { b"-nan" } else { b"nan" });
            } else {
                let _ = write!(pts, "{value:.6}");
            }
        }
        let _ = pts.write_all(b"\n");
        count += 1;
    }
    drop(pts);
    if settings.options.developer {
        message(&[b"[dev] wrote ", &output, format!(" ({count} point{})", plural(count)).as_bytes()]);
    }
}

#[derive(Default)]
struct Totals {
    scanned: usize,
    entities: usize,
    matched: usize,
    results: usize,
}

struct Search<'a> {
    settings: &'a Settings,
    filters: Filters,
    totals: Totals,
    log: Option<BufWriter<File>>,
    line: Vec<u8>,
}

impl Search<'_> {
    fn emit(&mut self) {
        let _ = io::stdout().write_all(&self.line);
        if let Some(log) = &mut self.log {
            let _ = log.write_all(&self.line);
        }
        self.line.clear();
    }

    fn dev(&self, action: &[u8], file: &[u8]) {
        if self.settings.options.developer {
            message(&[b"[dev] ", action, b" ", file]);
        }
    }

    fn scan(&mut self, file: &[u8], data: &[u8], packed: bool) {
        self.totals.scanned += 1;
        let mut hits = Vec::new();
        let filters = &mut self.filters;
        let warn = map::scan(data, packed || extension(file, b".bsp"), |entity, props| {
            self.totals.entities += 1;
            if !filters.class.matches(entity.class) {
                return;
            }
            for &prop in props {
                if !filters.property.matches(prop.key) {
                    continue;
                }
                let flags = if self.settings.flags.iter().any(|name| name.eq_ignore_ascii_case(prop.key)) {
                    integer(prop.value).unwrap_or_default()
                } else {
                    0
                };
                if filters.value.matches(prop.value) || filters.bits.is_some_and(|bits| {
                    bits != 0 && flags & bits == bits
                }) {
                    hits.push(Hit { entity, sequence: self.totals.entities, prop, flags });
                }
            }
        });
        if let Some(warn) = warn {
            warning(file, &warn);
        }
        if hits.is_empty() {
            return;
        }
        self.totals.matched += 1;
        self.totals.results += hits.len();
        // Points follow entity order, not the sort order of the display.
        if self.settings.options.pts && !packed {
            write_pts(self.settings, file, &hits);
        }
        hits.sort_by(|a, b| a.order(b, self.settings.options.by_line));
        self.line.push(b'\n');
        self.line.extend_from_slice(file);
        let suffix = if hits.len() == 1 { "" } else { "es" };
        writeln!(self.line, " -- {} match{suffix}", hits.len()).unwrap();
        self.emit();
        for hit in hits {
            hit.print(&mut self.line);
            self.emit();
        }
    }

    fn read(&mut self, file: &[u8], pak: bool) {
        self.dev(b"reading", file);
        let data = match load(file) {
            Ok(data) => data,
            Err(err) => {
                if !pak {
                    self.totals.scanned += 1;
                }
                warning(file, &err);
                return;
            }
        };
        if !pak {
            self.scan(file, &data, false);
            return;
        }
        match map::pak(&data) {
            Ok(maps) => {
                for (name, bytes) in maps {
                    let label = [file, b":", name].concat();
                    self.dev(b"reading", &label);
                    self.scan(&label, bytes, true);
                }
            }
            Err(err) => warning(file, err.as_bytes()),
        };
    }

    fn walk(&mut self, dir: &[u8], depth: usize) {
        if depth > 64 {
            warning(dir, b"too deep, not descending further");
            return;
        }
        let Ok(entries) = fs::read_dir(path(dir)) else { return };
        let mut names: Vec<_> = entries.filter_map(Result::ok).map(|e| e.file_name()).collect();
        names.sort_unstable();
        let mut file = dir.to_vec();
        file.push(b'/');
        for name in names {
            let name = name.as_encoded_bytes();
            file.truncate(dir.len() + 1);
            file.extend_from_slice(name);
            let file = prefix(&file, 1023);
            let Ok(meta) = fs::metadata(path(file)) else { continue };
            if meta.is_dir() {
                if self.filters.excluded(file, name) {
                    self.dev(b"skipping excluded directory", file);
                } else {
                    self.walk(file, depth + 1);
                }
            } else if meta.is_file() {
                let pak = extension(name, b".pak");
                if extension(name, b".map") || self.settings.options.compiled && (pak || extension(name, b".bsp")) {
                    if self.filters.excluded(file, name) {
                        self.dev(b"skipping excluded file", file);
                    } else {
                        self.read(file, pak);
                    }
                }
            }
        }
    }

    fn run(&mut self, [class, key, value]: [&[u8]; 3]) -> ExitCode {
        for part in [b"mapsearch: classname \"", pattern(class), b"\", property \"", pattern(key),
                     b"\", value \"", pattern(value), b"\""] {
            self.line.extend_from_slice(part);
        }
        if self.filters.bits.is_some() {
            self.line.extend_from_slice(b"  (an integer: also matched against flag bits)");
        }
        self.line.push(b'\n');
        self.emit();
        for root in &self.settings.search {
            match fs::metadata(path(root)) {
                Ok(meta) if meta.is_dir() => {
                    self.dev(b"searching", root);
                    self.walk(root, 0);
                }
                Ok(meta) if meta.is_file() => self.read(root, false),
                _ => warning(root, b"no such directory"),
            }
        }
        let Totals { scanned, entities, matched, results } = self.totals;
        let suffix = if entities == 1 { "y" } else { "ies" };
        writeln!(self.line,
            "\nsearched {scanned} map file{} ({entities} entit{suffix}); {matched} file{} matched, {results} result{}",
            plural(scanned), plural(matched), plural(results)).unwrap();
        self.emit();
        if self.log.take().is_some() {
            message(&[b"mapsearch: results also written to ", &self.settings.logfile]);
        }
        if results == 0 { ExitCode::FAILURE } else { ExitCode::SUCCESS }
    }
}

fn run(args: &[OsString]) -> Result<ExitCode, Vec<u8>> {
    let mut config = None;
    let mut switches = Vec::new();
    let mut positional: [&[u8]; 3] = [b""; 3];
    let mut count = 0;
    let mut iter = args.iter().map(|s| s.as_encoded_bytes());
    let exe = iter.next().unwrap_or_default();
    while let Some(arg) = iter.next() {
        match arg {
            b"--help" | b"-help" | b"/?" => {
                print!("{USAGE}");
                return Ok(ExitCode::SUCCESS);
            }
            b"--version" => {
                print!("{VERSION}");
                return Ok(ExitCode::SUCCESS);
            }
            b"--config" if iter.len() > 0 => {
                config = iter.next();
                continue;
            }
            _ => (),
        }
        if let Some(file) = arg.strip_prefix(b"--config=") {
            config = Some(file);
            continue;
        }
        if (count == 3 || matches!(arg.first(), Some(b'+' | b'-')))
            && arg.iter().all(|c| matches!(c, b'+' | b'-') || LETTERS.contains(c))
            && arg.iter().any(|c| LETTERS.contains(c))
        {
            switches.push(arg);
            continue;
        }
        if arg.starts_with(b"--") || arg.strip_prefix(b"-").is_some_and(|rest| {
            !rest.is_empty() && rest.iter().all(u8::is_ascii_alphabetic)
        }) {
            return Err([b"unknown option \"", arg, b"\"; option letters are [", LETTERS, b"]"].concat());
        }
        if count == 3 {
            return Err([b"unexpected argument \"", arg, b"\""].concat());
        }
        positional[count] = arg;
        count += 1;
    }
    if count == 0 {
        print!("{USAGE}");
        return Ok(ExitCode::from(2));
    }
    let settings = settings(exe, config, &switches)?;
    let filters = Filters::new(&settings, positional)?;
    let log = settings.options.log.then(|| create(&settings.logfile)).transpose()?;
    let mut search = Search {
        settings: &settings,
        filters,
        totals: Totals::default(),
        log,
        line: Vec::new(),
    };
    Ok(search.run(positional))
}

// MapSearch uses grep-like status codes, and reserves stdout for results.
fn main() -> ExitCode {
    match run(&env::args_os().collect::<Vec<_>>()) {
        Ok(status) => status,
        Err(err) => {
            message(&[b"mapsearch: ", &err]);
            ExitCode::from(2)
        }
    }
}
