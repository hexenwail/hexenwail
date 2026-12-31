// SPDX-License-Identifier: GPL-2.0-or-later
// Windows system services for the client and both dedicated servers.
// Copyright (C) 1996-1997  Id Software, Inc.
// Copyright (C) 2005-2012  O.Sezer <sezero@users.sourceforge.net>
// Copyright (C) 2026  uHexen2 contributors
// Copyright (C) 2026 Hexenwail contributors.
//
// Win32 has a fixed-width ABI even on 64-bit Windows. The native harness
// implements the same calls, including the UTF-16 and 32-bit clock contracts.
// Only the main thread runs startup, console and frame services. File calls
// also run on the save worker: no shared conversion buffers or find records.
// Host parameters, argv and the hunk are process-lifetime storage; C borrows
// them. No Rust reference spans a host call. The CRT owns exit and atexit.

#![deny(unsafe_op_in_unsafe_fn)]

#[cfg(feature = "hwsv_target")]
use crate::sys_start::devlog;
#[cfg(not(feature = "hwsv_target"))]
use crate::sys_start::isDedicated;
use crate::sys_start::{self, Action};
use crate::host_args::QuakeParmsC;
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
const HWSV: bool = cfg!(feature = "hwsv_target");
const CLIENT: bool = !HWSV && !cfg!(feature = "h2ded_target");

// WIN32_FIND_DATAW, INPUT_RECORD (only the KEY_EVENT view is used) and
// SYSTEMTIME. sys_win_target.c checks the SDK layouts on the target.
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

#[cfg(feature = "sv_main_hw")]
use crate::sv_main_hw::SV_Init;
#[cfg(feature = "quakefs")]
use crate::quakefs::{FS_GetGamedir, FS_GetUserdir};
#[cfg(all(feature = "net_udp_hw", any(unix, windows)))]
use crate::net_udp_hw::HWNET_CheckReadTimeout as NET_CheckReadTimeout;
#[cfg(feature = "platform_web")]
use crate::platform_web::Sys_DoubleTime;

extern "system" {
    fn GetCommandLineW() -> *const u16;
    #[cfg(not(any(feature = "h2ded_target", feature = "hwsv_target")))]
    fn MessageBoxA(owner: Handle, text: Str, title: Str, flags: u32) -> c_int;
    fn CommandLineToArgvW(line: *const u16, count: *mut c_int) -> *mut *const u16;
    fn LocalFree(block: Handle) -> Handle;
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
    #[cfg(not(any(feature = "h2ded_target", feature = "hwsv_target")))]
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
    fn Sys_NativePath(path: Str, dst: Buf, cap: usize) -> Str;
    #[cfg(not(feature = "platform_web"))]
    fn Sys_DoubleTime() -> f64;
    fn COM_CheckParm(arg: Str) -> c_int;
    fn HW_WinPattern(dst: *mut u16, path: *const u16, pattern: Str) -> c_int;
    static mut host_parms: *mut QuakeParmsC;
    #[cfg(not(any(feature = "h2ded_target", feature = "hwsv_target")))]
    static HW_WinErrorTitle: Str;
    #[cfg(not(feature = "hwsv_target"))]
    fn LOG_Init(p: *mut QuakeParmsC);
    fn CON_Printf(flags: u32, fmt: Str, ...);
    fn COM_ValidateByteorder();
    fn Sys_Error(fmt: Str, ...) -> !;
    fn Sys_CheckSDL();
    fn Host_Init();
    fn Host_Frame(dt: f32);
    #[cfg(not(feature = "sv_main_hw"))]
    fn SV_Init();
    fn SV_Frame(dt: f32);
    #[cfg(not(feature = "quakefs"))]
    fn FS_GetGamedir() -> Str;
    #[cfg(not(feature = "quakefs"))]
    fn FS_GetUserdir() -> Str;
    #[cfg(not(all(feature = "net_udp_hw", any(unix, windows))))]
    fn NET_CheckReadTimeout(sec: c_long, usec: c_long) -> c_int;
}

// A path from the ANSI environment or basedir fallback may not be UTF-8.
// Only retry a decoding error, never a short destination (#647).
/// # Safety
/// Provide a terminated path and MAX_PATH disjoint writable UTF-16 units.
unsafe fn widen(path: Str, out: *mut u16) -> bool {
    // SAFETY: both conversions include the NUL and use the same bounded
    // destination. Read the thread's last error before any other API call.
    let n = unsafe { MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, path, -1, out, MAX_PATH as i32) };
    n != 0 || (unsafe { GetLastError() } == ERROR_NO_UNICODE_TRANSLATION
        && unsafe { MultiByteToWideChar(CP_ACP, 0, path, -1, out, MAX_PATH as i32) } != 0)
}

/// # Safety
/// Provide a terminated wide path and cap separate writable bytes (or null
/// for a zero-capacity query). cap must fit a signed Win32 count.
pub(crate) unsafe fn utf8(path: *const u16, out: Buf, cap: usize) -> i32 {
    // SAFETY: Win32 reads through the terminator, writing at most cap bytes.
    unsafe { WideCharToMultiByte(CP_UTF8, 0, path, -1, out, cap as i32, null(), null_mut()) }
}

// sys_cmdline.h: preserve the shell's quoting rules and convert through
// each NUL. Flags 0 replaces unpaired surrogates rather than rejecting argv.
/// # Safety
/// wide must supply min(count, max) readable, terminated UTF-16 strings.
#[no_mangle]
pub unsafe extern "C" fn Sys_ArgvUTF8Size(count: c_int, wide: *const *const u16, max: c_int) -> usize {
    policy::argv_size(count, max, |i| {
        // SAFETY: i is in the capped prefix; a sizing pass writes no bytes.
        unsafe { utf8(*wide.add(i), null_mut(), 0) }
    })
}

