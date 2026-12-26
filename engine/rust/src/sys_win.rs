// SPDX-License-Identifier: GPL-2.0-or-later
// Windows system services for hexen2/sys_win.c, hexen2/server/sys_win.c
// and hexenworld/server/sys_win.c.
// Copyright (C) 1996-1997  Id Software, Inc.
// Copyright (C) 2005-2012  O.Sezer <sezero@users.sourceforge.net>
// Copyright (C) 2026 Hexenwail contributors.
//
// Win32 has a fixed-width ABI even on 64-bit Windows. The native harness
// implements the same calls, including the UTF-16 and 32-bit clock contracts.
// Only the main thread runs startup, console and frame services. File calls
// also run on the save worker: no shared conversion buffers or find records.

use crate::zone::QuakeParmsC;
use core::ffi::{c_char, c_int, c_long, c_void, CStr};
use core::mem::{self, MaybeUninit};
use core::ptr::{self, null, null_mut};

type Handle = *mut c_void;
type Str = *const c_char;
type Buf = *mut c_char;
const INVALID: Handle = usize::MAX as Handle;
const MAX_PATH: usize = 260;
const MAX_ARGS: usize = 50;
const CP_UTF8: u32 = 65001;
const CP_ACP: u32 = 0;
const MB_ERR_INVALID_CHARS: u32 = 8;
const ERROR_NO_UNICODE_TRANSLATION: u32 = 1113;
const ERROR_ALREADY_EXISTS: u32 = 183;
const DIRECTORY: u32 = 0x10;
const MOVEFILE_REPLACE_EXISTING: u32 = 1;
const CLIENT: c_int = 0;
const HWSV: c_int = 2;

// WIN32_FIND_DATAW, INPUT_RECORD (only the KEY_EVENT view is used) and
// SYSTEMTIME. sys_win_target.h checks the SDK layouts on the target.
#[repr(C)]
struct FindData {
    attrs: u32,
    times: [u32; 6],
    high: u32,
    low: u32,
    reserved: [u32; 2],
    name: [u16; MAX_PATH],
    alternate: [u16; 14],
}

#[repr(C)]
struct InputRecord {
    kind: u16,
    down: i32,
    repeat: u16,
    key: u16,
    scan: u16,
    ascii: c_char,
    control: u32,
}

#[repr(C)]
struct SystemTime {
    year: u16,
    month: u16,
    weekday: u16,
    day: u16,
    hour: u16,
    minute: u16,
    second: u16,
    millis: u16,
}

extern "system" {
    fn GetLastError() -> u32;
    fn MultiByteToWideChar(cp: u32, flags: u32, src: Str, n: i32, dst: *mut u16, cap: i32) -> i32;
    fn WideCharToMultiByte(cp: u32, flags: u32, src: *const u16, n: i32, dst: Buf, cap: i32,
                           default: Str, used: *mut i32) -> i32;
    fn CreateDirectoryW(path: *const u16, security: Handle) -> i32;
    fn RemoveDirectoryW(path: *const u16) -> i32;
    fn DeleteFileW(path: *const u16) -> i32;
    fn MoveFileExW(from: *const u16, to: *const u16, flags: u32) -> i32;
    fn CopyFileW(from: *const u16, to: *const u16, exclusive: i32) -> i32;
    fn GetFileAttributesW(path: *const u16) -> u32;
    fn FindFirstFileW(path: *const u16, data: *mut FindData) -> Handle;
    fn FindNextFileW(handle: Handle, data: *mut FindData) -> i32;
    fn FindClose(handle: Handle) -> i32;
    fn GetCurrentDirectoryW(cap: u32, dst: *mut u16) -> u32;
    fn GetCurrentDirectoryA(cap: u32, dst: Buf) -> u32;
    fn GetModuleFileNameW(module: Handle, dst: *mut u16, cap: u32) -> u32;
    fn GetModuleFileNameA(module: Handle, dst: Buf, cap: u32) -> u32;
    fn LoadLibraryA(name: Str) -> Handle;
    fn GetProcAddress(module: Handle, name: Str) -> Option<unsafe extern "system" fn()>;
    fn AllocConsole() -> i32;
    fn FreeConsole() -> i32;
    fn GetStdHandle(which: u32) -> Handle;
    fn GetNumberOfConsoleInputEvents(handle: Handle, count: *mut u32) -> i32;
    fn ReadConsoleInputA(handle: Handle, record: *mut InputRecord, n: u32, count: *mut u32) -> i32;
    fn WriteFile(handle: Handle, data: *const u8, len: u32, written: *mut u32, overlapped: Handle) -> i32;
    fn GetLocalTime(time: *mut SystemTime);
    fn timeBeginPeriod(period: u32) -> u32;
    fn timeGetTime() -> u32;
    fn Sleep(millis: u32);
}

