// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Hexenwail contributors.
include!("host.rs");
#[path = "../../src/c_cast.rs"]
pub mod c_cast;
use crate::shared_consts::SRC_CLIENT;
use crate::{cmd::*, cvar::Cvar_FindVarAfter, zone::{Hunk_LowMark, Memory_Init}};
use std::{cell::{Cell, RefCell}, env, ffi::{c_char, CStr, CString}, process::Command, ptr};

extern "C" {
    fn add_var(spec: *const c_char);
    fn set_file(spec: *const c_char);
    fn set_args(spec: *const c_char);
    fn run_vm_commands();
    fn run_vm_failures();
    static mut host_initialized: i32;
}

// The registry, aliases, tokenizer and one-shot stuffcmds are process statics.
// A fresh test process per case also lets us check fatal diagnostics without
// ever longjmp'ing through a Rust stack frame.
fn child(test: &str, scenario: &str) -> Command {
    let mut cmd = Command::new(env::current_exe().unwrap());
    cmd.args(["--exact", test, "--nocapture"]).env("CMD_SCENARIO", scenario)
        .env("VM_HOST_CHECK", HOST);
    cmd
}

fn run(mut cmd: Command) {
    let out = cmd.output().unwrap();
    let stdout = String::from_utf8_lossy(&out.stdout);
    assert!(out.status.success() && stdout.contains("1 passed;"),
        "{cmd:?}: {}\n{stdout}\n{}", out.status, String::from_utf8_lossy(&out.stderr));
}

fn init() -> usize {
    // The arena must outlive every hunk node in this child.
    let arena = vec![u128::MAX / 255 * 0xee; (8 << 20) / 16].leak();
    let base = arena.as_mut_ptr();
    unsafe { Memory_Init(base.cast(), size_of_val(arena) as i32) };
    base as usize
}

const BASIS: u64 = 14695981039346656037;
thread_local! {
    static TRACE: Cell<(usize, u64)> = const { Cell::new((0, BASIS)) };
}
fn record(data: &[u8]) {
    let (n, h) = TRACE.get();
    let h = data.iter().fold(h, |h, &b| (h ^ u64::from(b)).wrapping_mul(1099511628211));
    TRACE.set((n + data.len(), h));
}
#[no_mangle]
unsafe extern "C" fn rec(p: *const u8, len: usize) {
    record(std::slice::from_raw_parts(p, len));
}
fn number(x: i32) { record(&x.to_ne_bytes()); }
unsafe fn text(s: *const c_char) { record(CStr::from_ptr(s).to_bytes_with_nul()); }
unsafe extern "C" fn echo() {
    number(0);
    record(b"echo-ran\n\0");
}
unsafe extern "C" fn migrate() {
    number((*Cvar_FindVarAfter(c"".as_ptr(), 0)).value as i32);
}

unsafe fn snapshot(base: usize) {
    number(Cmd_Argc());
    for i in 0..Cmd_Argc() {
        let p = Cmd_Argv(i);
        let offset = (p as usize).wrapping_sub(base);
        assert!(offset < 8 << 20);
        text(p);
        number(offset as i32);
    }
    number(Hunk_LowMark());
    let mut v = Cvar_FindVarAfter(c"".as_ptr(), 0);
    while !v.is_null() {
        text((*v).name);
        text((*v).string);
        number((*v).flags as i32);
        record(&(*v).value.to_ne_bytes());
        number((*v).integer);
        v = (*v).next;
    }
    number(-1);
    for probe in [c"stuffcmds", c"exec", c"echo", c"alias", c"unalias", c"unaliasall", c"wait",
        c"commands", c"cmdlist", c"cvarlist", c"aliaslist", c"apropos", c"find", c"notacommand",
        c"harnesscmd", c"earlycommand", c"latecommand", c"forwarded", c"cfg_enginedefaults", c"greet",
        c"a1", c"a2", c"ha", c"from_config", c"from_autoexec", c"from_args", c"from_mod", c"unwanted",
        c"zoom_in", c"zoom_out"] {
        number(Cmd_Exists(probe.as_ptr()));
        number(Cmd_CheckCommand(probe.as_ptr()));
        number(Cmd_AliasExists(probe.as_ptr()));
    }
    number(cmd_source);
}