/// # Safety
/// Supply min(count, max) terminated wide inputs, that many writable argv
/// slots plus a sentinel, and size bytes of disjoint output storage.
#[no_mangle]
pub unsafe extern "C" fn Sys_ArgvToUTF8(
    count: c_int, wide: *const *const u16, max: c_int, argv: *mut Buf, buf: Buf, size: usize,
) -> c_int {
    let count = count.min(max).max(0);
    let mut used = 0;
    for i in 0..count as usize {
        let room = (size - used).min(c_int::MAX as usize);
        if room == 0 {
            return -1;
        }
        // SAFETY: used advances only on complete conversions, so room bytes
        // remain. i selects a live input in the capped prefix.
        let dst = unsafe { buf.add(used) };
        let n = unsafe { utf8(*wide.add(i), dst, room) };
        if n <= 0 {
            return -1;
        }
        // SAFETY: publish only a complete, terminated conversion.
        unsafe { *argv.add(i) = dst; }
        used += n as usize;
    }
    // SAFETY: the caller reserved one slot beyond the capped count.
    unsafe { *argv.add(count as usize) = null_mut(); }
    count
}

/// # Safety
/// Supply max writable argument slots plus a sentinel. The returned strings
/// share a CRT allocation retained for the process lifetime.
#[no_mangle]
pub unsafe extern "C" fn Sys_GetUTF8Argv(argv: *mut Buf, max: c_int) -> c_int {
    let mut count = 0;
    // SAFETY: the OS command line is terminated and the count is writable.
    let wide = unsafe { CommandLineToArgvW(GetCommandLineW(), &mut count) };
    if wide.is_null() {
        return 0;
    }
    // SAFETY: the shell owns count strings in this live LocalAlloc block.
    let size = unsafe { Sys_ArgvUTF8Size(count, wide, max) };
    let mut argc = 0;
    if size != 0 {
        // SAFETY: argv_size checked the total including each NUL.
        let buf: Buf = unsafe { malloc(size) }.cast();
        if !buf.is_null() {
            // SAFETY: the shell inputs and both outputs are disjoint and live.
            argc = unsafe { Sys_ArgvToUTF8(count, wide, max, argv, buf, size) };
            if argc <= 0 {
                // No dangling pointers when WinMain reuses these same slots.
                // SAFETY: a positive size implies a positive capped count.
                // Clear the slots and release only our failed allocation.
                unsafe {
                    ptr::write_bytes(argv, 0, count.min(max) as usize + 1);
                    free(buf.cast());
                }
                argc = 0;
            }
        }
    }
    // SAFETY: the shell block is no longer used; successful argv is independent.
    unsafe { LocalFree(wide.cast()); }
    argc
}

type Wide = MaybeUninit<[u16; MAX_PATH]>;

/// # Safety
/// Supply a C path live through diagnostics and a fatal-error context if crash is set.
#[no_mangle]
pub unsafe extern "C" fn Sys_mkdir(path: Str, crash: c_int) -> c_int {
    let mut buffer = Wide::uninit();
    let wide = buffer.as_mut_ptr().cast();
    // SAFETY: wide has MAX_PATH units. Only use it after successful conversion.
    let message = if !unsafe { widen(path, wide) } {
        c"Unable to convert path to UTF-16: "
    } else if unsafe { CreateDirectoryW(wide, null_mut()) } != 0
        || unsafe { GetLastError() } == ERROR_ALREADY_EXISTS {
        return 0;
    } else {
        c"Unable to create directory "
    };
    if crash != 0 {
        // SAFETY: the diagnostic and path are terminated and match %s%s.
        unsafe { Sys_Error(c"%s%s".as_ptr(), message.as_ptr(), path); }
    }
    -1
}

/// # Safety
/// path is a C string; op must consume a converted path synchronously.
unsafe fn remove(path: Str, op: unsafe extern "system" fn(*const u16) -> i32) -> c_int {
    let mut buffer = Wide::uninit();
    let wide = buffer.as_mut_ptr().cast();
    // SAFETY: wide has MAX_PATH units; op sees it only after conversion.
    if unsafe { widen(path, wide) } && unsafe { op(wide) } != 0 { 0 } else { -1 }
}

/// # Safety
/// Provide a readable C path.
#[no_mangle]
pub unsafe extern "C" fn Sys_rmdir(path: Str) -> c_int {
    // SAFETY: RemoveDirectoryW consumes the temporary name synchronously.
    unsafe { remove(path, RemoveDirectoryW) }
}

/// # Safety
/// Provide a readable C path.
#[no_mangle]
pub unsafe extern "C" fn Sys_unlink(path: Str) -> c_int {
    // SAFETY: DeleteFileW consumes the temporary name synchronously.
    unsafe { remove(path, DeleteFileW) }
}

/// # Safety
/// Both paths must be readable C strings.
unsafe fn transfer(from: Str, to: Str, rename: bool) -> c_int {
    let (mut a, mut b) = (Wide::uninit(), Wide::uninit());
    let (src, dst) = (a.as_mut_ptr().cast(), b.as_mut_ptr().cast());
    // SAFETY: each path has a dedicated MAX_PATH conversion buffer.
    if !unsafe { widen(from, src) } || !unsafe { widen(to, dst) } {
        return -1;
    }
    // POSIX rename replacement: never unlink an existing save first.
    // SAFETY: both conversions succeeded and stay live until the call returns.
    let ok = if rename {
        unsafe { MoveFileExW(src, dst, MOVEFILE_REPLACE_EXISTING) }
    } else {
        unsafe { CopyFileW(src, dst, 0) }
    };
    if ok != 0 { 0 } else { -1 }
}