extern "C" {
    fn malloc(size: usize) -> Handle;
    fn free(p: Handle);
    fn atoi(s: Str) -> c_int;
    fn Sys_GetUTF8Argv(argv: *mut Buf, max: c_int) -> c_int;
    fn Sys_NativePath(path: Str, dst: Buf, cap: usize) -> Str;
    fn Sys_DoubleTime() -> f64;
    fn COM_CheckParm(arg: Str) -> c_int;
    fn HW_WinPattern(dst: *mut u16, path: *const u16, pattern: Str) -> c_int;
}

// A path from the ANSI environment or basedir fallback may not be UTF-8.
// Only retry a decoding error, never a short destination (#647).
unsafe fn widen(path: Str, out: *mut u16) -> bool {
    MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, path, -1, out, MAX_PATH as i32) != 0
        || (GetLastError() == ERROR_NO_UNICODE_TRANSLATION
            && MultiByteToWideChar(CP_ACP, 0, path, -1, out, MAX_PATH as i32) != 0)
}

unsafe fn utf8(path: *const u16, out: Buf, cap: usize) -> i32 {
    WideCharToMultiByte(CP_UTF8, 0, path, -1, out, cap as i32, null(), null_mut())
}

type Wide = MaybeUninit<[u16; MAX_PATH]>;

#[no_mangle]
pub unsafe extern "C" fn HW_WinMkdir(path: Str, crash: c_int, error: *mut Str) -> c_int {
    let mut buffer = Wide::uninit();
    let wide = buffer.as_mut_ptr().cast();
    let message = if !widen(path, wide) {
        c"Unable to convert path to UTF-16: "
    } else if CreateDirectoryW(wide, null_mut()) != 0 || GetLastError() == ERROR_ALREADY_EXISTS {
        return 0;
    } else {
        c"Unable to create directory "
    };
    if crash != 0 {
        *error = message.as_ptr();
    }
    -1
}

unsafe fn remove(path: Str, op: unsafe extern "system" fn(*const u16) -> i32) -> c_int {
    let mut buffer = Wide::uninit();
    let wide = buffer.as_mut_ptr().cast();
    if widen(path, wide) && op(wide) != 0 { 0 } else { -1 }
}

#[no_mangle]
pub unsafe extern "C" fn Sys_rmdir(path: Str) -> c_int {
    remove(path, RemoveDirectoryW)
}

#[no_mangle]
pub unsafe extern "C" fn Sys_unlink(path: Str) -> c_int {
    remove(path, DeleteFileW)
}

unsafe fn transfer(from: Str, to: Str, rename: bool) -> c_int {
    let (mut a, mut b) = (Wide::uninit(), Wide::uninit());
    let (src, dst) = (a.as_mut_ptr().cast(), b.as_mut_ptr().cast());
    if !widen(from, src) || !widen(to, dst) {
        return -1;
    }
    // POSIX rename replacement: never unlink an existing save first.
    let ok = if rename {
        MoveFileExW(src, dst, MOVEFILE_REPLACE_EXISTING)
    } else {
        CopyFileW(src, dst, 0)
    };
    if ok != 0 { 0 } else { -1 }
}

#[no_mangle]
pub unsafe extern "C" fn Sys_rename(from: Str, to: Str) -> c_int {
    transfer(from, to, true)
}

#[no_mangle]
pub unsafe extern "C" fn Sys_CopyFile(from: Str, to: Str) -> c_int {
    transfer(from, to, false)
}

#[no_mangle]
pub unsafe extern "C" fn Sys_FileType(path: Str) -> c_int {
    let mut buffer = Wide::uninit();
    let wide = buffer.as_mut_ptr().cast();
    if !widen(path, wide) {
        return 0;
    }
    match GetFileAttributesW(wide) {
        u32::MAX => 0,
        attrs if attrs & DIRECTORY != 0 => 2,
        _ => 1,
    }
}

