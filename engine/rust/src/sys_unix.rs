// SPDX-License-Identifier: GPL-2.0-or-later
// Unix system services, user directory selection and process entry for the
// SDL client (including Emscripten), h2ded and hwsv.
// Copyright (C) 1996-1997  Id Software, Inc.
// Copyright (C) 2001 contributors of the Anvil of Thyrion project
// Copyright (C) 2004-2005  Steven Atkinson <stevenaaus@yahoo.com>
// Copyright (C) 2005-2012  O.Sezer <sezero@users.sourceforge.net>
// Copyright (C) 2026 Hexenwail contributors.

#![deny(unsafe_op_in_unsafe_fn)]

use crate::quakestore::{Path, PATH_MAX};
#[cfg(feature = "sys_unix_hw")]
use crate::sys_start::devlog;
#[cfg(not(feature = "sys_unix_server"))]
use crate::sys_start::isDedicated;
use crate::sys_start::{self, Action};
use crate::host_args::QuakeParmsC;
use core::ffi::{c_char, c_int, c_long, c_uint, c_void, CStr};
#[cfg(not(feature = "sys_unix_hw"))]
use core::ffi::c_ulong;
use core::mem::{size_of, MaybeUninit};
use core::ptr::{null, null_mut};

type Str = *const c_char;
type Buf = *mut c_char;
type Handle = *mut c_void;
const FILE: c_int = 1;
const DIRECTORY: c_int = 2;
const TERM: c_uint = 1; // _PRINT_TERMONLY

extern "C" {
    fn malloc(size: usize) -> Handle;
    fn free(ptr: Handle);
    fn exit(status: c_int) -> !;
    fn getenv(key: Str) -> Buf;
    fn getcwd(dst: Buf, size: usize) -> Buf;
    fn strerror(error: c_int) -> Buf;
    fn rmdir(path: Str) -> c_int;
    fn unlink(path: Str) -> c_int;
    fn rename(from: Str, to: Str) -> c_int;
    fn read(fd: c_int, dst: Handle, count: usize) -> isize;
    fn fputs(s: Str, stream: Handle) -> c_int;
    fn fclose(stream: Handle) -> c_int;
    fn fread(buf: Handle, size: usize, count: usize, stream: Handle) -> usize;
    fn fwrite(buf: *const c_void, size: usize, count: usize, stream: Handle) -> usize;
    #[cfg(not(feature = "sys_unix_server"))]
    fn fflush(stream: Handle) -> c_int;

    static HW_UnixExist: c_int;
    static HW_UnixIntr: c_int;
    static HW_UnixAgain: c_int;
    fn HW_UnixErrno() -> c_int;
    fn HW_UnixMkdir(path: Str) -> c_int;
    fn HW_UnixStat(path: Str, size: *mut i64, modified: *mut i64) -> c_int;
    fn HW_UnixUtime(path: Str, modified: i64);
    fn HW_UnixOpenDir(path: Str) -> Handle;
    fn HW_UnixReadDir(dir: Handle, error: *mut c_int) -> Str;
    fn HW_UnixCloseDir(dir: Handle);
    fn HW_UnixMatch(pattern: Str, name: Str) -> c_int;
    fn HW_UnixReady() -> c_int;
    fn HW_UnixStdout() -> Handle;
    fn HW_UnixStderr() -> Handle;
    pub(crate) static HW_UnixHome: Option<unsafe extern "C" fn() -> Str>;
    static HW_UnixDemo: c_int;

    static mut host_parms: *mut QuakeParmsC;
    fn COM_CheckParm(name: Str) -> c_int;
    fn COM_ValidateByteorder();
    fn CON_Printf(flags: c_uint, fmt: Str, ...);
    fn Sys_Error(fmt: Str, ...) -> !;
    fn Sys_fopen(path: Str, mode: Str) -> Handle;
    fn q_strlcpy(dst: Buf, src: Str, size: usize) -> usize;
    fn q_snprintf(dst: Buf, size: usize, fmt: Str, ...) -> c_int;
    fn va(fmt: Str, ...) -> Buf;
}

#[cfg(not(feature = "sys_unix_hw"))]
extern "C" {
    fn LOG_Init(parms: *mut QuakeParmsC);
}

#[cfg(not(feature = "sys_unix_server"))]
extern "C" {
    static HW_UnixWebFatal: Option<unsafe extern "C" fn(Str)>;
    static HW_UnixWebQuit: Option<unsafe extern "C" fn()>;
    fn Sys_CheckSDL();
}