/// # Safety
/// Both paths must be readable C strings.
#[no_mangle]
pub unsafe extern "C" fn Sys_rename(from: Str, to: Str) -> c_int {
    // SAFETY: transfer borrows the paths only for this call.
    unsafe { transfer(from, to, true) }
}

/// # Safety
/// Both paths must be readable C strings.
#[no_mangle]
pub unsafe extern "C" fn Sys_CopyFile(from: Str, to: Str) -> c_int {
    // SAFETY: transfer borrows the paths only for this call.
    unsafe { transfer(from, to, false) }
}

/// # Safety
/// Provide a readable C path.
#[no_mangle]
pub unsafe extern "C" fn Sys_FileType(path: Str) -> c_int {
    let mut buffer = Wide::uninit();
    let wide = buffer.as_mut_ptr().cast();
    // SAFETY: wide has MAX_PATH units, terminated on success.
    if !unsafe { widen(path, wide) } {
        return 0;
    }
    // SAFETY: conversion succeeded and the path remains on the stack.
    policy::file_type(unsafe { GetFileAttributesW(wide) })
}

/// # Safety
/// Provide a readable C path.
#[no_mangle]
pub unsafe extern "C" fn Sys_filesize(path: Str) -> c_long {
    let mut buffer = Wide::uninit();
    let wide = buffer.as_mut_ptr().cast();
    // SAFETY: wide has MAX_PATH units, terminated on success.
    if !unsafe { widen(path, wide) } {
        return -1;
    }
    let mut record = MaybeUninit::uninit();
    let data = record.as_mut_ptr();
    // SAFETY: wide is terminated and record has the target's FindData layout.
    let handle = unsafe { FindFirstFileW(wide, data) };
    if handle == INVALID {
        return -1;
    }
    // SAFETY: success transfers a handle and initializes these fields only;
    // never assume padding or the unused tail of the record was written.
    unsafe { FindClose(handle); }
    let (attrs, high, low) = unsafe { ((*data).attrs, (*data).high, (*data).low) };
    policy::file_size(attrs, high, low)
}

// sys.h fsfind_t. FindNextFileW needs only the handle between calls: keep
// that in priv and let each call supply its own stack record.
#[repr(C)]
pub struct Find {
    handle: Handle,
    name: [c_char; MAX_PATH],
}

/// # Safety
/// Supply readable C strings and separate aligned writable FindData storage.
unsafe fn search(path: Str, pattern: Str, data: *mut FindData) -> Handle {
    let (mut a, mut b) = (Wide::uninit(), Wide::uninit());
    let (wide, query) = (a.as_mut_ptr().cast(), b.as_mut_ptr().cast::<u16>());
    // SAFETY: wide has MAX_PATH units, terminated on success.
    if !unsafe { widen(path, wide) } {
        return INVALID;
    }
    // _snwprintf may fill the entire output without a terminator.
    // SAFETY: the target writes at most MAX_PATH units to a separate query.
    let n = unsafe { HW_WinPattern(query, wide, pattern) };
    if n < 0 || n as usize >= MAX_PATH {
        return INVALID;
    }
    // SAFETY: n is in bounds, giving FindFirstFileW a terminated query.
    unsafe { *query.add(n as usize) = 0; }
    unsafe { FindFirstFileW(query, data) }
}

/// # Safety
/// ctx exclusively owns a live search. data holds its current record and
/// remains writable for the next one.
unsafe fn file_name(ctx: *mut Find, data: *mut FindData) -> Str {
    // SAFETY: a successful find initialized attrs. Advance only with the
    // owning handle and stop before touching data after a failed read.
    while unsafe { (*data).attrs } & DIRECTORY != 0 {
        if unsafe { FindNextFileW((*ctx).handle, data) } == 0 {
            return null();
        }
    }
    // SAFETY: the current name is terminated and separate from ctx.name.
    let name = unsafe { (&raw mut (*ctx).name).cast() };
    if unsafe { utf8((&raw const (*data).name).cast(), name, MAX_PATH) } == 0 { null() } else { name }
}

/// # Safety
/// Supply an exclusive unopened context and separate C strings. Close the
/// context even if the first result is null. Names borrow ctx until advancement.
#[no_mangle]
pub unsafe extern "C" fn Sys_FindFirstFile(ctx: *mut Find, path: Str, pattern: Str) -> Str {
    // SAFETY: initialize a closable context without reading any caller bytes.
    unsafe {
        (*ctx).handle = null_mut();
        (*ctx).name[0] = 0;
    }
    let mut record = MaybeUninit::uninit();
    // SAFETY: the caller's inputs and the stack output are disjoint.
    let handle = unsafe { search(path, pattern, record.as_mut_ptr()) };
    if handle == INVALID {
        return null();
    }
    // SAFETY: the search succeeded; transfer its handle to the caller
    // before filtering the current record.
    unsafe { (*ctx).handle = handle; }
    unsafe { file_name(ctx, record.as_mut_ptr()) }
}

/// # Safety
/// Supply the exclusive context initialized by FindFirst. Consume any
/// returned name before advancing or closing it.
#[no_mangle]
pub unsafe extern "C" fn Sys_FindNextFile(ctx: *mut Find) -> Str {
    let mut record = MaybeUninit::uninit();
    // SAFETY: ctx has a null or live handle, and record accepts one result.
    let handle = unsafe { (*ctx).handle };
    if handle.is_null() || unsafe { FindNextFileW(handle, record.as_mut_ptr()) } == 0 {
        return null();
    }
    // SAFETY: FindNextFileW initialized the current record.
    unsafe { file_name(ctx, record.as_mut_ptr()) }
}

