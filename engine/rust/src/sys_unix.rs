// SPDX-License-Identifier: GPL-2.0-or-later
// Unix system services, user directory selection and process entry for the
// SDL client (including Emscripten), h2ded and hwsv.
// Copyright (C) 1996-1997  Id Software, Inc.
// Copyright (C) 2001 contributors of the Anvil of Thyrion project
// Copyright (C) 2004-2005  Steven Atkinson <stevenaaus@yahoo.com>
// Copyright (C) 2005-2012  O.Sezer <sezero@users.sourceforge.net>
// Copyright (C) 2026 Hexenwail contributors.

use crate::quakestore::{Path, PATH_MAX};
#[cfg(feature = "sys_unix_hw")]
use crate::sys_start::devlog;
#[cfg(not(feature = "sys_unix_server"))]
use crate::sys_start::isDedicated;
use crate::sys_start::{self, Action};
use crate::zone::QuakeParmsC;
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
    #[cfg(any(not(feature = "sys_unix_server"), feature = "sys_unix_hw"))]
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
    static HW_UnixPlatform: Str;
    static HW_UnixVersion: Str;
    static HW_UnixEngine: f64;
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
    static HW_UnixOptions: c_int;
    static mut con_debuglog: c_uint;
    fn LOG_Init(parms: *mut QuakeParmsC);
    fn LOG_Print(text: Str);
    fn Host_Shutdown();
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
    static HW_UnixRelease: Str;
    static mut sv_logfile: Handle;
    fn fprintf(stream: Handle, fmt: Str, ...) -> c_int;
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

#[no_mangle]
pub unsafe extern "C" fn Sys_mkdir(path: Str, crash: c_int) -> c_int {
    let rc = HW_UnixMkdir(path);
    if rc != 0 {
        if HW_UnixErrno() == HW_UnixExist && Sys_FileType(path) == DIRECTORY {
            return 0;
        }
        if crash != 0 {
            Sys_Error(c"Unable to create directory %s: %s".as_ptr(), path, strerror(HW_UnixErrno()));
        }
    }
    rc
}

#[no_mangle]
pub unsafe extern "C" fn Sys_rmdir(path: Str) -> c_int {
    rmdir(path)
}

#[no_mangle]
pub unsafe extern "C" fn Sys_unlink(path: Str) -> c_int {
    unlink(path)
}

#[no_mangle]
pub unsafe extern "C" fn Sys_rename(from: Str, to: Str) -> c_int {
    rename(from, to)
}

#[no_mangle]
pub unsafe extern "C" fn Sys_FileType(path: Str) -> c_int {
    HW_UnixStat(path, null_mut(), null_mut()).max(0)
}

#[no_mangle]
pub unsafe extern "C" fn Sys_filesize(path: Str) -> c_long {
    let mut size = 0;
    if HW_UnixStat(path, &mut size, null_mut()) == FILE { size as c_long } else { -1 }
}

