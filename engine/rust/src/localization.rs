// SPDX-License-Identifier: GPL-2.0-or-later
//
// Copyright (C) 1996-2001 Id Software, Inc.
// Copyright (C) 2002-2009 John Fitzgibbons and others
// Copyright (C) 2010-2014 QuakeSpasm developers
// Copyright (C) 2026 Hexenwail contributors.
//
// The 2021 Quake rerelease's $ strings (#1291). Ported from Ironwail
// d5979e28, Quake/common.c and Quake/unicode_translit.h via loc_core.c
// and localization.c. The VM and cvar callbacks run on the engine thread.

use crate::cvar::{CvarC, CvarCallback};
use crate::quakefs::MzZipArchive;
use crate::quakestore::{join, PATH_MAX};
use core::ffi::{c_char, c_int, c_long, c_uint, c_void, CStr};
use core::mem::{size_of, zeroed};
use core::ptr::{self, null, null_mut};

type Text = *const c_char;
type GetArg = unsafe extern "C" fn(c_int, *mut c_void) -> Text;
const PRINT_DEVEL: c_uint = 2;
const CVAR_ARCHIVE: c_uint = 1;
const FS_QUAKE_NONE: c_int = 0;

extern "C" {
    fn realloc(ptr: *mut c_void, size: usize) -> *mut c_void;
    fn free(ptr: *mut c_void);
    fn strcmp(a: Text, b: Text) -> c_int;
    fn CON_Printf(flags: c_uint, fmt: Text, ...);
    fn Cvar_RegisterVariable(var: *mut CvarC);
    fn Cvar_SetCallback(var: *mut CvarC, callback: CvarCallback);
    fn FS_LoadMallocFile(name: Text, path_id: *mut c_uint) -> *mut u8;
    fn FS_QuakeGeneration() -> c_uint;
    fn FS_QuakeMode() -> c_int;
    fn FS_QuakePak() -> Text;
    fn va(fmt: Text, ...) -> *mut c_char;
}

// The parser also runs standalone, where diagnostics are optional. Rust can
// call variadic functions, not define them: call CON_Printf directly for
// the engine's default sink, retaining the C hook for external callers.
#[no_mangle]
pub static mut loc_print: Option<unsafe extern "C" fn(Text, ...)> = None;
static mut INITIALIZED: bool = false;

macro_rules! diagnostic {
    ($fmt:literal, $($arg:expr),+) => {
        if let Some(print) = loc_print {
            print($fmt.as_ptr(), $($arg),+);
        } else if INITIALIZED {
            CON_Printf(PRINT_DEVEL, $fmt.as_ptr(), $($arg),+);
        }
    };
}

struct Entry {
    key: Text,
    value: Text,
}

// Keys and values point into the single malloc'd text. Keep the scratch
// allocations across reloads, but publish the index only once complete.
static mut TEXT: *mut c_char = null_mut();
static mut ENTRIES: *mut Entry = null_mut();
static mut CAPACITY: usize = 0;
static mut INDICES: *mut u32 = null_mut();
static mut SLOTS: usize = 0;

unsafe fn reserve<T>(buffer: *mut T, count: usize) -> Option<*mut T> {
    let bytes = count.checked_mul(size_of::<T>())?;
    let grown = realloc(buffer.cast(), bytes).cast::<T>();
    (!grown.is_null()).then_some(grown)
}

// Ironwail's COM_HashString (FNV-1a).
unsafe fn hash(mut key: Text) -> usize {
    let mut h = 0x811c9dc5u32;
    while *key != 0 {
        h = (h ^ *key as u8 as u32).wrapping_mul(0x01000193);
        key = key.add(1);
    }
    h as usize
}

fn whitespace(c: u8) -> bool {
    c == b' ' || (b'\t'..=b'\r').contains(&c)
}