/// # Safety
/// Supply the exclusive context initialized by FindFirst.
#[no_mangle]
pub unsafe extern "C" fn Sys_FindClose(ctx: *mut Find) {
    // SAFETY: the context owns this handle until it is closed and cleared.
    let handle = unsafe { (*ctx).handle };
    if !handle.is_null() {
        unsafe {
            FindClose(handle);
            (*ctx).handle = null_mut();
        }
    }
}

/// # Safety
/// Provide a C path and max disjoint writable 64-byte slots.
#[no_mangle]
pub unsafe extern "C" fn Sys_ListDirectories(path: Str, dirs: *mut [c_char; 64], max: c_int) -> c_int {
    if max <= 0 {
        return 0;
    }
    let mut record = MaybeUninit::uninit();
    let data = record.as_mut_ptr();
    // SAFETY: terminated inputs and a separate stack record.
    let handle = unsafe { search(path, c"*".as_ptr(), data) };
    if handle == INVALID {
        return 0;
    }
    let mut count = 0;
    loop {
        // SAFETY: each successful search initializes attrs and a terminated name.
        if unsafe { (*data).attrs & DIRECTORY != 0 && (*data).name[0] != b'.' as u16 } {
            let mut buf = MaybeUninit::<[c_char; MAX_PATH]>::uninit();
            let name = buf.as_mut_ptr().cast();
            // SAFETY: the conversion buffer holds MAX_PATH bytes.
            let n = unsafe { utf8((&raw const (*data).name).cast(), name, MAX_PATH) };
            if n > 0 {
                // SAFETY: count is below max and the slot holds 64 bytes.
                let slot = unsafe { dirs.add(count as usize).cast::<c_char>() };
                let len = (n as usize - 1).min(63);
                // SAFETY: copy only converted bytes, reserving a NUL in the slot.
                unsafe {
                    ptr::copy_nonoverlapping(name, slot, len);
                    *slot.add(len) = 0;
                }
            }
            // Hexen II counts an unconvertible entry without writing its
            // slot; HexenWorld skips it and reuses the slot.
            if n > 0 || !HWSV {
                count += 1;
            }
        }
        // SAFETY: the search handle and its stack record are still private.
        if count == max || unsafe { FindNextFileW(handle, data) } == 0 {
            break;
        }
    }
    // SAFETY: release the successful search once, including an early limit.
    unsafe { FindClose(handle); }
    count
}

static mut INPUT: Handle = null_mut();
static mut OUTPUT: Handle = null_mut();
static mut LINE: policy::Line = policy::Line::new();

/// # Safety
/// Run on the console thread with a live synchronous output handle.
unsafe fn write(bytes: &[u8]) {
    let mut written = 0;
    // SAFETY: the byte slice outlives this non-overlapped call and the
    // target-width count cannot exceed the slice length.
    unsafe { WriteFile(OUTPUT, bytes.as_ptr(), bytes.len() as u32, &mut written, null_mut()); }
}

/// # Safety
/// Serialize with startup's publication of dedicated mode.
unsafe fn dedicated() -> bool {
    #[cfg(feature = "hwsv_target")]
    { true }
    #[cfg(not(feature = "hwsv_target"))]
    // SAFETY: only startup changes this flag.
    unsafe { isDedicated != 0 }
}

// WriteFile is unbuffered, unlike the Unix stdio terminal.
#[cfg(not(any(feature = "h2ded_target", feature = "hwsv_target")))]
#[no_mangle]
pub extern "C" fn Sys_FlushTerm() {}

/// # Safety
/// Provide a terminated message and serialize with console and cvar changes.
#[no_mangle]
pub unsafe extern "C" fn Sys_PrintTerm(msg: Str) {
    // SAFETY: the host thread owns these flags and the console handles.
    if unsafe { dedicated() && sys_start::sys_nostdout.integer == 0 } {
        // SAFETY: msg remains valid through the synchronous write.
        unsafe { write(CStr::from_ptr(msg).to_bytes()); }
    }
}

/// # Safety
/// Only the host thread may poll these live console handles. Consume a
/// returned line before polling again.
unsafe fn console(enter: bool) -> Result<Str, &'static CStr> {
    let mut record = MaybeUninit::uninit();
    let event = record.as_mut_ptr();
    loop {
        let mut n = 0;
        // SAFETY: INPUT is the host's handle; n is a writable DWORD.
        if unsafe { GetNumberOfConsoleInputEvents(INPUT, &mut n) } == 0 {
            return Err(c"Error getting # of console events");
        }
        if n == 0 {
            return Ok(null());
        }
        // SAFETY: one SDK-layout record is available. Read fields only
        // after the API confirms it returned exactly one event.
        if unsafe { ReadConsoleInputA(INPUT, event, 1, &mut n) } == 0 {
            return Err(c"Error reading console input");
        }
        if n != 1 {
            return Err(c"Couldn't read console input");
        }
        // SAFETY: kind is initialized for every record. Only KEY_EVENT
        // initializes the key union fields, so test the tag first.
        if unsafe { (*event).kind != 1 || (*event).down != 0 } {
            continue;
        }
        // SAFETY: ReadConsoleInputA supplied the ASCII view of a key event.
        let ch = unsafe { (*event).ascii };
        let line = &raw mut LINE;
        match ch as u8 {
            b'\r' => {
                // SAFETY: echo before mutating thread-owned line storage;
                // the temporary borrow ends before returning its address.
                unsafe { write(b"\r\n"); }
                if unsafe { (*line).finish() } {
                    // SAFETY: finish terminated the static line.
                    return Ok(unsafe { (&raw const (*line).bytes).cast() });
                }
                if enter {
                    return Ok(c"\r".as_ptr());
                }
            }
            8 => {
                // SAFETY: console thread owns LINE; never borrow over write.
                unsafe { write(b"\x08 \x08"); }
                unsafe { (*line).erase(); }
            }
            _ if ch >= b' ' as c_char => {
                // SAFETY: synchronous echo, then a private line update.
                unsafe { write(&[ch as u8]); }
                unsafe { (*line).push(ch); }
            }
            _ => {}
        }
    }
}

