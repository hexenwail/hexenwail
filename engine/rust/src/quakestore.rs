// SPDX-License-Identifier: GPL-2.0-or-later
//
// Finding Quake where a store installed it: Steam, GOG and the Epic Games
// Store (#1186), for the Quake modes' unset `quake_path` (quakefs.rs).
//
// Copyright (C) 1996-2001 Id Software, Inc.
// Copyright (C) 2002-2005 John Fitzgibbons and others
// Copyright (C) 2002-2009 John Fitzgibbons and others
// Copyright (C) 2007-2008 Kristian Duske
// Copyright (C) 2010-2014 QuakeSpasm developers
// Copyright (C) 2022 A. Drexler
// Copyright (C) 2026 Hexenwail contributors.
//
// Adapted from Ironwail, https://github.com/andrei-drexler/ironwail, at
// d5979e289c788f24df5ede727a41386c864ca731:
//
//   Quake/steam.c         VDB_ParseString, VDB_ParseEntry, VDB_Parse,
//                         VDB_OnLibFolderProperty, ACF_OnManifestProperty,
//                         Steam_IsValidPath, Steam_FindGame,
//                         Steam_ResolvePath and EGS_FindGame
//   Quake/steam.h         QUAKE_STEAM_APPID and the QUAKE_EGS_* ids
//   Quake/sys_sdl_unix.c  Sys_GetSteamDir and Unix home lookup
//   Quake/sys_sdl_win.c   Sys_GetRegistryString, Steam, GOG and Epic roots
//   Quake/common.c        COM_InitBaseDir's store order: Steam, then GOG,
//                         then Epic, within the original and the rerelease;
//                         its choice when both are found (-prefremaster,
//                         -remaster, -remastered, -preforiginal, -original)
//   Quake/steam.c         ChooseQuakeFlavor's question, Remastered first
//
// steam.c and steam.h are kept verbatim as original_steam.c and
// original_steam.h in engine/rust/quakestore/tests/; tools/test_quake_store.py
// runs that VDF parser against this one and reads the ids from that header.
//
// Where this differs from Ironwail, and why:
//
// - It only finds folders.  Ironwail makes the store's install its basedir;
//   here a store is one more place an unset quake_path looks, after Quake's
//   id1 in the Hexen II folder, and the first candidate whose PAK0.PAK is
//   Quake's (pak_quake) is used.
// - When an original and a rerelease are both found, `pick` takes the
//   flavour asked for.  Ironwail asks at every launch with a message box
//   (ChooseQuakeFlavor) unless a switch names one; here Mods > Quake asks
//   once and quakepath.cfg keeps the answer (quake_flavor), the same
//   switches still win, and nothing asked for yet means the original, so
//   an existing setup keeps what it found before #1191.  Which pak0 is
//   which is read from the pak (PAK_RERELEASE), not from which folder
//   holds it, so the Hexen II folder's id1 takes part too.
// - Every valid Steam folder is tried, not only the first: native and
//   Flatpak Steam can both exist, with Quake in either.
// - A Steam manifest with no installdir is a miss.  Ironwail's
//   Steam_FindGame takes strlen of the NULL it leaves.
// - JSON is read by a small scanner here, not Ironwail's json.c.  It reads
//   the same fields, takes the first member of each name as JSON_Find does,
//   and ignores a file that is not a whole JSON document, as JSON_Parse's
//   NULL does.
// - No Steam API, achievements or Nightdive user folder: install detection
//   only.

#![deny(unsafe_op_in_unsafe_fn)]

use core::ffi::{c_char, c_int, c_long, c_void, CStr};

/// `MAX_OSPATH` from common/q_stdinc.h, which is the C library's PATH_MAX:
/// 4096 on glibc and emscripten's musl, 260 on mingw-w64, 1024 on Apple
/// and the BSDs. The standalone store fixture also needs this size for
/// sys.h's `fsfind_t` when compiled without the filesystem module.
#[cfg(windows)]
pub const PATH_MAX: usize = 260;
#[cfg(any(target_vendor = "apple", target_os = "freebsd", target_os = "netbsd",
          target_os = "openbsd", target_os = "dragonfly"))]
pub const PATH_MAX: usize = 1024;
#[cfg(not(any(windows, target_vendor = "apple", target_os = "freebsd", target_os = "netbsd",
              target_os = "openbsd", target_os = "dragonfly")))]
pub const PATH_MAX: usize = 4096;
pub type Path = [c_char; PATH_MAX];

/// steam.h `QUAKE_STEAM_APPID`, as the text the VDF files hold.
const QUAKE_STEAM_APPID: &[u8] = b"2310";
/// steam.h `QUAKE_EGS_NAMESPACE`, `QUAKE_EGS_ITEM_ID`, `QUAKE_EGS_APP_NAME`.
const QUAKE_EGS_NAMESPACE: &[u8] = b"f57987ad149c43b3a7a66a7f10828f92";
const QUAKE_EGS_ITEM_ID: &[u8] = b"19e3c0be6d6c4d4b84b1bc2248f94b43";
const QUAKE_EGS_APP_NAME: &[u8] = b"18161d3ef68e4166968036626d173f25";

/// sys_sdl_unix.c Sys_GetSteamDir: where Steam lives under the home folder,
/// native first, then Flatpak.
const STEAM_HOME_DIRS: [&[u8]; 4] = [
    b"/.steam/steam",
    b"/.local/share/Steam",
    b"/.var/app/com.valvesoftware.Steam/.steam/steam",
    b"/.var/app/com.valvesoftware.Steam/.local/share/Steam",
];

/// Where a Quake PAK was found: `FS_QUAKE_FROM_*` in quakefs.h.
pub const FROM_NONE: c_int = 0;
pub const FROM_PATH: c_int = 1;
pub const FROM_BASEDIR: c_int = 2;
pub const FROM_STEAM: c_int = 3;
pub const FROM_STEAM_RERELEASE: c_int = 4;
pub const FROM_GOG: c_int = 5;
pub const FROM_GOG_ENHANCED: c_int = 6;
pub const FROM_EPIC: c_int = 7;

/// Which places an unset quake_path searches; quakefs.rs narrows this from
/// the command line (-steam, -nogog and the rest).
pub const SEARCH_BASEDIR: u32 = 1;
pub const SEARCH_STEAM: u32 = 2;
pub const SEARCH_GOG: u32 = 4;
pub const SEARCH_EPIC: u32 = 8;
pub const SEARCH_ALL: u32 = SEARCH_BASEDIR | SEARCH_STEAM | SEARCH_GOG | SEARCH_EPIC;

