// SPDX-License-Identifier: GPL-2.0-or-later
// Replay of engine/h2shared/cvar.c. Copyright (C) 1996-1997 Id Software, Inc.
// Copyright (C) 2008-2010 O.Sezer <sezero@users.sourceforge.net>
// Copyright (C) 2026 Hexenwail contributors.

use cvar_rs::cvar::*;
use std::cell::RefCell;
use std::ffi::{c_char, c_void, CStr, VaList};
use std::fmt::Write;
use std::process::Command;
use std::ptr;

const TRACE: &str = include_str!("fixtures/cvar.txt");
const GUARD: u8 = 0xa5;

extern "C" {
    fn alarm(seconds: u32) -> u32;
    fn vsnprintf(out: *mut c_char, n: usize, fmt: *const c_char, args: VaList) -> i32;
    fn open_memstream(data: *mut *mut c_char, n: *mut usize) -> *mut c_void;
    fn fclose(file: *mut c_void) -> i32;
    fn free(p: *mut c_void);
}

fn encode(data: &[u8]) -> String {
    let mut text = String::new();
    for &b in data {
        if b.is_ascii_graphic() && !matches!(b, b'%' | b'|') {
            text.push(b as char);
        } else {
            write!(text, "%{b:02x}").unwrap();
        }
    }
    text
}

fn decode(mut s: &str) -> Vec<u8> {
    let mut data = Vec::new();
    while !s.is_empty() {
        if s.starts_with('%') {
            data.push(u8::from_str_radix(&s[1..3], 16).unwrap());
            s = &s[3..];
        } else {
            data.push(s.as_bytes()[0]);
            s = &s[1..];
        }
    }
    data
}

// Quarantine frees as in the generator. Check both guard bands and poison
// after a free, and compare the allocation *index*, not just live vs literal.
struct Block {
    bytes: Vec<u8>,
    freed: bool,
}

impl Block {
    fn data(&self) -> *const c_char {
        self.bytes.as_ptr().wrapping_add(17).cast()
    }

    fn check(&self) {
        let end = self.bytes.len() - 16;
        assert!(self.bytes[..17].iter().all(|&b| b == GUARD));
        assert!(self.bytes[end..].iter().all(|&b| b == GUARD));
        if self.freed {
            assert!(self.bytes[17..end].iter().all(|&b| b == 0xdd));
        } else {
            assert!(self.bytes[17..end].contains(&0));
        }
    }
}

type Cmd = unsafe extern "C" fn();

#[derive(Default)]
struct Host {
    zone: Vec<Block>,
    nodes: Vec<*mut CvarC>,
    commands: Vec<(&'static CStr, Cmd)>,
    argv: Vec<*const c_char>,
    callbacks: usize,
    events: String,
}

impl Host {
    fn index(&self, v: *const CvarC) -> i32 {
        if v.is_null() { return -1; }
        self.nodes.iter().position(|&p| ptr::eq(p, v)).unwrap() as i32
    }

    fn allocation(&self, p: *const c_char) -> Option<usize> {
        self.zone.iter().position(|b| b.data() == p).inspect(|&i| {
            assert!(!self.zone[i].freed, "stale allocation {i}");
        })
    }

    unsafe fn storage(&self, p: *const c_char) -> String {
        if p.is_null() { return "-".into(); }
        let id = self.allocation(p).map_or(-1, |i| i as i32);
        format!("{id}:{}", encode(CStr::from_ptr(p).to_bytes()))
    }