/// # Safety
/// Poll on the console thread and consume the result before polling again.
#[no_mangle]
pub unsafe extern "C" fn Sys_ConsoleInput() -> Str {
    // SAFETY: the caller owns console access and fatal error handling.
    match unsafe { console(false) } {
        Ok(line) => line,
        // SAFETY: console errors are static C strings.
        Err(message) => unsafe { Sys_Error(c"%s".as_ptr(), message.as_ptr()) },
    }
}

/// # Safety
/// Main thread only. text must remain terminated and live for all reporting.
pub(crate) unsafe fn fatal(text: Str) {
    #[cfg(not(any(feature = "h2ded_target", feature = "hwsv_target")))]
    // SAFETY: startup mode is stable throughout shutdown.
    if !unsafe { dedicated() } {
        const MB_SETFOREGROUND: u32 = 0x10000;
        const MB_ICONSTOP: u32 = 0x10;
        // SAFETY: title and text remain valid through this synchronous dialog.
        unsafe { MessageBoxA(null_mut(), text, HW_WinErrorTitle, MB_SETFOREGROUND | MB_ICONSTOP); }
        return;
    }
    // SAFETY: all three inputs remain live during synchronous console writes.
    unsafe {
        write(b"\nFATAL ERROR: ");
        write(CStr::from_ptr(text).to_bytes());
        write(b"\n");
    }
    if CLIENT {
        // SAFETY: a dedicated client owns the console and platform clock.
        unsafe { write(b"\nPress Enter to exit\n"); }
        let begin = unsafe { Sys_DoubleTime() };
        loop {
            // SAFETY: polling and clock access stay on this thread. Errors
            // are static diagnostics, not references into the line buffer.
            match unsafe { console(true) } {
                Err(message) => unsafe { Sys_Error(c"%s".as_ptr(), message.as_ptr()) },
                Ok(line) if line.is_null() && unsafe { Sys_DoubleTime() } - begin < 60.0 => {}
                _ => break,
            }
        }
    }
}

/// # Safety
/// Host thread only, after the final console user has finished.
pub(crate) unsafe fn quit() {
    // SAFETY: release only a dedicated client's own console.
    if CLIENT && unsafe { dedicated() } {
        unsafe { FreeConsole(); }
    }
}

static mut START: u32 = 0;

/// # Safety
/// Serialize with startup's initialization of the timer origin.
#[cfg_attr(any(feature = "h2ded_target", feature = "hwsv_target"), export_name = "Sys_DoubleTime")]
pub unsafe extern "C" fn win_time() -> f64 {
    // SAFETY: sample the Win32 clock and this thread's published origin.
    let now = unsafe { timeGetTime() };
    policy::time(now, unsafe { START })
}

static mut DATE: [u8; 20] = [0; 20];

/// # Safety
/// Supply 20 writable bytes or null for the host-thread buffer. Consume
/// the latter before requesting another static result.
#[cfg_attr(any(feature = "h2ded_target", feature = "hwsv_target"), export_name = "Sys_DateTimeString")]
pub unsafe extern "C" fn win_date(buf: Buf) -> Buf {
    let mut st = MaybeUninit::uninit();
    // SAFETY: GetLocalTime fills all eight WORD fields of this SDK layout.
    unsafe { GetLocalTime(st.as_mut_ptr()); }
    let date = policy::date(unsafe { st.assume_init() });
    let dst = if buf.is_null() { (&raw mut DATE).cast() } else { buf.cast::<u8>() };
    // SAFETY: both destinations accept one complete terminated timestamp,
    // including uninitialized C storage.
    unsafe { dst.cast::<[u8; 20]>().write(date); }
    dst.cast()
}

static mut CWD: [c_char; 1024] = [0; 1024];
static mut PROGRAM: [c_char; MAX_PATH] = [0; MAX_PATH];
static mut ARGV: [Buf; MAX_ARGS + 1] = [null_mut(); MAX_ARGS + 1];

/// # Safety
/// Supply cap writable bytes for the startup directory, with cap fitting i32.
unsafe fn basedir(dst: Buf, cap: usize) -> bool {
    // SAFETY: the zero-size query accepts null and includes the terminator.
    let size = unsafe { GetCurrentDirectoryW(0, null_mut()) };
    let mut n = 0;
    if size != 0 {
        // SAFETY: the system path length fits a byte allocation of u16 units.
        let wide = unsafe { malloc(size as usize * mem::size_of::<u16>()) }.cast::<u16>();
        if !wide.is_null() {
            // SAFETY: the allocated buffer holds size UTF-16 units.
            let rc = unsafe { GetCurrentDirectoryW(size, wide) };
            // If the directory grew between calls, rc is the new required size.
            if rc != 0 && rc < size {
                // SAFETY: the complete name and destination are disjoint.
                n = unsafe { utf8(wide, dst, cap) };
            }
            // SAFETY: no reference to the temporary conversion escapes.
            unsafe { free(wide.cast()); }
        }
    }
    let len = if n == 0 {
        // SAFETY: the ANSI fallback uses the same caller-provided capacity.
        let rc = unsafe { GetCurrentDirectoryA(cap as u32, dst) } as usize;
        if rc == 0 || rc >= cap {
            return false;
        }
        rc
    } else {
        n as usize - 1
    };
    // SAFETY: both successful paths initialized len bytes plus a NUL.
    let path = unsafe { core::slice::from_raw_parts_mut(dst.cast::<u8>(), len) };
    policy::trim(path);
    true
}