/// Which flavour `pick` prefers when an original and a rerelease are both
/// found: Ironwail's quakeflavor_t, plus not asked yet, which keeps the
/// original.  `FS_QUAKE_FLAVOR_*` in quakefs.h.
pub const FLAVOR_ASK: c_int = 0;
pub const FLAVOR_ORIGINAL: c_int = 1;
pub const FLAVOR_REMASTERED: c_int = 2;

/// What `pick` saw among the candidates, `FS_QUAKE_FOUND_*` in quakefs.h:
/// both bits is when Ironwail asks.
pub const FOUND_ORIGINAL: u32 = 1;
pub const FOUND_RERELEASE: u32 = 2;

/// The most candidates `candidates` makes: id1 and ID1 in the Hexen II
/// folder, Steam's original and rerelease, GOG's two, Epic's one.
pub const MAX_CANDIDATES: usize = 8;

/// `FS_ENT_*` from quakefs.h.
const FS_ENT_FILE: c_int = 1 << 0;
const FS_ENT_DIRECTORY: c_int = 1 << 1;

/// `MAX_FILES_IN_PACK` and `PAK_PATH_LENGTH`, as fs_load_pack_file uses them.
const MAX_FILES_IN_PACK: i64 = 2048;
const PAK_PATH_LENGTH: usize = 56;
const PAK_ENTRY: usize = 64;

/// The largest store file read: Steam's library list grows with every app
/// installed, but nothing it holds comes near this.
const MAX_STORE_FILE: c_long = 16 << 20;

const SEEK_SET: c_int = 0;
const SEEK_END: c_int = 2;


#[cfg(feature = "sys_win")]
use crate::sys_win::{Sys_FileType, Sys_FindClose, Sys_FindFirstFile, Sys_FindNextFile};
#[cfg(not(feature = "sys_win"))]
extern "C" {
    fn Sys_FileType(path: *const c_char) -> c_int;
    fn Sys_FindClose(ctx: *mut FindC);
    fn Sys_FindFirstFile(ctx: *mut FindC, path: *const c_char, pattern: *const c_char) -> *const c_char;
    fn Sys_FindNextFile(ctx: *mut FindC) -> *const c_char;
}

extern "C" {
    // On Windows, Sys_fopen converts the UTF-8 path for the wide CRT (#647).
    #[cfg_attr(windows, link_name = "Sys_fopen")]
    fn fopen(path: *const c_char, mode: *const c_char) -> *mut c_void;
    fn fclose(f: *mut c_void) -> c_int;
    fn fread(ptr: *mut c_void, size: usize, n: usize, f: *mut c_void) -> usize;
    fn fseek(f: *mut c_void, off: c_long, whence: c_int) -> c_int;
    fn ftell(f: *mut c_void) -> c_long;
    fn malloc(size: usize) -> *mut c_void;
    fn free(ptr: *mut c_void);
}

#[cfg(feature = "quakefs")]
use crate::quakefs::FSFindC as FindC;
#[cfg(not(feature = "quakefs"))]
/// sys.h's `fsfind_t`: `name` is MAX_OSPATH, which is PATH_MAX above.
#[repr(C)]
pub(crate) struct FindC {
    priv_: *mut c_void,
    name: [c_char; PATH_MAX],
}

//============================================================================
// paths
//============================================================================

/// The bytes of a NUL-terminated path buffer.
pub fn path_bytes(p: &Path) -> &[u8] {
    let n = p.iter().position(|&c| c == 0).unwrap_or(PATH_MAX);
    // SAFETY: c_char and u8 have the same size and alignment.
    unsafe { core::slice::from_raw_parts(p.as_ptr().cast::<u8>(), n) }
}

// Path can be constructed by the standalone store fixture too. Do not pass
// a buffer lacking a terminator to the OS, even when every byte is nonzero.
fn path_cstr(path: &Path) -> Option<&CStr> {
    // SAFETY: every initialized c_char is also a byte, with identical alignment.
    let bytes = unsafe { core::slice::from_raw_parts(path.as_ptr().cast(), PATH_MAX) };
    CStr::from_bytes_until_nul(bytes).ok()
}

fn file_type(path: &Path) -> c_int {
    let Some(path) = path_cstr(path) else { return 0 };
    // SAFETY: the borrowed path is terminated and valid for the query.
    unsafe { Sys_FileType(path.as_ptr()) }
}

pub use records::*;

//============================================================================
// files
//============================================================================

/// A whole file in malloc'd memory, with a NUL after it, as
/// COM_LoadMallocFile_TextMode_OSPath returns one.
struct FileBuf {
    ptr: *mut u8,
    len: usize,
}

impl FileBuf {
    fn bytes(&self) -> &[u8] {
        // SAFETY: read_file allocated len + 1 bytes and filled them.
        unsafe { core::slice::from_raw_parts(self.ptr, self.len + 1) }
    }
    fn bytes_mut(&mut self) -> &mut [u8] {
        // SAFETY: as bytes(), and the buffer is this value's alone.
        unsafe { core::slice::from_raw_parts_mut(self.ptr, self.len + 1) }
    }
}

impl Drop for FileBuf {
    fn drop(&mut self) {
        // SAFETY: from malloc in read_file, freed once.
        unsafe { free(self.ptr.cast::<c_void>()) }
    }
}

/// # Safety
/// `f` must be a live, exclusively used FILE.
unsafe fn file_size(f: *mut c_void) -> c_long {
    // SAFETY: seek, tell and rewind the same open file.
    if unsafe { fseek(f, 0, SEEK_END) } != 0 {
        return -1;
    }
    // SAFETY: the stream remains open after a successful seek.
    let size = unsafe { ftell(f) };
    // SAFETY: no alias has changed or closed the stream.
    if size < 0 || unsafe { fseek(f, 0, SEEK_SET) } != 0 {
        return -1;
    }
    size
}

fn read_file(path: &Path) -> Option<FileBuf> {
    let path = path_cstr(path)?;
    // SAFETY: both strings are terminated and valid for fopen.
    let f = unsafe { fopen(path.as_ptr(), c"rb".as_ptr()) };
    if f.is_null() {
        return None;
    }
    // SAFETY: f is the newly opened stream, used here exclusively.
    let size = unsafe { file_size(f) };
    if !(0..=MAX_STORE_FILE).contains(&size) {
        // SAFETY: this branch ends ownership of the stream.
        unsafe { fclose(f) };
        return None;
    }
    let len = size as usize;
    // SAFETY: the size limit leaves room for one extra terminator byte.
    let ptr = unsafe { malloc(len + 1) }.cast::<u8>();
    if ptr.is_null() {
        // SAFETY: this branch ends ownership of the stream.
        unsafe { fclose(f) };
        return None;
    }
    // SAFETY: ptr has len writable bytes, and f is closed once after reading.
    let got = unsafe {
        let got = fread(ptr.cast::<c_void>(), 1, len, f);
        fclose(f);
        got
    };
    if got != len {
        // SAFETY: discard our incomplete allocation before publishing it.
        unsafe { free(ptr.cast::<c_void>()) };
        return None;
    }
    // SAFETY: len is the reserved byte after the fully initialized payload.
    unsafe { *ptr.add(len) = 0 };
    Some(FileBuf { ptr, len })
}