// `line` includes the newline or final NUL. Split first: transliterating
// an unterminated, unquoted value would rewrite the following lines.
unsafe fn parse_line(line: &mut [u8], number: c_int) -> Option<Entry> {
    let end = line.len() - 1;
    line[end] = 0;
    let mut start = 0;
    while matches!(line[start], b' ' | b'\t') {
        start += 1;
    }
    if line[start] == b'/' {
        if line[start + 1] != b'/' {
            diagnostic!(c"LOC_LoadFile: malformed comment on line %d\n", number);
        }
        return None;
    }
    let equals = start + line[start..end].iter().position(|&c| c == b'=')?;
    let mut key_end = equals;
    while key_end > start && whitespace(line[key_end - 1]) {
        key_end -= 1;
    }
    line[key_end] = 0;
    let mut value = equals + 1;
    while whitespace(line[value]) {
        value += 1;
    }
    if line[value] == b'"' {
        value += 1;
    }
    let mut read = value;
    let mut written = value;
    while read < end && line[read] != b'"' {
        let mut ch = line[read];
        read += 1;
        if ch == b'\\' && read < end {
            ch = match line[read] {
                b'n' => b'\n',
                b't' => b'\t',
                b'v' => 11,
                b'b' => 8,
                b'f' => 12,
                c @ (b'"' | b'\'') => c,
                c => {
                    diagnostic!(c"LOC_LoadFile: unrecognized escape sequence \\%c on line %d\n", c as c_int, number);
                    c
                }
            };
            read += 1;
        }
        line[written] = ch;
        written += 1;
    }
    if read == end {
        while written > value && matches!(line[written - 1], b' ' | b'\t') {
            written -= 1;
        }
    }
    line[written] = 0;
    let base = line.as_mut_ptr().cast::<c_char>();
    let dst = base.add(value);
    UTF8_ToQuake(dst, written - value + 1, dst);
    Some(Entry { key: base.add(start), value: dst })
}

unsafe fn parse(text: &mut [u8]) -> Option<usize> {
    let skip = if text.starts_with(b"\xef\xbb\xbf") { 3 } else { 0 };
    let mut count = 0;
    for (i, line) in text[skip..].split_inclusive_mut(|&b| b == b'\n').enumerate() {
        let Some(entry) = parse_line(line, i as c_int + 1) else { continue };
        if count == CAPACITY {
            let n = 32.max(count + count / 2);
            ENTRIES = reserve(ENTRIES, n)?;
            CAPACITY = n;
        }
        ENTRIES.add(count).write(entry);
        count += 1;
    }
    if count == 0 || count > c_int::MAX as usize {
        return None;
    }
    // 50% load; index + 1 leaves zero for empty slots. Inserting in file
    // order makes duplicate keys resolve to their first definition.
    let slots = count * 2;
    INDICES = reserve(INDICES, slots)?;
    INDICES.write_bytes(0, slots);
    for i in 0..count {
        let mut pos = hash((*ENTRIES.add(i)).key) % slots;
        while *INDICES.add(pos) != 0 {
            pos = (pos + 1) % slots;
        }
        *INDICES.add(pos) = i as u32 + 1;
    }
    SLOTS = slots;
    Some(count)
}

#[no_mangle]
pub unsafe extern "C" fn LOC_ParseText(text: *mut c_char) -> c_int {
    SLOTS = 0;
    free(TEXT.cast());
    TEXT = null_mut();
    if text.is_null() {
        return 0;
    }
    let size = CStr::from_ptr(text).to_bytes_with_nul().len();
    if let Some(count) = parse(core::slice::from_raw_parts_mut(text.cast(), size)) {
        TEXT = text;
        count as c_int
    } else {
        free(text.cast());
        0
    }
}

#[no_mangle]
pub unsafe extern "C" fn LOC_LookupRaw(key: Text) -> Text {
    if SLOTS == 0 || key.is_null() || *key != b'$' as c_char {
        return null();
    }
    let key = key.add(1);
    let mut pos = hash(key) % SLOTS;
    loop {
        let index = *INDICES.add(pos);
        if index == 0 {
            return null();
        }
        let entry = &*ENTRIES.add(index as usize - 1);
        if strcmp(key, entry.key) == 0 {
            return entry.value;
        }
        pos = (pos + 1) % SLOTS;
    }
}

#[no_mangle]
pub unsafe extern "C" fn LOC_Lookup(key: Text) -> Text {
    let value = LOC_LookupRaw(key);
    if value.is_null() { key } else { value }
}

// {} defaults to zero. Malformed braces remain literal.
unsafe fn placeholder(mut p: Text) -> Option<(c_int, Text)> {
    if *p != b'{' as c_char {
        return None;
    }
    p = p.add(1);
    let mut arg: c_int = 0;
    while (*p as u8).is_ascii_digit() {
        arg = arg.checked_mul(10)?.checked_add(*p as c_int - 48)?;
        p = p.add(1);
    }
    (*p == b'}' as c_char).then(|| (arg, p.add(1)))
}

#[no_mangle]
pub unsafe extern "C" fn LOC_HasPlaceholdersIn(mut s: Text) -> c_int {
    if SLOTS == 0 {
        return 0;
    }
    while *s != 0 {
        if placeholder(s).is_some() {
            return 1;
        }
        s = s.add(1);
    }
    0
}