/// # Safety
/// dst must hold MAX_PATH writable bytes.
unsafe fn program(dst: Buf) {
    let mut buffer = Wide::uninit();
    let wide = buffer.as_mut_ptr().cast();
    // SAFETY: query this executable into a MAX_PATH stack buffer. Only
    // convert a complete, terminated name into the separate destination.
    let n = unsafe { GetModuleFileNameW(null_mut(), wide, MAX_PATH as u32) };
    if n == 0 || n as usize >= MAX_PATH || unsafe { utf8(wide, dst, MAX_PATH) } == 0 {
        // SAFETY: the fallback fits the same bound; force a NUL on failure or truncation.
        let n = unsafe { GetModuleFileNameA(null_mut(), dst, MAX_PATH as u32) };
        unsafe { *dst.add(if n == 0 { 0 } else { MAX_PATH - 1 }) = 0; }
    }
}

// Dr. MinGW defaults to writing beside the executable, which may be read
// only. Use the writable work directory if the setter and an exact ANSI
// spelling exist. Never redirect a truncated report path to a different file.
/// # Safety
/// module is null or the loaded Dr. MinGW library. dir and exe are live C strings.
unsafe fn crash_report(module: Handle, dir: Buf, exe: Buf) {
    // SAFETY: dir is readable through its terminator.
    if module.is_null() || unsafe { *dir } == 0 {
        return;
    }
    // SAFETY: module is loaded and the symbol name is terminated.
    let Some(func) = (unsafe { GetProcAddress(module, c"ExcHndlSetLogFileNameA".as_ptr()) }) else { return };
    // SAFETY: both paths are complete. Finish borrowing before calling out.
    let dir = unsafe { CStr::from_ptr(dir) }.to_bytes();
    let exe = unsafe { CStr::from_ptr(exe) }.to_bytes();
    let mut path = [0u8; MAX_PATH];
    if !policy::report(dir, exe, &mut path) { return; }
    let mut native = MaybeUninit::<[c_char; MAX_PATH]>::uninit();
    // SAFETY: report emitted a complete path; native is separate storage.
    let name = unsafe { Sys_NativePath(path.as_ptr().cast(), native.as_mut_ptr().cast(), MAX_PATH) };
    if !name.is_null() {
        // SAFETY: ExcHndlSetLogFileNameA has this WINAPI signature and
        // consumes the chosen live path synchronously.
        let set_log: unsafe extern "system" fn(Str) -> i32 = unsafe { mem::transmute(func) };
        unsafe { set_log(name); }
    }
}

/// # Safety
/// Enter once with published host parameters, a writable process-lifetime
/// WinMain command string and the optional Dr. MinGW module.
unsafe fn client_args(p: *mut QuakeParmsC, line: Buf, module: Handle) {
    let exe = (&raw mut PROGRAM).cast();
    // SAFETY: both process-lifetime buffers are private to startup. No
    // reference to the published parameters spans the library callback.
    unsafe { program(exe); }
    unsafe { crash_report(module, (&raw mut CWD).cast(), exe); }
    let argv = (&raw mut ARGV).cast::<Buf>();
    // SAFETY: ARGV has MAX_ARGS slots plus one sentinel, published before
    // conversion. Preserve the full module path rather than a relative argv[0].
    unsafe { (*p).argv = argv; }
    let argc = unsafe { Sys_GetUTF8Argv(argv, MAX_ARGS as c_int) };
    unsafe {
        (*p).argc = argc;
        *argv = exe;
    }
    if argc > 0 {
        return;
    }
    // No wide command line: the original ASCII-only, unquoted WinMain split.
    // SAFETY: WinMain supplies a writable string independent of ARGV. No
    // platform call can reenter while the splitter borrows either buffer.
    let len = unsafe { CStr::from_ptr(line) }.count_bytes();
    let text = unsafe { core::slice::from_raw_parts_mut(line, len + 1) };
    let slots = unsafe { &mut *(&raw mut ARGV) };
    let count = policy::split(text, slots);
    // SAFETY: only publish the count after writing the sentinel.
    unsafe { (*p).argc = count; }
}

/// # Safety
/// Only the startup thread may install standard console handles.
unsafe fn handles() {
    // SAFETY: use STD_INPUT_HANDLE and STD_OUTPUT_HANDLE on this console.
    unsafe { INPUT = GetStdHandle(-10i32 as u32); }
    unsafe { OUTPUT = GetStdHandle(-11i32 as u32); }
}

static mut PARMS: QuakeParmsC = QuakeParmsC {
    basedir: null(), userdir: null(), argc: 0, argv: null_mut(),
    membase: null_mut(), memsize: 0, errstate: 0,
};

/// # Safety
/// Invoke from a thread that can block during frame scheduling.
#[cfg_attr(feature = "h2ded_target", export_name = "Sys_Sleep")]
unsafe extern "C" fn win_sleep(millis: core::ffi::c_ulong) {
    // SAFETY: Sleep takes a by-value DWORD duration.
    unsafe { Sleep(millis as u32); }
}

