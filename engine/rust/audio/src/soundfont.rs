// SPDX-License-Identifier: GPL-2.0-or-later
// Shared MIDI SoundFont discovery, from engine/h2shared/soundfont.c and soundfont.h.
// Copyright (C) 2025-2026  uHexen2 contributors
// Copyright (C) 2026  uHexen2 contributors
// Copyright (C) 2026 Hexenwail contributors.

#![allow(non_snake_case)]
#![deny(unsafe_op_in_unsafe_fn)]

use super::CON_Printf;
use engine_rs::{
    cvar::{CvarC, Cvar_RegisterVariable},
    quakefs::FS_GetBasedir,
    quakestore::{Path, PATH_MAX},
    sys_files::{Sys_GetExeDir, Sys_fopen},
};
use std::{
    ffi::{c_char, c_int, c_long, c_void, CStr},
    io::{self, Read, Seek, SeekFrom},
    ptr,
};

extern "C" {
    fn Sys_FileType(path: *const c_char) -> c_int;
    fn fread(buf: *mut c_void, size: usize, n: usize, file: *mut c_void) -> usize;
    fn fseek(file: *mut c_void, offset: c_long, whence: c_int) -> c_int;
    fn fclose(file: *mut c_void) -> c_int;
}

#[allow(non_upper_case_globals)]
pub(super) static mut snd_soundfont: CvarC = CvarC::new(c"snd_soundfont", c"", 1); // CVAR_ARCHIVE

/// # Safety
/// Run on the host thread after cvar initialization without concurrent
/// access to the registration flag or the shared soundfont cvar.
pub(super) unsafe fn SF_RegisterCvar() {
    // Both synths can initialize in the same client.
    static mut REGISTERED: bool = false;
    // SAFETY: both synths register serially on the host.
    if !unsafe { REGISTERED } {
        // SAFETY: publish first to prevent duplicate registration on reentry.
        // The cvar has static storage throughout the engine's lifetime.
        unsafe {
            REGISTERED = true;
            Cvar_RegisterVariable(&raw mut snd_soundfont);
        }
    }
}

/// # Safety
/// `path` is a readable, terminated engine path for the duration of the call.
pub(super) unsafe fn SF_FileExists(path: *const c_char) -> c_int {
    const FS_ENT_FILE: c_int = 1;
    // SAFETY: Sys_FileType consumes the caller's C path synchronously.
    unsafe { (Sys_FileType(path) == FS_ENT_FILE) as c_int }
}

// Keep the engine's UTF-8/legacy Windows path handling. riff only needs
// absolute seeks; don't read an entire sample bank into memory to sniff it.
struct Font(*mut c_void);

impl Drop for Font {
    fn drop(&mut self) {
        // SAFETY: Font takes sole ownership of a successful Sys_fopen result.
        unsafe { fclose(self.0) };
    }
}

impl Read for Font {
    fn read(&mut self, buf: &mut [u8]) -> io::Result<usize> {
        // SAFETY: the file stays live and buf provides exactly len writable bytes.
        Ok(unsafe { fread(buf.as_mut_ptr().cast(), 1, buf.len(), self.0) })
    }
}

impl Seek for Font {
    fn seek(&mut self, pos: SeekFrom) -> io::Result<u64> {
        let SeekFrom::Start(pos) = pos else {
            return Err(io::ErrorKind::Unsupported.into());
        };
        let offset = c_long::try_from(pos).map_err(|_| io::ErrorKind::InvalidInput)?;
        // SAFETY: exclusive access to a live FILE and a representable SEEK_SET offset.
        if unsafe { fseek(self.0, offset, 0) } != 0 {
            return Err(io::Error::last_os_error());
        }
        Ok(pos)
    }
}

#[forbid(unsafe_code)]
mod discovery {
    use engine_rs::quakestore::{join, Path};
    use std::{ffi::CStr, io::{self, Read, Seek}};

