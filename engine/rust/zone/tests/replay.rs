// SPDX-License-Identifier: GPL-2.0-or-later
use super::{CLIENT, FIXTURE};
use std::cell::RefCell;
use std::ffi::{c_char, c_void, CStr, CString};
use std::fmt::Write;
use std::process::{self, Command};
use std::ptr::{self, null_mut};
use std::{env, slice};
use super::host_args::QuakeParmsC;
use super::zone::*;

const BYTES: usize = 4 * 1024 * 1024;
#[repr(align(16))]
struct Arena([u64; BYTES / 8]);

// The parent runs only the property sweep in-process. Each fixture scenario
// runs in a fresh process: the allocator owns static lists with no reset API.
static mut ARENA: Arena = Arena([0; BYTES / 8]);
static mut USERS: [CacheUserC; 6] = [const { CacheUserC { data: null_mut() } }; 6];
static mut PARMS: QuakeParmsC = unsafe { std::mem::zeroed() };
#[no_mangle]
static mut host_parms: *mut QuakeParmsC = &raw mut PARMS;
#[no_mangle]
static mut isDedicated: i32 = 0;
thread_local! { static MESSAGE: RefCell<String> = const { RefCell::new(String::new()) }; }

fn arena() -> *mut u8 {
    (&raw mut ARENA).cast()
}

fn user(i: usize) -> *mut CacheUserC {
    assert!(i < 6);
    (&raw mut USERS).cast::<CacheUserC>().wrapping_add(i)
}

#[no_mangle]
unsafe extern "C" fn COM_CheckParm(s: *const c_char) -> i32 {
    for i in 1..PARMS.argc {
        if CStr::from_ptr(*PARMS.argv.add(i as usize)) == CStr::from_ptr(s) {
            return i;
        }
    }
    0
}

#[no_mangle]
unsafe extern "C" fn Cmd_AddCommand(name: *const c_char, callback: Option<unsafe extern "C" fn()>) {
    assert!(callback.is_some());
    MESSAGE.with_borrow_mut(|msg| write!(msg, "cmd:{}", CStr::from_ptr(name).to_str().unwrap()).unwrap());
}

#[no_mangle]
unsafe extern "C" fn zone_message(flags: i32, text: *const c_char) {
    let text = CStr::from_ptr(text).to_str().unwrap();
    MESSAGE.with_borrow_mut(|msg| {
        if flags != -1 {
            write!(msg, "print:{flags}:").unwrap();
        }
        msg.push_str(text);
    });
    if flags == -1 {
        eprintln!("{}", state(-1));
        process::exit(42);
    }
}

unsafe fn init(size: &str, dedicated: i32) {
    let size_arg = CString::new(size).unwrap();
    let mut args = [c"hexenwail".as_ptr(), c"-zone".as_ptr(), size_arg.as_ptr(), ptr::null()];
    PARMS.argc = match size {
        "default" => 1,
        "missing" => 2,
        _ => 3,
    };
    args[PARMS.argc as usize] = ptr::null();
    PARMS.argv = args.as_mut_ptr().cast();
    isDedicated = dedicated;
    Memory_Init(arena().cast(), BYTES as i32);
    PARMS.argv = null_mut();
    assert_eq!(size_arg.to_bytes(), size.as_bytes());
}

fn offset(p: *mut c_void) -> i32 {
    if p.is_null() {
        return -1;
    }
    let off = (p as usize).wrapping_sub(arena() as usize);
    assert!(off < BYTES);
    off as i32
}

unsafe fn state(result: i32) -> String {
    let mut out = format!("{result} {} {}", Hunk_LowMark(), high_usage());
    if CLIENT {
        for i in 0..6 {
            write!(out, " {}", offset((*user(i)).data)).unwrap();
        }
    }
    let addresses = static_addresses();
    let normalize = |&word: &u64| {
        let addr = word as usize;
        let rel = addr.wrapping_sub(arena() as usize);
        if rel < BYTES {
            return 0xb0000000 + rel as u64;
        }
        if let Some(i) = addresses.iter().position(|&p| p == addr) {
            return 0xc0000001 + i as u64;
        }
        let handle = addr.wrapping_sub(user(0) as usize);
        if handle < 6 * size_of::<CacheUserC>() {
            return 0xd0000000 + handle as u64;
        }
        word
    };
    let words = &*(&raw const ARENA.0);
    for region in [&words[..], &words[..512], &words[words.len() - 512..]] {
        let hash = region.iter().map(normalize).fold(14695981039346656037u64, |h, v| {
            (h ^ v).wrapping_mul(1099511628211)
        });
        write!(out, " {hash:016x}").unwrap();
    }
    for edge in [&words[..32], &words[words.len() - 32..]] {
        for run in edge.chunk_by(|a, b| a == b) {
            write!(out, " {:x}", normalize(&run[0])).unwrap();
            if run.len() > 1 {
                write!(out, "x{}", run.len()).unwrap();
            }
        }
    }
    MESSAGE.with_borrow_mut(|msg| {
        if !msg.is_empty() {
            write!(out, " : {}", msg.replace('\n', "\\n")).unwrap();
            msg.clear();
        }
    });
    out
}