// Console servers print before publishing host_parms. A client needs its
// working directory, full module name and a valid console before printing.
/// # Safety
/// Enter once on the main thread with CRT argc/argv for a server, or the
/// writable WinMain line and optional loaded crash module for the client.
unsafe fn start(argc: c_int, argv: *mut Buf, line: Buf, module: Handle) -> c_int {
    const TERM: u32 = 1; // printsys.h: _PRINT_TERMONLY
    let p = &raw mut PARMS;
    if !CLIENT {
        let args = (&raw mut ARGV).cast();
        // SAFETY: ARGV holds the converted vector and a sentinel. Fall back
        // to the original process-lifetime CRT arguments on failure.
        let n = unsafe { Sys_GetUTF8Argv(args, MAX_ARGS as c_int) };
        let (count, args) = if n > 0 { (n, args) } else { (argc, argv) };
        // SAFETY: the startup thread owns PARMS and sets up console output
        // before printing or handling early command-line actions.
        unsafe { ((*p).argc, (*p).argv) = (count, args); }
        unsafe { handles(); }
        unsafe { sys_start::version(); }
        match unsafe { sys_start::action((*p).argc, (*p).argv) } {
            Action::Run => {}
            Action::Version => return 0,
            Action::Help => {
                // SAFETY: server argv[0] is live and handles are installed.
                unsafe { sys_start::help((*p).argv, false); }
                return 0;
            }
        }
    }

    let cwd = (&raw mut CWD).cast();
    // SAFETY: only startup publishes PARMS. CWD is static and holds 1024
    // bytes; use the smaller historical limit for server paths.
    unsafe {
        (*p).basedir = cwd;
        (*p).userdir = cwd;
        host_parms = p;
    }
    if !unsafe { basedir(cwd, if CLIENT { 1024 } else { MAX_PATH }) } {
        // SAFETY: host_parms is available for fatal reporting.
        unsafe { Sys_Error(c"Couldn't determine current directory".as_ptr()); }
    }
    if CLIENT {
        // SAFETY: only WinMain enters this branch. Retain no PARMS borrow
        // while setting up the client or parsing its newly installed argv.
        unsafe { client_args(p, line, module); }
        if unsafe { COM_CheckParm(c"-dedicated".as_ptr()) } != 0 {
            // SAFETY: startup owns the console; report failures before use.
            if unsafe { AllocConsole() } == 0 {
                unsafe { Sys_Error(c"Couldn't create dedicated server console".as_ptr()); }
            }
            // SAFETY: install and validate both handles on the startup thread.
            unsafe { handles(); }
            let (input, output) = unsafe { (INPUT, OUTPUT) };
            if input == INVALID || output == INVALID || input.is_null() || output.is_null() {
                unsafe { Sys_Error(c"Couldn't retrieve server console handles".as_ptr()); }
            }
            #[cfg(not(feature = "hwsv_target"))]
            // SAFETY: only startup changes dedicated mode.
            unsafe { isDedicated = 1; }
        }
        // SAFETY: client console mode is now final.
        unsafe { sys_start::version(); }
    }
    // SAFETY: directories and argv are live; only startup initializes logging.
    #[cfg(feature = "hwsv_target")]
    unsafe { devlog = COM_CheckParm(c"-devlog".as_ptr()); }
    #[cfg(not(feature = "hwsv_target"))]
    unsafe { LOG_Init(p); }
    if !CLIENT {
        // SAFETY: both directory strings are terminated. Load them separately
        // from PARMS so no references cross a console callback.
        unsafe {
            CON_Printf(TERM, c"basedir is: %s\n".as_ptr(), (*p).basedir);
            CON_Printf(TERM, c"userdir is: %s\n".as_ptr(), (*p).userdir);
        }
    }
    // SAFETY: validate platform prerequisites before hunk allocation.
    unsafe { COM_ValidateByteorder(); }
    if CLIENT {
        unsafe { Sys_CheckSDL(); }
    }
    // SAFETY: published PARMS is ready for its first hunk. Failures carry
    // static C diagnostics.
    if let Err(message) = unsafe { sys_start::allocate(p) } {
        unsafe { Sys_Error(c"%s".as_ptr(), message.as_ptr()); }
    }
    if CLIENT {
        // SAFETY: the process owns parameters, arguments and hunk indefinitely.
        return unsafe { sys_start::client_loop() };
    }

    // SAFETY: the server thread installs its timer origin before any frame.
    unsafe { timeBeginPeriod(1); }
    unsafe { START = timeGetTime(); }
    if HWSV {
        // SAFETY: SV_Init publishes live filesystem strings for these %s calls.
        unsafe { SV_Init(); }
        unsafe {
            CON_Printf(TERM, c"gamedir is: %s\n".as_ptr(), FS_GetGamedir());
            CON_Printf(TERM, c"userdir is: %s\n".as_ptr(), FS_GetUserdir());
        }
        // SAFETY: server callbacks stay installed for the life of the loop.
        unsafe { sys_start::hwsv_loop(win_time, NET_CheckReadTimeout, SV_Frame) }
    } else {
        // SAFETY: host parameters are live. Dedicated host frames cannot
        // unwind or jump back through this loop.
        unsafe { Host_Init(); }
        unsafe { sys_start::h2ded_loop(win_time, win_sleep, Host_Frame) }
    }
}