/// pak_quake's answers, worst first, so pick can rank by them.
pub const PAK_NOT_QUAKE: c_int = 0;
/// The 2021 rerelease's pak0: Quake's, ranked after the original unless
/// FLAVOR_REMASTERED asks for it (`rank`).
pub const PAK_RERELEASE: c_int = 1;
/// id's original pak0, shareware or registered.
pub const PAK_ORIGINAL: c_int = 2;

/// Is `path` Quake's PAK0.PAK, by the test FS_QuakeProbe makes: a pack that
/// fs_load_pack_file would take, holding maps/e1m1.bsp, gfx/palette.lmp
/// and progs.dat inside the file.  PAK_RERELEASE when it also holds
/// maps/e2m1.bsp, which only the rerelease's pak0 does, as fs_quake_load
/// tells them apart.  A read, not a mount: nothing is allocated from the
/// zone and gameflags is not touched, so the search can try every
/// candidate.
///
/// # Safety
/// `path` must point to a readable C string for this call.
pub unsafe fn pak_quake(path: *const c_char) -> c_int {
    // SAFETY: path is caller-provided and the mode is a literal.
    let f = unsafe { fopen(path, c"rb".as_ptr()) };
    if f.is_null() {
        return PAK_NOT_QUAKE;
    }
    // SAFETY: we have exclusive use of this stream up to its close.
    let kind = unsafe { pak_kind(f) };
    // SAFETY: pak_kind borrows the stream and never closes it.
    unsafe { fclose(f) };
    kind
}

fn probe(path: &Path) -> c_int {
    let Some(path) = path_cstr(path) else { return PAK_NOT_QUAKE };
    // SAFETY: path is terminated and borrowed for the duration of the probe.
    unsafe { pak_quake(path.as_ptr()) }
}

/// # Safety
/// `f` is a live, exclusively borrowed binary stream.
unsafe fn pak_kind(f: *mut c_void) -> c_int {
    // SAFETY: only this probe uses the stream.
    let size = unsafe { file_size(f) } as i64;
    let mut header = [0u8; 12];
    // SAFETY: the header has space for 12 bytes from the rewound stream.
    if size <= 0 || unsafe { fread(header.as_mut_ptr().cast(), 1, 12, f) } != 12 {
        return PAK_NOT_QUAKE;
    }
    let Some((dirofs, dirlen)) = pak::directory(&header, size) else {
        return PAK_NOT_QUAKE;
    };
    // SAFETY: directory() bounds the allocation by MAX_FILES_IN_PACK entries.
    let dir = unsafe { malloc(dirlen) }.cast::<u8>();
    if dir.is_null() {
        return PAK_NOT_QUAKE;
    }
    // SAFETY: seek in the same stream, then initialize at most dirlen bytes.
    let ok = unsafe {
        fseek(f, dirofs, SEEK_SET) == 0 && fread(dir.cast(), 1, dirlen, f) == dirlen
    };
    let kind = if ok {
        // SAFETY: the complete directory was read and remains live through kind.
        let entries = unsafe { core::slice::from_raw_parts(dir, dirlen) };
        pak::kind(entries, size)
    } else {
        PAK_NOT_QUAKE
    };
    // SAFETY: the directory borrow has ended and we own the allocation.
    unsafe { free(dir.cast()) };
    kind
}

mod pak {
    #![forbid(unsafe_code)]

    use super::*;

    #[inline]
    fn le32(b: &[u8]) -> i64 {
        i32::from_le_bytes([b[0], b[1], b[2], b[3]]) as i64
    }

    pub(super) fn directory(header: &[u8; 12], size: i64) -> Option<(c_long, usize)> {
        if &header[..4] != b"PACK" {
            return None;
        }
        let (dirofs, dirlen) = (le32(&header[4..]), le32(&header[8..]));
        if dirofs < 0
            || dirlen <= 0
            || dirlen % PAK_ENTRY as i64 != 0
            || dirlen > MAX_FILES_IN_PACK * PAK_ENTRY as i64
            || dirofs + dirlen > size
        {
            return None;
        }
        Some((dirofs as c_long, dirlen as usize))
    }

    pub(super) fn kind(entries: &[u8], size: i64) -> c_int {
        let mut seen = 0u8;
        for e in entries.chunks_exact(PAK_ENTRY) {
            let name = &e[..PAK_PATH_LENGTH];
            let name = &name[..name.iter().position(|&c| c == 0).unwrap_or(PAK_PATH_LENGTH)];
            let (pos, len) = (le32(&e[56..]), le32(&e[60..]));
            if pos < 0 || len < 0 || pos + len > size {
                continue;
            }
            seen |= match name {
                b"maps/e1m1.bsp" => 1,
                b"gfx/palette.lmp" => 2,
                b"progs.dat" => 4,
                b"maps/e2m1.bsp" => 8,
                _ => 0,
            };
        }
        match seen {
            7 => PAK_ORIGINAL,
            15 => PAK_RERELEASE,
            _ => PAK_NOT_QUAKE,
        }
    }
}

/// The names Quake's PAK0.PAK goes by inside a folder: the folder may be
/// id1 itself or the install above it, and Steam's original Quake spells
/// its folder Id1 (Ironwail's ChooseQuakeFlavor FIXME).
const PAK0_NAMES: [&[u8]; 8] = [
    b"PAK0.PAK",
    b"pak0.pak",
    b"id1/PAK0.PAK",
    b"id1/pak0.pak",
    b"ID1/PAK0.PAK",
    b"ID1/pak0.pak",
    b"Id1/PAK0.PAK",
    b"Id1/pak0.pak",
];

/// The first PAK0_NAMES file in `dir`, into `out`.
///
/// # Safety
/// `dir` must be a readable C string disjoint from `out`.
pub unsafe fn find_pak0(dir: *const c_char, out: &mut Path) -> bool {
    // SAFETY: the caller supplies a live, non-aliasing C string.
    let dir = unsafe { CStr::from_ptr(dir) };
    records::first_pak(dir.to_bytes(), out)
}