#[cfg(all(feature = "sys_unix_hw", feature = "quakefs"))]
use crate::quakefs::{FS_GetGamedir, FS_GetUserdir};
#[cfg(all(feature = "sys_unix_hw", feature = "net_udp_hw", any(unix, windows)))]
use crate::net_udp_hw::HWNET_CheckReadTimeout as NET_CheckReadTimeout;
#[cfg(all(feature = "sys_unix_hw", feature = "sv_main_hw"))]
use crate::sv_main_hw::{SV_Frame, SV_Init};

#[cfg(feature = "sys_unix_hw")]
extern "C" {
    fn isatty(fd: c_int) -> c_int;
    #[cfg(not(feature = "quakefs"))]
    fn FS_GetGamedir() -> Str;
    #[cfg(not(feature = "quakefs"))]
    fn FS_GetUserdir() -> Str;
    #[cfg(not(all(feature = "net_udp_hw", any(unix, windows))))]
    fn NET_CheckReadTimeout(sec: c_long, usec: c_long) -> c_int;
    #[cfg(not(feature = "sv_main_hw"))]
    fn SV_Init();
    #[cfg(not(feature = "sv_main_hw"))]
    fn SV_Frame(dt: f32);
}

/// # Safety
/// path must be terminated and live through error reporting; crash requires
/// the host's fatal-error context.
#[no_mangle]
pub unsafe extern "C" fn Sys_mkdir(path: Str, crash: c_int) -> c_int {
    // SAFETY: the target wrapper consumes the path synchronously.
    let rc = unsafe { HW_UnixMkdir(path) };
    if rc != 0 {
        // SAFETY: read thread-local errno immediately after mkdir failed.
        if unsafe { HW_UnixErrno() == HW_UnixExist } && unsafe { Sys_FileType(path) } == DIRECTORY {
            return 0;
        }
        if crash != 0 {
            // SAFETY: both arguments are live strings matching the two %s.
            unsafe { Sys_Error(c"Unable to create directory %s: %s".as_ptr(), path, strerror(HW_UnixErrno())); }
        }
    }
    rc
}

/// # Safety
/// path must be a readable C string.
#[no_mangle]
pub unsafe extern "C" fn Sys_rmdir(path: Str) -> c_int {
    // SAFETY: rmdir consumes the path synchronously.
    unsafe { rmdir(path) }
}

/// # Safety
/// path must be a readable C string.
#[no_mangle]
pub unsafe extern "C" fn Sys_unlink(path: Str) -> c_int {
    // SAFETY: unlink consumes the path synchronously.
    unsafe { unlink(path) }
}

/// # Safety
/// Both paths must be readable C strings.
#[no_mangle]
pub unsafe extern "C" fn Sys_rename(from: Str, to: Str) -> c_int {
    // SAFETY: rename consumes both paths synchronously.
    unsafe { rename(from, to) }
}

/// # Safety
/// path must be a readable C string.
#[no_mangle]
pub unsafe extern "C" fn Sys_FileType(path: Str) -> c_int {
    // SAFETY: the target wrapper accepts null for both unused outputs.
    unsafe { HW_UnixStat(path, null_mut(), null_mut()) }.max(0)
}

/// # Safety
/// path must be a readable C string.
#[no_mangle]
pub unsafe extern "C" fn Sys_filesize(path: Str) -> c_long {
    let mut size = 0;
    // SAFETY: size is writable and the unused timestamp may be null.
    if unsafe { HW_UnixStat(path, &mut size, null_mut()) } == FILE { size as c_long } else { -1 }
}

/// # Safety
/// Both paths must be readable C strings through the copy and any diagnostics.
#[no_mangle]
pub unsafe extern "C" fn Sys_CopyFile(from: Str, to: Str) -> c_int {
    let (mut size, mut modified) = (0, 0);
    // SAFETY: paths stay live; metadata goes to disjoint stack values.
    if unsafe { HW_UnixStat(from, &mut size, &mut modified) } < 0 {
        // SAFETY: both %s arguments are terminated.
        unsafe { CON_Printf(0, c"%s: unable to stat %s\n".as_ptr(), c"Sys_CopyFile".as_ptr(), from); }
        return 1;
    }
    // SAFETY: terminated source and a literal binary read mode.
    let input = unsafe { Sys_fopen(from, c"rb".as_ptr()) };
    if input.is_null() {
        // SAFETY: both %s arguments are terminated.
        unsafe { CON_Printf(0, c"%s: unable to open %s\n".as_ptr(), c"Sys_CopyFile".as_ptr(), from); }
        return 1;
    }
    // SAFETY: terminated destination and a literal binary write mode.
    let output = unsafe { Sys_fopen(to, c"wb".as_ptr()) };
    if output.is_null() {
        // SAFETY: both %s arguments are terminated. Only input is open.
        unsafe {
            CON_Printf(0, c"%s: unable to create %s\n".as_ptr(), c"Sys_CopyFile".as_ptr(), to);
            fclose(input);
        }
        return 1;
    }
    let mut remaining = size as usize;
    let mut buf = MaybeUninit::<[u8; 8192]>::uninit();
    while remaining != 0 {
        let n = remaining.min(8192);
        // SAFETY: n fits the stack buffer; only a full read permits fwrite
        // to consume those initialized bytes. Both streams are privately owned.
        if unsafe { fread(buf.as_mut_ptr().cast(), 1, n, input) } != n
            || unsafe { fwrite(buf.as_ptr().cast(), 1, n, output) } != n
        {
            break;
        }
        remaining -= n;
    }
    // SAFETY: release both streams once, including the short-transfer path.
    unsafe {
        fclose(input);
        fclose(output);
    }
    if remaining != 0 {
        return 1;
    }
    // SAFETY: to is still live; use the source timestamp only on success.
    unsafe { HW_UnixUtime(to, modified); }
    0
}