/// # Safety
/// Invoke as the process entry point with a writable, persistent command line.
#[cfg(not(any(feature = "h2ded_target", feature = "hwsv_target")))]
#[no_mangle]
pub unsafe extern "system" fn WinMain(_: Handle, previous: Handle, line: Buf, _: c_int) -> c_int {
    if !previous.is_null() {
        return 0;
    }
    // DllMain installs Dr. MinGW's optional crash filter before any startup.
    // SAFETY: literal DLL name. The optional module remains loaded until exit;
    // this client path uses the WinMain line instead of CRT argv.
    let module = unsafe { LoadLibraryA(c"exchndl.dll".as_ptr()) };
    unsafe { start(0, null_mut(), line, module) }
}

// Only the native differential harness supplies its own CRT main.
/// # Safety
/// Enter once on the main thread with process-lifetime CRT arguments.
#[cfg(any(feature = "h2ded_target", feature = "hwsv_target"))]
#[cfg_attr(windows, export_name = "main")]
#[cfg_attr(not(windows), export_name = "engine_main")]
pub unsafe extern "C" fn server_main(argc: c_int, argv: *mut Buf) -> c_int {
    // SAFETY: servers use CRT argv rather than the WinMain command line.
    unsafe { start(argc, argv, null_mut(), null_mut()) }
}

mod policy {
    #![forbid(unsafe_code)]
    use super::{c_char, c_int, c_long, Buf, SystemTime, DIRECTORY, HWSV, MAX_ARGS, MAX_PATH};
    use core::ptr::null_mut;

    pub(super) fn argv_size(count: c_int, max: c_int, width: impl Fn(usize) -> i32) -> usize {
        let mut total = 0usize;
        for i in 0..count.min(max) {
            let n = width(i as usize);
            if n <= 0 { return 0; }
            let Some(next) = total.checked_add(n as usize) else { return 0 };
            total = next;
        }
        total
    }

    pub(super) fn file_type(attrs: u32) -> c_int {
        match attrs {
            u32::MAX => 0,
            attrs if attrs & DIRECTORY != 0 => 2,
            _ => 1,
        }
    }

    pub(super) fn file_size(attrs: u32, high: u32, low: u32) -> c_long {
        // Windows long is signed 32-bit even on a 64-bit host.
        if attrs & DIRECTORY != 0 || high != 0 || low > i32::MAX as u32 {
            -1
        } else {
            low as c_long
        }
    }

    pub(super) struct Line {
        pub(super) bytes: [c_char; 257],
        len: u8,
    }

    impl Line {
        pub(super) const fn new() -> Self { Self { bytes: [0; 257], len: 0 } }

        pub(super) fn push(&mut self, ch: c_char) {
            self.bytes[self.len as usize] = ch;
            self.len = self.len.wrapping_add(1);
        }

        pub(super) fn erase(&mut self) { self.len = self.len.saturating_sub(1); }

        pub(super) fn finish(&mut self) -> bool {
            if self.len == 0 { return false; }
            // Keep pasted commands separate in hwsv's frame queue.
            let end = self.len as usize;
            if HWSV { self.bytes[end] = b'\n' as c_char; }
            self.bytes[end + HWSV as usize] = 0;
            self.len = 0;
            true
        }
    }

    pub(super) fn time(now: u32, start: u32) -> f64 {
        // Keep the original wrap boundary: max -> zero contributes zero ms.
        let elapsed = if now < start { u32::MAX - start + now } else { now - start };
        elapsed as f64 / 1000.0
    }

    pub(super) fn date(st: SystemTime) -> [u8; 20] {
        let mut out = *b"00/00/0000 00:00:00\0";
        for (off, value) in [
            (0, st.month), (3, st.day), (6, st.year / 100), (8, st.year % 100),
            (11, st.hour), (14, st.minute), (17, st.second),
        ] {
            out[off] = (value / 10) as u8 + b'0';
            out[off + 1] = (value % 10) as u8 + b'0';
        }
        out
    }

    pub(super) fn trim(path: &mut [u8]) {
        let mut end = path.len();
        while end > 1 && matches!(path[end - 1], b'/' | b'\\') {
            end -= 1;
            path[end] = 0;
        }
    }

    pub(super) fn report(dir: &[u8], exe: &[u8], path: &mut [u8; MAX_PATH]) -> bool {
        let mut base = exe.rsplit(|b| matches!(b, b'/' | b'\\')).next().unwrap_or_default();
        if base.len() > 4 && base[base.len() - 4..].eq_ignore_ascii_case(b".exe") {
            base = &base[..base.len() - 4];
        } else if base.is_empty() {
            base = b"hexenwail";
        }
        if dir.len() + 1 + base.len() + 4 >= MAX_PATH { return false; }
        let mut end = 0;
        for part in [dir, b"\\", base, b".RPT\0"] {
            path[end..end + part.len()].copy_from_slice(part);
            end += part.len();
        }
        true
    }

    // Include the original terminator in the borrowed storage. Publish
    // pointers only after terminating each word; slot zero holds the program.
    pub(super) fn split(line: &mut [c_char], argv: &mut [Buf; MAX_ARGS + 1]) -> c_int {
        let mut count = 1;
        let mut pos = 0;
        while pos < line.len() && count < MAX_ARGS {
            if !(33..=126).contains(&line[pos]) {
                pos += 1;
                continue;
            }
            let start = pos;
            while pos < line.len() && (33..=126).contains(&line[pos]) {
                pos += 1;
            }
            if pos < line.len() {
                line[pos] = 0;
                pos += 1;
            }
            argv[count] = line.as_mut_ptr().wrapping_add(start);
            count += 1;
        }
        argv[count] = null_mut();
        count as c_int
    }
}