// The find API reuses its name buffer. Finish each visit before advancing
// and close even an empty search, as on the C side.
fn visit_manifests(dir: &Path, mut visit: impl FnMut(&[u8]) -> bool) -> bool {
    let Some(dir) = path_cstr(dir) else { return false };
    let mut find = FindC { priv_: core::ptr::null_mut(), name: [0; PATH_MAX] };
    // SAFETY: find has the platform fsfind_t layout; both paths are terminated.
    let mut name = unsafe {
        Sys_FindFirstFile((&raw mut find).cast(), dir.as_ptr(), c"*.item".as_ptr())
    };
    let mut found = false;
    while !name.is_null() {
        // SAFETY: this result lives until the next advance or close.
        let current = unsafe { CStr::from_ptr(name) };
        if visit(current.to_bytes()) {
            found = true;
            break;
        }
        // SAFETY: the visitor cannot retain current or access the find state.
        name = unsafe { Sys_FindNextFile((&raw mut find).cast()) };
    }
    // SAFETY: this search is closed exactly once on either exit.
    unsafe { Sys_FindClose((&raw mut find).cast()) };
    found
}

mod records {
    #![forbid(unsafe_code)]

    use super::*;

    /// `parts` joined into `out`, NUL-terminated.  False, and `out` emptied,
    /// when it would not fit: a truncated path names some other file.
    pub fn join(out: &mut Path, parts: &[&[u8]]) -> bool {
        let mut n = 0;
        for part in parts {
            if n + part.len() >= PATH_MAX {
                out[0] = 0;
                return false;
            }
            for &b in *part {
                out[n] = b as c_char;
                n += 1;
            }
        }
        out[n] = 0;
        true
    }

    pub(super) fn first_pak(dir: &[u8], out: &mut Path) -> bool {
        for name in PAK0_NAMES {
            if join(out, &[dir, b"/", name]) && file_type(out) == FS_ENT_FILE {
                return true;
            }
        }
        false
    }

    //============================================================================
    // VDF, Valve's KeyValues text (steam.c VDB_*)
    //============================================================================

    /// A string inside the buffer being parsed, by its byte range.
    pub type Span = (usize, usize);

    /// q_isspace: the C locale's isspace.
    #[inline]
    fn is_space(c: u8) -> bool {
        matches!(c, b' ' | b'\t' | b'\n' | b'\r' | 0x0b | 0x0c)
    }

    /// VDB_Parse's state.  `path` is vdbcontext_t's, the names of the nodes
    /// the parser is inside.  The buffer is read as C reads a string: a NUL,
    /// or its end, stops it.
    struct Vdb<'a, 'f> {
        buf: &'a mut [u8],
        pos: usize,
        depth: usize,
        path: [Span; 256],
        callback: &'f mut dyn FnMut(&[u8], &[Span], Span, Span),
    }

    impl Vdb<'_, '_> {
        #[inline]
        fn at(&self, i: usize) -> u8 {
            if i < self.buf.len() {
                self.buf[i]
            } else {
                0
            }
        }

        fn skip_space(&mut self) {
            while is_space(self.at(self.pos)) {
                self.pos += 1;
            }
        }

        /// VDB_ParseString: a quoted string, unescaped in place.
        fn parse_string(&mut self) -> Option<Span> {
            self.skip_space();
            if self.at(self.pos) != b'"' {
                return None;
            }
            self.pos += 1;
            let start = self.pos;
            let mut write = self.pos;
            loop {
                let c = self.at(self.pos);
                if c == 0 {
                    return None;
                }
                if c == b'\\' {
                    self.pos += 1;
                    let e = match self.at(self.pos) {
                        b'\'' => b'\'',
                        b'"' => b'"',
                        b'?' => b'?',
                        b'\\' => b'\\',
                        b'a' => 0x07,
                        b'b' => 0x08,
                        b'f' => 0x0c,
                        b'n' => b'\n',
                        b'r' => b'\r',
                        b't' => b'\t',
                        b'v' => 0x0b,
                        _ => return None,
                    };
                    self.buf[write] = e;
                    write += 1;
                    self.pos += 1;
                    continue;
                }
                if c == b'"' {
                    self.pos += 1;
                    self.buf[write] = 0;
                    return Some((start, write));
                }
                self.buf[write] = c;
                write += 1;
                self.pos += 1;
            }
        }

        /// VDB_ParseEntry: a key and value, or a named node of entries.
        fn parse_entry(&mut self) -> bool {
            self.skip_space();
            if self.at(self.pos) == 0 {
                return true;
            }
            let Some(name) = self.parse_string() else {
                return false;
            };
            self.skip_space();

            if self.at(self.pos) == b'"' {
                let Some(value) = self.parse_string() else {
                    return false;
                };
                (self.callback)(&*self.buf, &self.path[..self.depth], name, value);
                return true;
            }

            if self.at(self.pos) == b'{' {
                self.pos += 1;
                if self.depth == self.path.len() {
                    return false;
                }
                self.path[self.depth] = name;
                self.depth += 1;

                while self.at(self.pos) != 0 {
                    self.skip_space();
                    if self.at(self.pos) == b'}' {
                        self.pos += 1;
                        self.depth -= 1;
                        break;
                    }
                    if self.at(self.pos) == b'"' {
                        if !self.parse_entry() {
                            return false;
                        }
                        continue;
                    }
                    if self.at(self.pos) != 0 {
                        return false;
                    }
                }
                return true;
            }

            false
        }
    }

    /// VDB_Parse: every key and value in `buf`, in order, to `callback` with
    /// the buffer, the names of the enclosing nodes, the key and the value.
    /// False on a syntax error, after reporting the pairs before it.
    pub fn vdb_parse(buf: &mut [u8], callback: &mut dyn FnMut(&[u8], &[Span], Span, Span)) -> bool {
        let mut vdb = Vdb { buf, pos: 0, depth: 0, path: [(0, 0); 256], callback };
        while vdb.at(vdb.pos) != 0 {
            if !vdb.parse_entry() {
                return false;
            }
        }
        true
    }

    /// sscanf (s, "%d", &idx) == 1.
    fn scans_int(s: &[u8]) -> bool {
        let mut i = 0;
        while i < s.len() && is_space(s[i]) {
            i += 1;
        }
        if i < s.len() && (s[i] == b'+' || s[i] == b'-') {
            i += 1;
        }
        i < s.len() && s[i].is_ascii_digit()
    }