// fsfind_t lives in the caller. The save worker must not touch zone storage
// or va's shared ring, even when the foreground is scanning the same folder.
#[repr(C)]
pub struct Find {
    state: *mut Search,
    name: Path,
}

struct Search {
    dir: Handle,
    path: Path,
    pattern: Path,
}

/// # Safety
/// Supply an exclusive, unopened fsfind_t and separate readable C strings.
/// Close the context even if the first search result is null.
#[no_mangle]
pub unsafe extern "C" fn Sys_FindFirstFile(ctx: *mut Find, path: Str, pattern: Str) -> Str {
    // SAFETY: initialize a closable caller record without reading any of it.
    unsafe {
        (*ctx).state = null_mut();
        (*ctx).name[0] = 0;
    }
    // SAFETY: malloc supplies suitably aligned private search storage.
    let state = unsafe { malloc(size_of::<Search>()) }.cast::<Search>();
    if state.is_null() {
        return null();
    }
    // SAFETY: path is a terminated input.
    let dir = unsafe { HW_UnixOpenDir(path) };
    if dir.is_null() {
        // SAFETY: ownership has not been transferred to ctx yet.
        unsafe { free(state.cast()); }
        return null();
    }
    // SAFETY: both arrays hold PATH_MAX bytes. Publish only after initializing
    // the handle and copying terminated names into private storage.
    unsafe {
        (*state).dir = dir;
        q_strlcpy((&raw mut (*state).path).cast(), path, PATH_MAX);
        q_strlcpy((&raw mut (*state).pattern).cast(), pattern, PATH_MAX);
        (*ctx).state = state;
    }
    // SAFETY: ctx now owns a live search.
    unsafe { Sys_FindNextFile(ctx) }
}

/// # Safety
/// Pass the exclusive context initialized by FindFirst. Consume the
/// borrowed result before advancing or closing it.
#[no_mangle]
pub unsafe extern "C" fn Sys_FindNextFile(ctx: *mut Find) -> Str {
    // SAFETY: FindFirst initialized state on every path.
    let state = unsafe { (*ctx).state };
    if state.is_null() {
        return null();
    }
    let mut full = MaybeUninit::<Path>::uninit();
    loop {
        // SAFETY: this search exclusively owns dir; name lasts to the next read.
        let name = unsafe { HW_UnixReadDir((*state).dir, null_mut()) };
        if name.is_null() {
            return null();
        }
        // SAFETY: both the private pattern and the directory name are terminated.
        if unsafe { HW_UnixMatch((&raw const (*state).pattern).cast(), name) } != 0 {
            continue;
        }
        // SAFETY: state remains live until FindClose.
        let path = unsafe { (&raw const (*state).path).cast::<c_char>() };
        let dst = full.as_mut_ptr().cast();
        // SAFETY: full holds PATH_MAX bytes, and q_snprintf terminates the
        // joined path. Never stat a truncated result.
        if unsafe { q_snprintf(dst, PATH_MAX, c"%s/%s".as_ptr(), path, name) } < PATH_MAX as c_int
            && unsafe { Sys_FileType(dst) } == FILE
        {
            // SAFETY: copy into caller storage before readdir can reuse name.
            let result = unsafe { (&raw mut (*ctx).name).cast() };
            unsafe { q_strlcpy(result, name, PATH_MAX); }
            return result;
        }
    }
}

/// # Safety
/// Pass an exclusive context previously initialized by FindFirst.
#[no_mangle]
pub unsafe extern "C" fn Sys_FindClose(ctx: *mut Find) {
    // SAFETY: the context owns the search or has a null state.
    let state = unsafe { (*ctx).state };
    if !state.is_null() {
        // SAFETY: release the directory and allocation once, then disarm ctx.
        unsafe {
            HW_UnixCloseDir((*state).dir);
            free(state.cast());
            (*ctx).state = null_mut();
        }
    }
}