#[no_mangle]
pub unsafe extern "C" fn LOC_FormatWith(
    mut format: Text, getarg: GetArg, userdata: *mut c_void, out: *mut c_char, len: usize,
) -> usize {
    if len == 0 {
        return 0;
    }
    let mut written = 0;
    while written < len - 1 && *format != 0 {
        if let Some((index, next)) = placeholder(format) {
            let insert = CStr::from_ptr(getarg(index, userdata)).to_bytes();
            let n = insert.len().min(len - 1 - written);
            ptr::copy_nonoverlapping(insert.as_ptr(), out.add(written).cast(), n);
            written += n;
            format = next;
        } else {
            *out.add(written) = *format;
            written += 1;
            format = format.add(1);
        }
    }
    *out.add(written) = 0;
    written
}

// Preserve Ironwail's byte consumption on malformed UTF-8 too: a bad
// continuation consumes that byte unless it was the string terminator.
unsafe fn read_codepoint(src: &mut *const u8) -> u32 {
    let first = **src;
    *src = src.add(1);
    if first < 0xc0 {
        return 0xfffd;
    }
    let width = first.leading_ones().min(6);
    let mut cp = (first & (0x7f >> width)) as u32;
    for _ in 1..width {
        let next = **src;
        if next == 0 {
            return 0xfffd;
        }
        *src = src.add(1);
        if next & 0x80 == 0 {
            return 0xfffd;
        }
        cp = (cp << 6) | (next & 63) as u32;
    }
    if width > 4 { 0xfffd } else { cp }
}

// Invert qchar_to_unicode, preferring the lowest nonzero qchar. These
// overrides take precedence over the Unidecode table; unknowns draw a box.
const BOX: [u8; 2] = [11, 0];
fn transliterate(cp: u32) -> [u8; 2] {
    match cp {
        0x00b7 => [5, 0],
        0x25a0 => BOX,
        0x25b6 => [13, 0],
        0x301a => [16, 0],
        0x301b => [17, 0],
        0x2190 => [127, 0],
        0x2022 => [133, 0],
        1..=127 => [cp as u8, 0],
        0x00a0..=0x024f => LATIN[cp as usize - 0x00a0],
        0x0400..=0x052f => CYRILLIC[cp as usize - 0x0400],
        0x2000..=0x206f => PUNCTUATION[cp as usize - 0x2000],
        _ => BOX,
    }
}

#[no_mangle]
pub unsafe extern "C" fn UTF8_ToQuake(dst: *mut c_char, maxbytes: usize, src: Text) -> usize {
    if maxbytes == 0 {
        return 0;
    }
    let mut src = src.cast::<u8>();
    let dst = dst.cast::<u8>();
    let mut n = 0;
    // No borrowed slice: src and dst may be identical. A two-character
    // replacement always consumes at least two bytes before writing.
    while n < maxbytes - 1 && *src != 0 {
        if *src < 128 {
            *dst.add(n) = *src;
            src = src.add(1);
            n += 1;
        } else {
            let [first, second] = transliterate(read_codepoint(&mut src));
            *dst.add(n) = first;
            n += 1;
            if second != 0 && n < maxbytes - 1 {
                *dst.add(n) = second;
                n += 1;
            }
        }
    }
    *dst.add(n) = 0;
    n + 1
}

// miniz is built with MINIZ_NO_STDIO. Keep the caller's FILE, including
// UTF-8 paths opened through Sys_fopen on Windows. The archive layout is
// the same one checked against miniz.h by the filesystem ABI tests.
extern "C" {
    #[cfg_attr(windows, link_name = "Sys_fopen")]
    fn fopen(path: Text, mode: Text) -> *mut c_void;
    fn fclose(f: *mut c_void) -> c_int;
    fn fseek(f: *mut c_void, offset: c_long, origin: c_int) -> c_int;
    fn ftell(f: *mut c_void) -> c_long;
    fn fread(buf: *mut c_void, size: usize, n: usize, f: *mut c_void) -> usize;
    fn mz_zip_reader_init(zip: *mut MzZipArchive, size: u64, flags: c_uint) -> c_int;
    fn mz_zip_reader_extract_file_to_heap(
        zip: *mut MzZipArchive, name: Text, len: *mut usize, flags: c_uint,
    ) -> *mut c_void;
    fn mz_zip_reader_end(zip: *mut MzZipArchive) -> c_int;
}

unsafe extern "C" fn zip_read(f: *mut c_void, offset: u64, buf: *mut c_void, n: usize) -> usize {
    if offset > c_long::MAX as u64 || fseek(f, offset as c_long, 0) != 0 {
        return 0;
    }
    fread(buf, 1, n, f)
}

