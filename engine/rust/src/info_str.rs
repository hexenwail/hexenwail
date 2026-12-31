// SPDX-License-Identifier: GPL-2.0-or-later
//
// Rust replacement for engine/hexenworld/shared/info_str.c.
//
// Copyright (C) 1996-1997  Id Software, Inc.
// Copyright (C) 2026 Hexenwail contributors.
//
// Info strings are the backslash-separated key/value lists HexenWorld carries
// as `svs.info` (serverinfo), `localinfo` and each client's `userinfo`.  Three
// properties of the C original shape this port.
//
// 1. The file has two variants in one body, split by `#ifndef SERVERONLY`, and
//    only one of them has ever been compiled.  info_str.c appears in exactly
//    one CMake source list -- HWSV_SOURCES, engine/CMakeLists.txt -- and hwsv
//    is the only target built with SERVERONLY (and H2W).  Every Hexen II use of
//    Info_* sits inside `#if defined(H2W)` (pr_cmds.c, gl_model.c, pr_edict.c,
//    quakefs.c), so hexenwail and h2ded never reference these symbols at all.
//    The port therefore implements the SERVERONLY variant, and the fixture
//    generator (info_str/tests/gen_fixtures.sh) compiles the C exactly as hwsv
//    does, so the frozen values are the code that actually ships rather than
//    the client variant no binary in this tree contains.
//
//    The client variant differs only in the byte filter, Info_FilterChar
//    (filter_char here): it forces 7-bit characters except for the key
//    "name", lowercases "team" through q_strcasecmp, and needs neither
//    sv_highchars nor the q_ctype helpers.  If a client ever compiles this file
//    again, that branch has to be added here (and the q_strcasecmp/q_tolower
//    imports with it).
//
// 2. `Info_ValueForKey` owns real static state: `static char value[4][512]` and
//    `static int valueindex`.  The index rotates on EVERY call, including the
//    calls that return "" -- the rotation happens before anything is parsed --
//    so the four buffers exist to let two or more returned values be held at
//    once (Info_SetValueForKey's callers compare a value taken before a write
//    with one taken after: sv_main.c:1532, :1565, :1602).  Callers observe the
//    rotation, so it is part of the contract, and the fixture replay checks
//    successive calls rather than a single one.
//
// 3. The C reads the hwsv-only global `sv_highchars` directly. This port
//    predates the per-feature-set archives: it reads through Cvar_FindVar
//    because the former all-target archive could not reference that global.
//    Keep the proved-equivalent lookup (see sv_highchars_integer); the hwsv
//    archive now contains this module, while the client and h2ded archives do
//    not. A future hwsv-only port need not inherit this indirection.
//
// The parse order, the in-place rewrite boundaries (Info_RemoveKey's overlapping
// copy, Info_RemovePrefixedKeys restarting from the beginning), the
// filter-then-check order of the setters (#687)
// and the `> 13` retention are the contract, and the
// replay compares them across successive calls and against the caller's own
// buffer, not just against a return value.

#![deny(unsafe_op_in_unsafe_fn)]

use core::ffi::{c_char, c_int, c_uint, CStr};
use core::{mem::MaybeUninit, slice};

#[path = "info_pair.rs"]
mod info_pair;

/// Scratch width for lookup and printing, including the NUL.
const MAX_INFO_VALUE: usize = info_pair::WIDTH;

/// The `> 63` length rejection: keys and values must be < 64 characters.
const MAX_KEYVALUE: usize = 63;

/// `_PRINT_NORMAL` from engine/h2shared/printsys.h -- what the C's Con_Printf
/// macro passes as CON_Printf's first argument.
use crate::print_flags::PRINT_NORMAL;

const BACKSLASH: c_char = b'\\' as c_char;

#[cfg(feature = "cvar")]
use crate::cvar::Cvar_FindVar;
#[cfg(not(feature = "cvar"))]
extern "C" {
    fn Cvar_FindVar(var_name: *const c_char) -> *mut CvarC;
}