/// # Safety
/// Main thread only (uses va). Supply a C path and max disjoint writable
/// 64-byte slots, neither pointing into va's scratch ring.
#[no_mangle]
pub unsafe extern "C" fn Sys_ListDirectories(path: Str, dirs: *mut [c_char; 64], max: c_int) -> c_int {
    // SAFETY: path is a terminated input.
    let dir = unsafe { HW_UnixOpenDir(path) };
    if dir.is_null() {
        return 0;
    }
    let mut count = 0;
    loop {
        // SAFETY: name is borrowed until the next read from this private dir.
        let name = unsafe { HW_UnixReadDir(dir, null_mut()) };
        if name.is_null() || count >= max {
            break;
        }
        // SAFETY: a non-null result is terminated; stat consumes va's
        // formatted path before the next scratch allocation.
        if unsafe { *name } != b'.' as c_char
            && unsafe { Sys_FileType(va(c"%s/%s".as_ptr(), path, name)) } == DIRECTORY {
            // SAFETY: count is below max and each slot holds 64 bytes.
            unsafe { q_strlcpy(dirs.add(count as usize).cast(), name, 64); }
            count += 1;
        }
    }
    // SAFETY: the opened directory is still owned here.
    unsafe { HW_UnixCloseDir(dir); }
    count
}

/// # Safety
/// Supply a power-of-two page size, a valid range and a callback accepting
/// that range rounded out to page boundaries without unwinding.
#[cfg(not(feature = "sys_unix_server"))]
#[no_mangle]
pub unsafe extern "C" fn HW_UnixWriteable(addr: c_ulong, len: c_ulong, page: c_ulong,
    protect: unsafe extern "C" fn(c_ulong, c_ulong) -> c_int) {
    let (start, size) = policy::pages(addr, len, page);
    // SAFETY: the caller permits the page-rounded protection change.
    if unsafe { protect(start, size) } == -1 {
        // SAFETY: static fatal diagnostic, no format arguments.
        unsafe { Sys_Error(c"Protection change failed\n".as_ptr()); }
    }
}

/// # Safety
/// Host thread only; text stays terminated and live through the web callback.
pub(crate) unsafe fn fatal(text: Str) {
    #[cfg(not(feature = "sys_unix_server"))]
    // SAFETY: the target installs a process-lifetime optional notifier.
    if let Some(notify) = unsafe { HW_UnixWebFatal } {
        unsafe { notify(text); }
    }
    // SAFETY: stderr is a live CRT stream, and all inputs are terminated.
    let err = unsafe { HW_UnixStderr() };
    unsafe {
        fputs(c"\nFATAL ERROR: ".as_ptr(), err);
        fputs(text, err);
        fputs(c"\n\n".as_ptr(), err);
    }
}

/// # Safety
/// Run on the host thread after host shutdown, before CRT exit.
pub(crate) unsafe fn quit() {
    #[cfg(not(feature = "sys_unix_server"))]
    // SAFETY: this target's optional quit callback has process lifetime.
    if let Some(notify) = unsafe { HW_UnixWebQuit } {
        unsafe { notify(); }
    }
}

/// # Safety
/// Provide a live C string and serialize against changes to sys_nostdout.
#[no_mangle]
pub unsafe extern "C" fn Sys_PrintTerm(text: Str) {
    // SAFETY: serialized cvar read; stdout accepts the terminated string.
    if unsafe { sys_start::sys_nostdout.integer } == 0 {
        unsafe { fputs(text, HW_UnixStdout()); }
    }
}

/// # Safety
/// Serialize against changes to sys_nostdout.
#[cfg(not(feature = "sys_unix_server"))]
#[no_mangle]
pub unsafe extern "C" fn Sys_FlushTerm() {
    // SAFETY: serialized cvar read and a live CRT output stream.
    if unsafe { sys_start::sys_nostdout.integer } == 0 {
        unsafe { fflush(HW_UnixStdout()); }
    }
}

// Only hwsv needs an explicit tty opt-in. It queues the newline in the same
// command as the text, including the final unterminated line at EOF.
const WORLD: bool = cfg!(feature = "sys_unix_hw");
static mut INPUT_DISABLED: bool = WORLD;
static mut LINE: policy::Line = policy::Line::new();

