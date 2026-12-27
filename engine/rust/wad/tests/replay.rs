// SPDX-License-Identifier: GPL-2.0-or-later
// Replay the client wad.c observations without linking the C implementation.
use std::cell::RefCell;
use std::ffi::{c_char, c_uint, c_void, CStr};
use std::fmt::Write;
use std::process::{self, Command};
use std::ptr;
use std::sync::Mutex;
use wad_rs::wad::*;

const FIXTURE: &str = include_str!("fixtures/wad.txt");
const GUARD: usize = 16;
const CAP: usize = 4096 + 2 * GUARD;
const POISON: u8 = 0xee;
// A distinct noreturn exit, not a panic/crash or a core dump per diagnostic.
const SYS_ERROR: i32 = 73;

fn hex(bytes: &[u8]) -> String {
    if bytes.is_empty() {
        return "-".into();
    }
    let mut s = String::with_capacity(2 * bytes.len());
    for b in bytes {
        write!(s, "{b:02x}").unwrap();
    }
    s
}

fn bytes(s: &str) -> Vec<u8> {
    if s == "-" {
        return Vec::new();
    }
    (0..s.len())
        .step_by(2)
        .map(|i| u8::from_str_radix(&s[i..i + 2], 16).unwrap())
        .collect()
}

// Serialize users of the three exported globals. The fixed address lets the
// free wrapper forward unrelated libc/runtime frees without touching any TLS.
static LOCK: Mutex<()> = Mutex::new(());
#[repr(align(8))]
struct Storage([u8; CAP]);
static mut STORAGE: Storage = Storage([POISON; CAP]);

fn storage() -> *mut u8 {
    unsafe { (&raw mut STORAGE.0).cast() }
}

#[derive(Default)]
struct Observer {
    shift: usize,
    image: Vec<u8>,
    mapped: usize,
    events: String,
    argument: Vec<u8>,
    original: Vec<u8>,
}

thread_local! {
    static OBS: RefCell<Observer> = RefCell::default();
}

impl Observer {
    fn zone(&self) -> *mut u8 {
        storage().wrapping_add(GUARD + self.shift)
    }

    fn offset<T>(&self, p: *mut T) -> isize {
        if p.is_null() {
            -1
        } else {
            (p as isize).wrapping_sub(self.zone() as isize)
        }
    }

    unsafe fn map(&mut self, image: &[u8]) {
        assert!(GUARD + self.shift + image.len() + GUARD <= CAP);
        storage().write_bytes(POISON, CAP);
        self.zone().copy_from_nonoverlapping(image.as_ptr(), image.len());
        self.mapped = image.len();
    }

    // Keep the argument live and guarded through Sys_Error as well as returns.
    fn prepare(&mut self, name: &[u8]) -> *const c_char {
        self.events.clear();
        self.argument.clear();
        self.argument.resize(GUARD + self.shift, 0xa5);
        self.argument.extend_from_slice(name);
        self.argument.push(0);
        self.argument.extend_from_slice(&[0xa5; GUARD]);
        self.original.clone_from(&self.argument);
        self.argument.as_mut_ptr().wrapping_add(GUARD + self.shift).cast()
    }

    unsafe fn snapshot(&self, result: &str, error: &[u8]) -> String {
        assert_eq!(self.argument, self.original, "caller string changed");
        let buf = std::slice::from_raw_parts(storage(), CAP);
        let start = GUARD + self.shift;
        let end = start + self.mapped;
        assert!(buf[..start].iter().chain(&buf[end..]).all(|&b| b == POISON));
        let events = if self.events.is_empty() { "-" } else { &self.events };
        format!(
            "{result} {} {} {} {events} {} {}",
            { wad_numlumps }, self.offset(wad_base), self.offset(wad_lumps),
            hex(error), hex(&buf[start..end]),
        )
    }
}

extern "C" {
    fn __real_free(p: *mut c_void);
}

#[no_mangle]
unsafe extern "C" fn __wrap_free(p: *mut c_void) {
    if (p as usize).wrapping_sub(storage() as usize) < CAP {
        OBS.with_borrow_mut(|o| {
            let offset = o.offset(p);
            write!(o.events, "F{offset};").unwrap();
        });
    } else {
        __real_free(p);
    }
}

#[no_mangle]
unsafe extern "C" fn FS_LoadMallocFile(path: *const c_char, path_id: *mut c_uint) -> *mut u8 {
    OBS.with_borrow_mut(|o| {
        let path = CStr::from_ptr(path).to_str().unwrap();
        write!(o.events, "L{}:{path};", u8::from(!path_id.is_null())).unwrap();
        if o.image.is_empty() {
            return ptr::null_mut();
        }
        let image = std::mem::take(&mut o.image);
        o.map(&image);
        o.image = image;
        o.zone()
    })
}