#[no_mangle]
pub unsafe extern "C" fn LOC_ReadZipEntry(f: *mut c_void, name: Text) -> *mut c_char {
    if f.is_null() || fseek(f, 0, 2) != 0 {
        return null_mut();
    }
    let size = ftell(f);
    if size <= 0 {
        return null_mut();
    }
    let mut zip: MzZipArchive = zeroed();
    zip.m_pRead = Some(zip_read);
    zip.m_pIO_opaque = f;
    if mz_zip_reader_init(&mut zip, size as u64, 0) == 0 {
        return null_mut();
    }
    let mut len = 0;
    let data = mz_zip_reader_extract_file_to_heap(&mut zip, name, &mut len, 0);
    mz_zip_reader_end(&mut zip);
    if data.is_null() {
        return null_mut();
    }
    // miniz's default allocator is malloc; extend the same allocation.
    let Some(text) = len.checked_add(1).and_then(|n| reserve::<c_char>(data.cast(), n)) else {
        free(data);
        return null_mut();
    };
    *text.add(len) = 0;
    text
}

// Hexen II already owns `language` (gfx/language); the Quake VM's table
// follows quake_language and the lifetime of the mounted Quake PAK.
static mut LANGUAGE: CvarC = CvarC::new(c"quake_language", c"auto", CVAR_ARCHIVE);
static mut GENERATION: c_uint = 0;
static mut STALE: bool = true;

#[cfg(not(feature = "h2ded_target"))]
unsafe fn system_language() -> Text {
    #[repr(C)]
    struct Locale {
        language: Text,
        country: Text,
    }
    extern "C" {
        fn SDL_GetPreferredLocales(count: *mut c_int) -> *mut *mut Locale;
        fn SDL_free(ptr: *mut c_void);
    }
    let known = [
        (b"en", c"english"), (b"fr", c"french"), (b"de", c"german"),
        (b"it", c"italian"), (b"es", c"spanish"),
    ];
    let mut n = 0;
    let prefs = SDL_GetPreferredLocales(&mut n);
    let mut lang = c"english";
    if !prefs.is_null() {
        for i in 0..n {
            let code = (**prefs.add(i as usize)).language;
            if !code.is_null() {
                let bytes = CStr::from_ptr(code).to_bytes();
                if let Some((_, name)) = known.iter().find(|(id, _)| bytes.eq_ignore_ascii_case(*id)) {
                    lang = name;
                    break;
                }
            }
        }
        SDL_free(prefs.cast());
    }
    lang.as_ptr()
}

#[cfg(feature = "h2ded_target")]
fn system_language() -> Text {
    c"english".as_ptr()
}

fn parent(path: &[u8]) -> Option<&[u8]> {
    let end = path.iter().rposition(|&b| b == b'/' || (cfg!(windows) && b == b'\\'))?;
    Some(&path[..end])
}

unsafe fn read_kpf(file: Text) -> *mut c_char {
    let pak = CStr::from_ptr(FS_QuakePak()).to_bytes();
    let Some(id1) = parent(pak) else { return null_mut() };
    let mut path = [0; PATH_MAX];
    for dir in [parent(id1), Some(id1)].into_iter().flatten() {
        if !join(&mut path, &[dir, b"/QuakeEX.kpf"]) {
            continue;
        }
        let f = fopen(path.as_ptr(), c"rb".as_ptr());
        if f.is_null() {
            continue;
        }
        let text = LOC_ReadZipEntry(f, file);
        fclose(f);
        if !text.is_null() {
            return text;
        }
        CON_Printf(PRINT_DEVEL, c"No %s in %s\n".as_ptr(), file, path.as_ptr());
    }
    null_mut()
}

unsafe fn load(file: Text) -> bool {
    let mut text = FS_LoadMallocFile(file, null_mut()).cast::<c_char>();
    if text.is_null() {
        text = read_kpf(file);
    }
    if text.is_null() {
        return false;
    }
    let count = LOC_ParseText(text);
    if count == 0 {
        CON_Printf(0, c"No localized strings in file '%s'\n".as_ptr(), file);
        return false;
    }
    CON_Printf(PRINT_DEVEL, c"Loaded %d strings from '%s'\n".as_ptr(), count, file);
    true
}

