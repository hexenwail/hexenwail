// SPDX-License-Identifier: GPL-2.0-or-later
//
// Hexen II client language tables, puzzle pieces and mission objectives.
// Copyright (C) 1996-1997  Id Software, Inc.
// Copyright (C) 1997-1998  Raven Software Corp.
// Copyright (C) 2026 Hexenwail contributors.

use crate::cvar::CvarC;
use crate::host_string::{
    fs_filesize, q_strcasecmp, CON_Printf, FS_FileExists, FS_LoadMallocFile, Host_Error,
    Host_LoadGameTable, Hunk_AllocName, Lines, PRINT_DEVEL,
};
use core::ffi::{c_char, c_int, c_long, c_uint, c_void, CStr};
use core::ptr::{self, null, null_mut};
use core::slice;

extern "C" {
    fn Cvar_SetQuick(var: *mut CvarC, value: *const c_char);
    fn free(ptr: *mut c_void);
    fn strtol(value: *const c_char, end: *mut *mut c_char, base: c_int) -> c_long;
}

// Only the map's Host_LoadStrings latches the choice. Local progs may
// already hold pointers into its table when the client loads the others.
#[no_mangle]
pub static mut cl_language: CvarC = CvarC::new(c"language", c"0", 1); // CVAR_ARCHIVE
static mut LANGUAGE_PATH: c_uint = 0;

#[no_mangle]
pub static mut puzzle_string_count: c_int = 0;
static mut PUZZLES: *const c_char = null();
static mut PUZZLE_INDEX: *const Puzzle = null();
#[no_mangle]
pub static mut info_string_count: c_int = 0;
static mut INFO: Lines = Lines::EMPTY;

#[no_mangle]
pub unsafe extern "C" fn CL_ClearStrings() {
    LANGUAGE_PATH = 0;
    PUZZLES = null();
    PUZZLE_INDEX = null();
    puzzle_string_count = 0;
    INFO = Lines::EMPTY;
    info_string_count = 0;
}

fn line_break(ch: &u8) -> bool {
    matches!(ch, b'\r' | b'\n')
}

fn space(ch: &u8) -> bool {
    matches!(ch, b' ' | b'\t')
}

// Every file uses its own first terminator throughout. A translation can
// omit its final terminator: the map copy gets one before it is indexed.
fn next_line<'a>(data: &mut &'a [u8], eol: &mut u8, translated: bool) -> Option<&'a [u8]> {
    let Some(n) = data.iter().position(line_break) else {
        return translated.then(|| core::mem::take(data));
    };
    let (line, rest) = data.split_at(n);
    if *eol != 0 && rest[0] != *eol {
        return None;
    }
    *eol = rest[0];
    *data = &rest[if rest.starts_with(b"\r\n") { 2 } else { 1 }..];
    Some(line)
}

fn match_lines(mut root: &[u8], mut text: &[u8]) -> bool {
    let (mut root_eol, mut text_eol) = (0, 0);
    while !root.is_empty() && !text.is_empty() {
        let Some(a) = next_line(&mut root, &mut root_eol, false) else { return false };
        let Some(b) = next_line(&mut text, &mut text_eol, true) else { return false };
        // Blank slots are indices too. Even map titles can go over the
        // wire, where MSG_ReadString limits their length.
        if b.len() > 2046 || a.iter().all(space) != b.iter().all(space) {
            return false;
        }
    }
    root.is_empty() && text.is_empty()
}

#[derive(Clone, Copy, Default)]
struct Puzzle {
    key: c_int,
    name: c_int,
}

const MAX_PUZZLE_NAMES: usize = 256;
type PuzzleIndex = [Puzzle; MAX_PUZZLE_NAMES + 1];