// All wad diagnostics have one or two %s substitutions. As in info_str's
// observer, pointer arguments occupy the same registers on Linux x86-64 and
// AArch64. Only read the second pointer for formats that actually supply it.
#[no_mangle]
unsafe extern "C" fn Sys_Error(fmt: *const c_char, a: *const c_char, b: *const c_char) -> ! {
    let mut error = Vec::new();
    let mut parts = CStr::from_ptr(fmt).to_str().unwrap().split("%s");
    error.extend_from_slice(parts.next().unwrap().as_bytes());
    for (i, suffix) in parts.enumerate() {
        assert!(i < 2);
        let arg = if i == 0 { a } else { b };
        error.extend_from_slice(CStr::from_ptr(arg).to_bytes());
        error.extend_from_slice(suffix.as_bytes());
    }
    eprintln!("{}", OBS.with_borrow(|o| o.snapshot("-", &error)));
    process::exit(SYS_ERROR);
}

// Start fresh or resume from the C snapshot immediately before/after a fatal
// operation. Successful sequences always use the live Rust mapping and globals.
unsafe fn restore(shift: usize, previous: &str) {
    OBS.with_borrow_mut(|o| {
        o.shift = shift;
        if previous == "reset" {
            o.map(&[]);
            wad_numlumps = 0;
            wad_base = ptr::null_mut();
            wad_lumps = ptr::null_mut();
        } else {
            let (_, state) = previous.split_once(" | ").unwrap();
            let fields: Vec<_> = state.split_whitespace().collect();
            let pointer = |s: &str| match s {
                "-1" => ptr::null_mut(),
                _ => o.zone().wrapping_add(s.parse().unwrap()),
            };
            wad_numlumps = fields[1].parse().unwrap();
            wad_base = pointer(fields[2]);
            wad_lumps = pointer(fields[3]).cast();
            o.map(&bytes(fields[6]));
        }
    });
}

unsafe fn call(input: &str) -> String {
    let mut fields = input.split_whitespace();
    let kind = fields.next().unwrap();
    let arg = fields.next().unwrap();
    let result = match kind {
        "load" => {
            let path = OBS.with_borrow_mut(|o| {
                o.image = bytes(fields.next().unwrap());
                o.prepare(arg.as_bytes())
            });
            W_LoadWadFile(path);
            "-".into()
        }
        "info" | "data" => {
            let name = OBS.with_borrow_mut(|o| o.prepare(&bytes(arg)));
            let p = if kind == "info" {
                W_GetLumpinfo(name).cast()
            } else {
                W_GetLumpName(name)
            };
            OBS.with_borrow(|o| o.offset(p).to_string())
        }
        "pic" => {
            let mut pic = [0x5a; 64];
            let pos = OBS.with_borrow_mut(|o| {
                o.prepare(&[]);
                GUARD + o.shift
            });
            pic[pos..pos + 12].copy_from_slice(&bytes(arg));
            SwapPic(pic.as_mut_ptr().add(pos).cast());
            assert!(pic[..pos].iter().chain(&pic[pos + 12..]).all(|&b| b == 0x5a));
            hex(&pic[pos..pos + 12])
        }
        _ => panic!("unknown operation: {input}"),
    };
    assert!(fields.next().is_none());
    OBS.with_borrow(|o| o.snapshot(&result, &[]))
}

#[test]
fn layout_and_endian() {
    let layout = [
        WadInfoC_sizeof(), WadInfoC_offsetof_identification(), WadInfoC_offsetof_numlumps(),
        WadInfoC_offsetof_infotableofs(), LumpInfoC_sizeof(), LumpInfoC_alignof(),
        LumpInfoC_offsetof_filepos(), LumpInfoC_offsetof_disksize(), LumpInfoC_offsetof_size(),
        LumpInfoC_offsetof_type(), LumpInfoC_offsetof_compression(), LumpInfoC_offsetof_pad1(),
        LumpInfoC_offsetof_pad2(), LumpInfoC_offsetof_name(), QPicC_sizeof(), QPicC_alignof(),
        QPicC_offsetof_width(), QPicC_offsetof_height(), QPicC_offsetof_data(),
    ];
    let mut layouts = 0;
    let mut longs = 0;
    for line in FIXTURE.lines() {
        if let Some(fields) = line.strip_prefix("layout ") {
            let expected: Vec<usize> = fields.split_whitespace().map(|s| s.parse().unwrap()).collect();
            assert_eq!(layout.as_slice(), expected);
            layouts += 1;
        } else if let Some(fields) = line.strip_prefix("long ") {
            let (arg, expected) = fields.split_once(' ').unwrap();
            assert_eq!(Wad_LittleLong(arg.parse().unwrap()), expected.parse::<i32>().unwrap());
            longs += 1;
        }
    }
    assert!(layouts >= 1 && longs >= 6);
}