#[no_mangle]
pub unsafe extern "C" fn Sys_filesize(path: Str) -> c_long {
    let mut buffer = Wide::uninit();
    let wide = buffer.as_mut_ptr().cast();
    if !widen(path, wide) {
        return -1;
    }
    let mut record = MaybeUninit::uninit();
    let data = record.as_mut_ptr();
    let handle = FindFirstFileW(wide, data);
    if handle == INVALID {
        return -1;
    }
    FindClose(handle);
    // Windows long is signed 32-bit. Never truncate a large file to a
    // plausible allocation size, even on a 64-bit host.
    if (*data).attrs & DIRECTORY != 0 || (*data).high != 0 || (*data).low > i32::MAX as u32 {
        -1
    } else {
        (*data).low as c_long
    }
}

// sys.h fsfind_t. FindNextFileW needs only the handle between calls: keep
// that in priv and let each call supply its own stack record.
#[repr(C)]
pub struct Find {
    handle: Handle,
    name: [c_char; MAX_PATH],
}

unsafe fn search(path: Str, pattern: Str, data: *mut FindData) -> Handle {
    let (mut a, mut b) = (Wide::uninit(), Wide::uninit());
    let (wide, query) = (a.as_mut_ptr().cast(), b.as_mut_ptr().cast::<u16>());
    if !widen(path, wide) {
        return INVALID;
    }
    // _snwprintf may fill the entire output without a terminator.
    let n = HW_WinPattern(query, wide, pattern);
    if n < 0 || n as usize >= MAX_PATH {
        return INVALID;
    }
    *query.add(n as usize) = 0;
    FindFirstFileW(query, data)
}

unsafe fn file_name(ctx: *mut Find, data: *mut FindData) -> Str {
    while (*data).attrs & DIRECTORY != 0 {
        if FindNextFileW((*ctx).handle, data) == 0 {
            return null();
        }
    }
    let name = (&raw mut (*ctx).name).cast();
    if utf8((&raw const (*data).name).cast(), name, MAX_PATH) == 0 { null() } else { name }
}

#[no_mangle]
pub unsafe extern "C" fn Sys_FindFirstFile(ctx: *mut Find, path: Str, pattern: Str) -> Str {
    (*ctx).handle = null_mut();
    (*ctx).name[0] = 0;
    let mut record = MaybeUninit::uninit();
    let handle = search(path, pattern, record.as_mut_ptr());
    if handle == INVALID {
        return null();
    }
    (*ctx).handle = handle;
    file_name(ctx, record.as_mut_ptr())
}

#[no_mangle]
pub unsafe extern "C" fn Sys_FindNextFile(ctx: *mut Find) -> Str {
    let mut record = MaybeUninit::uninit();
    if (*ctx).handle.is_null() || FindNextFileW((*ctx).handle, record.as_mut_ptr()) == 0 {
        return null();
    }
    file_name(ctx, record.as_mut_ptr())
}

#[no_mangle]
pub unsafe extern "C" fn Sys_FindClose(ctx: *mut Find) {
    if !(*ctx).handle.is_null() {
        FindClose((*ctx).handle);
        (*ctx).handle = null_mut();
    }
}

#[no_mangle]
pub unsafe extern "C" fn Sys_ListDirectories(path: Str, dirs: *mut [c_char; 64], max: c_int) -> c_int {
    if max <= 0 {
        return 0;
    }
    let mut record = MaybeUninit::uninit();
    let data = record.as_mut_ptr();
    let handle = search(path, c"*".as_ptr(), data);
    if handle == INVALID {
        return 0;
    }
    let mut count = 0;
    loop {
        if (*data).attrs & DIRECTORY != 0 && (*data).name[0] != b'.' as u16 {
            let mut buf = MaybeUninit::<[c_char; MAX_PATH]>::uninit();
            let name = buf.as_mut_ptr().cast();
            let n = utf8((&raw const (*data).name).cast(), name, MAX_PATH);
            if n > 0 {
                let slot = dirs.add(count as usize).cast::<c_char>();
                let len = (n as usize - 1).min(63);
                ptr::copy_nonoverlapping(name, slot, len);
                *slot.add(len) = 0;
            }
            // Hexen II counts an unconvertible entry without writing its
            // slot; HexenWorld skips it and reuses the slot.
            if n > 0 || TARGET != HWSV {
                count += 1;
            }
        }
        if count == max || FindNextFileW(handle, data) == 0 {
            break;
        }
    }
    FindClose(handle);
    count
}

static mut TARGET: c_int = CLIENT;
static mut INPUT: Handle = null_mut();
static mut OUTPUT: Handle = null_mut();
static mut LINE: [c_char; 257] = [0; 257];
static mut LENGTH: usize = 0;