extern "C" {
    /// The real function behind the `Con_Printf(fmt, ...)` macro: every call
    /// site here passes _PRINT_NORMAL, exactly as the macro expands.
    fn CON_Printf(flags: c_uint, fmt: *const c_char, ...);

    fn strcmp(a: *const c_char, b: *const c_char) -> c_int;
}

//============================================================================
// cvar_t
//============================================================================

// `cvar_t` from engine/h2shared/cvar.h -- the HexenWorld server compiles the
// same header.  Only `integer` is ever read here, so the layout lives with the
// port that owns the type (cvar.rs); declaring it a second time would be a
// second thing to keep in step, and the CvarC_* layout accessors that
// check-rust-abi.sh compares with the real struct are exported from there too.
// cvar.rs is compiled whenever this module is (see lib.rs), which is what makes
// the import legal in an info_str-only build, the test crate's included.
#[cfg(not(feature = "cvar"))]
use crate::cvar::CvarC;

/// `sv_highchars.integer` from engine/hexenworld/server/sv_main.c, read through
/// the cvar table instead of the global.
///
/// The C reads the global directly and this module cannot (see the module
/// comment).  The two are the same value in every state the engine reaches,
/// and the reason is init ordering, not luck:
///
///   * `cvar_t sv_highchars = {"sv_highchars", "1", CVAR_NONE}` is registered by
///     pointer -- `Cvar_RegisterVariable(&sv_highchars)`, inside SV_InitLocal
///     (sv_main_hw.rs since #469 slice I2).  So Cvar_FindVar("sv_highchars") returns exactly
///     &sv_highchars after that call, and `.integer` is the same field of the
///     same object the C reads.
///   * Registration cannot fail or land on another variable: the two ways
///     Cvar_RegisterVariable bails out are an existing cvar of that name and a
///     command of that name, and everything that could create either -- server
///     configs (`exec server.cfg`) and the command line's +commands -- is
///     stuffed strictly after SV_InitLocal, by SV_Init's Cbuf_InsertText and
///     Cmd_StuffCmds_f.
///   * Before registration the two agree as well: Cvar_FindVar returns NULL
///     and the answer is 0, which is what the C global's `.integer` holds --
///     the brace initialiser sets only name, string and flags, so the rest of
///     the struct is zero.  That is the ordering that applies to any Info_ call
///     reached during init, and it is why NULL must map to 0 rather than to
///     "filtering off".
///
/// Cvar_VariableValue is NOT equivalent and is deliberately not used: it
/// returns the float `value`, so "0.5" would give 0.5 there while the C's
/// `.integer` is 0 -- opposite filtering decisions.
///
/// Read once per Info_SetValueForStarKey / Info_SetValueForKey call rather than
/// per filtered byte as the C does: the filter calls nothing that could set a
/// cvar, so the value cannot change inside it.
///
/// # Safety
/// Run on the engine thread with the cvar table stable during lookup.
pub(crate) unsafe fn sv_highchars_integer() -> c_int {
    // SAFETY: static terminated name; the caller serializes the cvar table.
    let var = unsafe { Cvar_FindVar(c"sv_highchars".as_ptr()) };

    if var.is_null() {
        0
    } else {
        // SAFETY: a hit is a registered cvar, still live on this thread.
        unsafe { (*var).integer }
    }
}

//============================================================================
// value buffers
//============================================================================

/// C: `static char value[4][512]` -- four rotation slots, so the value a caller
/// already holds is not overwritten by the next lookup.
static mut INFO_VALUE: [[c_char; MAX_INFO_VALUE]; 4] = [[0; MAX_INFO_VALUE]; 4];

/// C: `static int valueindex`.  Advanced at the top of every
/// Info_ValueForKey call, including calls that return "".
static mut INFO_VALUE_INDEX: usize = 0;

/// C returns a string literal `""` on every miss; that pointer is a different
/// object from the rotation slot, which is why the replay compares the
/// text and the pointer's slot, not the address.
const EMPTY: *const c_char = c"".as_ptr();