// Root files tolerate malformed rows and one more name than advertised.
// A translation must account for every key and its own header.
unsafe fn index_puzzles(data: *mut c_char, index: &mut PuzzleIndex, strict: bool) -> usize {
    let mut p = null_mut();
    let expected = strtol(data, &mut p, 10);
    if expected < 1 || (strict && expected > MAX_PUZZLE_NAMES as c_long) {
        return 0;
    }
    let expected = expected.min(MAX_PUZZLE_NAMES as c_long) as usize;
    let len = CStr::from_ptr(data).to_bytes().len();
    let bytes = slice::from_raw_parts_mut(data.cast::<u8>(), len);
    let Some(mut end) = bytes.iter().position(line_break) else { return 0 };
    if strict {
        let consumed = p.offset_from(data) as usize;
        if consumed > end || !bytes[consumed..end].iter().all(space) {
            return 0;
        }
    }

    let mut count = 0;
    while count <= expected {
        let mut key = end;
        while key < len && (space(&bytes[key]) || line_break(&bytes[key])) {
            key += 1;
        }
        if key == len {
            break;
        }
        end = key + bytes[key..].iter().position(line_break).unwrap_or(len - key);
        let sep = key + bytes[key..end].iter().position(space).unwrap_or(end - key);
        let mut name = sep;
        while name < end && space(&bytes[name]) {
            name += 1;
        }
        if name == end {
            if strict {
                return 0;
            }
            continue;
        }
        bytes[sep] = 0;
        let mut trim = end;
        while space(&bytes[trim - 1]) {
            trim -= 1;
        }
        if end < len {
            end += 1;
        }
        if trim < len {
            bytes[trim] = 0;
        }
        index[count] = Puzzle { key: key as c_int, name: name as c_int };
        count += 1;
    }
    if strict && count != expected { 0 } else { count }
}

unsafe fn select_puzzles(root: *mut c_char, text: *mut c_char) -> bool {
    let mut original = [Puzzle::default(); MAX_PUZZLE_NAMES + 1];
    let count = index_puzzles(root, &mut original, false);
    if count == 0 {
        return false;
    }
    // Keys are not positional. A duplicate cannot stand in for a missing key.
    let mut translated = [Puzzle::default(); MAX_PUZZLE_NAMES + 1];
    let use_text = !text.is_null() && index_puzzles(text, &mut translated, true) == count
        && original[..count].iter().all(|a| {
            translated[..count].iter().any(|b| {
                q_strcasecmp(root.add(a.key as usize), text.add(b.key as usize)) == 0
            })
        });
    let chosen = if use_text { &translated } else { &original };
    let size = count * size_of::<Puzzle>();
    let index = Hunk_AllocName(size as c_int, c"puzzle_string_index".as_ptr()).cast::<Puzzle>();
    ptr::copy_nonoverlapping(chosen.as_ptr(), index, count);
    PUZZLE_INDEX = index;
    puzzle_string_count = (count * 2) as c_int;
    CON_Printf(PRINT_DEVEL, c"Read in %d puzzle piece names\n".as_ptr(), count as c_int);
    use_text
}

#[derive(Clone, Copy, PartialEq)]
enum Table { Strings, Puzzles, Info }

impl Table {
    fn names(self) -> (&'static CStr, &'static CStr) {
        match self {
            Self::Strings => (c"strings.txt", c"gfx/language/strings.txt"),
            Self::Puzzles => (c"puzzles.txt", c"gfx/language/puzzles.txt"),
            Self::Info => (c"infolist.txt", c"gfx/language/infolist.txt"),
        }
    }

    // Never let a base translation cover a mod's own root or fill holes
    // in a higher-priority pack. Keep legacy 8-bit glyphs, not UTF-8 BOMs,
    // embedded NULs or control bytes. Only puzzles use tab separators.
    unsafe fn translation(self, root_path: c_uint, path: &mut c_uint) -> *mut c_char {
        let file = self.names().1.as_ptr();
        if FS_FileExists(file, path) == 0 || *path < root_path
            || fs_filesize <= 0 || fs_filesize > 1024 * 1024
        {
            return null_mut();
        }
        let data = FS_LoadMallocFile(file, path);
        if data.is_null() {
            return null_mut();
        }
        let text = slice::from_raw_parts(data, fs_filesize as usize);
        if text.starts_with(b"\xef\xbb\xbf") || text.iter().any(|ch| {
            *ch < 32 && !line_break(ch) && !(self == Self::Puzzles && *ch == b'\t')
        }) {
            free(data.cast());
            return null_mut();
        }
        data.cast()
    }