    /// VDB_OnLibFolderProperty over a whole libraryfolders.vdf: the path of
    /// the library whose "apps" lists `appid`.
    pub fn vdf_library_for(buf: &mut [u8], appid: &[u8]) -> Option<Span> {
        let mut current: Option<Span> = None;
        let mut result: Option<Span> = None;
        let ok = vdb_parse(buf, &mut |b: &[u8], path: &[Span], key: Span, value: Span| {
            let s = |r: Span| &b[r.0..r.1];
            if path.len() >= 2 && s(path[0]) == b"libraryfolders" && scans_int(s(path[1])) {
                if path.len() == 2 {
                    if s(key) == b"path" {
                        current = Some(value);
                    }
                } else if path.len() == 3 && s(key) == appid && s(path[2]) == b"apps" {
                    result = current;
                }
            }
        });
        if ok {
            result
        } else {
            None
        }
    }

    /// ACF_OnManifestProperty over a whole appmanifest_<appid>.acf: its
    /// installdir, the folder under steamapps/common.
    pub fn acf_install_dir(buf: &mut [u8]) -> Option<Span> {
        let mut result: Option<Span> = None;
        let ok = vdb_parse(buf, &mut |b: &[u8], path: &[Span], key: Span, value: Span| {
            if path.len() == 1 && &b[key.0..key.1] == b"installdir" && &b[path[0].0..path[0].1] == b"AppState" {
                result = Some(value);
            }
        });
        if ok {
            result
        } else {
            None
        }
    }

    //============================================================================
    // Steam (Steam_IsValidPath, Steam_FindGame, Steam_ResolvePath)
    //============================================================================

    /// Steam_FindGame then Steam_ResolvePath for the Steam install at
    /// `steam_dir`: `<library>/steamapps/common/<installdir>`.  Steam_IsValidPath
    /// is the read of config/libraryfolders.vdf failing.
    fn steam_find_game(steam_dir: &[u8], appid: &[u8], out: &mut Path) -> bool {
        let mut path = [0 as c_char; PATH_MAX];
        if !join(&mut path, &[steam_dir, b"/config/libraryfolders.vdf"])
            || file_type(&path) != FS_ENT_FILE
        {
            return false;
        }
        let Some(mut cfg) = read_file(&path) else {
            return false;
        };
        let Some(lib) = vdf_library_for(cfg.bytes_mut(), appid) else {
            return false;
        };
        let library = &cfg.bytes()[lib.0..lib.1];
        if !join(&mut path, &[library, b"/steamapps/appmanifest_", appid, b".acf"]) {
            return false;
        }
        let Some(mut manifest) = read_file(&path) else {
            return false;
        };
        let Some(sub) = acf_install_dir(manifest.bytes_mut()) else {
            return false;
        };
        let subdir = &manifest.bytes()[sub.0..sub.1];
        join(out, &[library, b"/steamapps/common/", subdir])
    }

    /// Quake's Steam install, from the first Steam folder that has one: the
    /// registry's on Windows, the home folder's four elsewhere.
    fn steam_find_quake(roots: &Roots, out: &mut Path) -> bool {
        if roots.steam[0] != 0 && steam_find_game(path_bytes(&roots.steam), QUAKE_STEAM_APPID, out) {
            return true;
        }
        if roots.home[0] != 0 {
            let home = path_bytes(&roots.home);
            let mut dir = [0 as c_char; PATH_MAX];
            for sub in STEAM_HOME_DIRS {
                if join(&mut dir, &[home, sub]) && steam_find_game(path_bytes(&dir), QUAKE_STEAM_APPID, out) {
                    return true;
                }
            }
        }
        false
    }

    //============================================================================
    // JSON, for the Epic Games Store's files
    //============================================================================

    /// Deepest nesting skip_value follows; the files read here use three.
    const JSON_MAX_DEPTH: usize = 64;

    fn json_ws(b: &[u8], mut i: usize) -> usize {
        while i < b.len() && matches!(b[i], b' ' | b'\t' | b'\n' | b'\r') {
            i += 1;
        }
        i
    }

    fn hex4(b: &[u8], i: usize) -> Option<u32> {
        let mut v = 0;
        for k in 0..4 {
            let d = (*b.get(i + k)? as char).to_digit(16)?;
            v = v * 16 + d;
        }
        Some(v)
    }

    /// Append `c` to a decoded string; None when `out` is full.
    fn json_put(out: &mut Option<&mut [u8]>, n: &mut usize, c: &[u8]) -> Option<()> {
        if let Some(o) = out.as_deref_mut() {
            o.get_mut(*n..*n + c.len())?.copy_from_slice(c);
        }
        *n += c.len();
        Some(())
    }

    /// The string starting at the quote `b[i]`, decoded into `out` when given.
    /// The index after its closing quote, and the decoded length.
    fn json_string(b: &[u8], mut i: usize, mut out: Option<&mut [u8]>) -> Option<(usize, usize)> {
        if b.get(i) != Some(&b'"') {
            return None;
        }
        i += 1;
        let mut n = 0;
        loop {
            let c = *b.get(i)?;
            i += 1;
            match c {
                b'"' => return Some((i, n)),
                b'\\' => {
                    let e = *b.get(i)?;
                    i += 1;
                    let simple = match e {
                        b'"' => b'"',
                        b'\\' => b'\\',
                        b'/' => b'/',
                        b'b' => 0x08,
                        b'f' => 0x0c,
                        b'n' => b'\n',
                        b'r' => b'\r',
                        b't' => b'\t',
                        b'u' => 0,
                        _ => return None,
                    };
                    if e != b'u' {
                        json_put(&mut out, &mut n, &[simple])?;
                        continue;
                    }
                    let mut cp = hex4(b, i)?;
                    i += 4;
                    if (0xd800..0xdc00).contains(&cp) {
                        if b.get(i) != Some(&b'\\') || b.get(i + 1) != Some(&b'u') {
                            return None;
                        }
                        let lo = hex4(b, i + 2)?;
                        if !(0xdc00..0xe000).contains(&lo) {
                            return None;
                        }
                        i += 6;
                        cp = 0x10000 + ((cp - 0xd800) << 10) + (lo - 0xdc00);
                    } else if (0xdc00..0xe000).contains(&cp) {
                        return None;
                    }
                    let mut utf8 = [0u8; 4];
                    let s = char::from_u32(cp)?.encode_utf8(&mut utf8);
                    json_put(&mut out, &mut n, s.as_bytes())?;
                }
                0..=0x1f => return None,
                _ => json_put(&mut out, &mut n, &[c])?,
            }
        }
    }