unsafe fn write(bytes: &[u8]) {
    let mut written = 0;
    WriteFile(OUTPUT, bytes.as_ptr(), bytes.len() as u32, &mut written, null_mut());
}

#[no_mangle]
pub unsafe extern "C" fn HW_WinPrintTerm(msg: Str, dedicated: c_int, silent: c_int) {
    if dedicated != 0 && silent == 0 {
        write(CStr::from_ptr(msg).to_bytes());
    }
}

unsafe fn console(enter: bool) -> Result<Str, &'static CStr> {
    let mut record = MaybeUninit::uninit();
    let event = record.as_mut_ptr();
    loop {
        let mut n = 0;
        if GetNumberOfConsoleInputEvents(INPUT, &mut n) == 0 {
            return Err(c"Error getting # of console events");
        }
        if n == 0 {
            return Ok(null());
        }
        if ReadConsoleInputA(INPUT, event, 1, &mut n) == 0 {
            return Err(c"Error reading console input");
        }
        if n != 1 {
            return Err(c"Couldn't read console input");
        }
        if (*event).kind != 1 || (*event).down != 0 {
            continue;
        }
        let ch = (*event).ascii;
        match ch as u8 {
            b'\r' => {
                write(b"\r\n");
                if LENGTH != 0 {
                    // Keep pasted commands separate in hwsv's frame queue.
                    if TARGET == HWSV {
                        LINE[LENGTH] = b'\n' as c_char;
                        LENGTH += 1;
                    }
                    LINE[LENGTH] = 0;
                    LENGTH = 0;
                    return Ok((&raw const LINE).cast());
                }
                if enter {
                    return Ok(c"\r".as_ptr());
                }
            }
            8 => {
                write(b"\x08 \x08");
                LENGTH = LENGTH.saturating_sub(1);
            }
            _ if ch >= b' ' as c_char => {
                write(&[ch as u8]);
                LINE[LENGTH] = ch;
                LENGTH = (LENGTH + 1) & 255;
            }
            _ => {}
        }
    }
}

#[no_mangle]
pub unsafe extern "C" fn HW_WinConsoleInput(error: *mut Str) -> Str {
    match console(false) {
        Ok(line) => line,
        Err(message) => {
            *error = message.as_ptr();
            null()
        }
    }
}

// The GUI callback is the client's MessageBox call. Return input errors
// to the variadic Sys_Error adapter, never through a Rust stack frame.
#[no_mangle]
pub unsafe extern "C" fn HW_WinFatal(text: Str, dedicated: c_int, dialog: Option<unsafe extern "C" fn(Str)>) -> Str {
    if let Some(show) = dialog.filter(|_| dedicated == 0) {
        show(text);
        return null();
    }
    write(b"\nFATAL ERROR: ");
    write(CStr::from_ptr(text).to_bytes());
    write(b"\n");
    if TARGET == CLIENT {
        write(b"\nPress Enter to exit\n");
        let begin = Sys_DoubleTime();
        loop {
            match console(true) {
                Err(message) => return message.as_ptr(),
                Ok(line) if line.is_null() && Sys_DoubleTime() - begin < 60.0 => {}
                _ => break,
            }
        }
    }
    null()
}

#[no_mangle]
pub unsafe extern "C" fn HW_WinQuit(dedicated: c_int) {
    if TARGET == CLIENT && dedicated != 0 {
        FreeConsole();
    }
}

static mut START: u32 = 0;

#[no_mangle]
pub unsafe extern "C" fn HW_WinTime() -> f64 {
    let now = timeGetTime();
    // Keep the original wrap boundary: max -> zero contributes zero ms.
    let elapsed = if now < START { u32::MAX - START + now } else { now - START };
    elapsed as f64 / 1000.0
}

static mut DATE: [u8; 20] = [0; 20];

#[no_mangle]
pub unsafe extern "C" fn HW_WinDate(buf: Buf) -> Buf {
    let mut st = MaybeUninit::uninit();
    GetLocalTime(st.as_mut_ptr());
    let st = st.assume_init();
    let dst = if buf.is_null() { (&raw mut DATE).cast() } else { buf.cast::<u8>() };
    for (off, value) in [
        (0, st.month), (3, st.day), (6, st.year / 100), (8, st.year % 100),
        (11, st.hour), (14, st.minute), (17, st.second),
    ] {
        *dst.add(off) = (value / 10) as u8 + b'0';
        *dst.add(off + 1) = (value % 10) as u8 + b'0';
    }
    *dst.add(2) = b'/';
    *dst.add(5) = b'/';
    *dst.add(10) = b' ';
    *dst.add(13) = b':';
    *dst.add(16) = b':';
    *dst.add(19) = 0;
    dst.cast()
}

