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

#![deny(unsafe_op_in_unsafe_fn)]

use crate::cvar::{CvarC, CvarCallback};
use crate::quakefs::MzZipArchive;
use crate::quakestore::{join, PATH_MAX};
use core::ffi::{c_char, c_int, c_long, c_uint, c_void, CStr};
use core::mem::{size_of, zeroed};
use core::ptr::{self, null, null_mut};

type Text = *const c_char;
type GetArg = unsafe extern "C" fn(c_int, *mut c_void) -> Text;
use crate::print_flags::PRINT_DEVEL;
use crate::shared_consts::CVAR_ARCHIVE;
const FS_QUAKE_NONE: c_int = 0;

extern "C" {
    fn realloc(ptr: *mut c_void, size: usize) -> *mut c_void;
    fn free(ptr: *mut c_void);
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

// Offsets instead of interior pointers let lookup and collision probing stay
// inside the published text slice, with two machine words per entry as before.
struct Entry {
    key: usize,
    value: usize,
}

// Keep the single malloc'd text and its length together. Reuse scratch
// allocations across reloads, but publish the index only once complete.
static mut TEXT: *mut c_char = null_mut();
static mut TEXT_LEN: usize = 0;
static mut ENTRIES: *mut Entry = null_mut();
static mut CAPACITY: usize = 0;
static mut INDICES: *mut u32 = null_mut();
static mut SLOTS: usize = 0;

/// # Safety
/// `buffer` must be null or a uniquely owned malloc-family allocation.
/// `count` and T's size must be positive; T must be malloc-aligned.
unsafe fn reserve<T>(buffer: *mut T, count: usize) -> Option<*mut T> {
    let bytes = count.checked_mul(size_of::<T>())?;
    // SAFETY: the caller owns buffer and the nonzero size was checked above.
    let grown = unsafe { realloc(buffer.cast(), bytes) }.cast::<T>();
    (!grown.is_null()).then_some(grown)
}

mod text {
    #![forbid(unsafe_code)]

    use super::{c_int, Entry, LATIN, CYRILLIC, PUNCTUATION};

    // Ironwail's COM_HashString (FNV-1a). During index construction the
    // next key can follow the NUL, so stop hashing at the first terminator.
    fn hash(key: &[u8]) -> usize {
        let mut h = 0x811c9dc5u32;
        for &byte in key {
            if byte == 0 { break; }
            h = (h ^ byte as u32).wrapping_mul(0x01000193);
        }
        h as usize
    }

    fn whitespace(c: u8) -> bool {
        c == b' ' || (b'\t'..=b'\r').contains(&c)
    }

    // `line` includes the newline or final NUL. Split first: transliterating
    // an unterminated, unquoted value would rewrite the following lines.
    pub(super) fn parse_line(line: &mut [u8], mut report: impl FnMut(Option<u8>)) -> Option<(usize, usize, usize)> {
        let end = line.len() - 1;
        line[end] = 0;
        let mut start = 0;
        while matches!(line[start], b' ' | b'\t') {
            start += 1;
        }
        if line[start] == b'/' {
            if line[start + 1] != b'/' {
                report(None);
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
                        report(Some(c));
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
        Some((start, value, written))
    }

    // 50% load; index + 1 leaves zero for empty slots. File order makes
    // duplicate keys resolve to their first definition.
    pub(super) fn index(text: &[u8], entries: &[Entry], indices: &mut [u32]) {
        let slots = indices.len();
        for (i, entry) in entries.iter().enumerate() {
            let mut pos = hash(&text[entry.key..]) % slots;
            while indices[pos] != 0 {
                pos = (pos + 1) % slots;
            }
            indices[pos] = i as u32 + 1;
        }
    }

    pub(super) fn lookup(text: &[u8], entries: &[Entry], indices: &[u32], key: &[u8]) -> Option<usize> {
        if key.first() != Some(&b'$') { return None; }
        let key = &key[1..];
        let mut pos = hash(key) % indices.len();
        loop {
            let index = indices[pos];
            if index == 0 { return None; }
            let entry = &entries[index as usize - 1];
            // key includes the NUL; a mere prefix is not a match.
            if text[entry.key..].starts_with(key) {
                return Some(entry.value);
            }
            pos = (pos + 1) % indices.len();
        }
    }

    // Called after an opening brace. {} defaults to zero; overflow and
    // malformed braces leave the opening brace literal.
    pub(super) fn placeholder(mut next: impl FnMut() -> u8) -> Option<c_int> {
        let mut arg: c_int = 0;
        loop {
            let digit = next();
            if !digit.is_ascii_digit() {
                return (digit == b'}').then_some(arg);
            }
            arg = arg.checked_mul(10)?.checked_add(digit as c_int - 48)?;
        }
    }

    pub(super) fn has_placeholders(bytes: &[u8]) -> bool {
        for (i, &byte) in bytes.iter().enumerate() {
            if byte == b'{' {
                let mut tail = bytes[i + 1..].iter().copied();
                if placeholder(|| tail.next().unwrap_or(0)).is_some() {
                    return true;
                }
            }
        }
        false
    }

    // Preserve Ironwail's byte consumption on malformed UTF-8 too: a bad
    // continuation consumes that byte unless it was the string terminator.
    fn read_codepoint(first: u8, mut read: impl FnMut() -> u8) -> u32 {
        if first < 0xc0 {
            return 0xfffd;
        }
        let width = first.leading_ones().min(6);
        let mut cp = (first & (0x7f >> width)) as u32;
        for _ in 1..width {
            let next = read();
            if next == 0 {
                return 0xfffd;
            }
            if next & 0x80 == 0 {
                return 0xfffd;
            }
            cp = (cp << 6) | (next & 63) as u32;
        }
        if width > 4 { 0xfffd } else { cp }
    }

    // Invert qchar_to_unicode, preferring the lowest nonzero qchar. These
    // overrides take precedence over the Unidecode table; unknowns draw a box.
    pub(super) const BOX: [u8; 2] = [11, 0];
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

    // The source may also be the destination. Consume a whole codepoint
    // before emitting either byte; replacements never overtake unread input.
    pub(super) fn convert(maxbytes: usize, mut read: impl FnMut() -> u8, mut write: impl FnMut(u8)) -> usize {
        let mut n = 0;
        while n < maxbytes - 1 {
            let first = read();
            if first == 0 { break; }
            if first < 128 {
                write(first);
                n += 1;
            } else {
                let [first, second] = transliterate(read_codepoint(first, &mut read));
                write(first);
                n += 1;
                if second != 0 && n < maxbytes - 1 {
                    write(second);
                    n += 1;
                }
            }
        }
        write(0);
        n + 1
    }

    fn parent(path: &[u8]) -> Option<&[u8]> {
        let end = path.iter().rposition(|&b| b == b'/' || (cfg!(windows) && b == b'\\'))?;
        Some(&path[..end])
    }

    pub(super) fn kpf_path(pak: &[u8], candidate: usize, path: &mut crate::quakestore::Path) -> bool {
        let Some(id1) = parent(pak) else { return false };
        let Some(dir) = [parent(id1), Some(id1)].into_iter().flatten().nth(candidate) else {
            return false;
        };
        super::join(path, &[dir, b"/QuakeEX.kpf"])
    }
}

use text::BOX;

/// # Safety
/// The engine thread must own the unpublished table and scratch buffers.
/// Diagnostic hooks must not reenter parsing or access the input allocation.
unsafe fn parse(text: &mut [u8]) -> Option<usize> {
    let skip = if text.starts_with(b"\xef\xbb\xbf") { 3 } else { 0 };
    let mut count = 0;
    let mut offset = skip;
    for (i, line) in text[skip..].split_inclusive_mut(|&b| b == b'\n').enumerate() {
        let start = offset;
        offset += line.len();
        let number = i as c_int + 1;
        let fields = text::parse_line(line, |escape| {
            // SAFETY: the diagnostic sink runs synchronously on the engine
            // thread. Only c_int values matching the literal format escape.
            unsafe {
                if let Some(c) = escape {
                    diagnostic!(c"LOC_LoadFile: unrecognized escape sequence \\%c on line %d\n", c as c_int, number);
                } else {
                    diagnostic!(c"LOC_LoadFile: malformed comment on line %d\n", number);
                }
            }
        });
        let Some((key, value, written)) = fields else { continue };
        let dst = line[value..=written].as_mut_ptr().cast();
        // SAFETY: parse_line terminated the value at written. Conversion may
        // alias its input and cannot reach any following line.
        unsafe { UTF8_ToQuake(dst, written - value + 1, dst); }
        // SAFETY: the scratch table is unpublished and engine-thread owned.
        if count == unsafe { CAPACITY } {
            let n = 32.max(count + count / 2);
            // SAFETY: only replace the live buffer on successful growth.
            unsafe {
                ENTRIES = reserve(ENTRIES, n)?;
                CAPACITY = n;
            }
        }
        let entry = Entry { key: start + key, value: start + value };
        // SAFETY: count is now below capacity. Both offsets are into text.
        unsafe { ENTRIES.add(count).write(entry) };
        count += 1;
    }
    if count == 0 || count > c_int::MAX as usize {
        return None;
    }
    let slots = count * 2;
    // SAFETY: the entries prefix was initialized above; initialize every
    // index before making the disjoint scratch allocations into slices.
    let (entries, indices) = unsafe {
        INDICES = reserve(INDICES, slots)?;
        INDICES.write_bytes(0, slots);
        (core::slice::from_raw_parts(ENTRIES, count),
         core::slice::from_raw_parts_mut(INDICES, slots))
    };
    text::index(text, entries, indices);
    Some(count)
}

/// # Safety
/// On the engine thread transfer a distinct, writable, malloc-owned C string
/// or null. All old lookup results expire. Diagnostics must not reenter the
/// parser or access its input.
#[no_mangle]
pub unsafe extern "C" fn LOC_ParseText(text: *mut c_char) -> c_int {
    // SAFETY: withdraw the index before releasing the previous owned text.
    unsafe {
        SLOTS = 0;
        free(TEXT.cast());
        TEXT = null_mut();
        TEXT_LEN = 0;
    }
    if text.is_null() {
        return 0;
    }
    // SAFETY: the input is terminated and uniquely transferred to us.
    let size = unsafe { CStr::from_ptr(text) }.to_bytes_with_nul().len();
    // SAFETY: the old index is unpublished; the measured input is exclusively
    // writable through its terminator for the duration of parsing.
    let parsed = unsafe { parse(core::slice::from_raw_parts_mut(text.cast(), size)) };
    if let Some(count) = parsed {
        // SAFETY: publish the completed buffers together on the engine thread.
        unsafe {
            TEXT = text;
            TEXT_LEN = size;
            SLOTS = count * 2;
        }
        count as c_int
    } else {
        // SAFETY: failure did not publish or otherwise release this input.
        unsafe { free(text.cast()) };
        0
    }
}

/// # Safety
/// Engine thread only. `key` is null or a live C string. Results point into
/// the current table and expire on the next parse or refresh.
#[no_mangle]
pub unsafe extern "C" fn LOC_LookupRaw(key: Text) -> Text {
    // SAFETY: nonzero SLOTS means a complete table was published.
    let slots = unsafe { SLOTS };
    if slots == 0 || key.is_null() {
        return null();
    }
    // SAFETY: no callbacks while borrowed. Publication initialized the text,
    // exactly slots/2 entries and slots indices; the caller supplies the key.
    let (text, entries, indices, key) = unsafe {
        (core::slice::from_raw_parts(TEXT.cast::<u8>(), TEXT_LEN),
         core::slice::from_raw_parts(ENTRIES, slots / 2),
         core::slice::from_raw_parts(INDICES, slots),
         CStr::from_ptr(key).to_bytes_with_nul())
    };
    match text::lookup(text, entries, indices, key) {
        Some(offset) => text[offset..].as_ptr().cast(),
        None => null(),
    }
}

/// # Safety
/// Same as `LOC_LookupRaw`. On a miss the returned key borrows caller storage.
#[no_mangle]
pub unsafe extern "C" fn LOC_Lookup(key: Text) -> Text {
    // SAFETY: this function forwards the same key and thread contract.
    let value = unsafe { LOC_LookupRaw(key) };
    if value.is_null() { key } else { value }
}

/// # Safety
/// On the engine thread provide a live C string whenever a table is active.
#[no_mangle]
pub unsafe extern "C" fn LOC_HasPlaceholdersIn(s: Text) -> c_int {
    // SAFETY: publication and all reads are confined to the engine thread.
    if unsafe { SLOTS } == 0 {
        return 0;
    }
    // SAFETY: with an active table s is a caller-provided C string.
    let bytes = unsafe { CStr::from_ptr(s) }.to_bytes();
    text::has_placeholders(bytes) as c_int
}

/// # Safety
/// For nonzero len provide a terminated format and len writable output bytes.
/// `getarg` must accept every parsed index and userdata and return a readable
/// C string disjoint from the destination. Format and output storage must
/// survive callbacks; no borrow into either spans a call.
#[no_mangle]
pub unsafe extern "C" fn LOC_FormatWith(
    mut format: Text, getarg: GetArg, userdata: *mut c_void, out: *mut c_char, len: usize,
) -> usize {
    if len == 0 {
        return 0;
    }
    let mut written = 0;
    while written < len - 1 {
        // SAFETY: format advances only over non-NUL bytes of the live string.
        let byte = unsafe { *format };
        if byte == 0 { break; }
        let mut next = format.wrapping_add(1);
        if byte as u8 == b'{' {
            let arg = text::placeholder(|| {
                // SAFETY: placeholder stops on the first nondigit, including NUL.
                let b = unsafe { *next } as u8;
                next = next.wrapping_add(1);
                b
            });
            if let Some(index) = arg {
                // SAFETY: invoke the caller's callback without any format or
                // output reference live. Consume its result before the next one.
                let insert = unsafe { CStr::from_ptr(getarg(index, userdata)) }.to_bytes();
                let n = insert.len().min(len - 1 - written);
                // SAFETY: at most the remaining capacity, with no overlap.
                unsafe { ptr::copy_nonoverlapping(insert.as_ptr(), out.add(written).cast(), n) };
                written += n;
                format = next;
                continue;
            }
        }
        // SAFETY: written is strictly below len - 1, leaving room for NUL.
        unsafe { *out.add(written) = byte };
        written += 1;
        format = format.wrapping_add(1);
    }
    // SAFETY: every branch maintained written < len.
    unsafe { *out.add(written) = 0 };
    written
}

/// # Safety
/// For nonzero maxbytes, `src` is a live C string and `dst` has maxbytes
/// writable bytes. The two buffers may be identical or disjoint.
#[no_mangle]
pub unsafe extern "C" fn UTF8_ToQuake(dst: *mut c_char, maxbytes: usize, src: Text) -> usize {
    if maxbytes == 0 {
        return 0;
    }
    let mut src = src.cast::<u8>();
    let mut dst = dst.cast::<u8>();
    text::convert(maxbytes, || {
        // SAFETY: stop at (and never advance past) the input NUL. Use only
        // raw pointers because the conversion may be in place.
        let byte = unsafe { *src };
        if byte != 0 { src = src.wrapping_add(1); }
        byte
    }, |byte| {
        // SAFETY: convert emits at most maxbytes bytes including the NUL.
        unsafe { *dst = byte };
        dst = dst.wrapping_add(1);
    })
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

/// # Safety
/// miniz must supply the live FILE from LOC_ReadZipEntry and a writable
/// output region of n bytes.
unsafe extern "C" fn zip_read(f: *mut c_void, offset: u64, buf: *mut c_void, n: usize) -> usize {
    // SAFETY: the callback borrows the open stream; reject unrepresentable offsets.
    if offset > c_long::MAX as u64 || unsafe { fseek(f, offset as c_long, 0) != 0 } {
        return 0;
    }
    // SAFETY: miniz provides n bytes of writable storage.
    unsafe { fread(buf, 1, n, f) }
}

/// # Safety
/// Supply a null or exclusively borrowed binary FILE and a terminated member
/// name. The caller retains the stream and owns any returned malloc buffer.
#[no_mangle]
pub unsafe extern "C" fn LOC_ReadZipEntry(f: *mut c_void, name: Text) -> *mut c_char {
    // SAFETY: the short circuit excludes null before seeking the borrowed FILE.
    if f.is_null() || unsafe { fseek(f, 0, 2) } != 0 {
        return null_mut();
    }
    // SAFETY: the stream remains open and positioned at its end.
    let size = unsafe { ftell(f) };
    if size <= 0 {
        return null_mut();
    }
    // SAFETY: miniz specifies an all-zero initial archive; its Rust mirror
    // uses nullable function pointers and zero-valid scalar fields.
    let mut zip: MzZipArchive = unsafe { zeroed() };
    zip.m_pRead = Some(zip_read);
    zip.m_pIO_opaque = f;
    // SAFETY: the reader and its FILE stay live through extraction and end.
    if unsafe { mz_zip_reader_init(&mut zip, size as u64, 0) } == 0 {
        return null_mut();
    }
    let mut len = 0;
    // SAFETY: the initialized reader is exclusively borrowed, name is a live
    // C string, and extraction returns storage independent of the reader.
    let data = unsafe {
        let data = mz_zip_reader_extract_file_to_heap(&mut zip, name, &mut len, 0);
        mz_zip_reader_end(&mut zip);
        data
    };
    if data.is_null() {
        return null_mut();
    }
    // miniz's default allocator is malloc; extend the same allocation.
    // SAFETY: extraction transferred sole ownership, and the size includes NUL.
    let Some(text) = len.checked_add(1).and_then(|n| unsafe { reserve::<c_char>(data.cast(), n) }) else {
        // SAFETY: failed growth leaves the original allocation with us.
        unsafe { free(data) };
        return null_mut();
    };
    // SAFETY: reserve added this byte after the extracted payload.
    unsafe { *text.add(len) = 0 };
    text
}

// Hexen II already owns `language` (gfx/language); the Quake VM's table
// follows quake_language and the lifetime of the mounted Quake PAK.
static mut LANGUAGE: CvarC = CvarC::new(c"quake_language", c"auto", CVAR_ARCHIVE);
static mut GENERATION: c_uint = 0;
static mut STALE: bool = true;

#[cfg(not(feature = "h2ded_target"))]
fn system_language() -> Text {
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
    // SAFETY: SDL writes the count to the supplied local and returns one
    // allocation holding the list and all of its locale strings.
    let prefs = unsafe { SDL_GetPreferredLocales(&mut n) };
    let mut lang = c"english";
    if !prefs.is_null() {
        for i in 0..n {
            // SAFETY: n counts initialized locale pointers owned by prefs.
            let code = unsafe { (**prefs.add(i as usize)).language };
            if !code.is_null() {
                // SAFETY: SDL guarantees a terminated code until SDL_free.
                let bytes = unsafe { CStr::from_ptr(code) }.to_bytes();
                if let Some((_, name)) = known.iter().find(|(id, _)| bytes.eq_ignore_ascii_case(*id)) {
                    lang = name;
                    break;
                }
            }
        }
        // SAFETY: no SDL-owned string escapes; lang references a literal.
        unsafe { SDL_free(prefs.cast()) };
    }
    lang.as_ptr()
}

#[cfg(feature = "h2ded_target")]
fn system_language() -> Text {
    c"english".as_ptr()
}

/// # Safety
/// Run on the engine thread with a live, terminated member name.
unsafe fn read_kpf(file: Text) -> *mut c_char {
    let mut path = [0; PATH_MAX];
    for candidate in 0..2 {
        // SAFETY: the mount supplies a C string. Resolve one candidate at a
        // time so no path borrow survives I/O or the console callback.
        let pak = unsafe { CStr::from_ptr(FS_QuakePak()) };
        if !text::kpf_path(pak.to_bytes(), candidate, &mut path) {
            continue;
        }
        // SAFETY: join terminated the path; mode is a C literal.
        let f = unsafe { fopen(path.as_ptr(), c"rb".as_ptr()) };
        if f.is_null() {
            continue;
        }
        // SAFETY: we own the opened stream, borrow it for one extraction,
        // then close it regardless of whether the member was found.
        let text = unsafe {
            let text = LOC_ReadZipEntry(f, file);
            fclose(f);
            text
        };
        if !text.is_null() {
            return text;
        }
        // SAFETY: file and path are live C strings matching the format.
        unsafe { CON_Printf(PRINT_DEVEL, c"No %s in %s\n".as_ptr(), file, path.as_ptr()) };
    }
    null_mut()
}

/// # Safety
/// The engine thread must supply a terminated file name that survives the
/// load and callbacks, with no outstanding users of old localization data.
unsafe fn load(file: Text) -> bool {
    // SAFETY: the file name is live and the optional path ID is not requested.
    let mut text = unsafe { FS_LoadMallocFile(file, null_mut()) }.cast::<c_char>();
    if text.is_null() {
        // SAFETY: the same engine-thread and file name contract applies.
        text = unsafe { read_kpf(file) };
    }
    if text.is_null() {
        return false;
    }
    // SAFETY: either loader produced a unique, terminated malloc allocation.
    let count = unsafe { LOC_ParseText(text) };
    if count == 0 {
        // SAFETY: the original file name matches the literal %s.
        unsafe { CON_Printf(0, c"No localized strings in file '%s'\n".as_ptr(), file) };
        return false;
    }
    // SAFETY: count is c_int and file is the live C string for %s.
    unsafe { CON_Printf(PRINT_DEVEL, c"Loaded %d strings from '%s'\n".as_ptr(), count, file) };
    true
}

/// # Safety
/// Called after LOC_Init on the engine thread. Any previous table results
/// may be invalidated, including by a load triggered by this refresh.
unsafe fn refresh() {
    // SAFETY: engine-thread mount query and comparison with the last load.
    let generation = unsafe { FS_QuakeGeneration() };
    // SAFETY: the stale flag and recorded generation have no concurrent writers.
    if unsafe { !STALE && GENERATION == generation } {
        return;
    }
    // SAFETY: record this attempt before calling out so a subsequent cvar
    // callback can mark it stale again. No static reference spans the reload.
    unsafe {
        STALE = false;
        GENERATION = generation;
        LOC_ParseText(null_mut());
    }
    // SAFETY: the mount query returns a readable string in Quake mode.
    if unsafe { FS_QuakeMode() == FS_QUAKE_NONE || *FS_QuakePak() == 0 } {
        return;
    }
    // SAFETY: the registered cvar owns a live C string. Finish inspecting it
    // before any further engine calls.
    let mut lang = unsafe { LANGUAGE.string.cast_const() };
    // SAFETY: no callback has intervened since reading the cvar.
    if unsafe { CStr::from_ptr(lang) }.to_bytes().eq_ignore_ascii_case(b"auto") {
        lang = system_language();
    }
    // SAFETY: the cvar or a language literal supplies the single %s. Use
    // the engine's formatted C string immediately, without retaining a borrow.
    let file = unsafe { va(c"localization/loc_%s.txt".as_ptr(), lang) };
    // SAFETY: refresh owns the localization table throughout the load.
    if !unsafe { load(file) } {
        // SAFETY: same ownership and a static fallback name.
        unsafe { load(c"localization/loc_english.txt".as_ptr()); }
    }
}

/// # Safety
/// The cvar subsystem must invoke this callback on the engine thread.
unsafe extern "C" fn language_changed(_: *mut CvarC) {
    // SAFETY: the callback is serialized with refresh on the engine thread.
    unsafe {
        STALE = true;
    }
}

/// # Safety
/// Initialize once on the engine thread after the cvar system is available.
#[no_mangle]
pub unsafe extern "C" fn LOC_Init() {
    // SAFETY: initialization precedes any parser diagnostics.
    unsafe { INITIALIZED = true };
    let var = &raw mut LANGUAGE;
    // SAFETY: the static cvar outlives registration and its callback. No
    // Rust reference to it is held over either engine call.
    unsafe {
        Cvar_RegisterVariable(var);
        Cvar_SetCallback(var, Some(language_changed));
    }
}

/// # Safety
/// Run on the engine thread after LOC_Init. A non-null key must be a C
/// string that survives refresh. A translation expires on the next reload;
/// an untranslated result aliases the original key.
#[no_mangle]
pub unsafe extern "C" fn LOC_GetString(key: Text) -> Text {
    // SAFETY: a non-null key provides at least its first byte.
    if key.is_null() || unsafe { *key } != b'$' as c_char {
        return key;
    }
    // SAFETY: the caller permits invalidating earlier lookup results.
    unsafe { refresh() };
    // SAFETY: key remains readable after refresh.
    unsafe { LOC_Lookup(key) }
}

/// # Safety
/// Run after LOC_Init on the engine thread; s must remain a C string across
/// any table reload triggered by this call.
#[no_mangle]
pub unsafe extern "C" fn LOC_HasPlaceholders(s: Text) -> c_int {
    // SAFETY: the caller permits invalidating earlier lookup results.
    unsafe { refresh() };
    // SAFETY: s remains readable after refresh.
    unsafe { LOC_HasPlaceholdersIn(s) }
}

/// # Safety
/// The format, output, callback, userdata and returned strings must satisfy
/// the same lifetime and capacity requirements as `LOC_FormatWith`.
#[no_mangle]
pub unsafe extern "C" fn LOC_Format(
    format: Text, getarg: GetArg, userdata: *mut c_void, out: *mut c_char, len: usize,
) -> usize {
    // SAFETY: this ABI entry point forwards the unchanged formatting contract.
    unsafe { LOC_FormatWith(format, getarg, userdata, out, len) }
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