    /// The index after the value starting at `b[i]` (no leading space).
    fn json_skip(b: &[u8], i: usize, depth: usize) -> Option<usize> {
        if depth > JSON_MAX_DEPTH {
            return None;
        }
        match *b.get(i)? {
            b'"' => json_string(b, i, None).map(|(end, _)| end),
            b'{' => json_members(b, i, depth, &mut |_: usize, _: usize| true),
            b'[' => json_elements(b, i, depth, &mut |_: usize| true),
            b't' if b[i..].starts_with(b"true") => Some(i + 4),
            b'f' if b[i..].starts_with(b"false") => Some(i + 5),
            b'n' if b[i..].starts_with(b"null") => Some(i + 4),
            b'-' | b'0'..=b'9' => {
                let mut j = i + (b[i] == b'-') as usize;
                let digits = |b: &[u8], mut j: usize| {
                    let s = j;
                    while j < b.len() && b[j].is_ascii_digit() {
                        j += 1;
                    }
                    (j > s).then_some(j)
                };
                j = digits(b, j)?;
                if b.get(j) == Some(&b'.') {
                    j = digits(b, j + 1)?;
                }
                if matches!(b.get(j), Some(b'e' | b'E')) {
                    j += 1;
                    if matches!(b.get(j), Some(b'+' | b'-')) {
                        j += 1;
                    }
                    j = digits(b, j)?;
                }
                Some(j)
            }
            _ => None,
        }
    }

    /// Each member of the object at `b[i]`, as (key start, value start), until
    /// `f` returns false.  The index after the object.
    fn json_members(
        b: &[u8],
        i: usize,
        depth: usize,
        f: &mut dyn FnMut(usize, usize) -> bool,
    ) -> Option<usize> {
        let mut j = json_ws(b, i + 1);
        if b.get(j) == Some(&b'}') {
            return Some(j + 1);
        }
        let mut more = true;
        loop {
            let key = j;
            j = json_string(b, j, None)?.0;
            j = json_ws(b, j);
            if b.get(j) != Some(&b':') {
                return None;
            }
            let value = json_ws(b, j + 1);
            if more {
                more = f(key, value);
            }
            j = json_ws(b, json_skip(b, value, depth + 1)?);
            match *b.get(j)? {
                b',' => j = json_ws(b, j + 1),
                b'}' => return Some(j + 1),
                _ => return None,
            }
        }
    }

    /// Each element of the array at `b[i]`, by its start, until `f` returns
    /// false.  The index after the array.
    fn json_elements(b: &[u8], i: usize, depth: usize, f: &mut dyn FnMut(usize) -> bool) -> Option<usize> {
        let mut j = json_ws(b, i + 1);
        if b.get(j) == Some(&b']') {
            return Some(j + 1);
        }
        let mut more = true;
        loop {
            if more {
                more = f(j);
            }
            j = json_ws(b, json_skip(b, j, depth + 1)?);
            match *b.get(j)? {
                b',' => j = json_ws(b, j + 1),
                b']' => return Some(j + 1),
                _ => return None,
            }
        }
    }

    /// Is `b` one JSON value, with nothing but space around it?  JSON_Parse's
    /// test: a file that fails it is not read at all.  A UTF-8 byte order mark
    /// is skipped first, as JSON_Parse skips it.
    fn json_document(b: &[u8]) -> Option<usize> {
        let bom = if b.starts_with(b"\xef\xbb\xbf") { 3 } else { 0 };
        let start = json_ws(b, bom);
        let end = json_ws(b, json_skip(b, start, 0)?);
        (end == b.len()).then_some(start)
    }

    /// JSON_Find: the value of the object at `b[obj]`'s first member named
    /// `name`, by its start.
    fn json_find(b: &[u8], obj: usize, name: &[u8]) -> Option<usize> {
        if b.get(obj) != Some(&b'{') {
            return None;
        }
        let mut found = None;
        json_members(b, obj, 0, &mut |key: usize, value: usize| {
            let mut k = [0u8; 64];
            match json_string(b, key, Some(&mut k)) {
                Some((_, n)) if &k[..n] == name => {
                    found = Some(value);
                    false
                }
                _ => true,
            }
        })?;
        found
    }

    /// JSON_FindString, decoded into `out`: its length.
    fn json_find_string(b: &[u8], obj: usize, name: &[u8], out: &mut [u8]) -> Option<usize> {
        let v = json_find(b, obj, name)?;
        json_string(b, v, Some(out)).map(|(_, n)| n)
    }

    /// JSON_FindBoolean.
    fn json_find_bool(b: &[u8], obj: usize, name: &[u8]) -> Option<bool> {
        let v = json_find(b, obj, name)?;
        match b[v] {
            b't' => Some(true),
            b'f' => Some(false),
            _ => None,
        }
    }

    /// One install record, matched on all three ids, with a location: the
    /// location into `out`.  `keys` are the record's names for the namespace,
    /// item and app ids, which differ between the two files.
    fn egs_match(b: &[u8], obj: usize, keys: [&[u8]; 3], out: &mut Path) -> bool {
        let want = [QUAKE_EGS_NAMESPACE, QUAKE_EGS_ITEM_ID, QUAKE_EGS_APP_NAME];
        for (key, want) in keys.iter().zip(want) {
            let mut v = [0u8; 64];
            match json_find_string(b, obj, key, &mut v) {
                Some(n) if &v[..n] == want => {}
                _ => return false,
            }
        }
        let mut loc = [0u8; PATH_MAX];
        match json_find_string(b, obj, b"InstallLocation", &mut loc) {
            Some(n) if n > 0 && !loc[..n].contains(&0) => join(out, &[&loc[..n]]),
            _ => false,
        }
    }

    /// EGS_FindGame for Quake: LauncherInstalled.dat's InstallationList first,
    /// then each manifest under EpicGamesLauncher/Data/Manifests that is not an
    /// incomplete install.
    fn egs_find_quake(programdata: &[u8], out: &mut Path) -> bool {
        let mut path = [0 as c_char; PATH_MAX];
        if join(&mut path, &[programdata, b"/Epic/UnrealEngineLauncher/LauncherInstalled.dat"]) {
            if let Some(file) = read_file(&path) {
                let b = &file.bytes()[..file.len];
                if let Some(root) = json_document(b) {
                    if let Some(list) = json_find(b, root, b"InstallationList").filter(|&v| b[v] == b'[') {
                        let mut found = false;
                        json_elements(b, list, 0, &mut |item: usize| {
                            found = egs_match(b, item, [b"NamespaceId", b"ItemId", b"AppName"], out);
                            !found
                        });
                        if found {
                            return true;
                        }
                    }
                }
            }
        }

        let mut dir = [0 as c_char; PATH_MAX];
        if !join(&mut dir, &[programdata, b"/Epic/EpicGamesLauncher/Data/Manifests"]) {
            return false;
        }
        visit_manifests(&dir, |name| {
            if !join(&mut path, &[path_bytes(&dir), b"/", name]) {
                return false;
            }
            let Some(file) = read_file(&path) else { return false };
            let b = &file.bytes()[..file.len];
            let Some(root) = json_document(b) else { return false };
            json_find_bool(b, root, b"bIsIncompleteInstall") != Some(true)
                && egs_match(b, root, [b"CatalogNamespace", b"CatalogItemId", b"AppName"], out)
        })
    }