    // libTiMidity would play Vorbis bytes as PCM. Either the INFO version or
    // a single flagged sample suffices, regardless of filename (uhexen2-d4e7).
    pub(super) fn compressed(file: &mut (impl Read + Seek)) -> io::Result<bool> {
        let root = riff::Chunk::read(file, 0)?;
        if root.id() != riff::RIFF_ID || root.len() < 4 || root.read_type(file)?.value != *b"sfbk" {
            return Ok(false);
        }
        // Keep even the final padded offset representable on 32-bit stdio.
        let end = 8 + u64::from(root.len().min(0x7fff_fff0));
        scan(file, b"sfbk", 12, end)
    }

    fn scan(file: &mut (impl Read + Seek), form: &[u8; 4], mut pos: u64, end: u64) -> io::Result<bool> {
        // Unlike an unconstrained child iterator, clamp each payload to its
        // parent. Never take a marker from a sibling or from outside the RIFF.
        while pos + 8 <= end {
            let chunk = riff::Chunk::read(file, pos)?;
            pos += 8;
            let size = u64::from(chunk.len()).min(end - pos);
            match (form, &chunk.id().value) {
                (b"sfbk", b"LIST") if size >= 4 => {
                    let kind = chunk.read_type(file)?.value;
                    if matches!(&kind, b"INFO" | b"pdta") && scan(file, &kind, pos + 4, pos + size)? {
                        return Ok(true);
                    }
                }
                (b"INFO", b"ifil") if size >= 4 => {
                    let mut major = [0; 2];
                    file.read_exact(&mut major)?;
                    if u16::from_le_bytes(major) >= 3 {
                        return Ok(true);
                    }
                }
                (b"pdta", b"shdr") => {
                    // sfSampleType occupies the last two bytes of each record.
                    let mut record = [0; 46];
                    for _ in 0..size / 46 {
                        file.read_exact(&mut record)?;
                        if record[44] & 0x10 != 0 {
                            return Ok(true);
                        }
                    }
                }
                _ => (),
            }
            pos += size + (size & 1);
        }
        Ok(false)
    }

    // Flatpak's /usr is the runtime, not the app. Prefer the shipped bank.
    const SYSTEM: &[&CStr] = &[
        c"/app/share/soundfonts/default.sf2",
        c"/app/share/soundfonts/FluidR3_GM.sf2",
        c"/app/share/sounds/sf2/FluidR3_GM.sf2",
        c"/usr/share/soundfonts/default.sf2",
        c"/usr/share/soundfonts/FluidR3_GM.sf2",
        c"/usr/share/soundfonts/FluidR3_GS.sf2",
        c"/usr/share/sounds/sf2/FluidR3_GM.sf2",
        c"/usr/share/sounds/sf2/FluidR3_GS.sf2",
        c"/usr/share/sounds/sf2/default-GM.sf2",
        c"/usr/share/sounds/sf2/TimGM6mb.sf2",
        c"/usr/share/sounds/sf3/FluidR3_GM.sf3",
        c"/usr/share/sounds/sf3/default-GM.sf3",
    ];

    pub(super) struct Search<'a> {
        pub(super) requested: &'a CStr,
        pub(super) exe: Option<&'a CStr>,
        pub(super) base: &'a CStr,
        pub(super) installed: Option<&'a str>,
        pub(super) allow_compressed: bool,
    }

    impl Search<'_> {
        pub(super) fn find<'a>(
            &'a self,
            scratch: &'a mut Path,
            is_file: impl Fn(&CStr) -> bool,
            mut print: impl FnMut(u32, &CStr, &CStr),
        ) -> Option<&'a CStr> {
            let mut usable = |path: &CStr, explicit: bool| {
                if !is_file(path) {
                    if explicit {
                        print(0, c"snd_soundfont '%s' not found\n", path);
                    }
                    return false;
                }
                if self.allow_compressed || !super::is_compressed(path) {
                    return true;
                }
                if explicit {
                    print(0, c"snd_soundfont '%s' is a compressed SF3, which this build's MIDI synth cannot decode; ignoring it\n", path);
                } else {
                    print(2, c"soundfont: skipping compressed SF3 '%s'\n", path);
                }
                false
            };
            if !self.requested.is_empty() && usable(self.requested, true) {
                return Some(self.requested);
            }

            const LOCAL: &[&[u8]] = &[
                b"/soundfont.sf2",
                b"/soundfont.sf3",
                b"/data1/soundfont.sf2",
                b"/data1/soundfont.sf3",
            ];
            let portable = self.exe.into_iter().flat_map(|dir| {
                LOCAL[..2].iter().map(move |name| [dir.to_bytes(), *name])
            });
            let game = LOCAL.iter().map(|name| [self.base.to_bytes(), *name]);
            let installed = self.installed.map(|path| [b"".as_slice(), path.as_bytes()]);
            for parts in portable.chain(game).chain(installed) {
                if join(scratch, &parts) && usable(super::path_string(scratch), false) {
                    // Only lend scratch to the caller once candidate writes end.
                    return Some(super::path_string(scratch));
                }
            }
            SYSTEM.iter().copied().find(|path| usable(path, false))
        }
    }
}