unsafe fn refresh() {
    let generation = FS_QuakeGeneration();
    if !STALE && GENERATION == generation {
        return;
    }
    STALE = false;
    GENERATION = generation;
    LOC_ParseText(null_mut());
    if FS_QuakeMode() == FS_QUAKE_NONE || *FS_QuakePak() == 0 {
        return;
    }
    let mut lang = LANGUAGE.string.cast_const();
    if CStr::from_ptr(lang).to_bytes().eq_ignore_ascii_case(b"auto") {
        lang = system_language();
    }
    if !load(va(c"localization/loc_%s.txt".as_ptr(), lang)) {
        load(c"localization/loc_english.txt".as_ptr());
    }
}

unsafe extern "C" fn language_changed(_: *mut CvarC) {
    STALE = true;
}

#[no_mangle]
pub unsafe extern "C" fn LOC_Init() {
    INITIALIZED = true;
    Cvar_RegisterVariable(&raw mut LANGUAGE);
    Cvar_SetCallback(&raw mut LANGUAGE, Some(language_changed));
}

#[no_mangle]
pub unsafe extern "C" fn LOC_GetString(key: Text) -> Text {
    if key.is_null() || *key != b'$' as c_char {
        return key;
    }
    refresh();
    LOC_Lookup(key)
}

#[no_mangle]
pub unsafe extern "C" fn LOC_HasPlaceholders(s: Text) -> c_int {
    refresh();
    LOC_HasPlaceholdersIn(s)
}

#[no_mangle]
pub unsafe extern "C" fn LOC_Format(
    format: Text, getarg: GetArg, userdata: *mut c_void, out: *mut c_char, len: usize,
) -> usize {
    LOC_FormatWith(format, getarg, userdata, out, len)
}