//============================================================================
// lookup
//============================================================================

/// `Info_ValueForKey`
///
/// # Safety
/// `s` and `key` must be readable C strings. Serialize access to the four
/// result slots; do not keep references into a slot across its reuse. A hit
/// borrows the slot until the fourth following lookup, including misses.
#[no_mangle]
pub unsafe extern "C" fn Info_ValueForKey(
    s: *const c_char,
    key: *const c_char,
) -> *const c_char {
    let mut pkey = [0 as c_char; MAX_INFO_VALUE];
    let mut s = s;

    // The rotation is unconditional and happens before any parsing, so a miss
    // still consumes a slot.
    // SAFETY: lookups are serialized. Use a raw pointer, not a borrow of the
    // array: callers may still hold pointers into any of the four slots.
    let value = unsafe {
        INFO_VALUE_INDEX = (INFO_VALUE_INDEX + 1) % 4;
        (&raw mut INFO_VALUE[INFO_VALUE_INDEX]).cast::<c_char>()
    };

    // SAFETY: `s` starts a C string. Only skip a non-NUL separator.
    if unsafe { *s } == BACKSLASH {
        s = s.wrapping_add(1);
    }

    loop {
        // SAFETY: each iteration starts at or before NUL. The local key and
        // rotating slot have WIDTH bytes. For input in that slot, the value
        // is copied forward from after the key, behind the read cursor.
        let Some(end) = (unsafe { info_pair::read::<false>(s, &mut pkey, value) }) else {
            return EMPTY;
        };
        s = end;

        // SAFETY: read terminated pkey. Compare now, after any slot write,
        // rather than keeping a borrow of the caller's key across it.
        if unsafe { strcmp(key, pkey.as_ptr()) } == 0 {
            return value;
        }

        // SAFETY: a successful server read ends on NUL or a separator.
        if unsafe { *s } == 0 {
            return EMPTY;
        }
        s = s.wrapping_add(1);
    }
}

//============================================================================
// removal
//============================================================================

/// `Info_RemoveKey` -- rewrites the caller's buffer in place.
///
/// # Safety
/// `s` must be an exclusively writable C string and `key` a readable one.
/// The two raw pointers may overlap; `key` is consumed before mutation.
#[no_mangle]
pub unsafe extern "C" fn Info_RemoveKey(s: *mut c_char, key: *const c_char) {
    // SAFETY: the caller supplies a terminated key, read only until the
    // search ends. In particular, it can be a suffix of the info string.
    let key = unsafe { CStr::from_ptr(key) }.to_bytes();
    if key.contains(&b'\\') {
        // SAFETY: literal format takes no arguments.
        unsafe { CON_Printf(PRINT_NORMAL, c"Can't use a key with a \\\n".as_ptr()) };
        return;
    }

    // SAFETY: read only through the caller's NUL, before mutating `s`.
    let info = unsafe { CStr::from_ptr(s) };
    let Some((start, end)) = text::find(info.to_bytes(), key) else {
        return;
    };
    let size = info.to_bytes_with_nul().len();
    // SAFETY: both shared borrows have ended. Only the initialized string
    // including its NUL is needed; the caller grants exclusive write access.
    let buf = unsafe { slice::from_raw_parts_mut(s.cast::<u8>(), size) };
    text::remove(buf, start, end);
}

/// `Info_RemovePrefixedKeys` -- rewrites the caller's buffer in place, possibly
/// several times: after each removal the walk restarts from the beginning.
///
/// # Safety
/// `start` must point to an exclusively writable C string.
#[no_mangle]
pub unsafe extern "C" fn Info_RemovePrefixedKeys(start: *mut c_char, prefix: c_char) {
    // SAFETY: measure just the initialized string, then borrow it exclusively
    // through the terminator. No engine calls occur during compaction.
    let size = unsafe { CStr::from_ptr(start) }.to_bytes_with_nul().len();
    // SAFETY: the preceding read has ended and all `size` bytes are writable.
    let buf = unsafe { slice::from_raw_parts_mut(start.cast::<u8>(), size) };
    text::remove_prefixed(buf, prefix as u8);
}