/// # Safety
/// Poll on the host thread only. Consume a returned line before polling again.
#[no_mangle]
pub unsafe extern "C" fn Sys_ConsoleInput() -> Str {
    // SAFETY: console state is exclusively owned by this thread.
    if unsafe { INPUT_DISABLED } {
        return null();
    }
    let line = &raw mut LINE;
    loop {
        // SAFETY: poll the process stdin descriptor without borrowing LINE.
        let ready = unsafe { HW_UnixReady() };
        if ready == 0 || (!WORLD && ready < 0) {
            return null();
        }
        let mut byte = 0u8;
        // SAFETY: read at most one byte into this local.
        let n = unsafe { read(0, (&raw mut byte).cast(), 1) };
        if n <= 0 {
            if !WORLD && n < 0 {
                // SAFETY: sample errno before any other libc operations.
                let err = unsafe { HW_UnixErrno() };
                if unsafe { err == HW_UnixIntr || err == HW_UnixAgain } {
                    return null();
                }
            }
            // SAFETY: only the console thread changes this flag.
            unsafe { INPUT_DISABLED = true; }
            if !WORLD {
                // SAFETY: reset the private line before reporting EOF.
                unsafe { (*line).clear(); }
                unsafe { Sys_PrintTerm(c"\nstdin at EOF, console input disabled\n".as_ptr()); }
                return null();
            }
            byte = b'\n';
        }
        // SAFETY: borrow only during byte processing; no references survive
        // into terminal output or the next readiness callback.
        match unsafe { (*line).feed(byte) } {
            policy::Input::More => {}
            policy::Input::Complete => {
                // SAFETY: feed terminated the line in static storage.
                return unsafe { (&raw const (*line).bytes).cast() };
            }
            policy::Input::Overflow => {
                // SAFETY: static diagnostic on the terminal thread.
                unsafe { Sys_PrintTerm(c"\nConsole input too long!\n".as_ptr()); }
                return null();
            }
        }
    }
}

#[cfg(feature = "sys_unix_server")]
mod server {
    use super::*;

    extern "C" {
        fn HW_UnixTime(sec: *mut i64, usec: *mut c_int);
        fn HW_UnixLocalTime(fields: *mut c_int);
    }
    static mut START: Option<f64> = None;
    static mut DATE: [u8; 20] = [0; 20];

    /// # Safety
    /// Serialize calls on the server thread to initialize the time origin.
    #[no_mangle]
    pub unsafe extern "C" fn Sys_DoubleTime() -> f64 {
        let (mut sec, mut usec) = (0, 0);
        // SAFETY: the target writes one value of each indicated width.
        unsafe { HW_UnixTime(&mut sec, &mut usec); }
        let now = sec as f64 + usec as f64 / 1e6;
        // SAFETY: START is private to the server thread.
        if let Some(start) = unsafe { START } {
            now - start
        } else {
            // SAFETY: establish the origin on the first sample only.
            unsafe { START = Some(now); }
            0.0
        }
    }

    /// # Safety
    /// Server thread only. Supply 20 writable bytes or null for a result
    /// borrowed until the next call using the static buffer.
    #[no_mangle]
    pub unsafe extern "C" fn Sys_DateTimeString(buf: Buf) -> Buf {
        let dst = if buf.is_null() { (&raw mut DATE).cast() } else { buf.cast::<u8>() };
        let mut fields = [0; 6];
        // SAFETY: the target fills six localtime fields. A whole-array
        // write also accepts initially uninitialized caller storage.
        unsafe { HW_UnixLocalTime(fields.as_mut_ptr()); }
        let date = policy::date(fields);
        unsafe { dst.cast::<[u8; 20]>().write(date); }
        dst.cast()
    }

    /// # Safety
    /// Invoke on the server thread where blocking is permitted.
    #[cfg(not(feature = "sys_unix_hw"))]
    #[no_mangle]
    pub unsafe extern "C" fn Sys_Sleep(ms: c_ulong) {
        extern "C" { fn usleep(usec: c_uint) -> c_int; }
        let usec = ms.wrapping_mul(1000) as c_uint;
        // SAFETY: usleep takes only a by-value target-width duration.
        unsafe { usleep(usec); }
    }

    /// # Safety
    /// Enter once on the server thread with published parameters and hunk.
    #[cfg(not(feature = "sys_unix_hw"))]
    pub unsafe fn run() -> ! {
        extern "C" {
            fn Host_Init();
            fn Host_Frame(dt: f32);
        }
        // SAFETY: host owns initialization and frame recovery. Callbacks
        // remain available for the lifetime of the server loop.
        unsafe { Host_Init(); }
        unsafe { sys_start::h2ded_loop(Sys_DoubleTime, Sys_Sleep, Host_Frame) }
    }