unsafe fn step(op: &str, input: &CStr, scenario: &str, names: &mut Vec<CString>) {
    let p = input.as_ptr();
    let prefix = if input.is_empty() { ptr::null() } else { p };
    match op {
        "init" => Cmd_Init(),
        "buffer" => Cbuf_Init(),
        "token" => { Cmd_TokenizeString(p); text(Cmd_Args()); }
        "add" => Cbuf_AddText(p),
        "insert" => Cbuf_InsertText(p),
        "clear" => Cbuf_Clear(),
        "drain" => assert_eq!(Cbuf_TryExecute(), 0),
        "exec" => assert_eq!(Cmd_TryExecuteString(p, 1), 0),
        "file" => set_file(p),
        "args" => set_args(p),
        "var" => add_var(p),
        "parm" => number(Cmd_CheckParm(p)),
        "unaliasall" => Cmd_Unaliasall_f(),
        "script" => text(Cmd_StartupScript()),
        "boot" => Cbuf_AddText(Cmd_StartupScript()),
        "stuff" => Cmd_StuffCmds_f(),
        "register" | "null" | "hook" => {
            let callback: XCommand = match op { "null" => None, "hook" => Some(migrate), _ => Some(echo) };
            names.push(input.to_owned()); // the registry borrows the caller's name
            Cmd_AddCommand(names.last().unwrap().as_ptr(), callback);
        }
        "commands" => number(ListCommands(prefix, ptr::null_mut(), 0)),
        "cvars" => number(ListCvars(prefix, ptr::null_mut(), 0)),
        "aliases" => number(ListAlias(prefix, ptr::null_mut(), 0)),
        "matches" => {
            let mut buf = [ptr::null(); 128];
            let n = ListCommands(prefix, buf.as_mut_ptr(), 0);
            number(n);
            for &s in &buf[..n as usize] { text(s); }
        }
        "vm" => run_vm_commands(),
        "nullparm" | "late" => {
            if env::var_os("CMD_FATAL").is_some() {
                if op == "late" {
                    host_initialized = 1;
                    Cmd_AddCommand(c"latecommand".as_ptr(), Some(echo));
                } else {
                    Cmd_CheckParm(ptr::null());
                }
                panic!("{op} returned");
            }
            let out = child("command_replay", scenario).env("CMD_FATAL", op).output().unwrap();
            assert_eq!(out.status.code(), Some(93), "{op} did not raise Sys_Error");
            assert_eq!(out.stderr, input.to_bytes());
            text(p);
        }
        _ => panic!("unknown command fixture step: {op}"),
    }
}

#[test]
fn command_replay() {
    let mut cases = RECORDS.split("case ");
    let layout = [CmdFunctionC_sizeof(), CmdFunctionC_alignof(), CmdFunctionC_offsetof_next(),
        CmdFunctionC_offsetof_name(), CmdFunctionC_offsetof_function(), CmdAliasC_sizeof(),
        CmdAliasC_alignof(), CmdAliasC_offsetof_next(), CmdAliasC_offsetof_name(),
        CmdAliasC_offsetof_value(), Cmd_MAX_ARGS() as usize, Cmd_MAX_ALIAS_NAME() as usize];
    let expected: Vec<usize> = cases.next().unwrap().strip_prefix("layout ").unwrap()
        .split_whitespace().map(|s| s.parse().unwrap()).collect();
    assert_eq!(layout.as_slice(), expected);
    let selected = env::var("CMD_SCENARIO").ok();
    let mut floors = vec![("init", 3), ("tokens", 13), ("buffer", 15), ("aliases", 16),
        ("dispatch", 27), ("vm", 1), ("startup", 8), ("after_init", 4), ("defaults", 46),
        ("hook", if ARM == "client" { 27 } else { 26 })];
    match ARM {
        "client" | "nosound" => floors.extend([("mod_switch", 13), ("lists", 15)]),
        "hwsv" => floors.push(("null_handler", 3)),
        "h2ded" => (),
        _ => unreachable!(),
    }
    let mut total = 0;
    for (name, floor) in floors {
        let mut lines = cases.next().unwrap().lines();
        assert_eq!(lines.next(), Some(name));
        assert!(lines.clone().count() >= floor, "{ARM} {name} truncated");
        if let Some(selected) = &selected {
            if name != selected { continue; }
            let base = init();
            let mut names = vec![];
            for line in lines {
                let mut fields = line.split('\t');
                let op = fields.next().unwrap();
                let arg = fields.next().unwrap().replace("\\n", "\n").replace("\\t", "\t");
                let input = CString::new(arg.as_bytes()).unwrap();
                TRACE.set((0, BASIS));
                unsafe {
                    step(op, &input, name, &mut names);
                    assert_eq!(input.as_bytes(), arg.as_bytes());
                    snapshot(base);
                }
                let n = fields.next().unwrap().parse().unwrap();
                let h = u64::from_str_radix(fields.next().unwrap(), 16).unwrap();
                assert_eq!(fields.next(), None);
                assert_eq!(TRACE.get(), (n, h), "{ARM} {name}: {line}");
            }
            return;
        }
        total += lines.map(|s| s.split('\t').nth(2).unwrap().parse::<usize>().unwrap()).sum::<usize>();
        run(child("command_replay", name));
    }
    assert!(selected.is_none() && cases.next().is_none());
    assert!(total >= 60_000, "{ARM}: {total} trace bytes");
}