// Ironwail d5979e28 Quake/unicode_translit.h (based on Unidecode).
// Two bytes per codepoint, starting at the indicated hex value. Only
// these three ranges have mappings; no 128 KiB runtime table is needed.
#[rustfmt::skip]
static LATIN: [[u8; 2]; 0x1b0] = [
    /* 00A0 */ *b" \0", *b"!\0", *b"C/", *b"PS", *b"$?", *b"Y=", *b"|\0", *b"SS",
    /* 00A8 */ *b"\"\0", BOX, *b"a\0", *b"<<", *b"!\0", BOX, BOX, *b"-\0",
    /* 00B0 */ BOX, *b"+-", *b"2\0", *b"3\0", *b"'\0", *b"u\0", *b"P\0", *b"*\0",
    /* 00B8 */ *b",\0", *b"1\0", *b"o\0", *b">>", BOX, BOX, BOX, *b"?\0",
    /* 00C0 */ *b"A\0", *b"A\0", *b"A\0", *b"A\0", *b"A\0", *b"A\0", *b"AE", *b"C\0",
    /* 00C8 */ *b"E\0", *b"E\0", *b"E\0", *b"E\0", *b"I\0", *b"I\0", *b"I\0", *b"I\0",
    /* 00D0 */ *b"D\0", *b"N\0", *b"O\0", *b"O\0", *b"O\0", *b"O\0", *b"O\0", *b"x\0",
    /* 00D8 */ *b"O\0", *b"U\0", *b"U\0", *b"U\0", *b"U\0", *b"Y\0", *b"Th", *b"ss",
    /* 00E0 */ *b"a\0", *b"a\0", *b"a\0", *b"a\0", *b"a\0", *b"a\0", *b"ae", *b"c\0",
    /* 00E8 */ *b"e\0", *b"e\0", *b"e\0", *b"e\0", *b"i\0", *b"i\0", *b"i\0", *b"i\0",
    /* 00F0 */ *b"d\0", *b"n\0", *b"o\0", *b"o\0", *b"o\0", *b"o\0", *b"o\0", *b"/\0",
    /* 00F8 */ *b"o\0", *b"u\0", *b"u\0", *b"u\0", *b"u\0", *b"y\0", *b"th", *b"y\0",
    /* 0100 */ *b"A\0", *b"a\0", *b"A\0", *b"a\0", *b"A\0", *b"a\0", *b"C\0", *b"c\0",
    /* 0108 */ *b"C\0", *b"c\0", *b"C\0", *b"c\0", *b"C\0", *b"c\0", *b"D\0", *b"d\0",
    /* 0110 */ *b"D\0", *b"d\0", *b"E\0", *b"e\0", *b"E\0", *b"e\0", *b"E\0", *b"e\0",
    /* 0118 */ *b"E\0", *b"e\0", *b"E\0", *b"e\0", *b"G\0", *b"g\0", *b"G\0", *b"g\0",
    /* 0120 */ *b"G\0", *b"g\0", *b"G\0", *b"g\0", *b"H\0", *b"h\0", *b"H\0", *b"h\0",
    /* 0128 */ *b"I\0", *b"i\0", *b"I\0", *b"i\0", *b"I\0", *b"i\0", *b"I\0", *b"i\0",
    /* 0130 */ *b"I\0", *b"i\0", *b"IJ", *b"ij", *b"J\0", *b"j\0", *b"K\0", *b"k\0",
    /* 0138 */ *b"k\0", *b"L\0", *b"l\0", *b"L\0", *b"l\0", *b"L\0", *b"l\0", *b"L\0",
    /* 0140 */ *b"l\0", *b"L\0", *b"l\0", *b"N\0", *b"n\0", *b"N\0", *b"n\0", *b"N\0",
    /* 0148 */ *b"n\0", *b"'n", *b"ng", *b"NG", *b"O\0", *b"o\0", *b"O\0", *b"o\0",
    /* 0150 */ *b"O\0", *b"o\0", *b"OE", *b"oe", *b"R\0", *b"r\0", *b"R\0", *b"r\0",
    /* 0158 */ *b"R\0", *b"r\0", *b"S\0", *b"s\0", *b"S\0", *b"s\0", *b"S\0", *b"s\0",
    /* 0160 */ *b"S\0", *b"s\0", *b"T\0", *b"t\0", *b"T\0", *b"t\0", *b"T\0", *b"t\0",
    /* 0168 */ *b"U\0", *b"u\0", *b"U\0", *b"u\0", *b"U\0", *b"u\0", *b"U\0", *b"u\0",
    /* 0170 */ *b"U\0", *b"u\0", *b"U\0", *b"u\0", *b"W\0", *b"w\0", *b"Y\0", *b"y\0",
    /* 0178 */ *b"Y\0", *b"Z\0", *b"z\0", *b"Z\0", *b"z\0", *b"Z\0", *b"z\0", *b"s\0",
    /* 0180 */ *b"b\0", *b"B\0", *b"B\0", *b"b\0", *b"6\0", *b"6\0", *b"O\0", *b"C\0",
    /* 0188 */ *b"c\0", *b"D\0", *b"D\0", *b"D\0", *b"d\0", *b"d\0", *b"3\0", *b"@\0",
    /* 0190 */ *b"E\0", *b"F\0", *b"f\0", *b"G\0", *b"G\0", *b"hv", *b"I\0", *b"I\0",
    /* 0198 */ *b"K\0", *b"k\0", *b"l\0", *b"l\0", *b"W\0", *b"N\0", *b"n\0", *b"O\0",
    /* 01A0 */ *b"O\0", *b"o\0", *b"OI", *b"oi", *b"P\0", *b"p\0", *b"YR", *b"2\0",
    /* 01A8 */ *b"2\0", *b"SH", *b"sh", *b"t\0", *b"T\0", *b"t\0", *b"T\0", *b"U\0",
    /* 01B0 */ *b"u\0", *b"Y\0", *b"V\0", *b"Y\0", *b"y\0", *b"Z\0", *b"z\0", *b"ZH",
    /* 01B8 */ *b"ZH", *b"zh", *b"zh", *b"2\0", *b"5\0", *b"5\0", *b"ts", *b"w\0",
    /* 01C0 */ *b"|\0", *b"||", *b"|=", *b"!\0", *b"DZ", *b"Dz", *b"dz", *b"LJ",
    /* 01C8 */ *b"Lj", *b"lj", *b"NJ", *b"Nj", *b"nj", *b"A\0", *b"a\0", *b"I\0",
    /* 01D0 */ *b"i\0", *b"O\0", *b"o\0", *b"U\0", *b"u\0", *b"U\0", *b"u\0", *b"U\0",
    /* 01D8 */ *b"u\0", *b"U\0", *b"u\0", *b"U\0", *b"u\0", *b"@\0", *b"A\0", *b"a\0",
    /* 01E0 */ *b"A\0", *b"a\0", *b"AE", *b"ae", *b"G\0", *b"g\0", *b"G\0", *b"g\0",
    /* 01E8 */ *b"K\0", *b"k\0", *b"O\0", *b"o\0", *b"O\0", *b"o\0", *b"ZH", *b"zh",
    /* 01F0 */ *b"j\0", *b"DZ", *b"Dz", *b"dz", *b"G\0", *b"g\0", *b"HV", *b"W\0",
    /* 01F8 */ *b"N\0", *b"n\0", *b"A\0", *b"a\0", *b"AE", *b"ae", *b"O\0", *b"o\0",
    /* 0200 */ *b"A\0", *b"a\0", *b"A\0", *b"a\0", *b"E\0", *b"e\0", *b"E\0", *b"e\0",
    /* 0208 */ *b"I\0", *b"i\0", *b"I\0", *b"i\0", *b"O\0", *b"o\0", *b"O\0", *b"o\0",
    /* 0210 */ *b"R\0", *b"r\0", *b"R\0", *b"r\0", *b"U\0", *b"u\0", *b"U\0", *b"u\0",
    /* 0218 */ *b"S\0", *b"s\0", *b"T\0", *b"t\0", *b"Y\0", *b"y\0", *b"H\0", *b"h\0",
    /* 0220 */ *b"N\0", *b"d\0", *b"OU", *b"ou", *b"Z\0", *b"z\0", *b"A\0", *b"a\0",
    /* 0228 */ *b"E\0", *b"e\0", *b"O\0", *b"o\0", *b"O\0", *b"o\0", *b"O\0", *b"o\0",
    /* 0230 */ *b"O\0", *b"o\0", *b"Y\0", *b"y\0", *b"l\0", *b"n\0", *b"t\0", *b"j\0",
    /* 0238 */ *b"db", *b"qp", *b"A\0", *b"C\0", *b"c\0", *b"L\0", *b"T\0", *b"s\0",
    /* 0240 */ *b"z\0", BOX, BOX, *b"B\0", *b"U\0", *b"^\0", *b"E\0", *b"e\0",
    /* 0248 */ *b"J\0", *b"j\0", *b"q\0", *b"q\0", *b"R\0", *b"r\0", *b"Y\0", *b"y\0",
];