unsafe fn configuration() {
    let [main, secondary, cache, dedicated] = target();
    assert_eq!([main, secondary, cache, dedicated], if CLIENT {
        [0x200000, 0x40000, 1, 0]
    } else {
        [0x100000, 0, 0, 1]
    });
    let mut line = format!("target {main} {secondary} {cache} {dedicated} {} {} {}",
        QuakeParmsC_sizeof(), QuakeParmsC_offsetof_argc(), QuakeParmsC_offsetof_argv());
    if CLIENT {
        write!(line, " {} {}", CacheUserC_sizeof(), CacheUserC_offsetof_data()).unwrap();
    }
    assert_eq!(line, FIXTURE.lines().next().unwrap());
}

unsafe fn drive(case: &str, fatal: usize) {
    configuration();
    arena().write_bytes(0xa5, BYTES);
    let mut slots = [null_mut(); 6];
    let mut saved = 0;
    for (i, record) in case.lines().enumerate().skip(1) {
        let (op, expected) = record.split_once(" | ").unwrap();
        let op = match op.strip_prefix("fatal ") {
            Some(_) if i != fatal => continue,
            Some(op) => op,
            None => op,
        };
        let mut fields = op.split_whitespace();
        let mut next = || fields.next().unwrap();
        let number = |s: &str| s.parse::<i32>().unwrap();
        let index = |s: &str| s.parse::<usize>().unwrap();
        let mut result = -1;
        match next() {
            "init" => init(next(), number(next())),
            "alloc" => {
                let slot = index(next());
                slots[slot] = Z_Malloc(number(next()), number(next()));
                result = offset(slots[slot]);
            }
            "free" => Z_Free(slots[index(next())]),
            "zdup" | "hdup" => {
                let input = CString::new(&op[5..]).unwrap();
                let p = if op.starts_with('z') {
                    Z_Strdup(input.as_ptr())
                } else {
                    Hunk_Strdup(input.as_ptr(), c"dup".as_ptr())
                };
                result = offset(p.cast());
                assert_eq!(CStr::from_ptr(p), input.as_c_str());
                assert_eq!(input.to_bytes(), op[5..].as_bytes());
            }
            "hunk" => result = offset(Hunk_Alloc(number(next()))),
            "low" | "high" => {
                let size = number(next());
                let name = CString::new(next()).unwrap();
                let alloc = if op.starts_with('l') { Hunk_AllocName } else { Hunk_HighAllocName };
                result = offset(alloc(size, name.as_ptr()));
            }
            "temp" => result = offset(Hunk_TempAlloc(number(next()))),
            "lowmark" | "highmark" => {
                saved = if op == "lowmark" { Hunk_LowMark() } else { Hunk_HighMark() };
                result = saved;
            }
            "freelow" | "freehigh" => {
                let mark = match next() { "saved" => saved, n => number(n) };
                if op.starts_with("freelow") { Hunk_FreeToLowMark(mark) } else { Hunk_FreeToHighMark(mark) }
            }
            "check" => Hunk_Check(),
            "cache" if CLIENT => {
                let handle = user(index(next()));
                let size = number(next());
                let name = CString::new(next()).unwrap();
                result = offset(Cache_Alloc(handle, size, name.as_ptr()));
            }
            "hit" if CLIENT => result = offset(Cache_Check(user(index(next())))),
            "drop" if CLIENT => Cache_Free(user(index(next()))),
            "flush" if CLIENT => Cache_Flush(),
            "report" if CLIENT => Cache_Report(),
            _ => panic!("unknown operation: {op}"),
        }
        assert_ne!(i, fatal, "{op} returned instead of calling Sys_Error");
        if fatal == 0 {
            assert_eq!(state(result), expected, "operation {i}: {op}");
        } else {
            MESSAGE.with_borrow_mut(String::clear);
        }
    }
}

