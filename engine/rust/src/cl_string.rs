// SPDX-License-Identifier: GPL-2.0-or-later
//
// Hexen II client language tables, puzzle pieces and mission objectives.
// Copyright (C) 1996-1997  Id Software, Inc.
// Copyright (C) 1997-1998  Raven Software Corp.
// Copyright (C) 2026 Hexenwail contributors.
#![deny(unsafe_op_in_unsafe_fn)]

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
static mut PUZZLES: Loaded = Loaded::EMPTY;
#[no_mangle]
pub static mut info_string_count: c_int = 0;
static mut INFO: (Lines, c_int) = (Lines::EMPTY, 0);

/// # Safety
/// Run on the engine thread before releasing the map hunk. No client may
/// continue using pointers into the discarded tables after the hunk reset.
#[no_mangle]
pub unsafe extern "C" fn CL_ClearStrings() {
    // SAFETY: Invalidate the puzzle pair before its backing hunk is freed.
    unsafe { set_puzzles(Loaded::EMPTY) };
    // SAFETY: Reset the remaining engine-thread publications without callbacks.
    unsafe {
        LANGUAGE_PATH = 0;
        INFO = (Lines::EMPTY, 0);
        info_string_count = 0;
    }
}

#[forbid(unsafe_code)]
fn line_break(ch: &u8) -> bool {
    matches!(ch, b'\r' | b'\n')
}

#[forbid(unsafe_code)]
fn space(ch: &u8) -> bool {
    matches!(ch, b' ' | b'\t')
}

// Every file uses its own first terminator throughout. A translation can
// omit its final terminator: the map copy gets one before it is indexed.
#[forbid(unsafe_code)]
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

#[forbid(unsafe_code)]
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

// Keep the hunk index's actual extent with its matching text. The exported
// count is in strings, not rows, and is not a bound for pointer arithmetic.
#[derive(Clone, Copy)]
struct Loaded {
    data: *mut c_char,
    index: *const [Puzzle],
}

impl Loaded {
    const EMPTY: Self = Self { data: null_mut(), index: ptr::from_ref::<[Puzzle]>(&[]) };
}

/// # Safety
/// On the engine thread, publish only an empty pair or a matched puzzle
/// index and text that both stay live until the map is cleared.
unsafe fn set_puzzles(loaded: Loaded) {
    let count = loaded.index.len() as c_int;
    // SAFETY: Publish the index and text together, with two strings per row.
    unsafe {
        PUZZLES = loaded;
        puzzle_string_count = count * 2;
    }
}

fn puzzle_header(data: &CStr) -> (c_long, usize) {
    let mut end = null_mut();
    // SAFETY: strtol gets terminated input and returns an end pointer into
    // that same string, including on failure to consume any digits.
    unsafe {
        let expected = strtol(data.as_ptr(), &mut end, 10);
        (expected, end.offset_from(data.as_ptr()) as usize)
    }
}

