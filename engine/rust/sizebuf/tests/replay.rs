// SPDX-License-Identifier: GPL-2.0-or-later

use sizebuf_rs::sizebuf::*;
use std::cell::RefCell;
use std::collections::HashMap;
use std::ffi::{c_char, c_void, CString, VaList};
use std::fmt::Write;
use std::process::{self, Command};
use std::ptr;

const FIXTURE: &str = include_str!("fixtures/sizebuf.txt");
const GUARD: u8 = 0xdb;

struct Storage {
    bytes: Vec<u8>,
    start: usize,
    end: usize,
}

impl Storage {
    fn new(size: usize, offset: usize, fill: u8) -> Self {
        let start = 16 + offset;
        let end = start + size;
        let mut bytes = vec![GUARD; end + 16];
        bytes[start..end].fill(fill);
        Self { bytes, start, end }
    }

    fn data(&mut self) -> *mut u8 {
        self.bytes.as_mut_ptr().wrapping_add(self.start)
    }

    fn checked(&self) -> &[u8] {
        assert!(self.bytes[..self.start].iter().all(|&b| b == GUARD));
        assert!(self.bytes[self.end..].iter().all(|&b| b == GUARD));
        &self.bytes[self.start..self.end]
    }
}

// Calls are synchronous. Keep the allocator and console isolated per test thread.
thread_local! {
    static HUNK: RefCell<Option<Storage>> = const { RefCell::new(None) };
    static EFFECT: RefCell<String> = const { RefCell::new(String::new()) };
}

#[no_mangle]
unsafe extern "C" fn Hunk_AllocName(size: i32, name: *const c_char) -> *mut c_void {
    let name = std::ffi::CStr::from_ptr(name).to_str().unwrap();
    EFFECT.with_borrow_mut(|s| write!(s, "alloc {size} {name}").unwrap());
    let mut region = Storage::new(size.try_into().unwrap(), 1, 0);
    let data = region.data();
    assert!(HUNK.replace(Some(region)).is_none());
    data.cast()
}

extern "C" {
    fn vsnprintf(dst: *mut c_char, size: usize, fmt: *const c_char, args: VaList) -> i32;
}

unsafe fn message(fmt: *const c_char, args: VaList) -> String {
    let mut bytes = [0; 512];
    let n = vsnprintf(bytes.as_mut_ptr().cast(), bytes.len(), fmt, args) as usize;
    assert!(n < bytes.len());
    std::str::from_utf8(&bytes[..n]).unwrap().replace('\n', "\\n")
}

#[no_mangle]
unsafe extern "C" fn CON_Printf(flags: u32, fmt: *const c_char, args: ...) {
    EFFECT.with_borrow_mut(|s| write!(s, "print {flags} {}", message(fmt, args)).unwrap());
}

#[no_mangle]
unsafe extern "C" fn Sys_Error(fmt: *const c_char, args: ...) -> ! {
    assert!(EFFECT.take().is_empty());
    eprintln!("{}", message(fmt, args));
    process::exit(42);
}

fn named(token: &str) -> Option<CString> {
    (token != "-").then(|| CString::new(token).unwrap())
}

fn name_ptr(name: &Option<CString>) -> *const c_char {
    name.as_ref().map_or(ptr::null(), |s| s.as_ptr())
}

fn dirty() -> SizeBufC {
    SizeBufC {
        allowoverflow: 1,
        overflowed: 1,
        data: ptr::null_mut(),
        maxsize: -1,
        cursize: -1,
        name: c"old".as_ptr(),
    }
}

fn fatal_child(operation: &str) {
    let fields: Vec<_> = operation.split_whitespace().collect();
    let mut buf = dirty();
    let size = fields[1].parse().unwrap();
    let mut storage = Storage::new(size, 1, 0xa5);
    let name = named(fields[4]);
    unsafe { SZ_Init(&mut buf, storage.data(), size as i32) };
    buf.cursize = fields[2].parse().unwrap();
    buf.allowoverflow = fields[3].parse().unwrap();
    buf.name = name_ptr(&name);
    unsafe { SZ_GetSpace(&mut buf, fields[5].parse().unwrap()) };
    panic!("{operation} unexpectedly returned");
}