fn isolated(name: &str, test: unsafe fn()) {
    if env::var_os("CMD_SCENARIO").is_none() { return run(child(name, name)); }
    init();
    unsafe { test() }
}

#[test]
fn callback_cancellation() {
    isolated("callback_cancellation", || unsafe { run_vm_failures() });
}

#[test]
fn token_ownership() {
    isolated("token_ownership", || unsafe {
        // Unaligned input, a quoted second argument, rollover at 80 and
        // whitespace/newline termination. argv owns copies, Args borrows.
        for count in 0..=96 {
            let mut words = Vec::new();
            let mut line = String::from("  ");
            for i in 0..count {
                if i != 0 { line.push_str(" \t"); }
                let word = format!("part {i};{count}");
                line.push('"'); line.push_str(&word); line.push('"');
                words.push(word);
            }
            let offset = if count > 1 { line.find("\t").unwrap() + 1 } else { 0 };
            line.push_str("\nignored");
            let mut bytes = vec![0xa5; count % 8 + 1];
            let start = bytes.len();
            bytes.extend(line.bytes()); bytes.push(0); bytes.push(0xa5);
            let before = bytes.clone();
            let p = bytes.as_mut_ptr().add(start);
            Cmd_TokenizeString(p.cast());
            assert_eq!(before, bytes);
            assert_eq!(Cmd_Argc() as usize, count.min(80));
            if count > 1 {
                assert_eq!(Cmd_Args(), p.add(offset).cast());
                *p.add(offset) = b'!';
                assert_eq!(*Cmd_Args(), b'!' as c_char);
            } else { assert!(CStr::from_ptr(Cmd_Args()).is_empty()); }
            bytes[start..start + line.len()].fill(b'*');
            for (i, word) in words.iter().take(80).enumerate() {
                assert_eq!(CStr::from_ptr(Cmd_Argv(i as i32)).to_bytes(), word.as_bytes());
            }
            for i in [-1, Cmd_Argc(), 128] { assert!(CStr::from_ptr(Cmd_Argv(i)).is_empty()); }
        }
    });
}

thread_local! {
    static EVENTS: RefCell<Vec<(i32, String)>> = const { RefCell::new(Vec::new()) };
}
unsafe extern "C" fn mark() {
    let arg = CStr::from_ptr(Cmd_Argv(1)).to_str().unwrap();
    EVENTS.with_borrow_mut(|events| events.push((cmd_source, arg.to_owned())));
}
unsafe extern "C" fn nest() {
    mark();
    Cmd_ExecuteString(c"mark nested".as_ptr(), SRC_CLIENT);
    Cbuf_InsertText(c"mark inserted".as_ptr());
}