    fn command(&self, name: &CStr) -> Option<Cmd> {
        self.commands.iter().find(|(s, _)| *s == name).map(|&(_, f)| f)
    }
}

// A child executes one case on one thread. Do not hold any RefCell borrow
// across a mutating cvar call: the command and callback paths re-enter.
thread_local! { static HOST: RefCell<Host> = RefCell::default(); }

macro_rules! event {
    ($($arg:tt)*) => {
        HOST.with_borrow_mut(|h| writeln!(h.events, $($arg)*).unwrap())
    };
}

#[no_mangle]
unsafe extern "C" fn Z_Malloc(size: i32, zone: i32) -> *mut c_void {
    assert!(size > 0);
    let n = size as usize;
    let mut bytes = vec![GUARD; n + 33];
    bytes[17..17 + n].fill(0);
    let p = bytes.as_mut_ptr().add(17);
    HOST.with_borrow_mut(|h| {
        writeln!(h.events, "malloc {} {size} {zone}", h.zone.len()).unwrap();
        h.zone.push(Block { bytes, freed: false });
    });
    p.cast()
}

#[no_mangle]
unsafe extern "C" fn Z_Strdup(s: *const c_char) -> *mut c_char {
    let s = CStr::from_ptr(s);
    event!("dup {}", encode(s.to_bytes()));
    let n = s.to_bytes_with_nul().len();
    let p = Z_Malloc(n as i32, 1).cast();
    ptr::copy_nonoverlapping(s.as_ptr(), p, n);
    p
}

#[no_mangle]
unsafe extern "C" fn Z_Free(p: *mut c_void) {
    HOST.with_borrow_mut(|h| {
        let i = h.allocation(p.cast()).expect("free outside zone");
        writeln!(h.events, "free {i}").unwrap();
        let block = &mut h.zone[i];
        block.check();
        let end = block.bytes.len() - 16;
        block.bytes[17..end].fill(0xdd);
        block.freed = true;
    });
}

#[no_mangle]
unsafe extern "C" fn q_snprintf(out: *mut c_char, n: usize, fmt: *const c_char, args: ...) -> i32 {
    vsnprintf(out, n, fmt, args)
}

#[no_mangle]
unsafe extern "C" fn q_strcasecmp(a: *const c_char, b: *const c_char) -> i32 {
    let lower = |p| CStr::from_ptr(p).to_bytes().iter().map(u8::to_ascii_lowercase);
    lower(a).cmp(lower(b)) as i32
}

#[no_mangle]
unsafe extern "C" fn CON_Printf(flags: u32, fmt: *const c_char, args: ...) {
    let mut buf = [0; 2048];
    let n = vsnprintf(buf.as_mut_ptr().cast(), buf.len(), fmt, args) as usize;
    assert!(n < buf.len());
    event!("print {flags} {}", encode(&buf[..n]));
}

#[no_mangle]
unsafe extern "C" fn Cmd_AddCommand(name: *const c_char, f: Option<Cmd>) {
    let name = CStr::from_ptr(name);
    event!("add {}", name.to_str().unwrap());
    HOST.with_borrow_mut(|h| h.commands.push((name, f.unwrap())));
}

#[no_mangle]
unsafe extern "C" fn Cmd_Exists(name: *const c_char) -> i32 {
    let name = CStr::from_ptr(name);
    event!("exists {}", name.to_str().unwrap());
    HOST.with_borrow(|h| h.command(name).is_some() as i32)
}

#[no_mangle]
extern "C" fn Cmd_Argc() -> i32 {
    HOST.with_borrow(|h| h.argv.len() as i32)
}

#[no_mangle]
extern "C" fn Cmd_Argv(i: i32) -> *const c_char {
    HOST.with_borrow(|h| h.argv.get(i as usize).copied().unwrap_or(c"".as_ptr()))
}

unsafe extern "C" fn record(v: *mut CvarC) {
    let (n, id) = HOST.with_borrow_mut(|h| {
        h.callbacks += 1;
        (h.callbacks, h.index(v))
    });
    event!("callback {n} {id} {} {:08x} {} {}", Cvar_ConfigDirty(), (*v).value.to_bits(),
        (*v).integer, encode(CStr::from_ptr((*v).string).to_bytes()));
}

unsafe extern "C" fn set_self(v: *mut CvarC) {
    record(v);
    Cvar_Set((*v).name, c"again".as_ptr());
}

unsafe extern "C" fn set_other(v: *mut CvarC) {
    record(v);
    Cvar_Set(c"other".as_ptr(), c"from-callback".as_ptr());
}

unsafe fn order(mut prev: *const c_char, flags: u32) {
    HOST.with_borrow_mut(|h| {
        h.events.push_str("order");
        for _ in 0..=h.nodes.len() {
            let v = Cvar_FindVarAfter(prev, flags);
            if v.is_null() {
                h.events.push('\n');
                return;
            }
            let i = h.index(v);
            write!(h.events, " {i}").unwrap();
            prev = (*v).name;
        }
        panic!("unterminated enumeration");
    });
}

unsafe fn state() {
    HOST.with_borrow_mut(|h| {
        writeln!(h.events, "state {} {} {}", Cvar_ConfigDirty(), h.commands.len(), h.callbacks).unwrap();
    });
    order(c"".as_ptr(), 0);
    HOST.with_borrow_mut(|h| {
        for b in &h.zone { b.check(); }
        for (i, &p) in h.nodes.iter().enumerate() {
            let v = &*p;
            let name = CStr::from_ptr(v.name).to_str().unwrap();
            let next = h.index(v.next);
            let value = h.storage(v.string);
            let default = h.storage(v.default_string);
            writeln!(h.events, "node {i} {name} {} {:08x} {} {} {next} {value} {default}",
                v.flags, v.value.to_bits(), v.integer, v.callback.is_some() as u8).unwrap();
        }
    });
}

unsafe fn with_config(check: impl FnOnce(&[u8])) {
    let mut data = ptr::null_mut();
    let mut size = 0;
    let f = open_memstream(&mut data, &mut size);
    assert!(!f.is_null());
    Cvar_WriteVariables(f);
    assert_eq!(fclose(f), 0);
    check(std::slice::from_raw_parts(data.cast(), size));
    free(data.cast());
}

// Retain original declaration storage across operations. All input strings
// start at odd offsets and are checked through the trailing NUL and guards.
struct Input {
    bytes: Vec<u8>,
    original: String,
}

impl Input {
    fn new(text: &str) -> Self {
        let mut bytes = vec![GUARD];
        bytes.extend(decode(text));
        bytes.extend([0, GUARD]);
        Self { bytes, original: text.into() }
    }