fn decode(text: &str) -> Vec<u8> {
    if text == "-" {
        return Vec::new();
    }
    assert_eq!(text.len() % 2, 0);
    (0..text.len())
        .step_by(2)
        .map(|i| u8::from_str_radix(&text[i..i + 2], 16).unwrap())
        .collect()
}

fn copy_input(buf: &mut SizeBufC, print: bool, mut data: Vec<u8>, offset: usize) {
    if print {
        data.push(0);
    }
    let mut input = Storage::new(data.len(), offset, 0);
    input.bytes[input.start..input.end].copy_from_slice(&data);
    unsafe {
        if print {
            SZ_Print(buf, input.data().cast());
        } else {
            SZ_Write(buf, input.data().cast(), data.len() as i32);
        }
    }
    assert_eq!(input.checked(), data, "modified source");
}

#[test]
fn replay_c_fixtures() {
    const CHILD: &str = "SIZEBUF_FATAL_OPERATION";
    if let Ok(op) = std::env::var(CHILD) {
        fatal_child(&op);
    }
    let mut counts = HashMap::new();
    for offset in 0..16 {
        let mut buf = dirty();
        let mut storage = None;
        let mut name = None;
        for (line, record) in FIXTURE.lines().enumerate() {
            if record.is_empty() || record.starts_with('#') {
                continue;
            }
            let mut parts = record.split(" | ");
            let op = parts.next().unwrap();
            let mut args = op.split_whitespace();
            let kind = args.next().unwrap();
            if offset == 0 {
                *counts.entry(kind).or_insert(0) += 1;
            }
            let mut returned = -1;
            match kind {
                "abi" => {
                    let layout = [
                        SizeBufC_sizeof(), SizeBufC_alignof(), SizeBufC_offsetof_allowoverflow(),
                        SizeBufC_offsetof_overflowed(), SizeBufC_offsetof_data(),
                        SizeBufC_offsetof_maxsize(), SizeBufC_offsetof_cursize(), SizeBufC_offsetof_name(),
                    ];
                    assert_eq!(layout.as_slice(), args.map(|s| s.parse().unwrap()).collect::<Vec<usize>>());
                    continue;
                }
                "fatal" => {
                    if offset == 0 {
                        let child = Command::new(std::env::current_exe().unwrap())
                            .args(["--exact", "replay_c_fixtures", "--nocapture"])
                            .env(CHILD, op)
                            .output()
                            .unwrap();
                        assert_eq!(child.status.code(), Some(42), "{op}: {child:?}");
                        assert_eq!(String::from_utf8(child.stderr).unwrap(), format!("{}\n", parts.next().unwrap()));
                    }
                    continue;
                }
                "init" | "alloc" => {
                    let n = args.next().unwrap().parse().unwrap();
                    buf = dirty();
                    name = None;
                    if kind == "init" {
                        let fill = u8::from_str_radix(args.next().unwrap(), 16).unwrap();
                        let mut region = Storage::new(n, offset, fill);
                        unsafe { SZ_Init(&mut buf, region.data(), n as i32) };
                        storage = Some(region);
                    } else {
                        unsafe { SZ_Init(&mut buf, ptr::null_mut(), n as i32) };
                        storage = HUNK.take();
                    }
                }
                "allow" => {
                    name = named(args.next().unwrap());
                    buf.name = name_ptr(&name);
                    buf.allowoverflow = 1;
                }
                "clear" => unsafe { SZ_Clear(&mut buf) },
                "get" => {
                    let n = args.next().unwrap().parse().unwrap();
                    let result = unsafe { SZ_GetSpace(&mut buf, n) };
                    returned = result.addr() as isize - buf.data.addr() as isize;
                }
                "write" | "print" => copy_input(&mut buf, kind == "print", decode(args.next().unwrap()), 15 - offset),
                _ => panic!("unknown operation {op}"),
            }
            assert!(args.next().is_none());
            let bytes = storage.as_ref().unwrap().checked();
            assert_eq!(buf.data.cast_const(), bytes.as_ptr(), "{op}: backing pointer");
            assert_eq!(buf.name, name_ptr(&name), "{op}: name pointer");
            let effect = EFFECT.take();
            let effect = if effect.is_empty() { "-" } else { &effect };
            let mut observed = format!("{op} | {} {} {} {} {} {returned} ", buf.allowoverflow,
                buf.overflowed, buf.maxsize, buf.cursize,
                name.as_ref().map_or("-", |s| s.to_str().unwrap()));
            for byte in bytes {
                write!(observed, "{byte:02x}").unwrap();
            }
            if bytes.is_empty() {
                observed.push('-');
            }
            write!(observed, " | {effect}").unwrap();
            assert_eq!(observed, record, "line {}, offset {offset}", line + 1);
        }
    }
    for (kind, floor) in [
        ("abi", 1), ("init", 5), ("alloc", 4), ("allow", 3), ("clear", 8),
        ("get", 33), ("write", 44), ("print", 8), ("fatal", 4),
    ] {
        assert!(counts[kind] >= floor, "too few {kind} records");
    }
}