#[no_mangle]
pub unsafe extern "C" fn Sys_CopyFile(from: Str, to: Str) -> c_int {
    let (mut size, mut modified) = (0, 0);
    if HW_UnixStat(from, &mut size, &mut modified) < 0 {
        CON_Printf(0, c"%s: unable to stat %s\n".as_ptr(), c"Sys_CopyFile".as_ptr(), from);
        return 1;
    }
    let input = Sys_fopen(from, c"rb".as_ptr());
    if input.is_null() {
        CON_Printf(0, c"%s: unable to open %s\n".as_ptr(), c"Sys_CopyFile".as_ptr(), from);
        return 1;
    }
    let output = Sys_fopen(to, c"wb".as_ptr());
    if output.is_null() {
        CON_Printf(0, c"%s: unable to create %s\n".as_ptr(), c"Sys_CopyFile".as_ptr(), to);
        fclose(input);
        return 1;
    }
    let mut remaining = size as usize;
    let mut buf = MaybeUninit::<[u8; 8192]>::uninit();
    while remaining != 0 {
        let n = remaining.min(8192);
        if fread(buf.as_mut_ptr().cast(), 1, n, input) != n
            || fwrite(buf.as_ptr().cast(), 1, n, output) != n
        {
            break;
        }
        remaining -= n;
    }
    fclose(input);
    fclose(output);
    if remaining != 0 {
        return 1;
    }
    HW_UnixUtime(to, modified);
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

#[no_mangle]
pub unsafe extern "C" fn Sys_FindFirstFile(ctx: *mut Find, path: Str, pattern: Str) -> Str {
    (*ctx).state = null_mut();
    (*ctx).name[0] = 0;
    let state = malloc(size_of::<Search>()).cast::<Search>();
    if state.is_null() {
        return null();
    }
    let dir = HW_UnixOpenDir(path);
    if dir.is_null() {
        free(state.cast());
        return null();
    }
    (*state).dir = dir;
    q_strlcpy((&raw mut (*state).path).cast(), path, PATH_MAX);
    q_strlcpy((&raw mut (*state).pattern).cast(), pattern, PATH_MAX);
    (*ctx).state = state;
    Sys_FindNextFile(ctx)
}

#[no_mangle]
pub unsafe extern "C" fn Sys_FindNextFile(ctx: *mut Find) -> Str {
    let state = (*ctx).state;
    if state.is_null() {
        return null();
    }
    let mut full = MaybeUninit::<Path>::uninit();
    loop {
        let name = HW_UnixReadDir((*state).dir, null_mut());
        if name.is_null() {
            return null();
        }
        if HW_UnixMatch((&raw const (*state).pattern).cast(), name) != 0 {
            continue;
        }
        let path = (&raw const (*state).path).cast::<c_char>();
        let dst = full.as_mut_ptr().cast();
        if q_snprintf(dst, PATH_MAX, c"%s/%s".as_ptr(), path, name) < PATH_MAX as c_int
            && Sys_FileType(dst) == FILE
        {
            let result = (&raw mut (*ctx).name).cast();
            q_strlcpy(result, name, PATH_MAX);
            return result;
        }
    }
}

#[no_mangle]
pub unsafe extern "C" fn Sys_FindClose(ctx: *mut Find) {
    let state = (*ctx).state;
    if !state.is_null() {
        HW_UnixCloseDir((*state).dir);
        free(state.cast());
        (*ctx).state = null_mut();
    }
}

#[no_mangle]
pub unsafe extern "C" fn Sys_ListDirectories(path: Str, dirs: *mut [c_char; 64], max: c_int) -> c_int {
    let dir = HW_UnixOpenDir(path);
    if dir.is_null() {
        return 0;
    }
    let mut count = 0;
    loop {
        let name = HW_UnixReadDir(dir, null_mut());
        if name.is_null() || count >= max {
            break;
        }
        if *name != b'.' as c_char && Sys_FileType(va(c"%s/%s".as_ptr(), path, name)) == DIRECTORY {
            q_strlcpy(dirs.add(count as usize).cast(), name, 64);
            count += 1;
        }
    }
    HW_UnixCloseDir(dir);
    count
}

#[cfg(not(feature = "sys_unix_server"))]
#[no_mangle]
pub unsafe extern "C" fn HW_UnixWriteable(addr: c_ulong, len: c_ulong, page: c_ulong,
    protect: unsafe extern "C" fn(c_ulong, c_ulong) -> c_int) {
    let mask = page.wrapping_sub(1);
    let start = addr & !mask;
    let end = addr.wrapping_add(len).wrapping_add(mask) & !mask;
    if protect(start, end.wrapping_sub(start)) == -1 {
        Sys_Error(c"Protection change failed\n".as_ptr());
    }
}

// Neither fatal errors nor quits use the host's recoverable abort protocol.
// hwsv has its own log and does not run the Hexen II shutdown sequence.
#[no_mangle]
pub unsafe extern "C" fn HW_UnixFatal(text: Str) -> ! {
    (*host_parms).errstate = (*host_parms).errstate.wrapping_add(1);
    let prefix = c"\nFATAL ERROR: ".as_ptr();
    let suffix = c"\n\n".as_ptr();
    #[cfg(feature = "sys_unix_hw")]
    if !sv_logfile.is_null() {
        fprintf(sv_logfile, c"\nFATAL ERROR: %s\n\n".as_ptr(), text);
        fflush(sv_logfile);
    }
    #[cfg(not(feature = "sys_unix_hw"))]
    {
        if con_debuglog != 0 {
            LOG_Print(prefix);
            LOG_Print(text);
            LOG_Print(suffix);
        }
        Host_Shutdown();
    }
    #[cfg(not(feature = "sys_unix_server"))]
    if let Some(notify) = HW_UnixWebFatal {
        notify(text);
    }
    let err = HW_UnixStderr();
    fputs(prefix, err);
    fputs(text, err);
    fputs(suffix, err);
    exit(1)
}

#[no_mangle]
pub unsafe extern "C" fn Sys_Quit() -> ! {
    #[cfg(not(feature = "sys_unix_hw"))]
    Host_Shutdown();
    #[cfg(not(feature = "sys_unix_server"))]
    if let Some(notify) = HW_UnixWebQuit {
        notify();
    }
    exit(0)
}

#[no_mangle]
pub unsafe extern "C" fn Sys_PrintTerm(text: Str) {
    if sys_start::sys_nostdout.integer == 0 {
        fputs(text, HW_UnixStdout());
    }
}

#[cfg(not(feature = "sys_unix_server"))]
#[no_mangle]
pub unsafe extern "C" fn Sys_FlushTerm() {
    if sys_start::sys_nostdout.integer == 0 {
        fflush(HW_UnixStdout());
    }
}

// Only hwsv needs an explicit tty opt-in. It queues the newline in the same
// command as the text, including the final unterminated line at EOF.
const WORLD: bool = cfg!(feature = "sys_unix_hw");
static mut INPUT_DISABLED: bool = WORLD;
static mut LINE: [c_char; 257] = [0; 257];
static mut LENGTH: usize = 0;

#[no_mangle]
pub unsafe extern "C" fn Sys_ConsoleInput() -> Str {
    if INPUT_DISABLED {
        return null();
    }
    let line = (&raw mut LINE).cast::<c_char>();
    loop {
        let ready = HW_UnixReady();
        if ready == 0 || (!WORLD && ready < 0) {
            return null();
        }
        let mut byte = 0u8;
        let n = read(0, (&raw mut byte).cast(), 1);
        if n <= 0 {
            if !WORLD && n < 0 {
                let err = HW_UnixErrno();
                if err == HW_UnixIntr || err == HW_UnixAgain {
                    return null();
                }
            }
            INPUT_DISABLED = true;
            if !WORLD {
                LENGTH = 0;
                *line = 0;
                Sys_PrintTerm(c"\nstdin at EOF, console input disabled\n".as_ptr());
                return null();
            }
            byte = b'\n';
        }
        match byte {
            b'\n' | b'\r' => {
                if WORLD {
                    *line.add(LENGTH) = b'\n' as c_char;
                    LENGTH += 1;
                }
                *line.add(LENGTH) = 0;
                LENGTH = 0;
                return line;
            }
            8 => LENGTH = LENGTH.saturating_sub(1),
            _ => {
                *line.add(LENGTH) = byte as c_char;
                LENGTH += 1;
                if LENGTH == 256 {
                    LENGTH = 0;
                    *line = 0;
                    Sys_PrintTerm(c"\nConsole input too long!\n".as_ptr());
                    return null();
                }
            }
        }
        *line.add(LENGTH) = 0;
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

    #[no_mangle]
    pub unsafe extern "C" fn Sys_DoubleTime() -> f64 {
        let (mut sec, mut usec) = (0, 0);
        HW_UnixTime(&mut sec, &mut usec);
        let now = sec as f64 + usec as f64 / 1e6;
        if let Some(start) = START {
            now - start
        } else {
            START = Some(now);
            0.0
        }
    }

    #[no_mangle]
    pub unsafe extern "C" fn Sys_DateTimeString(buf: Buf) -> Buf {
        let dst = if buf.is_null() { (&raw mut DATE).cast() } else { buf.cast::<u8>() };
        let mut fields = [0; 6];
        HW_UnixLocalTime(fields.as_mut_ptr());
        let [month, day, year, hour, min, sec] = fields;
        for (off, value) in [
            (0, month + 1), (3, day), (6, year / 100 + 19), (8, year % 100),
            (11, hour), (14, min), (17, sec),
        ] {
            *dst.add(off) = (value / 10 + 48) as u8;
            *dst.add(off + 1) = (value % 10 + 48) as u8;
        }
        for (off, byte) in [(2, b'/'), (5, b'/'), (10, b' '), (13, b':'), (16, b':'), (19, 0)] {
            *dst.add(off) = byte;
        }
        dst.cast()
    }

    #[cfg(not(feature = "sys_unix_hw"))]
    #[no_mangle]
    pub unsafe extern "C" fn Sys_Sleep(ms: c_ulong) {
        extern "C" { fn usleep(usec: c_uint) -> c_int; }
        usleep(ms.wrapping_mul(1000) as c_uint);
    }

    #[cfg(not(feature = "sys_unix_hw"))]
    pub unsafe fn run() -> ! {
        extern "C" {
            fn Host_Init();
            fn Host_Frame(dt: f32);
        }
        Host_Init();
        sys_start::h2ded_loop(Sys_DoubleTime, Sys_Sleep, Host_Frame)
    }

    #[cfg(feature = "sys_unix_hw")]
    pub unsafe fn run() -> ! {
        let term = getenv(c"TERM".as_ptr());
        INPUT_DISABLED = isatty(0) == 0
            || (!term.is_null() && matches!(CStr::from_ptr(term).to_bytes(), b"raw" | b"dumb"));
        if INPUT_DISABLED {
            CON_Printf(TERM, c"Terminal input not available.\n".as_ptr());
        }
        SV_Init();
        CON_Printf(TERM, c"gamedir is: %s\n".as_ptr(), FS_GetGamedir());
        CON_Printf(TERM, c"userdir is: %s\n".as_ptr(), FS_GetUserdir());
        sys_start::hwsv_loop(Sys_DoubleTime, NET_CheckReadTimeout, SV_Frame)
    }
}

// A fresh Unix install follows XDG; an existing legacy directory always
// wins. macOS and Haiku keep their platform-specific layout. A web build
// has no home callback: the launcher mounts one persistent root for both.
static mut USER_DIR: Path = [0; PATH_MAX];

unsafe fn parents(dst: Buf) {
    let mut p = dst.add(1);
    while *p != 0 {
        if *p == b'/' as c_char {
            *p = 0;
            Sys_mkdir(dst, 0);
            *p = b'/' as c_char;
        }
        p = p.add(1);
    }
}

unsafe fn default_userdir(dst: Buf, mut home: Str) {
    if home.is_null() {
        home = getenv(c"HOME".as_ptr());
        if home.is_null() {
            Sys_Error(c"Couldn't determine userspace directory".as_ptr());
        }
    }
    let demo = HW_UnixDemo != 0;
    let mut sub = match (cfg!(target_os = "macos"), cfg!(target_os = "haiku"), demo) {
        (true, _, true) => c"Library/Application Support/Hexen2 Demo",
        (true, _, false) => c"Library/Application Support/Hexen2",
        (_, true, true) => c"config/settings/hexen2demo",
        (_, true, false) => c"config/settings/hexen2",
        (_, _, true) => c".hexen2demo",
        _ => c".hexen2",
    };
    let mut using_xdg = false;
    if !cfg!(any(target_os = "macos", target_os = "haiku")) {
        if CStr::from_ptr(home).count_bytes() + sub.count_bytes() + 2 <= PATH_MAX {
            q_snprintf(dst, PATH_MAX, c"%s/%s".as_ptr(), home, sub.as_ptr());
            using_xdg = Sys_FileType(dst) != DIRECTORY;
        } else {
            using_xdg = true;
        }
        if using_xdg {
            let xdg = getenv(c"XDG_DATA_HOME".as_ptr());
            if !xdg.is_null() && *xdg == b'/' as c_char {
                home = xdg;
                sub = if demo { c"hexen2demo" } else { c"hexen2" };
            } else {
                sub = if demo { c".local/share/hexen2demo" } else { c".local/share/hexen2" };
            }
        }
    }
    let needed = CStr::from_ptr(home).count_bytes() + sub.count_bytes() + 50;
    if needed >= PATH_MAX {
        Sys_Error(c"%s: Insufficient bufsize %d. Need at least %d.".as_ptr(),
            c"Sys_GetDefaultUserdir".as_ptr(), PATH_MAX as c_int, needed as c_int);
    }
    q_snprintf(dst, PATH_MAX, c"%s/%s".as_ptr(), home, sub.as_ptr());
    if using_xdg {
        parents(dst);
    }
}

unsafe fn userdir(home: unsafe extern "C" fn() -> Str) -> Str {
    let dst = (&raw mut USER_DIR).cast();
    let i = COM_CheckParm(c"-userdir".as_ptr());
    if i == 0 {
        default_userdir(dst, home());
    } else {
        let p = host_parms;
        let path = if i < (*p).argc - 1 { *(*p).argv.add(i as usize + 1) } else { null_mut() };
        if path.is_null() || *path == 0 || *path == b'-' as c_char {
            Sys_Error(c"-userdir requires a directory path".as_ptr());
        }
        if CStr::from_ptr(path).count_bytes() + 50 >= PATH_MAX {
            Sys_Error(c"-userdir path is too long (max %d)".as_ptr(), (PATH_MAX - 50) as c_int);
        }
        q_strlcpy(dst, path, PATH_MAX);
        parents(dst);
    }
    Sys_mkdir(dst, 1);
    dst
}

unsafe fn version() {
    #[cfg(feature = "sys_unix_hw")]
    {
        CON_Printf(TERM, c"HexenWorld server %4.2f (%s)\n".as_ptr(), HW_UnixEngine, HW_UnixPlatform);
        CON_Printf(TERM, c"Hammer of Thyrion, release %s (%s)\n".as_ptr(), HW_UnixVersion, HW_UnixRelease);
    }
    #[cfg(not(feature = "sys_unix_hw"))]
    {
        let (flags, engine) = if cfg!(feature = "sys_unix_server") {
            (TERM, c"Hexen II dedicated server %4.2f\n")
        } else {
            // Con_Infof(SYS): CON_REPORT_FLAGS(SYS) from printsys.h.
            (4 | 8 | (1 << 8), c"Based on Hexen II %4.2f and Hammer of Thyrion 1.5.10\n")
        };
        CON_Printf(flags, c"Hexenwail %s (%s)\n".as_ptr(), HW_UnixVersion, HW_UnixPlatform);
        CON_Printf(flags, engine.as_ptr(), HW_UnixEngine);
    }
}

#[cfg(not(feature = "sys_unix_hw"))]
unsafe fn help(name: Str) {
    let options = HW_UnixOptions;
    CON_Printf(TERM, c"Usage: %s [options]\n".as_ptr(), name);
    Sys_PrintTerm(c"     [-v | --version]        Display version information\n".as_ptr());
    if !cfg!(feature = "sys_unix_server") {
        Sys_PrintTerm(c"     [-developer]            Show startup diagnostics\n".as_ptr());
        Sys_PrintTerm(c"     [-trace]                Show detailed diagnostics\n".as_ptr());
        Sys_PrintTerm(c"     [-devlog]               Write a full diagnostic log\n".as_ptr());
    }
    if options & 1 != 0 {
        Sys_PrintTerm(c"     [-noportals]            Disable the mission pack support\n".as_ptr());
    } else if options & 2 != 0 {
        Sys_PrintTerm(c"     [-portals | -h2mp ]     Run the Portal of Praevus mission pack\n".as_ptr());
    }
    if !cfg!(feature = "sys_unix_server") {
        Sys_PrintTerm(c"     [-w | -window ]         Run the game windowed\n".as_ptr());
        Sys_PrintTerm(c"     [-f | -fullscreen]      Run the game fullscreen\n".as_ptr());
        Sys_PrintTerm(c"     [-width X [-height Y]]  Select screen size\n".as_ptr());
        if options & 4 != 0 {
            Sys_PrintTerm(c"     [-bpp]                  Depth for GL fullscreen mode\n".as_ptr());
            Sys_PrintTerm(c"     [-vsync]                Enable sync with monitor refresh\n".as_ptr());
            Sys_PrintTerm(c"     [-g | -gllibrary]       Select 3D rendering library\n".as_ptr());
            Sys_PrintTerm(c"     [-fsaa N]               Enable N sample antialiasing\n".as_ptr());
        }
        if options & 8 != 0 {
            Sys_PrintTerm(c"     [-s | -nosound]         Run the game without sound\n".as_ptr());
            Sys_PrintTerm(c"     [-sndchannels N]        Speakers: 2 (default), 4, 6 (5.1), 8 (7.1)\n".as_ptr());
        }
        if options & 16 != 0 {
            Sys_PrintTerm(c"     [-sndsdl]               Use SDL sound\n".as_ptr());
        }
        Sys_PrintTerm(c"     [-nomouse]              Disable mouse usage\n".as_ptr());
        Sys_PrintTerm(c"     [-listen N]             Enable multiplayer with max N players\n".as_ptr());
    }
    Sys_PrintTerm(c"     [-heapsize KB]          Heapsize (memory to allocate, in KB)\n".as_ptr());
    Sys_PrintTerm(c"     [-vanillaprogs]         Ignore the bundled gamecode, use the game's own\n".as_ptr());
    if HW_UnixHome.is_some() {
        Sys_PrintTerm(c"     [-userdir DIR]          Write configs and savegames to DIR\n".as_ptr());
    }
    Sys_PrintTerm(c"\n".as_ptr());
}

// Storage outlives main: SDL shutdown runs via atexit and web frames run
// after the browser has regained control. Never borrow it across callbacks.
static mut PARMS: MaybeUninit<QuakeParmsC> = MaybeUninit::uninit();
static mut CWD: Path = [0; PATH_MAX];

#[cfg_attr(target_family = "wasm", export_name = "HW_UnixMain")]
#[cfg_attr(not(target_family = "wasm"), export_name = "main")]
pub unsafe extern "C" fn unix_main(argc: c_int, argv: *mut Buf) -> c_int {
    version();
    match sys_start::action(argc, argv) {
        Action::Version => exit(0),
        Action::Help => {
            #[cfg(feature = "sys_unix_hw")]
            Sys_PrintTerm(c"See the documentation for details\n".as_ptr());
            #[cfg(not(feature = "sys_unix_hw"))]
            help(*argv);
            exit(0);
        }
        Action::Run => {}
    }
    let cwd = (&raw mut CWD).cast::<c_char>();
    let p = (&raw mut PARMS).cast::<QuakeParmsC>();
    p.write(QuakeParmsC {
        basedir: cwd, userdir: cwd, argc, argv, membase: null_mut(), memsize: 0, errstate: 0,
    });
    host_parms = p;
    if getcwd(cwd, PATH_MAX - 1).is_null() {
        Sys_Error(c"Couldn't determine current directory".as_ptr());
    }
    let mut end = CStr::from_ptr(cwd).count_bytes();
    while end > 1 && *cwd.add(end - 1) == b'/' as c_char {
        end -= 1;
        *cwd.add(end) = 0;
    }
    if let Some(home) = HW_UnixHome {
        (*p).userdir = userdir(home);
    }
    #[cfg(feature = "sys_unix_hw")]
    { devlog = COM_CheckParm(c"-devlog".as_ptr()); }
    #[cfg(not(feature = "sys_unix_hw"))]
    LOG_Init(p);
    #[cfg(not(feature = "sys_unix_server"))]
    { isDedicated = (COM_CheckParm(c"-dedicated".as_ptr()) != 0) as c_int; }
    #[cfg(feature = "sys_unix_server")]
    {
        CON_Printf(TERM, c"basedir is: %s\n".as_ptr(), (*p).basedir);
        CON_Printf(TERM, c"userdir is: %s\n".as_ptr(), (*p).userdir);
    }
    COM_ValidateByteorder();
    #[cfg(not(feature = "sys_unix_server"))]
    Sys_CheckSDL();
    if let Err(error) = sys_start::allocate(p) {
        Sys_Error(c"%s".as_ptr(), error.as_ptr());
    }
    #[cfg(feature = "sys_unix_server")]
    server::run();
    #[cfg(not(feature = "sys_unix_server"))]
    sys_start::client_loop()
}