//============================================================================
// writing
//============================================================================

/// The size of C's `fkey[64]` / `fvalue[64]`: room for a 63-byte filtered key
/// or value and its NUL.  Longer ones are still measured, then rejected.
const FILTER_BUF: usize = 64;

/// `INFO_FOUND_BACKSLASH` / `INFO_FOUND_QUOTE`: what Info_FilterString saw.
const FOUND_BACKSLASH: c_int = 1;
const FOUND_QUOTE: c_int = 2;

mod text {
    #![forbid(unsafe_code)]

    use super::{
        c_char, c_int, CStr, MaybeUninit, FILTER_BUF, FOUND_BACKSLASH, FOUND_QUOTE,
        MAX_INFO_VALUE, MAX_KEYVALUE,
    };

    // `start` is the separator before the pair, or zero for a bare first
    // key. Leave the next separator for the next iteration. A dangling key
    // is not a pair, but a key followed by an empty value is.
    fn pair(s: &[u8], start: usize) -> Option<(&[u8], usize)> {
        let fields = &s[start..];
        let fields = fields.strip_prefix(b"\\").unwrap_or(fields);
        let split = fields.iter().position(|&c| c == b'\\')?;
        let rest = &fields[split + 1..];
        let value_len = rest.iter().position(|&c| c == b'\\').unwrap_or(rest.len());
        Some((&fields[..split], s.len() - rest.len() + value_len))
    }

    pub(super) fn find(s: &[u8], key: &[u8]) -> Option<(usize, usize)> {
        let mut start = 0;
        while let Some((pkey, end)) = pair(s, start) {
            if pkey == key {
                return Some((start, end));
            }
            start = end;
        }
        None
    }

    // Move the suffix including its NUL over the pair and its opening
    // separator. Do not touch the bytes left behind after the new NUL.
    pub(super) fn remove(buf: &mut [u8], start: usize, end: usize) {
        buf.copy_within(end.., start);
    }

    pub(super) fn remove_prefixed(buf: &mut [u8], prefix: u8) {
        let mut len = buf.len() - 1;
        let mut start = 0;
        while start < len {
            let Some((pkey, end)) = pair(&buf[..len], start) else { break };
            if pkey.first().copied().unwrap_or(0) == prefix {
                remove(&mut buf[..=len], start, end);
                len -= end - start;
                start = 0;
            } else {
                start = end;
            }
        }
    }

    // SERVERONLY: keep bytes above 13, or only 32..=127 after stripping the
    // high bit when sv_highchars is clear.
    pub(super) fn filter_char(highchars: c_int, mut c: c_int) -> c_int {
        if highchars == 0 {
            c &= 127;
            if c < 32 || c > 127 {
                return -1;
            }
        }
        if c > 13 {
            c
        } else {
            -1
        }
    }

    // Store at most 63 bytes but count and check *every* filtered byte.
    fn filter_string(
        highchars: c_int,
        src: &[u8],
        out: &mut [u8; FILTER_BUF],
        found: &mut c_int,
    ) -> usize {
        let mut len = 0;
        for &byte in src {
            let c = filter_char(highchars, byte as c_int);
            if c < 0 {
                continue;
            }
            if c == b'\\' as c_int {
                *found |= FOUND_BACKSLASH;
            } else if c == b'"' as c_int {
                *found |= FOUND_QUOTE;
            }
            if len < FILTER_BUF - 1 {
                out[len] = c as u8;
            }
            len += 1;
        }
        out[len.min(FILTER_BUF - 1)] = 0;
        len
    }