    /// # Safety
    /// Enter once on the server thread with published parameters and hunk.
    #[cfg(feature = "sys_unix_hw")]
    pub unsafe fn run() -> ! {
        // SAFETY: startup has exclusive environment access. Examine TERM
        // only while its storage is live, before calling the host.
        let term = unsafe { getenv(c"TERM".as_ptr()) };
        let disabled = unsafe { isatty(0) } == 0
            || (!term.is_null() && policy::no_input(unsafe { CStr::from_ptr(term) }.to_bytes()));
        // SAFETY: publish the input policy before printing or entering SV_Init.
        unsafe { INPUT_DISABLED = disabled; }
        if disabled {
            // SAFETY: static terminal message.
            unsafe { CON_Printf(TERM, c"Terminal input not available.\n".as_ptr()); }
        }
        // SAFETY: SV_Init publishes the filesystem's terminated directory names.
        unsafe { SV_Init(); }
        unsafe {
            CON_Printf(TERM, c"gamedir is: %s\n".as_ptr(), FS_GetGamedir());
            CON_Printf(TERM, c"userdir is: %s\n".as_ptr(), FS_GetUserdir());
        }
        // SAFETY: initialized server callbacks stay live for the frame loop.
        unsafe { sys_start::hwsv_loop(Sys_DoubleTime, NET_CheckReadTimeout, SV_Frame) }
    }
}

// A fresh Unix install follows XDG; an existing legacy directory always
// wins. macOS and Haiku keep their platform-specific layout. A web build
// has no home callback: the launcher mounts one persistent root for both.
static mut USER_DIR: Path = [0; PATH_MAX];

/// # Safety
/// dst must be an exclusive, writable, nonempty C path.
unsafe fn parents(dst: Buf) {
    // SAFETY: scan only the original nonempty path, without borrowing it
    // across directory creation.
    let len = unsafe { CStr::from_ptr(dst) }.count_bytes();
    for i in 1..len {
        // SAFETY: i is inside dst. Restore each temporary NUL before advancing.
        let p = unsafe { dst.add(i) };
        if unsafe { *p } == b'/' as c_char {
            unsafe {
                *p = 0;
                Sys_mkdir(dst, 0);
                *p = b'/' as c_char;
            }
        }
    }
}

/// # Safety
/// Startup owns dst (PATH_MAX bytes). home is null or a stable C string
/// separate from dst; no environment updates may race path selection.
unsafe fn default_userdir(dst: Buf, mut home: Str) {
    let env_home = || {
        // SAFETY: serialized startup lookup with a literal key.
        let home = unsafe { getenv(c"HOME".as_ptr()) };
        if home.is_null() {
            // SAFETY: host parameters are published before directory setup.
            unsafe { Sys_Error(c"Couldn't determine userspace directory".as_ptr()); }
        }
        home
    };
    let from_env = home.is_null();
    if from_env {
        home = env_home();
    }
    // SAFETY: immutable target flag.
    let demo = unsafe { HW_UnixDemo } != 0;
    let mut sub = policy::legacy(demo);
    let mut using_xdg = false;
    if !cfg!(any(target_os = "macos", target_os = "haiku")) {
        // SAFETY: home is now terminated and non-null. Probe the complete
        // legacy spelling only when it fits dst including slash and NUL.
        if unsafe { CStr::from_ptr(home) }.count_bytes() + sub.count_bytes() + 2 <= PATH_MAX {
            unsafe { q_snprintf(dst, PATH_MAX, c"%s/%s".as_ptr(), home, sub.as_ptr()); }
            using_xdg = unsafe { Sys_FileType(dst) } != DIRECTORY;
        } else {
            using_xdg = true;
        }
        if using_xdg {
            // SAFETY: startup owns environment access; only inspect the first
            // byte of a successful lookup.
            let xdg = unsafe { getenv(c"XDG_DATA_HOME".as_ptr()) };
            let absolute = !xdg.is_null() && unsafe { *xdg } == b'/' as c_char;
            if absolute {
                home = xdg;
            } else if from_env {
                // getenv can invalidate an earlier result even without updates.
                home = env_home();
            }
            sub = policy::xdg(demo, absolute);
        }
    }
    // SAFETY: the chosen home is live through the following formatting call.
    let needed = unsafe { CStr::from_ptr(home) }.count_bytes() + sub.count_bytes() + 50;
    if needed >= PATH_MAX {
        // SAFETY: the format receives a terminated label and two C integers.
        unsafe {
            Sys_Error(c"%s: Insufficient bufsize %d. Need at least %d.".as_ptr(),
                c"Sys_GetDefaultUserdir".as_ptr(), PATH_MAX as c_int, needed as c_int);
        }
    }
    // SAFETY: both strings plus separator and NUL fit the separate output.
    unsafe { q_snprintf(dst, PATH_MAX, c"%s/%s".as_ptr(), home, sub.as_ptr()); }
    if using_xdg {
        // SAFETY: dst now contains a nonempty path private to startup.
        unsafe { parents(dst); }
    }
}