    pub(super) fn collect(basedir: Option<&[u8]>, roots: &Roots, search: u32, out: &mut [Candidate]) -> usize {
        let mut n = 0;
        let mut push = |parts: &[&[u8]], from: c_int| {
            if n < out.len() && join(&mut out[n].dir, parts) {
                out[n].from = from;
                n += 1;
            }
        };
        if let Some(base) = basedir {
            for sub in [c"id1", c"ID1"] {
                push(&[base, b"/", sub.to_bytes()], FROM_BASEDIR);
            }
        }
        let mut steam = [0 as c_char; PATH_MAX];
        let has_steam = search & SEARCH_STEAM != 0 && steam_find_quake(roots, &mut steam);
        if has_steam {
            push(&[path_bytes(&steam)], FROM_STEAM);
        }
        if search & SEARCH_GOG != 0 && roots.gog[0] != 0 {
            push(&[path_bytes(&roots.gog)], FROM_GOG);
        }
        if has_steam {
            push(&[path_bytes(&steam), b"/rerelease"], FROM_STEAM_RERELEASE);
        }
        if search & SEARCH_GOG != 0 && roots.gog_enhanced[0] != 0 {
            push(&[path_bytes(&roots.gog_enhanced)], FROM_GOG_ENHANCED);
        }
        let mut dir = [0 as c_char; PATH_MAX];
        if search & SEARCH_EPIC != 0 && roots.programdata[0] != 0 && egs_find_quake(path_bytes(&roots.programdata), &mut dir) {
            push(&[path_bytes(&dir)], FROM_EPIC);
        }
        n
    }

    /// How `pick` ranks a pak_quake answer: the flavour asked for first, the
    /// other Quake second, a pak that is not Quake's last.
    fn rank(kind: c_int, flavor: c_int) -> c_int {
        match (kind, flavor) {
            (PAK_RERELEASE, FLAVOR_REMASTERED) => 2,
            (PAK_ORIGINAL, FLAVOR_REMASTERED) => 1,
            _ => kind,
        }
    }

    pub(super) fn choose(cands: &[Candidate], flavor: c_int, out: &mut Path, found: &mut u32) -> c_int {
        let mut pak = [0 as c_char; PATH_MAX];
        let mut best = FROM_NONE;
        let mut best_rank = -1;
        *found = 0;
        for c in cands {
            if file_type(&c.dir) != FS_ENT_DIRECTORY || !first_pak(path_bytes(&c.dir), &mut pak) {
                continue;
            }
            let kind = probe(&pak);
            *found |= match kind {
                PAK_ORIGINAL => FOUND_ORIGINAL,
                PAK_RERELEASE => FOUND_RERELEASE,
                _ => 0,
            };
            let r = rank(kind, flavor);
            if r > best_rank {
                *out = pak;
                best = c.from;
                best_rank = r;
            }
        }
        best
    }
}

//============================================================================
// the search
//============================================================================

/// The folders a store lookup starts from.  An empty one is a store this
/// machine does not have, or a platform where Ironwail does not look.
pub struct Roots {
    /// Linux and macOS: the home folder, for Steam's four.
    pub home: Path,
    /// Windows: Steam's SteamPath from the registry.
    pub steam: Path,
    /// Windows: GOG's Quake (1435828198) and Quake Enhanced (1739637082).
    pub gog: Path,
    pub gog_enhanced: Path,
    /// Windows: ProgramData, for the Epic launcher's records.
    pub programdata: Path,
}

impl Roots {
    pub const fn empty() -> Self {
        Roots {
            home: [0; PATH_MAX],
            steam: [0; PATH_MAX],
            gog: [0; PATH_MAX],
            gog_enhanced: [0; PATH_MAX],
            programdata: [0; PATH_MAX],
        }
    }
}

/// Steam resolves ~ against HOME first, even when the password entry differs.
/// The web client has no installed stores.
///
/// # Safety
/// Run on the engine thread with a stable process environment and home hook.
pub unsafe fn os_roots() -> Roots {
    #[cfg(target_family = "wasm")]
    return Roots::empty();
    #[cfg(not(target_family = "wasm"))]
    {
        let mut roots = Roots::empty();
        #[cfg(unix)]
        {
            extern "C" { fn getenv(name: *const c_char) -> *const c_char; }
            // SAFETY: HOME is terminated; the environment is stable during the copy.
            let home = unsafe { getenv(c"HOME".as_ptr()) };
            // SAFETY: non-null getenv results are readable C strings.
            if !home.is_null() && unsafe { *home } != 0 {
                // SAFETY: no intervening environment modification.
                let home = unsafe { CStr::from_ptr(home) };
                join(&mut roots.home, &[home.to_bytes()]);
            } else {
                #[cfg(feature = "sys_unix")]
                // SAFETY: the engine installs the hook before this lookup.
                if let Some(lookup) = unsafe { crate::sys_unix::HW_UnixHome } {
                    // SAFETY: invoked on the engine thread, with no borrowed environment data.
                    let home = unsafe { lookup() };
                    if !home.is_null() {
                        // SAFETY: consume the hook's C string before another lookup.
                        let home = unsafe { CStr::from_ptr(home) };
                        join(&mut roots.home, &[home.to_bytes()]);
                    }
                }
            }
        }
        #[cfg(all(windows, feature = "sys_win"))]
        windows_roots(&mut roots);
        roots
    }
}