// C writes the first replacement byte at data[-1] after restarting. This
// case cannot be generated from C; keep only its in-range effects.
#[test]
fn print_restart_preserves_guard_and_retained_suffix() {
    let mut storage = Storage::new(5, 1, 0xa5);
    let mut buf = dirty();
    // SAFETY: the guarded region is live; both strings are separate literals.
    unsafe { SZ_Init(&mut buf, storage.data(), 5) };
    buf.allowoverflow = 1;
    unsafe { SZ_Print(&mut buf, c"abc".as_ptr()) };
    unsafe { SZ_Print(&mut buf, c"xyz".as_ptr()) };
    assert_eq!(storage.checked(), b"yz\0\0\xa5");
    assert_eq!((buf.cursize, buf.allowoverflow, buf.overflowed), (3, 1, 1));
    assert_eq!(
        EFFECT.take(),
        "print 1 SZ_GetSpace: overflow\\nunnamed buffer: currently 4 of 5, requested 3\\n"
    );
}

// All legal starting positions and reservation sizes in small buffers. Model
// the destination as a byte window, including any stale suffix after restart.
#[test]
fn reservation_and_copy_grid() {
    for cap in 1..=32 {
        for used in 0..=cap {
            for len in 0..=cap {
                let restart = used + len > cap;
                let start = if restart { 0 } else { used };
                for kind in ["get", "write", "print", "replace"] {
                    // len is the reservation (including the new NUL unless one
                    // is reused). Restarting a replacement backs up before data.
                    if (kind == "print" && len == 0) || (kind == "replace" && (used == 0 || restart)) {
                        continue;
                    }
                    let mut storage = Storage::new(cap, used % 16, 0xa5);
                    let mut buf = dirty();
                    let data = storage.data();
                    unsafe { SZ_Init(&mut buf, data, cap as i32) };
                    buf.allowoverflow = 1;
                    buf.cursize = used as i32;
                    let mut expected = [0xa5; 32];
                    match kind {
                        "get" => {
                            let result = unsafe { SZ_GetSpace(&mut buf, len as i32) };
                            assert_eq!(result, data.wrapping_add(start).cast());
                        }
                        "write" => {
                            expected[start..start + len].fill(0x55);
                            copy_input(&mut buf, false, vec![0x55; len], len % 16);
                        }
                        _ => {
                            let replace = kind == "replace";
                            if replace {
                                unsafe { data.add(used - 1).write(0) };
                            }
                            let first = start - usize::from(replace);
                            let last = start + len - 1;
                            expected[first..last].fill(b'x');
                            expected[last] = 0;
                            copy_input(&mut buf, true, vec![b'x'; last - first], len % 16);
                        }
                    }
                    assert_eq!(storage.checked(), &expected[..cap], "{kind} {cap} {used} {len}");
                    assert_eq!(buf.cursize, (start + len) as i32);
                    assert_eq!(buf.overflowed, i32::from(restart));
                    assert_eq!(buf.allowoverflow, 1);
                    assert_eq!(buf.data, data);
                    assert_eq!(buf.maxsize, cap as i32);
                    assert!(buf.name.is_null());
                    let log = EFFECT.take();
                    if restart {
                        assert_eq!(log, format!("print 1 SZ_GetSpace: overflow\\nunnamed buffer: currently {used} of {cap}, requested {len}\\n"));
                    } else {
                        assert!(log.is_empty());
                    }
                }
            }
        }
    }
}