// Root files tolerate malformed rows and one more name than advertised.
// A translation must account for every key and its own header.
#[forbid(unsafe_code)]
fn index_puzzles(bytes: &mut [u8], index: &mut PuzzleIndex, strict: bool) -> usize {
    let Ok(data) = CStr::from_bytes_until_nul(bytes) else { return 0 };
    let (expected, consumed) = puzzle_header(data);
    if expected < 1 || (strict && expected > MAX_PUZZLE_NAMES as c_long) {
        return 0;
    }
    let expected = expected.min(MAX_PUZZLE_NAMES as c_long) as usize;
    let len = data.to_bytes().len();
    let bytes = &mut bytes[..len];
    let Some(mut end) = bytes.iter().position(line_break) else { return 0 };
    if strict {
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

/// # Safety
/// Run on the engine thread with a live map hunk. Both buffers include
/// the file loader's final NUL and fit in signed C offsets.
unsafe fn select_puzzles(root: &mut [u8], text: Option<&mut [u8]>) -> (bool, *const [Puzzle]) {
    let mut original = [Puzzle::default(); MAX_PUZZLE_NAMES + 1];
    let count = index_puzzles(root, &mut original, false);
    if count == 0 {
        return (false, Loaded::EMPTY.index);
    }
    // Keys are not positional. A duplicate cannot stand in for a missing key.
    let mut translated = [Puzzle::default(); MAX_PUZZLE_NAMES + 1];
    let use_text = text.is_some_and(|text| {
        index_puzzles(text, &mut translated, true) == count
            && original[..count].iter().all(|a| {
                let key = root[a.key as usize..].as_ptr().cast();
                translated[..count].iter().any(|b| {
                    let candidate = text[b.key as usize..].as_ptr().cast();
                    // SAFETY: Both keys were split at their separator and
                    // NUL-terminated by index_puzzles. Comparison is read-only.
                    unsafe { q_strcasecmp(key, candidate) == 0 }
                })
            })
    });
    let chosen = if use_text { &translated } else { &original };
    let size = count * size_of::<Puzzle>();
    // SAFETY: The hunk supplies fresh aligned space for exactly count rows;
    // count is bounded by the chosen stack array, including the extra slot.
    let index = unsafe {
        let index = Hunk_AllocName(size as c_int, c"puzzle_string_index".as_ptr()).cast::<Puzzle>();
        ptr::copy_nonoverlapping(chosen.as_ptr(), index, count);
        ptr::slice_from_raw_parts(index, count)
    };
    // SAFETY: The format takes one bounded row count. Keep the staged
    // index private until the winning text is also on the map hunk.
    unsafe { CON_Printf(PRINT_DEVEL, c"Read in %d puzzle piece names\n".as_ptr(), count as c_int) };
    (use_text, index)
}

#[derive(Clone, Copy, PartialEq)]
enum Table { Strings, Puzzles, Info }

impl Table {
    #[forbid(unsafe_code)]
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
    #[forbid(unsafe_code)]
    fn valid_translation(self, text: &[u8]) -> bool {
        !text.starts_with(b"\xef\xbb\xbf") && !text.iter().any(|ch| {
            *ch < 32 && !line_break(ch) && !(self == Self::Puzzles && *ch == b'\t')
        })
    }

    /// # Safety
    /// Requires serialized access to the mounted filesystem and its size
    /// result. The caller owns any returned malloc buffer.
    unsafe fn translation(self, root_path: c_uint, path: &mut c_uint) -> Option<(*mut u8, usize)> {
        let file = self.names().1.as_ptr();
        // SAFETY: Static name and private path output. Capture the VFS size
        // before any other lookup can replace it.
        let (found, size) = unsafe { (FS_FileExists(file, path), fs_filesize) };
        if found == 0 || *path < root_path || !(1..=1024 * 1024).contains(&size) {
            return None;
        }
        // SAFETY: Same live mount and outputs. Use the actual load's size,
        // not the probe's, in case the file changed between the two calls.
        let (data, size) = unsafe { (FS_LoadMallocFile(file, path), fs_filesize) };
        if data.is_null() {
            return None;
        }
        if *path >= root_path && (1..=1024 * 1024).contains(&size) {
            // SAFETY: The VFS allocated size initialized bytes plus a NUL.
            let text = unsafe { slice::from_raw_parts(data, size as usize) };
            if self.valid_translation(text) {
                return Some((data, text.len()));
            }
        }
        // SAFETY: Validation failed; the buffer is private and no longer borrowed.
        unsafe { free(data.cast()) };
        None
    }

    /// # Safety
    /// The caller owns a malloc buffer with `size` bytes plus a NUL. Its
    /// size plus two must fit a C int, and the map hunk must be live.
    unsafe fn commit(self, data: *mut c_char, size: usize, translated: bool) -> *mut c_char {
        let name = self.names().0.as_ptr();
        // SAFETY: The checked size fits the hunk API. The winning buffer
        // is disjoint from this fresh allocation and is consumed once.
        let dest = unsafe {
            let dest = Hunk_AllocName((size + 2) as c_int, name).cast::<u8>();
            ptr::copy_nonoverlapping(data.cast(), dest, size + 1);
            free(data.cast());
            dest
        };
        if translated && self != Self::Puzzles {
            // SAFETY: The copied payload is initialized for size bytes.
            let bytes = unsafe { slice::from_raw_parts(dest, size) };
            if bytes.last().is_some_and(|ch| !line_break(ch)) {
                let eol = bytes.iter().find(|ch| line_break(ch)).copied().unwrap_or(b'\n');
                // SAFETY: The hunk allocation reserved these two trailing bytes.
                unsafe {
                    *dest.add(size) = eol;
                    *dest.add(size + 1) = 0;
                }
            }
        }
        dest.cast()
    }

    /// # Safety
    /// Run on the engine thread with the filesystem, map hunk and cvars
    /// live through all host callbacks. Only strings.txt has a menu mode.
    unsafe fn load(self, for_menu: bool) -> Loaded {
        let name = self.names().0.as_ptr();
        // SAFETY: Snapshot only the selected engine-thread setting.
        let requested = if self == Self::Strings {
            unsafe { cl_language.value == 1.0 }
        } else {
            // SAFETY: Other tables consult the current map's engine-thread latch.
            unsafe { LANGUAGE_PATH != 0 }
        };
        let (mut root_path, mut size) = (0, 0);
        let malloc = requested || for_menu;
        // SAFETY: Static filename, independent outputs and serialized VFS.
        // Successful loads include a NUL outside the reported file size.
        let data = unsafe { Host_LoadGameTable(name, malloc as c_int, &mut root_path, &mut size) };
        if data.is_null() {
            return Loaded::EMPTY;
        }
        // The map copy needs room for an optional final newline and a NUL.
        // All hunk allocation sizes and persisted offsets are C ints.
        if !(0..=c_long::from(c_int::MAX - 2)).contains(&size) {
            if malloc {
                // SAFETY: This unpublished root came from the malloc loader.
                unsafe { free(data.cast()) };
            }
            return Loaded::EMPTY;
        }
        let mut size = size as usize;
        let mut loaded = Loaded { data, ..Loaded::EMPTY };
        let mut path = 0;
        let translation = if requested {
            if self != Self::Strings {
                // SAFETY: The current map owns its latched language path.
                root_path = root_path.max(unsafe { LANGUAGE_PATH });
            }
            // SAFETY: VFS and temporary heap storage remain live during loading.
            unsafe { self.translation(root_path, &mut path) }
        } else {
            None
        };
        let use_text = if self == Self::Puzzles {
            // SAFETY: Both loader results are private, writable, distinct
            // buffers, including their trailing NULs. Index only these bytes.
            let root = unsafe { slice::from_raw_parts_mut(data.cast(), size + 1) };
            let text = translation.map(|(text, len)| {
                // SAFETY: The validated translation is len bytes plus its terminator.
                unsafe { slice::from_raw_parts_mut(text, len + 1) }
            });
            // SAFETY: Both file extents fit C offsets and the map hunk is live.
            let (selected, index) = unsafe { select_puzzles(root, text) };
            loaded.index = index;
            selected
        } else if let Some((text, len)) = translation {
            // SAFETY: Both initialized payloads have their loader-reported
            // lengths. As before, a root's first embedded NUL ends its text.
            let (root, text) = unsafe {
                (slice::from_raw_parts(data.cast::<u8>(), size), slice::from_raw_parts(text, len))
            };
            let end = root.iter().position(|&ch| ch == 0).unwrap_or(root.len());
            match_lines(&root[..end], text)
        } else {
            false
        };
        if !requested {
            return loaded;
        }

        if let Some((text, len)) = translation.filter(|_| use_text) {
            // SAFETY: Only the winning translation is still needed; requested
            // roots are always malloc-backed. The index holds offsets only.
            unsafe { free(data.cast()) };
            loaded.data = text.cast();
            size = len;
            if !for_menu && self == Self::Strings {
                // SAFETY: Only a map load publishes this engine-thread latch.
                unsafe { LANGUAGE_PATH = path };
            }
            // SAFETY: One static filename matches the format's single %s.
            unsafe { CON_Printf(PRINT_DEVEL, c"Using gfx/language/%s\n".as_ptr(), name) };
        } else {
            if let Some((text, _)) = translation {
                // SAFETY: The rejected malloc buffer is no longer borrowed.
                unsafe { free(text.cast()) };
            }
            if !for_menu {
                // SAFETY: Both %s arguments are the same static filename.
                unsafe {
                    CON_Printf(0, c"Missing or incompatible gfx/language/%s; using %s\n".as_ptr(), name, name);
                }
                if self == Self::Strings {
                    // SAFETY: Registered cvar and static replacement; no
                    // reference to client state crosses the callback.
                    unsafe { Cvar_SetQuick(&raw mut cl_language, c"0".as_ptr()) };
                }
            }
        }
        if for_menu {
            return loaded;
        }

        // Commit only the winner. Unlike the menu, the map's readers
        // require a final terminator and index blank lines positionally.
        // SAFETY: Only requested tables reach here. The surviving buffer
        // belongs to malloc and its size was checked at load time.
        loaded.data = unsafe { self.commit(loaded.data, size, use_text) };
        loaded
    }
}

/// # Safety
/// Run on the engine thread with a live filesystem, cvars and map hunk.
/// Free a menu result with `free`; a map result belongs to the hunk.
#[no_mangle]
pub unsafe extern "C" fn CL_LoadGameStrings(for_menu: c_int) -> *mut c_char {
    if for_menu == 0 {
        // SAFETY: A new map owns the latch; menu previews never change it.
        unsafe { LANGUAGE_PATH = 0 };
    }
    // SAFETY: The caller supplies the serialized map/menu loading context.
    unsafe { Table::Strings.load(for_menu != 0) }.data
}

/// # Safety
/// Run on the engine thread with the current map hunk and filesystem live.
#[no_mangle]
pub unsafe extern "C" fn CL_LoadPuzzleStrings() {
    // SAFETY: Reentrant lookups during loading must not see stale offsets.
    unsafe { set_puzzles(Loaded::EMPTY) };
    // SAFETY: The map owns the selected text and its corresponding hunk index.
    let loaded = unsafe { Table::Puzzles.load(false) };
    // SAFETY: Publish only after any temporary heap storage has been copied.
    unsafe { set_puzzles(loaded) };
}

/// # Safety
/// On the engine thread, pass a terminated short name. The returned name,
/// if any, must not be used after the current map hunk is released.
#[no_mangle]
pub unsafe extern "C" fn CL_FindPuzzleString(shortname: *const c_char) -> *const c_char {
    // SAFETY: The pair was published together and either names live hunk
    // storage or the permanent empty slice. Comparison never calls back.
    let loaded = unsafe { PUZZLES };
    // SAFETY: The slice length is the number of initialized index rows.
    for puzzle in unsafe { &*loaded.index } {
        // SAFETY: Indexing terminated each key and recorded offsets inside
        // the selected text; the caller supplies the other C string.
        let key = unsafe { loaded.data.add(puzzle.key as usize) };
        // SAFETY: Both names are readable through their terminators.
        if unsafe { q_strcasecmp(shortname, key) } == 0 {
            // SAFETY: This name belongs to the same live indexed buffer.
            return unsafe { loaded.data.add(puzzle.name as usize) };
        }
    }
    null()
}

/// # Safety
/// Run on the engine thread with the current map hunk, filesystem and host
/// error handling initialized.
#[no_mangle]
pub unsafe extern "C" fn CL_LoadInfoStrings() {
    // SAFETY: A map load returns private writable, terminated hunk storage.
    let data = unsafe { Table::Info.load(false) }.data;
    if data.is_null() {
        // SAFETY: Static format with no conversions.
        unsafe { Host_Error(c"CL_LoadInfoStrings: couldn't load infolist.txt".as_ptr()) };
    }
    // SAFETY: The non-null buffer is not yet published and may be split in place.
    let (lines, count) = unsafe { Lines::parse(data, false, c"info_string_index") };
    if count == 0 {
        // SAFETY: Static format with no conversions.
        unsafe { Host_Error(c"CL_LoadInfoStrings: no string lines found".as_ptr()) };
    }
    // SAFETY: Publish matching hunk lines and count before calling the console.
    unsafe {
        INFO = (lines, count);
        info_string_count = count;
    }
    // SAFETY: The format takes the parsed count as a C int.
    unsafe { CON_Printf(PRINT_DEVEL, c"Read in %d objectives\n".as_ptr(), count) };
}

/// # Safety
/// Read on the engine thread and do not retain the result beyond this map.
#[no_mangle]
pub unsafe extern "C" fn CL_GetInfoString(idx: c_int) -> *const c_char {
    // A server can set any of the 64 objective bits even for a short list.
    // SAFETY: The engine thread publishes the initialized line count with
    // its index. Bound by that pair, not the C-visible count mirror.
    let (lines, count) = unsafe { INFO };
    if idx < 0 || idx >= count {
        return c"".as_ptr();
    }
    // SAFETY: idx is in the current hunk index, with no intervening callbacks.
    unsafe { lines.get(idx) }
}