#[cfg(all(windows, feature = "sys_win"))]
fn windows_roots(roots: &mut Roots) {
    use core::ptr::null_mut;
    type Key = *mut c_void;
    const HKCU: Key = 0x80000001u32 as i32 as isize as Key;
    const HKLM: Key = 0x80000002u32 as i32 as isize as Key;
    const KEY_READ: u32 = 0x20019;
    const REG_SZ: u32 = 1;
    const CSIDL_COMMON_APPDATA: i32 = 0x23;
    extern "system" {
        fn RegOpenKeyExW(root: Key, dir: *const u16, options: u32, access: u32, key: *mut Key) -> i32;
        fn RegQueryValueExW(key: Key, name: *const u16, reserved: *mut u32, kind: *mut u32,
                            data: *mut u8, bytes: *mut u32) -> i32;
        fn RegCloseKey(key: Key) -> i32;
        fn SHGetFolderPathW(window: Key, folder: i32, token: Key, flags: u32, out: *mut u16) -> i32;
    }

    // The registry keys are ASCII literals; their values can be any UTF-16.
    const fn wide<const N: usize>(s: &[u8; N]) -> [u16; N] {
        let mut out = [0; N];
        let mut i = 0;
        while i < N {
            out[i] = s[i] as u16;
            i += 1;
        }
        out
    }
    fn convert(path: &[u16], out: &mut Path) {
        // SAFETY: restrict input to a terminated wide string; output is disjoint
        // and the capacity passed to the Windows converter is its real size.
        if !path.contains(&0) || unsafe { crate::sys_win::utf8(path.as_ptr(), out.as_mut_ptr(), out.len()) } == 0 {
            out[0] = 0;
        }
    }
    fn registry(root: Key, dir: &[u16], value: &[u16], out: &mut Path) {
        // All key and value names come from the terminated literals below.
        assert_eq!(dir.last(), Some(&0));
        assert_eq!(value.last(), Some(&0));
        let mut key = null_mut();
        // SAFETY: a predefined registry root, terminated name and writable handle.
        if unsafe { RegOpenKeyExW(root, dir.as_ptr(), 0, KEY_READ, &mut key) } != 0 {
            return;
        }
        // REG_SZ does not guarantee a terminator. Reserve a separate word
        // for it and reject oversized values rather than using a prefix.
        let mut path = [0u16; PATH_MAX + 1];
        let mut size = (PATH_MAX * 2) as u32;
        let mut kind = 0;
        // SAFETY: key opened above; the data capacity is in bytes and leaves
        // one u16 for termination. No references escape before closing key.
        let rc = unsafe {
            let rc = RegQueryValueExW(key, value.as_ptr(), null_mut(), &mut kind, path.as_mut_ptr().cast(), &mut size);
            RegCloseKey(key);
            rc
        };
        if rc == 0 && kind == REG_SZ {
            path[size as usize / 2] = 0;
            convert(&path, out);
        }
    }
    registry(HKCU, &wide(b"Software\\Valve\\Steam\0"), &wide(b"SteamPath\0"), &mut roots.steam);
    for (key, out) in [
        (wide(b"SOFTWARE\\Wow6432Node\\GOG.com\\Games\\1435828198\0"), &mut roots.gog),
        (wide(b"SOFTWARE\\Wow6432Node\\GOG.com\\Games\\1739637082\0"), &mut roots.gog_enhanced),
    ] {
        registry(HKLM, &key, &wide(b"path\0"), out);
        let mut end = path_bytes(out).len();
        while end > 0 && matches!(out[end - 1] as u8, b'/' | b'\\') {
            end -= 1;
            out[end] = 0;
        }
    }
    let mut path = [0u16; PATH_MAX];
    // SAFETY: PATH_MAX on Windows is MAX_PATH wide characters.
    if unsafe { SHGetFolderPathW(null_mut(), CSIDL_COMMON_APPDATA, null_mut(), 0, path.as_mut_ptr()) } == 0 {
        convert(&path, &mut roots.programdata);
    }
}

/// One folder an unset quake_path looks in, and what it is.
#[derive(Clone, Copy)]
pub struct Candidate {
    pub dir: Path,
    pub from: c_int,
}

pub const NO_CANDIDATE: Candidate = Candidate { dir: [0; PATH_MAX], from: FROM_NONE };

/// Where an unset quake_path looks, in order: Quake's id1 in the Hexen II
/// folder, then the original Quake from Steam and GOG, then the 2021
/// rerelease from Steam, GOG and Epic -- COM_InitBaseDir's store order
/// within each flavour, as Ironwail fills `original` and `remastered`.
/// Within each flavour this order decides; which flavour wins is `pick`'s.
/// Only the places in `search`.  Folders, each one find_pak0 searches; a
/// store appears only when its records name an install.
///
/// # Safety
/// When enabled, `basedir` must be null or a C string disjoint from `out`.
pub unsafe fn candidates(basedir: *const c_char, roots: &Roots, search: u32, out: &mut [Candidate]) -> usize {
    let base = if search & SEARCH_BASEDIR != 0 && !basedir.is_null() {
        // SAFETY: enabled, non-null basedir is readable until collection ends.
        Some(unsafe { CStr::from_ptr(basedir) }.to_bytes())
    } else {
        None
    };
    records::collect(base, roots, search, out)
}

/// The first candidate whose PAK0.PAK is the flavour asked for, its PAK into
/// `out`, and where it came from: id's original unless `flavor` is
/// FLAVOR_REMASTERED.  When none is, the first pak0 of the other flavour,
/// and failing that the first PAK0.PAK found at all, so the caller can say
/// what is wrong with it; FROM_NONE when there is none.  Every candidate is
/// read, so `found` gets FOUND_ORIGINAL and FOUND_RERELEASE for whichever
/// flavours exist anywhere: both is the question to ask.
///
/// # Safety
/// The engine's filesystem hooks must be available for the search.
pub unsafe fn pick(cands: &[Candidate], flavor: c_int, out: &mut Path, found: &mut u32) -> c_int {
    records::choose(cands, flavor, out, found)
}

/// candidates then pick: the whole search for an unset quake_path.
///
/// # Safety
/// `basedir` must be null or a readable C string disjoint from both outputs;
/// the filesystem hooks must be available.
pub unsafe fn locate(
    basedir: *const c_char,
    roots: &Roots,
    search: u32,
    flavor: c_int,
    out: &mut Path,
    found: &mut u32,
) -> c_int {
    let mut cands = [NO_CANDIDATE; MAX_CANDIDATES];
    // SAFETY: basedir is caller-provided; the candidate array is private here.
    let n = unsafe { candidates(basedir, roots, search, &mut cands) };
    // SAFETY: only the initialized prefix is searched with live engine hooks.
    unsafe { pick(&cands[..n], flavor, out, found) }
}

/// What a FROM_* is called in a message.
pub fn from_name(from: c_int) -> &'static CStr {
    match from {
        FROM_PATH => c"quake_path",
        FROM_BASEDIR => c"the Hexen II folder",
        FROM_STEAM => c"Steam",
        FROM_STEAM_RERELEASE => c"Steam (rerelease)",
        FROM_GOG => c"GOG",
        FROM_GOG_ENHANCED => c"GOG (Enhanced)",
        FROM_EPIC => c"the Epic Games Store",
        _ => c"nowhere",
    }
}