    pub(super) fn filter_pair(
        highchars: c_int,
        key: &[u8],
        value: &[u8],
        fkey: &mut [u8; FILTER_BUF],
        fvalue: &mut [u8; FILTER_BUF],
    ) -> Result<(usize, usize), &'static CStr> {
        let mut found = 0;
        let keylen = filter_string(highchars, key, fkey, &mut found);
        let valuelen = filter_string(highchars, value, fvalue, &mut found);
        if found & FOUND_BACKSLASH != 0 {
            return Err(c"Can't use keys or values with a \\\n");
        }
        if found & FOUND_QUOTE != 0 {
            return Err(c"Can't use keys or values with a \"\n");
        }
        if keylen > MAX_KEYVALUE || valuelen > MAX_KEYVALUE {
            return Err(c"Keys and values must be < 64 characters.\n");
        }
        Ok((keylen, valuelen))
    }

    // Spare capacity in the caller's buffer need not be initialized.
    pub(super) fn append(out: &mut [MaybeUninit<u8>], key: &[u8], value: &[u8]) {
        let mut i = 0;
        for field in [key, value] {
            out[i].write(b'\\');
            i += 1;
            for &byte in field {
                out[i].write(byte);
                i += 1;
            }
        }
        out[i].write(0);
    }

    pub(super) fn pad(key: &mut [c_char; MAX_INFO_VALUE], len: usize) {
        if len < 20 {
            key[len..20].fill(b' ' as c_char);
            key[20] = 0;
        }
    }
}

/// `Info_SetValueForStarKey` -- the SERVERONLY variant, which is the one hwsv
/// compiles.  See the module comment for the client variant's differences.
///
/// The key and value are filtered first and every check runs on what would be
/// stored (#687).  The old order checked the caller's strings, then filtered
/// while appending: a value made only of dropped bytes passed the empty test
/// and was written as `\key\` with nothing after it, misaligning every later
/// pair, and with sv_highchars 0 the high-bit strip turned 0xa2 and 0xdc into
/// the `"` and `\` the checks had just refused.  A value that filters to ""
/// deletes the key, as "" does.  A key that filters to "" is handled exactly
/// as the key "" is: stored as `\\value`, which reads back and removes as the
/// key "".
///
/// # Safety
/// Run on the engine thread. `s` must be an exclusively writable C string
/// with space for at least `maxsize` bytes. `key` and `value` must be readable
/// C strings through filtering; either may point into `s`.
#[no_mangle]
pub unsafe extern "C" fn Info_SetValueForStarKey(
    s: *mut c_char,
    key: *const c_char,
    value: *const c_char,
    maxsize: usize,
) {
    // SAFETY: the engine thread owns the cvar registry.
    let highchars = unsafe { sv_highchars_integer() };
    let mut fkey = [0u8; FILTER_BUF];
    let mut fvalue = [0u8; FILTER_BUF];

    // SAFETY: both inputs are C strings. Finish reading both into local
    // scratch before any removal, even when either input aliases `s`.
    let filtered = text::filter_pair(
        highchars,
        unsafe { CStr::from_ptr(key) }.to_bytes(),
        unsafe { CStr::from_ptr(value) }.to_bytes(),
        &mut fkey,
        &mut fvalue,
    );
    let (keylen, valuelen) = match filtered {
        Ok(lengths) => lengths,
        Err(message) => {
            // SAFETY: all validation errors are literal formats without `%`.
            unsafe { CON_Printf(PRINT_NORMAL, message.as_ptr()) };
            return;
        }
    };

    // SAFETY: the local key is terminated and the caller grants write access
    // to `s`. Remove first: a value that filters to "" deletes the old pair.
    unsafe { Info_RemoveKey(s, fkey.as_ptr().cast::<c_char>()) };
    if fvalue[0] == 0 {
        return;
    }

    // SAFETY: removal leaves `s` terminated, possibly at a new position.
    let len = unsafe { CStr::from_ptr(s) }.to_bytes().len();
    // The two filtered lengths are <= 63 and a CStr length is < isize::MAX.
    let added = keylen + 1 + valuelen + 1;
    if added + len >= maxsize {
        // SAFETY: literal format takes no arguments.
        unsafe { CON_Printf(PRINT_NORMAL, c"Info string length exceeded\n".as_ptr()) };
        return;
    }

    // SAFETY: the check reserves both separators and a new NUL. Only the
    // suffix starting at the old NUL is borrowed, and it may be uninitialized.
    let out = unsafe {
        slice::from_raw_parts_mut(s.add(len).cast::<MaybeUninit<u8>>(), added + 1)
    };
    text::append(out, &fkey[..keylen], &fvalue[..valuelen]);
}