// Both standalone servers run frames in C (their error paths can jump).
// hwsv sends one immediate heartbeat, then waits up to 10ms for network
// activity. h2ded polls at the current sys_ticrate and yields between ticks.
static mut OLD_TIME: Option<f64> = None;
static mut HEARTBEAT: bool = false;
type Wait = unsafe extern "C" fn(c_long, c_long) -> c_int;

#[no_mangle]
pub unsafe extern "C" fn HW_WinNextFrame(ticrate: f32, wait: Option<Wait>) -> f32 {
    const FRAME: f64 = 0.05;
    if wait.is_some() && !HEARTBEAT {
        HEARTBEAT = true;
        return FRAME as f32;
    }
    let old = match OLD_TIME {
        Some(time) => time,
        None if wait.is_some() => HW_WinTime() - FRAME,
        None => HW_WinTime(),
    };
    loop {
        if let Some(readable) = wait {
            if readable(0, 10000) == -1 {
                continue;
            }
        }
        let now = HW_WinTime();
        let dt = now - old;
        if wait.is_none() && dt < ticrate as f64 {
            Sleep(1);
            continue;
        }
        OLD_TIME = Some(now);
        return dt as f32;
    }
}

static mut CWD: [c_char; 1024] = [0; 1024];
static mut PROGRAM: [c_char; MAX_PATH] = [0; MAX_PATH];
static mut ARGV: [Buf; MAX_ARGS + 1] = [null_mut(); MAX_ARGS + 1];
static mut EXCHNDL: Handle = null_mut();

unsafe fn basedir(dst: Buf, cap: usize) -> bool {
    let size = GetCurrentDirectoryW(0, null_mut());
    let mut n = 0;
    if size != 0 {
        let wide = malloc(size as usize * mem::size_of::<u16>()).cast::<u16>();
        if !wide.is_null() {
            let rc = GetCurrentDirectoryW(size, wide);
            // If the directory grew between calls, rc is the new required size.
            if rc != 0 && rc < size {
                n = utf8(wide, dst, cap);
            }
            free(wide.cast());
        }
    }
    let mut end = if n == 0 {
        let rc = GetCurrentDirectoryA(cap as u32, dst) as usize;
        if rc == 0 || rc >= cap {
            return false;
        }
        rc
    } else {
        n as usize - 1
    };
    while end > 1 && matches!(*dst.add(end - 1) as u8, b'/' | b'\\') {
        end -= 1;
        *dst.add(end) = 0;
    }
    true
}

unsafe fn program(dst: Buf) {
    let mut buffer = Wide::uninit();
    let wide = buffer.as_mut_ptr().cast();
    let n = GetModuleFileNameW(null_mut(), wide, MAX_PATH as u32);
    if n == 0 || n as usize >= MAX_PATH || utf8(wide, dst, MAX_PATH) == 0 {
        let n = GetModuleFileNameA(null_mut(), dst, MAX_PATH as u32);
        *dst.add(if n == 0 { 0 } else { MAX_PATH - 1 }) = 0;
    }
}

// Dr. MinGW defaults to writing beside the executable, which may be read
// only. Use the writable work directory if the setter and an exact ANSI
// spelling exist. Never redirect a truncated report path to a different file.
unsafe fn crash_report(dir: Buf, exe: Buf) {
    if EXCHNDL.is_null() || *dir == 0 {
        return;
    }
    let Some(func) = GetProcAddress(EXCHNDL, c"ExcHndlSetLogFileNameA".as_ptr()) else { return };
    let dir = CStr::from_ptr(dir).to_bytes();
    let exe = CStr::from_ptr(exe).to_bytes();
    let mut base = exe.rsplit(|b| matches!(b, b'/' | b'\\')).next().unwrap_or_default();
    if base.len() > 4 && base[base.len() - 4..].eq_ignore_ascii_case(b".exe") {
        base = &base[..base.len() - 4];
    } else if base.is_empty() {
        base = b"hexenwail";
    }
    if dir.len() + 1 + base.len() + 4 >= MAX_PATH {
        return;
    }
    let mut path = [0u8; MAX_PATH];
    let mut end = 0;
    for part in [dir, b"\\", base, b".RPT\0"] {
        path[end..end + part.len()].copy_from_slice(part);
        end += part.len();
    }
    let mut native = MaybeUninit::<[c_char; MAX_PATH]>::uninit();
    let name = Sys_NativePath(path.as_ptr().cast(), native.as_mut_ptr().cast(), MAX_PATH);
    if !name.is_null() {
        let set_log: unsafe extern "system" fn(Str) -> i32 = mem::transmute(func);
        set_log(name);
    }
}