#[test]
fn fixtures() {
    // Errors are non-returning. Replay their successful prefix in a fresh
    // child, then require both the exact diagnostic and post-error memory.
    let cases = FIXTURE.split("case ").skip(1);
    if let Ok(which) = env::var("ZONE_SCENARIO") {
        let mut parts = which.split(':').map(|n| n.parse::<usize>().unwrap());
        let case = cases.skip(parts.next().unwrap()).next().unwrap();
        unsafe { drive(case, parts.next().unwrap()) };
        return;
    }
    let mut records = 0;
    let mut errors = 0;
    let mut count = 1; // target configuration
    for (id, case) in cases.enumerate() {
        count += 1;
        for (i, line) in case.lines().enumerate() {
            if i != 0 {
                records += 1;
                if !line.starts_with("fatal ") { continue; }
                errors += 1;
            }
            let output = Command::new(env::current_exe().unwrap())
                .args(["--exact", "replay::fixtures", "--nocapture"])
                .env("ZONE_SCENARIO", format!("{id}:{i}"))
                .output().unwrap();
            let err = String::from_utf8_lossy(&output.stderr);
            assert_eq!(output.status.code(), Some(if i == 0 { 0 } else { 42 }), "{line}: {err}");
            if i == 0 {
                assert!(String::from_utf8_lossy(&output.stdout).contains("1 passed"), "{line}");
            } else {
                assert_eq!(err.trim_end_matches('\n'), line.split_once(" | ").unwrap().1, "{line}");
            }
        }
    }
    let (min_cases, min_records, min_errors, min_bytes) = if CLIENT { (8, 89, 13, 30000) } else { (6, 51, 10, 20000) };
    assert!(count >= min_cases && records >= min_records && errors >= min_errors);
    // Each state covers two verbatim 256-byte edges, before run compression.
    assert!(records * 512 >= min_bytes);
}

#[test]
fn allocation_properties() {
    unsafe {
        arena().write_bytes(0xa5, BYTES);
        init("64", 0);
        let start = Hunk_LowMark();
        // A permuted free order exercises coalescing in both directions.
        // Reuse must return clean, nonoverlapping payloads, even across zones.
        let mut seed = 0x51eedu32;
        for _ in 0..64 {
            let mut live = Vec::new();
            for i in 0..61 {
                seed = seed.wrapping_mul(1664525).wrapping_add(1013904223);
                let n = (seed >> 24) as usize + 1;
                let zone = if CLIENT && i % 2 == 1 { 2 } else { 1 };
                let p = Z_Malloc(n as i32, zone).cast::<u8>();
                assert_eq!(offset(p.cast()) % 8, 0);
                assert!(slice::from_raw_parts(p, n).iter().all(|&b| b == 0));
                p.write_bytes(i + 1, n);
                live.push((p, n, i + 1));
            }
            for i in 0..61 {
                let (p, n, fill) = live[(i * 17) % 61];
                assert!(slice::from_raw_parts(p, n).iter().all(|&b| b == fill));
                Z_Free(p.cast());
            }
            // Only a fully coalesced zone can satisfy this request.
            let p = Z_Malloc(65452, 1);
            Z_Free(p);
        }
        for n in 0usize..=511 {
            let size = n.next_multiple_of(16) + 32;
            let low = Hunk_Alloc(n as i32).cast::<u8>();
            let high = Hunk_HighAllocName(n as i32, c"grid".as_ptr()).cast::<u8>();
            assert_eq!(offset(low.cast()), start + 32);
            assert_eq!(high, arena().add(BYTES - size + 32));
            assert_eq!(Hunk_LowMark(), start + size as i32);
            assert_eq!(Hunk_HighMark(), size as i32);
            for p in [low, high] {
                assert!(slice::from_raw_parts(p, n).iter().all(|&b| b == 0));
                p.write_bytes(0xff, n);
            }
            Hunk_Check();
            Hunk_FreeToLowMark(start);
            Hunk_FreeToHighMark(0);
            for p in [low, high] {
                assert!(slice::from_raw_parts(p.sub(32), size).iter().all(|&b| b == 0));
            }
        }
        if CLIENT {
            // Constrain the cache to three equal entries. A touch must save
            // user 0 from eviction and a later move must preserve its data.
            let entry = 1024 + size_of::<CacheSystemC>();
            let high = BYTES - start as usize - 3 * entry - 32;
            assert!(!Hunk_HighAllocName(high as i32, c"limit".as_ptr()).is_null());
            for i in 0..3 {
                Cache_Alloc(user(i), 1024, c"entry".as_ptr());
            }
            let original = Cache_Check(user(0));
            original.write_bytes(0x37, 1024);
            Cache_Alloc(user(3), 1024, c"replace".as_ptr());
            assert!((*user(1)).data.is_null());
            assert_eq!((*user(0)).data, original);
            assert!(!(*user(2)).data.is_null());
            Hunk_FreeToHighMark(0);
            Hunk_Alloc(16);
            let moved = Cache_Check(user(0));
            assert!(!moved.is_null() && moved != original);
            assert!(slice::from_raw_parts(moved.cast::<u8>(), 1024).iter().all(|&b| b == 0x37));
            Cache_Flush();
            for i in 0..4 { assert!((*user(i)).data.is_null()); }
        }
    }
}