    unsafe fn load(self, for_menu: bool) -> *mut c_char {
        let name = self.names().0.as_ptr();
        let requested = if self == Self::Strings {
            cl_language.value == 1.0
        } else {
            LANGUAGE_PATH != 0
        };
        let (mut root_path, mut size) = (0, 0);
        let mut data = Host_LoadGameTable(
            name, (requested || for_menu) as c_int, &mut root_path, &mut size,
        );
        if data.is_null() {
            return null_mut();
        }
        if !requested {
            if self == Self::Puzzles {
                select_puzzles(data, null_mut());
            }
            return data;
        }

        let mut path = 0;
        if self != Self::Strings {
            root_path = root_path.max(LANGUAGE_PATH);
        }
        let text = self.translation(root_path, &mut path);
        let translated_size = fs_filesize;
        let use_text = if self == Self::Puzzles {
            select_puzzles(data, text)
        } else {
            !text.is_null() && match_lines(CStr::from_ptr(data).to_bytes(), CStr::from_ptr(text).to_bytes())
        };
        if use_text {
            free(data.cast());
            data = text;
            size = translated_size;
            if !for_menu && self == Self::Strings {
                LANGUAGE_PATH = path;
            }
            CON_Printf(PRINT_DEVEL, c"Using gfx/language/%s\n".as_ptr(), name);
        } else {
            free(text.cast());
            if !for_menu {
                CON_Printf(0, c"Missing or incompatible gfx/language/%s; using %s\n".as_ptr(), name, name);
                if self == Self::Strings {
                    Cvar_SetQuick(&raw mut cl_language, c"0".as_ptr());
                }
            }
        }
        if for_menu {
            return data;
        }

        // Commit only the winner. Unlike the menu, the map's readers
        // require a final terminator and index blank lines positionally.
        let size = size as usize;
        let dest = Hunk_AllocName((size + 2) as c_int, name).cast::<u8>();
        ptr::copy_nonoverlapping(data.cast(), dest, size + 1);
        free(data.cast());
        if use_text && self != Self::Puzzles && !line_break(&*dest.add(size - 1)) {
            let first = slice::from_raw_parts(dest, size).iter().find(|ch| line_break(ch));
            *dest.add(size) = first.copied().unwrap_or(b'\n');
            *dest.add(size + 1) = 0;
        }
        dest.cast()
    }
}

#[no_mangle]
pub unsafe extern "C" fn CL_LoadGameStrings(for_menu: c_int) -> *mut c_char {
    if for_menu == 0 {
        LANGUAGE_PATH = 0;
    }
    Table::Strings.load(for_menu != 0)
}

#[no_mangle]
pub unsafe extern "C" fn CL_LoadPuzzleStrings() {
    PUZZLE_INDEX = null();
    puzzle_string_count = 0;
    PUZZLES = Table::Puzzles.load(false);
}

#[no_mangle]
pub unsafe extern "C" fn CL_FindPuzzleString(shortname: *const c_char) -> *const c_char {
    for i in 0..puzzle_string_count / 2 {
        let puzzle = *PUZZLE_INDEX.add(i as usize);
        if q_strcasecmp(shortname, PUZZLES.add(puzzle.key as usize)) == 0 {
            return PUZZLES.add(puzzle.name as usize);
        }
    }
    null()
}

#[no_mangle]
pub unsafe extern "C" fn CL_LoadInfoStrings() {
    let data = Table::Info.load(false);
    if data.is_null() {
        Host_Error(c"CL_LoadInfoStrings: couldn't load infolist.txt".as_ptr());
    }
    let (lines, count) = Lines::parse(data, false, c"info_string_index");
    if count == 0 {
        Host_Error(c"CL_LoadInfoStrings: no string lines found".as_ptr());
    }
    INFO = lines;
    info_string_count = count;
    CON_Printf(PRINT_DEVEL, c"Read in %d objectives\n".as_ptr(), count);
}

#[no_mangle]
pub unsafe extern "C" fn CL_GetInfoString(idx: c_int) -> *const c_char {
    // A server can set any of the 64 objective bits even for a short list.
    if idx < 0 || idx >= info_string_count { c"".as_ptr() } else { INFO.get(idx) }
}