/// `Info_SetValueForKey`.  The `*` test reads the first byte the key will be
/// stored with (#687): now that the filtered key also removes the old pair, a
/// dropped byte in front of the `*` (or 0xaa with sv_highchars 0) would
/// otherwise let a client's setinfo overwrite a server-owned `*` key.
///
/// # Safety
/// Same engine-thread, C string, capacity and overlap requirements as
/// [`Info_SetValueForStarKey`].
#[no_mangle]
pub unsafe extern "C" fn Info_SetValueForKey(
    s: *mut c_char,
    key: *const c_char,
    value: *const c_char,
    maxsize: usize,
) {
    // SAFETY: the engine thread owns the cvar registry.
    let highchars = unsafe { sv_highchars_integer() };
    let mut k = key;
    let mut c: c_int = -1;

    while c < 0 {
        // SAFETY: advance only past a non-NUL byte of the caller's key.
        let byte = unsafe { *k };
        if byte == 0 {
            break;
        }
        c = text::filter_char(highchars, byte as u8 as c_int);
        k = k.wrapping_add(1);
    }
    if c == b'*' as c_int {
        // SAFETY: literal format takes no arguments.
        unsafe { CON_Printf(PRINT_NORMAL, c"Can't set * keys\n".as_ptr()) };
        return;
    }

    // SAFETY: the caller provides the same buffers and engine-thread access.
    unsafe { Info_SetValueForStarKey(s, key, value, maxsize) };
}

/// `Info_Print`
///
/// # Safety
/// Run on the engine thread. `s` must remain a readable C string, including
/// after each console callback returns.
#[no_mangle]
pub unsafe extern "C" fn Info_Print(s: *const c_char) {
    let mut field = [0 as c_char; MAX_INFO_VALUE];
    let mut s = s;
    // SAFETY: `s` starts a C string. Skip only a non-NUL separator.
    if unsafe { *s } == BACKSLASH {
        s = s.wrapping_add(1);
    }

    // SAFETY: each step advances to a delimiter or just past a separator.
    while unsafe { *s } != 0 {
        // SAFETY: the input is terminated and separate from local scratch.
        let (len, boundary) = unsafe { info_pair::field(s, &mut field) };
        if boundary != 0 && boundary != BACKSLASH {
            return;
        }
        s = s.wrapping_add(len);
        text::pad(&mut field, len);
        // SAFETY: field is terminated after padding. Only local scratch is
        // passed to the console; no reference into `s` crosses the callback.
        unsafe { CON_Printf(PRINT_NORMAL, c"%s".as_ptr(), field.as_ptr()) };

        // SAFETY: the caller keeps this cursor readable across console output.
        if unsafe { *s } == 0 {
            // SAFETY: literal format takes no arguments.
            unsafe { CON_Printf(PRINT_NORMAL, c"MISSING VALUE\n".as_ptr()) };
            return;
        }

        s = s.wrapping_add(1);
        // SAFETY: just skipped a non-NUL byte; scratch is still disjoint.
        let (len, boundary) = unsafe { info_pair::field(s, &mut field) };
        if boundary != 0 && boundary != BACKSLASH {
            return;
        }
        s = s.wrapping_add(len + usize::from(boundary == BACKSLASH));
        // SAFETY: the just-read value is a terminated local string for `%s`.
        unsafe { CON_Printf(PRINT_NORMAL, c"%s\n".as_ptr(), field.as_ptr()) };
    }
}