/// # Safety
/// Run once on the startup thread with published argv and a home lookup
/// returning a stable C string or null. No concurrent environment changes.
unsafe fn userdir(home: unsafe extern "C" fn() -> Str) -> Str {
    let dst = (&raw mut USER_DIR).cast();
    // SAFETY: argv is published before user directory selection.
    let i = unsafe { COM_CheckParm(c"-userdir".as_ptr()) };
    if i == 0 {
        // SAFETY: the target lookup supplies the home; USER_DIR holds PATH_MAX bytes.
        unsafe { default_userdir(dst, home()); }
    } else {
        // SAFETY: COM returns an argument index. Only fetch the next entry
        // when it lies within argc; never borrow argv over diagnostics.
        let p = unsafe { host_parms };
        let path = if i < unsafe { (*p).argc } - 1 {
            unsafe { *(*p).argv.add(i as usize + 1) }
        } else { null_mut() };
        // SAFETY: each non-null argv entry is terminated.
        if path.is_null() || unsafe { *path } == 0 || unsafe { *path } == b'-' as c_char {
            // SAFETY: startup has initialized the fatal-error context.
            unsafe { Sys_Error(c"-userdir requires a directory path".as_ptr()); }
        }
        // SAFETY: the checked argument is a live C string.
        if unsafe { CStr::from_ptr(path) }.count_bytes() + 50 >= PATH_MAX {
            // SAFETY: the limit is passed as a C integer for %d.
            unsafe { Sys_Error(c"-userdir path is too long (max %d)".as_ptr(), (PATH_MAX - 50) as c_int); }
        }
        // SAFETY: path fits USER_DIR and does not overlap it. Finish creating
        // parents before publishing this storage to the host.
        unsafe {
            q_strlcpy(dst, path, PATH_MAX);
            parents(dst);
        }
    }
    // SAFETY: both branches produce a terminated name.
    unsafe { Sys_mkdir(dst, 1); }
    dst
}

// Storage outlives main: SDL shutdown runs via atexit and web frames run
// after the browser has regained control. Never borrow it across callbacks.
static mut PARMS: MaybeUninit<QuakeParmsC> = MaybeUninit::uninit();
static mut CWD: Path = [0; PATH_MAX];

/// # Safety
/// Enter once on the main thread. Supply process-lifetime C argv storage
/// with argc terminated strings (including the executable name).
#[cfg_attr(target_family = "wasm", export_name = "HW_UnixMain")]
#[cfg_attr(not(target_family = "wasm"), export_name = "main")]
pub unsafe extern "C" fn unix_main(argc: c_int, argv: *mut Buf) -> c_int {
    // SAFETY: startup terminal and CRT argv are ready before host publication.
    unsafe { sys_start::version(); }
    match unsafe { sys_start::action(argc, argv) } {
        // SAFETY: use CRT exit before starting the host.
        Action::Version => unsafe { exit(0) },
        Action::Help => {
            // SAFETY: argv[0] is live, and the target's home callback is static.
            unsafe { sys_start::help(argv, HW_UnixHome.is_some()); }
            unsafe { exit(0); }
        }
        Action::Run => {}
    }
    let cwd = (&raw mut CWD).cast::<c_char>();
    let p = (&raw mut PARMS).cast::<QuakeParmsC>();
    // SAFETY: the single entry thread initializes PARMS before publication.
    unsafe {
        p.write(QuakeParmsC {
            basedir: cwd, userdir: cwd, argc, argv, membase: null_mut(), memsize: 0, errstate: 0,
        });
        host_parms = p;
    }
    // SAFETY: CWD has PATH_MAX bytes; a failed lookup is fatal.
    if unsafe { getcwd(cwd, PATH_MAX - 1) }.is_null() {
        unsafe { Sys_Error(c"Couldn't determine current directory".as_ptr()); }
    }
    // SAFETY: getcwd terminated the private path. Drop the byte view before
    // shortening it, keeping the filesystem root intact.
    let path = unsafe { CStr::from_ptr(cwd) }.to_bytes();
    let end = policy::trim(path);
    // SAFETY: end is at or before the original NUL.
    unsafe { *cwd.add(end) = 0; }
    // SAFETY: the target supplies an optional static lookup. No PARMS
    // reference spans directory creation or any subsequent host call.
    if let Some(home) = unsafe { HW_UnixHome } {
        let dir = unsafe { userdir(home) };
        unsafe { (*p).userdir = dir; }
    }
    // SAFETY: host argv and directories are now published; only startup
    // writes these target flags and initializes the log.
    #[cfg(feature = "sys_unix_hw")]
    unsafe { devlog = COM_CheckParm(c"-devlog".as_ptr()); }
    #[cfg(not(feature = "sys_unix_hw"))]
    unsafe { LOG_Init(p); }
    #[cfg(not(feature = "sys_unix_server"))]
    unsafe { isDedicated = (COM_CheckParm(c"-dedicated".as_ptr()) != 0) as c_int; }
    #[cfg(feature = "sys_unix_server")]
    // SAFETY: both directories are live C strings matching %s.
    unsafe {
        CON_Printf(TERM, c"basedir is: %s\n".as_ptr(), (*p).basedir);
        CON_Printf(TERM, c"userdir is: %s\n".as_ptr(), (*p).userdir);
    }
    // SAFETY: validate platform prerequisites before allocating the host hunk.
    unsafe { COM_ValidateByteorder(); }
    #[cfg(not(feature = "sys_unix_server"))]
    unsafe { Sys_CheckSDL(); }
    if let Err(error) = unsafe { sys_start::allocate(p) } {
        // SAFETY: allocate returns a static C diagnostic.
        unsafe { Sys_Error(c"%s".as_ptr(), error.as_ptr()); }
    }
    // SAFETY: published parameters, directories and hunk outlive the host loop.
    #[cfg(feature = "sys_unix_server")]
    unsafe { server::run() }
    #[cfg(not(feature = "sys_unix_server"))]
    unsafe { sys_start::client_loop() }
}

