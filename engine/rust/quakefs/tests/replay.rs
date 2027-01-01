// SPDX-License-Identifier: GPL-2.0-or-later
// Copyright (C) 2026 Hexenwail contributors.
#![allow(dead_code, non_snake_case)]

include!(concat!(env!("OUT_DIR"), "/shared_abi.rs"));

// The production crate has its own panic handler. Compile the same modules
// here, with the command ABI for a build without recoverable VM callbacks.
mod vm_callback {
    pub type VmResult<T> = Result<T, std::convert::Infallible>;

    pub unsafe fn invoke(callback: unsafe extern "C" fn()) -> VmResult<()> {
        callback();
        Ok(())
    }
}

#[macro_export]
macro_rules! vm_export {
    ($old:ident, $checked:ident, $body:ident($($arg:ident: $ty:ty),*)) => {
        #[no_mangle]
        pub unsafe extern "C" fn $old($($arg: $ty),*) {
            // SAFETY: Forward the fixture's command ABI arguments unchanged.
            unsafe { $body($($arg),*) }.unwrap()
        }
    };
}

const CLIENT: bool = cfg!(feature = "client");
const HWSV: bool = cfg!(feature = "h2w");
const H2W_INTEGRATED: bool = CLIENT;

#[path = "../../src/client_static.rs"] mod client_static;
#[cfg(feature = "sv_main_hw")]
mod sv_main_hw {
    use core::ffi::c_char;
    pub unsafe fn serverinfo() -> (*mut c_char, usize) {
        extern "C" { fn fixture_serverinfo(size: *mut usize) -> *mut c_char; }
        let mut size = 0;
        let info = fixture_serverinfo(&mut size);
        (info, size)
    }
}
const MUSIC: bool = CLIENT;

#[path = "../../src/byteorder.rs"] mod byteorder;
#[path = "../../src/cmd.rs"] mod cmd_impl;
mod cmd {
    pub(crate) use super::cmd_impl::*;

    // The C oracle wraps this call to record its position in the game switch.
    // Linker --wrap cannot intercept a call resolved inside the same Rust crate.
    extern "C" {
        #[link_name = "__wrap_Cmd_StartupScript"]
        pub fn Cmd_StartupScript() -> *const core::ffi::c_char;
    }
}
#[path = "../../src/crc.rs"] mod crc;
#[path = "../../src/lookup_batch.rs"] mod lookup_batch;
#[path = "../../src/cvar.rs"] mod cvar;
#[path = "../../src/fs_bases.rs"]
pub mod fs_bases;
#[cfg(not(windows))]
#[path = "../../src/fs_unix.rs"] mod fs_unix;
#[path = "../../hashindex/src/ffi.rs"] mod hashindex;
#[path = "../../src/info_str.rs"] mod info_str;
#[path = "../../src/quakefs.rs"] mod quakefs;
#[path = "../../src/quakestore.rs"] mod quakestore;
#[path = "../../src/sizebuf.rs"] mod sizebuf;
#[path = "../../src/strlcat.rs"] mod strlcat;
#[path = "../../src/strlcpy.rs"] mod strlcpy;
#[path = "../../src/host_args.rs"]
mod host_args;
#[path = "../../src/zone.rs"] mod zone;

use quakefs::*;
use std::ffi::{c_char, c_void, CStr};
use std::os::unix::fs::symlink;
use std::path::PathBuf;
use std::process::Command;
use std::{env, fs, ptr};

extern "C" {
    fn qf_setup();
    fn qf_case_count() -> usize;
    fn qf_run(index: usize) -> *const c_char;
    fn tmpfile() -> *mut c_void;
    fn fwrite(buf: *const c_void, size: usize, count: usize, file: *mut c_void) -> usize;
}

const ARM: &str = env!("QF_ARM");
const RECORDS: &str = include_str!(concat!("fixtures/", env!("QF_ARM"), ".txt"));

fn path_output(command: &mut Command) -> PathBuf {
    let result = command.output().unwrap();
    assert!(result.status.success(), "{}", String::from_utf8_lossy(&result.stderr));
    PathBuf::from(String::from_utf8(result.stdout).unwrap().trim_end())
}

struct Scratch(PathBuf);
impl Drop for Scratch {
    fn drop(&mut self) {
        fs::remove_dir_all(&self.0).unwrap();
    }
}