    fn ptr(&self) -> *const c_char { self.bytes.as_ptr().wrapping_add(1).cast() }

    fn check(&self) {
        let end = self.bytes.len() - 2;
        assert_eq!(self.bytes[0], GUARD);
        assert_eq!(self.bytes[end..], [0, GUARD]);
        assert_eq!(encode(&self.bytes[1..end]), self.original);
    }
}

unsafe fn execute(op: &str, args: &[Input]) {
    let arg = |i: usize| args[i].ptr();
    let number = |i: usize| args[i].original.parse::<usize>().unwrap();
    let float = |i: usize| args[i].original.parse::<f32>().unwrap();
    let node = |i| HOST.with_borrow(|h| h.nodes[number(i)]);
    match op {
        "node" => {
            let mut v: CvarC = std::mem::zeroed();
            v.name = arg(0);
            v.string = arg(1).cast_mut();
            v.flags = number(2) as u32;
            if args.len() == 4 { v.callback = Some(record); }
            HOST.with_borrow_mut(|h| h.nodes.push(Box::into_raw(Box::new(v))));
        }
        "state" => state(),
        "reg" => Cvar_RegisterVariable(node(0)),
        "init" => Cvar_Init(),
        "find" => {
            let v = Cvar_FindVar(arg(0));
            let i = HOST.with_borrow(|h| h.index(v));
            event!("found {i}");
        }
        "alias" => Cvar_RegisterAlias(node(0), node(1)),
        "cb" => {
            let callbacks: [CvarCallback; 4] = [None, Some(record), Some(set_self), Some(set_other)];
            Cvar_SetCallback(node(0), callbacks[number(1)]);
        }
        "set" => Cvar_Set(arg(0), arg(1)),
        "quick" => Cvar_SetQuick(node(0), arg(1)),
        "value" => Cvar_SetValue(arg(0), float(1)),
        "valueq" => Cvar_SetValueQuick(node(0), float(1)),
        "rom" => Cvar_SetROM(arg(0), arg(1)),
        "romval" => Cvar_SetValueROM(arg(0), float(1)),
        "lock" => Cvar_LockVar(arg(0)),
        "unlock" => Cvar_UnlockVar(arg(0)),
        "unlockall" => Cvar_UnlockAll(),
        "reset" => Cvar_Reset(arg(0)),
        "legacy" => (*node(0)).default_string = ptr::null_mut(),
        "number" => event!("number {:08x}", Cvar_VariableValue(arg(0)).to_bits()),
        "string" => {
            let s = HOST.with_borrow(|h| h.storage(Cvar_VariableString(arg(0))));
            event!("string {s}");
        }
        "has" => {
            let v = if args[0].original == "-" { ptr::null_mut() } else { node(0) };
            let s = args.get(1).map_or(ptr::null(), Input::ptr);
            event!("has {}", Cvar_HasValue(v, s));
        }
        "order" => order(arg(0), number(1) as u32),
        "dirty" => event!("dirty {}", Cvar_ConfigDirty()),
        "mark" => Cvar_MarkConfigDirty(),
        "written" => Cvar_ConfigWritten(),
        "write" => with_config(|bytes| event!("config {} {}", bytes.len(), encode(bytes))),
        "dispatch" | "cmd" => {
            HOST.with_borrow_mut(|h| h.argv = args.iter().map(Input::ptr).collect());
            if op == "dispatch" {
                let handled = Cvar_Command();
                event!("handled {handled}");
            } else {
                let f = HOST.with_borrow(|h| h.command(CStr::from_ptr(arg(0))).unwrap());
                f();
            }
        }
        _ => panic!("unknown operation {op}"),
    }
}

fn replay(case: &str) {
    let mut records = case.split("\n> ");
    let name = records.next().unwrap();
    let mut inputs = Vec::new();
    for (i, record) in records.enumerate() {
        let (op, expected) = record.split_once('\n').unwrap_or((record, ""));
        let mut fields = op.split('|');
        let verb = fields.next().unwrap();
        let start = inputs.len();
        inputs.extend(fields.map(Input::new));
        unsafe { execute(verb, &inputs[start..]); }
        let actual = HOST.with_borrow_mut(|h| std::mem::take(&mut h.events));
        assert_eq!(actual.strip_suffix('\n').unwrap_or(&actual), expected, "{name} step {i}: {op}");
    }
    for input in inputs { input.check(); }
}

#[test]
fn layout() {
    let observed = [CvarC_sizeof(), CvarC_alignof(), CvarC_offsetof_name(), CvarC_offsetof_string(),
        CvarC_offsetof_flags(), CvarC_offsetof_value(), CvarC_offsetof_integer(),
        CvarC_offsetof_callback(), CvarC_offsetof_next(), CvarC_offsetof_default_string()];
    let expected: Vec<usize> = TRACE.lines().next().unwrap().strip_prefix("layout ").unwrap()
        .split_whitespace().map(|s| s.parse().unwrap()).collect();
    assert_eq!(observed.as_slice(), expected);
    assert!(CvarC_offsetof_default_string() > CvarC_offsetof_next());
}

// Keep the gamecode preference and saved slots, not the transient mod slots.
unsafe fn mod_config() {
    use cvar_rs::pr_mod_cvars::{nomonsters, sv_gamecode, PR_RegisterGameCvars};
    Cvar_RegisterVariable(&raw mut sv_gamecode);
    Cvar_RegisterVariable(&raw mut nomonsters);
    PR_RegisterGameCvars();
    Cvar_ConfigWritten();
    for name in [c"nomonsters", c"gamecfg", c"scratch1", c"scratch2", c"scratch3", c"scratch4"] {
        Cvar_Set(name.as_ptr(), c"7".as_ptr());
        assert_eq!(Cvar_VariableValue(name.as_ptr()), 7.0, "{name:?}");
    }
    assert_eq!(Cvar_ConfigDirty(), 0);
    for (name, value) in [(c"sv_gamecode", c"3"), (c"savedgamecfg", c"5"), (c"saved1", c"1"), (c"saved2", c"2"),
                          (c"saved3", c"3"), (c"saved4", c"4")] {
        Cvar_Set(name.as_ptr(), value.as_ptr());
    }
    assert_ne!(Cvar_ConfigDirty(), 0);
    with_config(|bytes| assert_eq!(bytes,
        b"saved4 \"4\"\nsaved3 \"3\"\nsaved2 \"2\"\nsaved1 \"1\"\nsavedgamecfg \"5\"\nsv_gamecode \"3\"\n"));
}

fn run_case(name: &str) {
    let out = Command::new(std::env::current_exe().unwrap())
        .args(["--exact", "replay_cases"]).env("CVAR_REPLAY_CASE", name).output().unwrap();
    let stdout = String::from_utf8_lossy(&out.stdout);
    assert!(out.status.success() && stdout.contains("test replay_cases ... ok"),
        "{name}: {}\n{stdout}\n{}", out.status, String::from_utf8_lossy(&out.stderr));
}

#[test]
fn replay_cases() {
    let child = std::env::var("CVAR_REPLAY_CASE").ok();
    if child.as_deref() == Some("mod_config") {
        unsafe { alarm(10); mod_config(); }
        return;
    }
    let mut count = 0;
    for case in TRACE.trim_end_matches('\n').split("\ncase ").skip(1) {
        let name = case.lines().next().unwrap();
        if let Some(wanted) = &child {
            if wanted == name {
                unsafe { alarm(10); }
                replay(case);
                return;
            }
            continue;
        }
        run_case(name);
        count += 1;
    }
    assert!(count >= 12, "ran {count} scenarios");
    run_case("mod_config");
    for (kind, floor) in [("case", 12), (">", 680), ("state", 170), ("node", 620), ("order", 178),
        ("add", 14), ("exists", 164), ("callback", 17), ("malloc", 380), ("free", 55),
        ("dup", 326), ("print", 15), ("config", 4), ("found", 6), ("number", 3),
        ("string", 2), ("has", 28), ("dirty", 1), ("handled", 4)] {
        let actual = TRACE.lines().filter(|s| s.split_whitespace().next() == Some(kind)).count();
        assert!(actual >= floor, "only {actual} {kind} records");
    }
}

// The parent never exercises cvar globals except in this test: all fixture
// scenarios run in fresh executables, and the layout accessors are pure.
#[test]
fn zone_lifetime_grid() {
    unsafe {
        let mut v: CvarC = std::mem::zeroed();
        v.name = c"grid".as_ptr();
        v.string = c"".as_ptr().cast_mut();
        v.flags = 1; // archived
        let p = &raw mut v;
        Cvar_RegisterVariable(p);
        let default = v.default_string;
        assert!(!default.is_null() && default != v.string);
        for n in 0..=514 {
            let offset = 1 + n % 7;
            let mut input = vec![GUARD; offset + n + 2];
            input[offset + n] = 0;
            for (step, value) in [b'x', b'y', b'y'].into_iter().enumerate() {
                input[offset..offset + n].fill(value);
                let old = v.string;
                Cvar_ConfigWritten();
                Cvar_SetQuick(p, input.as_ptr().add(offset).cast());
                let changed = n != 0 && step < 2;
                assert_eq!(CStr::from_ptr(v.string).to_bytes(), &input[offset..offset + n]);
                assert_eq!(v.default_string, default);
                assert_eq!(CStr::from_ptr(default), c"");
                assert_eq!(v.string != old, n != 0 && value == b'x');
                assert_eq!(Cvar_ConfigDirty(), changed as i32);
                assert!(input[..offset].iter().all(|&b| b == GUARD));
                assert!(input[offset..offset + n].iter().all(|&b| b == value));
                assert_eq!(input[offset + n..], [0, GUARD]);
                HOST.with_borrow_mut(|h| {
                    let id = h.allocation(v.string).unwrap();
                    assert_eq!(h.zone[id].bytes.len(), 33 + n + 1);
                    assert_eq!(h.zone.len(), n + 2);
                    assert_eq!(h.zone.iter().filter(|b| !b.freed).count(), 2);
                    h.events.clear();
                });
            }
        }
        HOST.with_borrow(|h| {
            for b in &h.zone { b.check(); }
        });
    }
}