use discovery::{compressed, Search};

fn path_string(path: &Path) -> &CStr {
    // SAFETY: c_char and u8 have identical size, alignment and valid bits.
    // Bound the terminator search by the array, retaining its borrow.
    let bytes = unsafe { std::slice::from_raw_parts(path.as_ptr().cast(), path.len()) };
    CStr::from_bytes_until_nul(bytes).expect("joined path is terminated")
}

fn is_compressed(path: &CStr) -> bool {
    // SAFETY: the borrowed candidate is terminated and lives through the probe.
    unsafe { SF_IsCompressed(path.as_ptr()) != 0 }
}

/// # Safety
/// The input must remain a readable, terminated engine path while probed.
pub(super) unsafe fn SF_IsCompressed(path: *const c_char) -> c_int {
    // SAFETY: path and mode are terminated; Font owns the resulting FILE.
    let file = unsafe { Sys_fopen(path, c"rb".as_ptr()) };
    (!file.is_null() && compressed(&mut Font(file)).unwrap_or(false)) as c_int
}

/// # Safety
/// Search on the host after cvar and filesystem initialization, without
/// reentry or changes to the paths. Consume the returned path before the
/// next search, cvar update, or filesystem shutdown.
pub(super) unsafe fn SF_FindSoundFont(allow_compressed: c_int) -> *const c_char {
    static mut PATH: Path = [0; PATH_MAX];
    // SAFETY: the host keeps the registered cvar and directory strings live
    // during this search. The executable directory alone may be absent.
    let requested = unsafe { CStr::from_ptr(snd_soundfont.string) };
    // SAFETY: the initialized system returns a borrowed C path or null.
    let exe = unsafe { Sys_GetExeDir() };
    let search = Search {
        requested,
        exe: (!exe.is_null()).then(|| {
            // SAFETY: the directory is non-null, terminated, and stable here.
            unsafe { CStr::from_ptr(exe) }
        }),
        // -basedir moves the data, not host_parms->basedir (launch cwd).
        // SAFETY: the initialized VFS exposes its live, terminated base path.
        base: unsafe { CStr::from_ptr(FS_GetBasedir()) },
        installed: option_env!("SOUNDFONT_PATH"),
        allow_compressed: allow_compressed != 0,
    };
    // SAFETY: no concurrent search or outstanding user of the previous path.
    let scratch = unsafe { &mut *(&raw mut PATH) };
    search.find(
        scratch,
        |path| {
            // SAFETY: the candidate C string lives through the file query.
            unsafe { SF_FileExists(path.as_ptr()) != 0 }
        },
        |flags, fmt, path| {
            // SAFETY: discovery emits static formats with one %s and a live path.
            unsafe { CON_Printf(flags, fmt.as_ptr(), path.as_ptr()) }
        },
    )
    .map_or(ptr::null(), CStr::as_ptr)
}

#[cfg(test)]
mod tests {
    use super::*;
    use riff::{ChunkContents::*, ChunkId};
    use std::{ffi::CString, fs, io::Cursor};