#[test]
fn frame_and_reentry_order() {
    isolated("frame_and_reentry_order", || unsafe {
        Cbuf_Init(); Cmd_Init();
        Cmd_AddCommand(c"mark".as_ptr(), Some(mark));
        Cmd_AddCommand(c"nest".as_ptr(), Some(nest));
        Cmd_ExecuteString(c"alias run mark expanded".as_ptr(), SRC_COMMAND);
        // Model complete frames, then split the same stream at every byte.
        let stream = "nest first;mark \"a;b\"\nwait;run;wait\nmark last";
        for cut in 0..=stream.len() {
            Cbuf_AddText(c"mark discarded".as_ptr()); Cbuf_Clear();
            for part in [&stream[..cut], &stream[cut..]] {
                Cbuf_AddText(CString::new(part).unwrap().as_ptr());
            }
            for frame in [
                &[(SRC_COMMAND, "first"), (SRC_CLIENT, "nested"),
                  (SRC_COMMAND, "inserted"), (SRC_COMMAND, "a;b")][..],
                &[(SRC_COMMAND, "expanded")], &[(SRC_COMMAND, "last")], &[],
            ] {
                assert_eq!(Cbuf_TryExecute(), 0);
                EVENTS.with_borrow_mut(|events| {
                    assert!(events.iter().map(|(src, s)| (*src, s.as_str())).eq(frame.iter().copied()),
                        "cut {cut}: {events:?} != {frame:?}");
                    events.clear();
                });
            }
        }
        // Exact fill must be refused as a whole; a long command is truncated
        // to the line limit, but its discarded suffix cannot become a command.
        for len in [1022, 1023, 1024, 65535, 65536] {
            let line = CString::new(format!("mark {}", "x".repeat(len - 5))).unwrap();
            Cbuf_AddText(line.as_ptr()); Cbuf_Execute();
            EVENTS.with_borrow_mut(|events| {
                if len == 65536 { assert!(events.is_empty()); }
                else { assert_eq!(*events, [(SRC_COMMAND, "x".repeat(len.min(1023) - 5))]); }
                events.clear();
            });
        }
    });
}

#[test]
fn registry_and_alias_rules() {
    isolated("registry_and_alias_rules", || unsafe {
        Cbuf_Init(); Cmd_Init();
        let names: Vec<CString> = (0..150).map(|i| CString::new(format!("probe{i}")).unwrap()).collect();
        for name in &names { Cmd_AddCommand(name.as_ptr(), Some(mark)); }
        let mark_before = Hunk_LowMark();
        for name in &names {
            Cmd_AddCommand(name.as_ptr(), Some(nest));
            assert_eq!(Cmd_Exists(name.as_ptr()), 1);
            assert_eq!(Cmd_CheckCommand(name.as_ptr()), 1);
        }
        assert_eq!(Hunk_LowMark(), mark_before);
        assert_eq!(Cmd_Exists(c"PROBE0".as_ptr()), 0);
        assert_eq!(Cmd_CheckCommand(ptr::null()), 0);
        if matches!(ARM, "client" | "nosound") {
            for pos in [0, 1, 64, 127, 128] {
                let mut buf = [ptr::null(); 129];
                let n = ListCommands(c"PrObE".as_ptr(), buf.as_mut_ptr(), pos) as usize;
                assert_eq!(pos as usize + n, 128);
                assert!(buf[..pos as usize].iter().all(|p| p.is_null()) && buf[128].is_null());
                for (i, name) in names.iter().rev().take(n).enumerate() {
                    assert_eq!(buf[pos as usize + i], name.as_ptr());
                }
            }
        }
        for n in 1..=33 {
            let name = CString::new("a".repeat(n)).unwrap();
            let upper = CString::new("A".repeat(n)).unwrap();
            let line = CString::new(format!("alias {} probe0 hit", "a".repeat(n))).unwrap();
            Cmd_ExecuteString(line.as_ptr(), SRC_COMMAND);
            assert_eq!(Cmd_AliasExists(upper.as_ptr()), i32::from(n < 32));
            assert_eq!(Cmd_CheckCommand(name.as_ptr()), i32::from(n < 32));
            assert_eq!(Cmd_CheckCommand(upper.as_ptr()), 0);
        }
        Cmd_ExecuteString(c"unalias a".as_ptr(), SRC_COMMAND);
        assert_eq!(Cmd_AliasExists(c"A".as_ptr()), 0);
        assert_eq!(Cmd_AliasExists(c"AA".as_ptr()), 1);
        Cmd_ExecuteString(c"alias probe0 probe1 shadow".as_ptr(), SRC_COMMAND);
        Cbuf_AddText(c"PROBE0 direct;AA".as_ptr()); Cbuf_Execute();
        EVENTS.with_borrow(|events| assert_eq!(*events, [(SRC_COMMAND, "direct".into()), (SRC_COMMAND, "hit".into())]));
        Cmd_Unaliasall_f();
        assert_eq!(Cmd_AliasExists(c"AA".as_ptr()), 0);
    });
}