#[test]
fn replay() {
    let _lock = LOCK.lock().unwrap();
    // Never longjmp across Rust frames. Only a child that reached Sys_Error
    // with the exact diagnostic, mapping, globals and event trace can pass.
    if let Ok(target) = std::env::var("WAD_FATAL") {
        let (index, shift) = target.split_once(':').unwrap();
        let mut lines = FIXTURE.lines().skip(index.parse::<usize>().unwrap() - 1);
        unsafe {
            restore(shift.parse().unwrap(), lines.next().unwrap());
            call(lines.next().unwrap().split_once(" | ").unwrap().0);
        }
        panic!("fatal operation returned");
    }

    for shift in 0..4 {
        let mut resets = 0;
        let mut counts = [[0; 2]; 4];
        for (index, line) in FIXTURE.lines().enumerate() {
            if line.starts_with("layout ") || line.starts_with("long ") {
                continue;
            }
            if line == "reset" {
                unsafe { restore(shift, line) };
                resets += 1;
                continue;
            }
            let (input, expected) = line.split_once(" | ").unwrap();
            let kind = input.split_once(' ').unwrap().0;
            let op = ["load", "info", "data", "pic"].iter().position(|&s| s == kind).unwrap();
            let fatal = expected.split_whitespace().nth(5).unwrap() != "-";
            counts[op][usize::from(fatal)] += 1;
            let line_no = index + 1;
            if fatal {
                let out = Command::new(std::env::current_exe().unwrap())
                    .args(["--exact", "replay", "--nocapture"])
                    .env("WAD_FATAL", format!("{index}:{shift}"))
                    .output().unwrap();
                assert_eq!(out.status.code(), Some(SYS_ERROR), "line {line_no}: {out:?}");
                assert_eq!(out.stderr, format!("{expected}\n").as_bytes(), "line {line_no}");
                unsafe { restore(shift, line) };
            } else {
                assert_eq!(unsafe { call(input) }, expected, "line {line_no}, shift {shift}");
            }
        }
        assert!(resets >= 10);
        for (seen, floor) in counts.into_iter().zip([[12, 9], [21, 8], [6, 2], [5, 0]]) {
            assert!(seen[0] >= floor[0] && seen[1] >= floor[1], "counts: {counts:?}");
        }
    }
}

// Independent name semantics: every possible leading byte, every terminator
// position, dirty padding and two entries that collide after case folding. Also
// vary the actual table alignment, exercising every byte residue for both APIs.
#[test]
fn name_and_alignment_grid() {
    let _lock = LOCK.lock().unwrap();
    unsafe { restore(0, "reset") };
    for table in 12usize..16 {
        for len in 0..=16 {
            for first in 0..=255u8 {
                let mut name = *b"ABCDEFGHIJKLMNOP";
                name[0] = first;
                if len < 16 {
                    name[len] = 0;
                }
                let used = name.iter().position(|&b| b == 0).unwrap_or(16);
                let mut clean = [0; 16];
                clean[..used].copy_from_slice(&name[..used]);
                clean.make_ascii_lowercase();
                let data = table + 64;
                let mut image = [0xa5; 84];
                image[..4].copy_from_slice(b"WAD2");
                image[4..8].copy_from_slice(&2i32.to_le_bytes());
                image[8..12].copy_from_slice(&(table as i32).to_le_bytes());
                for i in 0..2 {
                    let e = table + 32 * i;
                    image[e..e + 4].copy_from_slice(&((data + i) as i32).to_le_bytes());
                    image[e + 4..e + 8].copy_from_slice(&1i32.to_le_bytes());
                    image[e + 8..e + 12].copy_from_slice(&0x1020304i32.to_le_bytes());
                    image[e + 12] = 0;
                    image[e + 13] = 1;
                    image[e + 16..e + 32].copy_from_slice(if i == 0 { &name } else { &clean });
                }
                let zone = OBS.with_borrow_mut(|o| {
                    o.image.clear();
                    o.image.extend_from_slice(&image);
                    o.events.clear();
                    o.zone()
                });
                unsafe { W_LoadWadFile(c"grid.wad".as_ptr()) };
                image[table + 16..table + 32].copy_from_slice(&clean);
                unsafe {
                    assert_eq!({ wad_base }, zone);
                    assert_eq!({ wad_lumps }.cast::<u8>(), zone.add(table));
                    assert_eq!({ wad_numlumps }, 2);
                    if used < 16 {
                        let key = name.as_ptr().cast();
                        assert_eq!(W_GetLumpinfo(key).cast::<u8>(), zone.add(table));
                        assert_eq!(W_GetLumpName(key).cast::<u8>(), zone.add(data));
                    }
                    assert_eq!(std::slice::from_raw_parts(zone, image.len()), image);
                }
            }
        }
    }
}