    fn bank(major: u8, sample_type: u8) -> Vec<u8> {
        let id = |value| ChunkId { value };
        let mut samples = vec![0; 92];
        samples[44] = 1;
        samples[90] = sample_type;
        let root = Children(
            riff::RIFF_ID,
            id(*b"sfbk"),
            vec![
                Children(riff::LIST_ID, id(*b"INFO"), vec![
                    Data(id(*b"INAM"), vec![0]),
                    Data(id(*b"ifil"), vec![major, 0, 3, 0]),
                ]),
                Children(riff::LIST_ID, id(*b"sdta"), vec![
                    Data(id(*b"ifil"), vec![3, 0, 0, 0]),
                ]),
                Children(riff::LIST_ID, id(*b"pdta"), vec![Data(id(*b"shdr"), samples)]),
            ],
        );
        let mut file = Cursor::new(Vec::new());
        root.write(&mut file).unwrap();
        file.into_inner()
    }

    fn sniff(bytes: &[u8]) -> bool {
        compressed(&mut Cursor::new(bytes)).unwrap_or(false)
    }

    #[test]
    fn version_and_vorbis_bit_are_independent() {
        assert!(!sniff(&bank(2, 1))); // 2.3, not 3; ignore ifil in sdta
        assert!(sniff(&bank(3, 1)));
        assert!(sniff(&bank(2, 0x11))); // only the second sample is compressed
    }

    #[test]
    fn malformed_chunks_cannot_borrow_a_marker_from_outside_the_parent() {
        let mut bytes = bank(2, 0x11);
        for n in 0..bytes.len() {
            assert!(!sniff(&bytes[..n]));
        }
        let shdr = bytes.len() - 92;
        bytes[shdr - 4..shdr].fill(0xff);
        assert!(sniff(&bytes)); // overclaimed shdr, but the marker fits
        bytes[shdr - 16..shdr - 12].copy_from_slice(&(12u32 + 91).to_le_bytes());
        assert!(!sniff(&bytes)); // the last byte is now padding outside pdta
        bytes[shdr - 16..shdr - 12].fill(0xff);
        bytes[4..8].copy_from_slice(&u32::MAX.to_le_bytes());
        assert!(sniff(&bytes));
        bytes[4..8].copy_from_slice(&3u32.to_le_bytes());
        assert!(!sniff(&bytes));
    }

    #[test]
    fn renamed_sf3_falls_through_to_a_playable_utf8_path() {
        let dir = std::env::temp_dir().join(format!("hexenwail-音-{}", std::process::id()));
        fs::create_dir(&dir).unwrap();
        let base = CString::new(dir.to_str().unwrap()).unwrap();
        let requested = CString::new(format!("{}/custom.sf2", dir.display())).unwrap();
        fs::write(dir.join("custom.sf2"), bank(2, 0x11)).unwrap();
        fs::write(dir.join("soundfont.sf2"), bank(3, 1)).unwrap();
        fs::write(dir.join("soundfont.sf3"), bank(2, 1)).unwrap();
        let mut search = Search {
            requested: &requested,
            exe: None,
            base: &base,
            installed: None,
            allow_compressed: false,
        };
        let mut path = [0; PATH_MAX];
        let mut warnings = Vec::new();
        let exists = |p: &CStr| std::path::Path::new(p.to_str().unwrap()).is_file();
        let found = search.find(&mut path, exists, |flag, _, _| warnings.push(flag));
        assert_eq!(found.unwrap().to_str().unwrap(), format!("{}/soundfont.sf3", dir.display()));
        assert_eq!(warnings, [0, 2]);
        search.allow_compressed = true;
        assert_eq!(search.find(&mut path, exists, |_, _, _| unreachable!()), Some(requested.as_c_str()));
        fs::remove_dir_all(dir).unwrap();
    }

    #[test]
    fn portable_game_install_and_web_fallback_order() {
        let search = Search {
            requested: c"",
            exe: Some(c"exe"),
            base: c"game",
            installed: Some("nix/font.sf2"),
            allow_compressed: true,
        };
        let paths = [
            c"exe/soundfont.sf3",
            c"game/soundfont.sf2",
            c"game/data1/soundfont.sf2",
            c"nix/font.sf2",
            c"/app/share/soundfonts/default.sf2",
            c"/usr/share/sounds/sf2/TimGM6mb.sf2",
        ];
        for start in 0..=paths.len() {
            let available = &paths[start..];
            let mut path = [0; PATH_MAX];
            let found = search.find(&mut path, |p| available.contains(&p), |_, _, _| unreachable!());
            assert_eq!(found, available.first().copied());
        }
    }
}