#[test]
fn filesystem_sessions() {
    // Restart libtest, not fork inside a multithreaded Rust test. The working
    // directory carries the disk state forward; no engine globals survive.
    if let Ok(s) = env::var("QF_CASE") {
        let index = s.parse::<usize>().unwrap();
        let expected = RECORDS.lines().nth(index).unwrap();
        unsafe {
            if index == 0 {
                qf_setup();
            }
            let record = qf_run(index);
            assert!(!record.is_null(), "native checks failed for case {index}");
            assert_eq!(CStr::from_ptr(record).to_str().unwrap(), expected, "{ARM} case {index}");
        }
        return;
    }
    let (min_cases, min_checks, min_bytes) = match ARM {
        "client" => (32, 268, 5000),
        "serveronly" => (26, 207, 5000),
        "h2w" => (4, 4, 1000),
        _ => unreachable!(),
    };
    let count = RECORDS.lines().count();
    assert_eq!(count, unsafe { qf_case_count() });
    let checks: usize = RECORDS.lines().map(|line| {
        line.rsplit_once(" checks ").unwrap().1.parse::<usize>().unwrap()
    }).sum();
    assert!(count >= min_cases && checks >= min_checks && RECORDS.len() >= min_bytes);
    let scratch = Scratch(path_output(Command::new("mktemp").arg("-d")));
    let demo = env::var_os("QF_DEMO").map(PathBuf::from).unwrap_or_else(|| {
        path_output(Command::new("nix").args(["build", "../../../#demodata", "--no-link", "--print-out-paths"]))
            .join("share/hexenwail")
    });
    symlink(demo.canonicalize().unwrap(), scratch.0.join("demo")).unwrap();
    let exe = env::current_exe().unwrap();
    for (index, line) in RECORDS.lines().enumerate() {
        let out = Command::new(&exe).args(["--exact", "filesystem_sessions"])
            .current_dir(&scratch.0)
            .env("QF_CASE", index.to_string())
            .env("RUST_MIN_STACK", "8388608")
            .output().unwrap();
        assert!(out.status.success(), "{ARM} {}: {}\n{}{}", line.split_once(' ').unwrap().0,
                out.status, String::from_utf8_lossy(&out.stdout), String::from_utf8_lossy(&out.stderr));
    }
}

// An inflated member and a PAK window embedded in a larger stream must both
// behave like the same slice, even on partial elements and out-of-range seeks.
#[test]
fn handle_boundaries() {
    let mut bytes = *b"prefix\x00abc\n\xfftail\nendSUFFIX";
    let original = bytes;
    let file = unsafe { tmpfile() };
    assert!(!file.is_null());
    assert_eq!(unsafe { fwrite(bytes.as_ptr().cast(), 1, bytes.len(), file) }, bytes.len());
    let mut handle = FSHandleC {
        file, pak: 1, start: 6, length: 0, pos: 0, data: ptr::null_mut(),
    };
    // A bad destination takes precedence over a zero-length read. With a
    // valid destination the same read must clear the previous libc error.
    assert_eq!(unsafe { FS_fread(ptr::null_mut(), 1, 0, &mut handle) }, 0);
    assert_eq!(std::io::Error::last_os_error().raw_os_error(), Some(14)); // EFAULT
    assert_eq!(unsafe { FS_fread(bytes.as_mut_ptr().cast(), 1, 0, &mut handle) }, 0);
    assert_eq!(std::io::Error::last_os_error().raw_os_error(), Some(0));

    for memory in [true, false] {
        handle.data = if memory { bytes[6..].as_mut_ptr() } else { ptr::null_mut() };
        for len in 0..=bytes.len() - 12 {
            let window = &original[6..6 + len];
            handle.length = len as i64;
            unsafe {
                FS_rewind(&mut handle);
                assert_eq!(FS_filelength(&mut handle), len as i64);
                for origin in 0..=3 {
                    for delta in -20..=20 {
                        let before = handle.pos;
                        let target = [0, before, len as i64, 0][origin] + delta;
                        let valid = origin < 3 && target >= 0;
                        assert_eq!(FS_fseek(&mut handle, delta, origin as i32), if valid { 0 } else { -1 });
                        let want = if valid { target.min(len as i64) } else { before };
                        assert_eq!(FS_ftell(&mut handle), want);
                    }
                }
                for start in 0..=len {
                    for size in 0..=7 {
                        for count in 0..=8 {
                            assert_eq!(FS_fseek(&mut handle, start as i64, 0), 0);
                            let mut buf = [0xa5; 64];
                            let n = FS_fread(buf[3..].as_mut_ptr().cast(), size, count, &mut handle);
                            let used = (size * count).min(len - start);
                            assert_eq!(n, used.div_ceil(size.max(1)));
                            let mut expected = [0xa5; 64];
                            expected[3..3 + used].copy_from_slice(&window[start..start + used]);
                            assert_eq!(buf, expected);
                            let pos = start + used;
                            assert_eq!(FS_ftell(&mut handle), pos as i64);
                            assert_eq!(FS_feof(&mut handle), if pos == len { -1 } else { 0 });
                            assert_eq!(FS_fgetc(&mut handle), window.get(pos).map_or(-1, |&c| c as i32));
                            assert_eq!(FS_ferror(&mut handle), 0);
                        }
                    }
                }
            }
        }
    }
    assert_eq!(unsafe { FS_fclose(&mut handle) }, 0);
    assert_eq!(bytes, original);
}