mod policy {
    #![forbid(unsafe_code)]
    use super::{c_char, CStr, WORLD};
    #[cfg(not(feature = "sys_unix_server"))]
    use super::c_ulong;

    #[cfg(not(feature = "sys_unix_server"))]
    pub(super) fn pages(addr: c_ulong, len: c_ulong, page: c_ulong) -> (c_ulong, c_ulong) {
        let mask = page.wrapping_sub(1);
        let start = addr & !mask;
        let end = addr.wrapping_add(len).wrapping_add(mask) & !mask;
        (start, end.wrapping_sub(start))
    }

    #[cfg(feature = "sys_unix_hw")]
    pub(super) fn no_input(term: &[u8]) -> bool {
        matches!(term, b"raw" | b"dumb")
    }

    pub(super) enum Input { More, Complete, Overflow }

    pub(super) struct Line {
        pub(super) bytes: [c_char; 257],
        len: u8,
    }

    impl Line {
        pub(super) const fn new() -> Self { Self { bytes: [0; 257], len: 0 } }

        pub(super) fn clear(&mut self) {
            self.len = 0;
            self.bytes[0] = 0;
        }

        pub(super) fn feed(&mut self, byte: u8) -> Input {
            let end = self.len as usize;
            match byte {
                b'\n' | b'\r' => {
                    if WORLD { self.bytes[end] = b'\n' as c_char; }
                    self.bytes[end + WORLD as usize] = 0;
                    self.len = 0;
                    return Input::Complete;
                }
                8 => self.len = self.len.saturating_sub(1),
                _ => {
                    self.bytes[end] = byte as c_char;
                    if self.len == 255 {
                        self.clear();
                        return Input::Overflow;
                    }
                    self.len += 1;
                }
            }
            self.bytes[self.len as usize] = 0;
            Input::More
        }
    }

    #[cfg(feature = "sys_unix_server")]
    pub(super) fn date([month, day, year, hour, min, sec]: [i32; 6]) -> [u8; 20] {
        let mut out = *b"00/00/0000 00:00:00\0";
        for (off, value) in [
            (0, month + 1), (3, day), (6, year / 100 + 19), (8, year % 100),
            (11, hour), (14, min), (17, sec),
        ] {
            out[off] = (value / 10 + 48) as u8;
            out[off + 1] = (value % 10 + 48) as u8;
        }
        out
    }

    pub(super) fn trim(path: &[u8]) -> usize {
        let mut end = path.len();
        while end > 1 && path[end - 1] == b'/' { end -= 1; }
        end
    }

    pub(super) fn legacy(demo: bool) -> &'static CStr {
        match (cfg!(target_os = "macos"), cfg!(target_os = "haiku"), demo) {
            (true, _, true) => c"Library/Application Support/Hexen2 Demo",
            (true, _, false) => c"Library/Application Support/Hexen2",
            (_, true, true) => c"config/settings/hexen2demo",
            (_, true, false) => c"config/settings/hexen2",
            (_, _, true) => c".hexen2demo",
            _ => c".hexen2",
        }
    }

    pub(super) fn xdg(demo: bool, absolute: bool) -> &'static CStr {
        match (absolute, demo) {
            (true, true) => c"hexen2demo",
            (true, false) => c"hexen2",
            (false, true) => c".local/share/hexen2demo",
            (false, false) => c".local/share/hexen2",
        }
    }
}