unsafe fn client_args(p: &mut QuakeParmsC, mut line: Buf) {
    let exe = (&raw mut PROGRAM).cast();
    program(exe);
    crash_report((&raw mut CWD).cast(), exe);
    p.argv = (&raw mut ARGV).cast();
    p.argc = Sys_GetUTF8Argv(p.argv, MAX_ARGS as c_int);
    *p.argv = exe; // keep the full module path, not the command's relative path
    if p.argc > 0 {
        return;
    }
    // No wide command line: the original ASCII-only, unquoted WinMain split.
    p.argc = 1;
    while *line != 0 && p.argc < MAX_ARGS as c_int {
        if !(33..=126).contains(&*line) {
            line = line.add(1);
            continue;
        }
        *p.argv.add(p.argc as usize) = line;
        p.argc += 1;
        while (33..=126).contains(&*line) {
            line = line.add(1);
        }
        if *line != 0 {
            *line = 0;
            line = line.add(1);
        }
    }
    *p.argv.add(p.argc as usize) = null_mut();
}

unsafe fn handles() {
    INPUT = GetStdHandle(-10i32 as u32);
    OUTPUT = GetStdHandle(-11i32 as u32);
}

// Startup is split at the host calls: the servers print their version before
// resolving the directory, while the client must first attach its console.
#[no_mangle]
pub unsafe extern "C" fn HW_WinStartup(p: *mut QuakeParmsC, target: c_int, previous: Handle,
                                        argc: c_int, argv: *mut Buf) -> c_int {
    TARGET = target;
    if target == CLIENT {
        if !previous.is_null() {
            return 1;
        }
        // Loading the optional DLL installs its exception filter immediately.
        EXCHNDL = LoadLibraryA(c"exchndl.dll".as_ptr());
        return 0;
    }
    let p = &mut *p;
    let args = (&raw mut ARGV).cast();
    let n = Sys_GetUTF8Argv(args, MAX_ARGS as c_int);
    (p.argc, p.argv) = if n > 0 { (n, args) } else { (argc, argv) };
    handles();
    for i in 1..p.argc {
        match CStr::from_ptr(*p.argv.add(i as usize)).to_bytes() {
            b"-v" | b"-version" | b"--version" => return 1,
            b"-h" | b"-help" | b"--help" | b"-?" => return 2,
            _ => {}
        }
    }
    0
}

#[no_mangle]
pub unsafe extern "C" fn HW_WinBasedir(p: *mut QuakeParmsC, line: Buf, option: *mut c_int) -> Str {
    let cwd = (&raw mut CWD).cast();
    (*p).basedir = cwd;
    (*p).userdir = cwd;
    if !basedir(cwd, if TARGET == CLIENT { 1024 } else { MAX_PATH }) {
        return c"Couldn't determine current directory".as_ptr();
    }
    if TARGET == CLIENT {
        client_args(&mut *p, line);
        if COM_CheckParm(c"-dedicated".as_ptr()) != 0 {
            if AllocConsole() == 0 {
                return c"Couldn't create dedicated server console".as_ptr();
            }
            handles();
            if INPUT == INVALID || OUTPUT == INVALID || INPUT.is_null() || OUTPUT.is_null() {
                return c"Couldn't retrieve server console handles".as_ptr();
            }
            *option = 1;
        }
    } else if TARGET == HWSV {
        *option = COM_CheckParm(c"-devlog".as_ptr());
    }
    null()
}

#[no_mangle]
pub unsafe extern "C" fn HW_WinAllocate(p: *mut QuakeParmsC) -> Str {
    let i = COM_CheckParm(c"-heapsize".as_ptr());
    let p = &mut *p;
    p.memsize = if i != 0 && i < p.argc - 1 {
        atoi(*p.argv.add(i as usize + 1)).wrapping_mul(1024)
    } else {
        512 * 1024 * 1024 // all targets must fit the same large BSP2 maps (#79)
    };
    p.membase = malloc(p.memsize as usize);
    if p.membase.is_null() {
        return c"Insufficient memory.".as_ptr();
    }
    if TARGET != CLIENT {
        timeBeginPeriod(1);
        START = timeGetTime();
    }
    null()
}