#[rustfmt::skip]
static CYRILLIC: [[u8; 2]; 0x130] = [
    /* 0400 */ *b"Ie", *b"Io", *b"Dj", *b"Gj", *b"Ie", *b"Dz", *b"I\0", *b"Yi",
    /* 0408 */ *b"J\0", *b"Lj", *b"Nj", BOX, *b"Kj", *b"I\0", *b"U\0", BOX,
    /* 0410 */ *b"A\0", *b"B\0", *b"V\0", *b"G\0", *b"D\0", *b"E\0", *b"Zh", *b"Z\0",
    /* 0418 */ *b"I\0", *b"I\0", *b"K\0", *b"L\0", *b"M\0", *b"N\0", *b"O\0", *b"P\0",
    /* 0420 */ *b"R\0", *b"S\0", *b"T\0", *b"U\0", *b"F\0", *b"Kh", *b"Ts", *b"Ch",
    /* 0428 */ *b"Sh", BOX, *b"'\0", *b"Y\0", *b"'\0", *b"E\0", *b"Iu", *b"Ia",
    /* 0430 */ *b"a\0", *b"b\0", *b"v\0", *b"g\0", *b"d\0", *b"e\0", *b"zh", *b"z\0",
    /* 0438 */ *b"i\0", *b"i\0", *b"k\0", *b"l\0", *b"m\0", *b"n\0", *b"o\0", *b"p\0",
    /* 0440 */ *b"r\0", *b"s\0", *b"t\0", *b"u\0", *b"f\0", *b"kh", *b"ts", *b"ch",
    /* 0448 */ *b"sh", BOX, *b"'\0", *b"y\0", *b"'\0", *b"e\0", *b"iu", *b"ia",
    /* 0450 */ *b"ie", *b"io", *b"dj", *b"gj", *b"ie", *b"dz", *b"i\0", *b"yi",
    /* 0458 */ *b"j\0", *b"lj", *b"nj", BOX, *b"kj", *b"i\0", *b"u\0", BOX,
    /* 0460 */ *b"O\0", *b"o\0", *b"E\0", *b"e\0", *b"Ie", *b"ie", *b"E\0", *b"e\0",
    /* 0468 */ *b"Ie", *b"ie", *b"O\0", *b"o\0", *b"Io", *b"io", *b"Ks", *b"ks",
    /* 0470 */ *b"Ps", *b"ps", *b"F\0", *b"f\0", *b"Y\0", *b"y\0", *b"Y\0", *b"y\0",
    /* 0478 */ *b"u\0", *b"u\0", *b"O\0", *b"o\0", *b"O\0", *b"o\0", *b"Ot", *b"ot",
    /* 0480 */ *b"Q\0", *b"q\0", BOX, BOX, BOX, BOX, BOX, BOX,
    /* 0488 */ BOX, BOX, BOX, BOX, *b"\"\0", *b"\"\0", *b"R'", *b"r'",
    /* 0490 */ *b"G'", *b"g'", *b"G'", *b"g'", *b"G'", *b"g'", BOX, BOX,
    /* 0498 */ *b"Z'", *b"z'", *b"K'", *b"k'", *b"K'", *b"k'", *b"K'", *b"k'",
    /* 04A0 */ *b"K'", *b"k'", *b"N'", *b"n'", *b"Ng", *b"ng", *b"P'", *b"p'",
    /* 04A8 */ *b"Kh", *b"kh", *b"S'", *b"s'", *b"T'", *b"t'", *b"U\0", *b"u\0",
    /* 04B0 */ *b"U'", *b"u'", BOX, BOX, BOX, BOX, BOX, BOX,
    /* 04B8 */ BOX, BOX, *b"H\0", *b"h\0", *b"Ch", *b"ch", BOX, BOX,
    /* 04C0 */ *b"`\0", *b"Zh", *b"zh", *b"K'", *b"k'", BOX, BOX, *b"N'",
    /* 04C8 */ *b"n'", BOX, BOX, *b"Ch", *b"ch", BOX, BOX, BOX,
    /* 04D0 */ *b"a\0", *b"a\0", *b"A\0", *b"a\0", *b"Ae", *b"ae", *b"Ie", *b"ie",
    /* 04D8 */ *b"@\0", *b"@\0", *b"@\0", *b"@\0", *b"Zh", *b"zh", *b"Z\0", *b"z\0",
    /* 04E0 */ *b"Dz", *b"dz", *b"I\0", *b"i\0", *b"I\0", *b"i\0", *b"O\0", *b"o\0",
    /* 04E8 */ *b"O\0", *b"o\0", *b"O\0", *b"o\0", *b"E\0", *b"e\0", *b"U\0", *b"u\0",
    /* 04F0 */ *b"U\0", *b"u\0", *b"U\0", *b"u\0", *b"Ch", *b"ch", BOX, BOX,
    /* 04F8 */ *b"Y\0", *b"y\0", BOX, BOX, BOX, BOX, BOX, BOX,
    /* 0500 */ BOX, BOX, BOX, BOX, BOX, BOX, BOX, BOX,
    /* 0508 */ BOX, BOX, BOX, BOX, BOX, BOX, BOX, BOX,
    /* 0510 */ BOX, BOX, BOX, BOX, BOX, BOX, BOX, BOX,
    /* 0518 */ BOX, BOX, BOX, BOX, BOX, BOX, BOX, BOX,
    /* 0520 */ BOX, BOX, BOX, BOX, BOX, BOX, BOX, BOX,
    /* 0528 */ BOX, BOX, BOX, BOX, BOX, BOX, BOX, BOX,
];

#[rustfmt::skip]
static PUNCTUATION: [[u8; 2]; 0x70] = [
    /* 2000 */ *b" \0", *b" \0", *b" \0", *b" \0", *b" \0", *b" \0", *b" \0", *b" \0",
    /* 2008 */ *b" \0", *b" \0", *b" \0", *b" \0", BOX, BOX, BOX, BOX,
    /* 2010 */ *b"-\0", *b"-\0", *b"-\0", *b"-\0", *b"--", *b"--", *b"||", *b"_\0",
    /* 2018 */ *b"'\0", *b"'\0", *b",\0", *b"'\0", *b"\"\0", *b"\"\0", *b",,", *b"\"\0",
    /* 2020 */ *b"+\0", *b"++", *b"*\0", *b"*>", *b".\0", *b"..", BOX, *b".\0",
    /* 2028 */ *b"\n\0", *b"\n\n", BOX, BOX, BOX, BOX, BOX, *b" \0",
    /* 2030 */ *b"%0", BOX, *b"'\0", *b"''", BOX, *b"`\0", *b"``", BOX,
    /* 2038 */ *b"^\0", *b"<\0", *b">\0", *b"*\0", *b"!!", *b"!?", *b"-\0", *b"_\0",
    /* 2040 */ *b"-\0", *b"^\0", BOX, *b"--", *b"/\0", *b"-[", *b"]-", *b"??",
    /* 2048 */ *b"?!", *b"!?", *b"&\0", *b"PP", *b"(]", *b"[)", *b"*\0", BOX,
    /* 2050 */ BOX, BOX, *b"%\0", *b"~\0", BOX, BOX, BOX, BOX,
    /* 2058 */ BOX, BOX, BOX, BOX, BOX, BOX, BOX, *b" \0",
    /* 2060 */ BOX, BOX, BOX, BOX, BOX, BOX, BOX, BOX,
    /* 2068 */ BOX, BOX, BOX, BOX, BOX, BOX, BOX, BOX,
];
