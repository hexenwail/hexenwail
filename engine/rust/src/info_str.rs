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
// The rest is deliberately literal: statement order, the parse loops, the
// in-place rewrite boundaries (Info_RemoveKey's memmove, Info_RemovePrefixedKeys
// restarting from `start`), the filter-then-check order of the setters (#687)
// and the `> 13` retention are the contract, and the
// replay compares them across successive calls and against the caller's own
// buffer, not just against a return value.

use core::ffi::{c_char, c_int, c_uint, c_void};

/// C's `pkey[512]` and `value[512]` in the parse loops, and the width of one
/// Info_ValueForKey rotation slot (`static char value[4][512]`).
const MAX_INFO_VALUE: usize = 512;

/// The `> 63` length rejection: keys and values must be < 64 characters.
const MAX_KEYVALUE: usize = 63;

/// `_PRINT_NORMAL` from engine/h2shared/printsys.h -- what the C's Con_Printf
/// macro passes as CON_Printf's first argument.
const PRINT_NORMAL: c_uint = 0;

const BACKSLASH: c_char = b'\\' as c_char;

extern "C" {
    /// The real function behind the `Con_Printf(fmt, ...)` macro: every call
    /// site here passes _PRINT_NORMAL, exactly as the macro expands.
    fn CON_Printf(flags: c_uint, fmt: *const c_char, ...);

    /// Declared in engine/h2shared/cvar.h, defined in cvar.c, which both
    /// COMMON_SOURCES (hexenwail, h2ded) and HWSV_SOURCES compile -- so unlike
    /// the sv_highchars global it stands in, this symbol exists in every target
    /// that links this archive.
    fn Cvar_FindVar(var_name: *const c_char) -> *mut CvarC;

    fn strstr(haystack: *const c_char, needle: *const c_char) -> *mut c_char;
    fn strlen(s: *const c_char) -> usize;
    fn strcmp(a: *const c_char, b: *const c_char) -> c_int;
    fn memmove(dst: *mut c_void, src: *const c_void, n: usize) -> *mut c_void;
    fn memset(dst: *mut c_void, value: c_int, n: usize) -> *mut c_void;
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
pub(crate) unsafe fn sv_highchars_integer() -> c_int {
    let var = Cvar_FindVar(c"sv_highchars".as_ptr());

    if var.is_null() {
        0
    } else {
        (*var).integer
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
#[no_mangle]
pub unsafe extern "C" fn Info_ValueForKey(
    s: *const c_char,
    key: *const c_char,
) -> *const c_char {
    let mut pkey = [0 as c_char; MAX_INFO_VALUE];
    let mut s = s;

    // The rotation is unconditional and happens before any parsing, so a miss
    // still consumes a slot.
    INFO_VALUE_INDEX = (INFO_VALUE_INDEX + 1) % 4;

    if *s == BACKSLASH {
        s = s.add(1);
    }

    loop {
        let mut o = pkey.as_mut_ptr();
        while *s != BACKSLASH {
            if *s == 0 {
                return EMPTY;
            }
            *o = *s;
            o = o.add(1);
            s = s.add(1);
        }
        *o = 0;
        s = s.add(1);

        let value = (&raw mut INFO_VALUE[INFO_VALUE_INDEX]).cast::<c_char>();

        // The C repeats `if (!*s) return ""` inside this loop, which the loop
        // condition already covers; there is no other exit.
        let mut o = value;
        while *s != BACKSLASH && *s != 0 {
            *o = *s;
            o = o.add(1);
            s = s.add(1);
        }
        *o = 0;

        if strcmp(key, pkey.as_ptr()) == 0 {
            return value;
        }

        if *s == 0 {
            return EMPTY;
        }
        s = s.add(1);
    }
}

//============================================================================
// removal
//============================================================================

/// `Info_RemoveKey` -- rewrites the caller's buffer in place.
#[no_mangle]
pub unsafe extern "C" fn Info_RemoveKey(s: *mut c_char, key: *const c_char) {
    let mut pkey = [0 as c_char; MAX_INFO_VALUE];
    let mut value = [0 as c_char; MAX_INFO_VALUE];
    let mut s = s;

    if !strstr(key, c"\\".as_ptr()).is_null() {
        CON_Printf(
            PRINT_NORMAL,
            c"Can't use a key with a \\\n".as_ptr(),
        );
        return;
    }

    loop {
        // Where this pair begins: the separator that precedes it, or the
        // pair's own first byte when it is the first pair in the string.  The
        // memmove below starts here, which is why removing a pair also removes
        // the separator before it.
        let start = s;
        if *s == BACKSLASH {
            s = s.add(1);
        }

        let mut o = pkey.as_mut_ptr();
        while *s != BACKSLASH {
            if *s == 0 {
                return;
            }
            *o = *s;
            o = o.add(1);
            s = s.add(1);
        }
        *o = 0;
        s = s.add(1);

        let mut o = value.as_mut_ptr();
        while *s != BACKSLASH && *s != 0 {
            *o = *s;
            o = o.add(1);
            s = s.add(1);
        }
        *o = 0;

        if strcmp(key, pkey.as_ptr()) == 0 {
            // memmove from the separator that preceded the pair (or from the
            // pair itself at the start of the string), NUL included.  This is
            // the whole in-place mutation boundary: everything after the
            // removed pair shifts left, and nothing else in the buffer moves.
            memmove(
                start.cast::<c_void>(),
                s.cast::<c_void>(),
                strlen(s) + 1,
            );
            return;
        }

        if *s == 0 {
            return;
        }
    }
}

/// `Info_RemovePrefixedKeys` -- rewrites the caller's buffer in place, possibly
/// several times: after each removal the walk restarts from `start`.
#[no_mangle]
pub unsafe extern "C" fn Info_RemovePrefixedKeys(start: *mut c_char, prefix: c_char) {
    let mut pkey = [0 as c_char; MAX_INFO_VALUE];
    let mut value = [0 as c_char; MAX_INFO_VALUE];
    let mut s = start;

    loop {
        if *s == BACKSLASH {
            s = s.add(1);
        }

        let mut o = pkey.as_mut_ptr();
        while *s != BACKSLASH {
            if *s == 0 {
                return;
            }
            *o = *s;
            o = o.add(1);
            s = s.add(1);
        }
        *o = 0;
        s = s.add(1);

        let mut o = value.as_mut_ptr();
        while *s != BACKSLASH && *s != 0 {
            *o = *s;
            o = o.add(1);
            s = s.add(1);
        }
        *o = 0;

        if pkey[0] == prefix {
            Info_RemoveKey(start, pkey.as_ptr());
            s = start;
        }

        if *s == 0 {
            return;
        }
    }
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

/// `Info_FilterChar`, SERVERONLY variant: the byte to store for `c`, or -1 when
/// it is dropped.  With sv_highchars set (the default) a byte is kept when it
/// is > 13, i.e. 14..255 through; with it clear the high bit is stripped and
/// anything below 32 or above 127 is dropped, which leaves 14..127.
fn filter_char(highchars: c_int, c: c_int) -> c_int {
    let mut c = c;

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

/// `Info_FilterString`: filters all of `src`, stores at most 63 bytes and a
/// NUL in `out`, ORs FOUND_* into `found` for every filtered byte, and returns
/// the full filtered length, so an overlong or rejected string is still
/// measured and scanned to its end.
unsafe fn filter_string(
    highchars: c_int,
    src: *const c_char,
    out: &mut [u8; FILTER_BUF],
    found: &mut c_int,
) -> usize {
    let mut len = 0;
    let mut p = src;

    while *p != 0 {
        let c = filter_char(highchars, *p as u8 as c_int);
        p = p.add(1);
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
#[no_mangle]
pub unsafe extern "C" fn Info_SetValueForStarKey(
    s: *mut c_char,
    key: *const c_char,
    value: *const c_char,
    maxsize: usize,
) {
    // Read once per call rather than per filtered byte as the C does: nothing
    // between here and the append can set a cvar, so the value cannot change.
    let highchars = sv_highchars_integer();
    let mut fkey = [0u8; FILTER_BUF];
    let mut fvalue = [0u8; FILTER_BUF];
    let mut found: c_int = 0;

    let keylen = filter_string(highchars, key, &mut fkey, &mut found);
    let valuelen = filter_string(highchars, value, &mut fvalue, &mut found);

    if found & FOUND_BACKSLASH != 0 {
        CON_Printf(
            PRINT_NORMAL,
            c"Can't use keys or values with a \\\n".as_ptr(),
        );
        return;
    }

    if found & FOUND_QUOTE != 0 {
        CON_Printf(
            PRINT_NORMAL,
            c"Can't use keys or values with a \"\n".as_ptr(),
        );
        return;
    }

    if keylen > MAX_KEYVALUE || valuelen > MAX_KEYVALUE {
        CON_Printf(
            PRINT_NORMAL,
            c"Keys and values must be < 64 characters.\n".as_ptr(),
        );
        return;
    }

    // The removal happens before the empty-value early return: setting a key to
    // "" (or to bytes that all filter away) deletes it.
    Info_RemoveKey(s, fkey.as_ptr().cast::<c_char>());
    if fvalue[0] == 0 {
        return;
    }

    // >= maxsize, not > maxsize, for the null termination; +1 for each of key
    // and value for the added `\` characters.  All size_t in the C, so the sum
    // is computed unsigned here too.
    if keylen + 1 + valuelen + 1 + strlen(s) >= maxsize {
        CON_Printf(PRINT_NORMAL, c"Info string length exceeded\n".as_ptr());
        return;
    }

    // C: `sprintf (s + strlen(s), "\\%s\\%s", fkey, fvalue)`.  Append, do not
    // overwrite.
    let mut d = s.add(strlen(s)).cast::<u8>();
    *d = b'\\';
    d = d.add(1);
    for &b in &fkey[..keylen] {
        *d = b;
        d = d.add(1);
    }
    *d = b'\\';
    d = d.add(1);
    for &b in &fvalue[..valuelen] {
        *d = b;
        d = d.add(1);
    }
    *d = 0;
}

/// `Info_SetValueForKey`.  The `*` test reads the first byte the key will be
/// stored with (#687): now that the filtered key also removes the old pair, a
/// dropped byte in front of the `*` (or 0xaa with sv_highchars 0) would
/// otherwise let a client's setinfo overwrite a server-owned `*` key.
#[no_mangle]
pub unsafe extern "C" fn Info_SetValueForKey(
    s: *mut c_char,
    key: *const c_char,
    value: *const c_char,
    maxsize: usize,
) {
    let highchars = sv_highchars_integer();
    let mut k = key;
    let mut c: c_int = -1;

    while *k != 0 && c < 0 {
        c = filter_char(highchars, *k as u8 as c_int);
        k = k.add(1);
    }
    if c == b'*' as c_int {
        CON_Printf(PRINT_NORMAL, c"Can't set * keys\n".as_ptr());
        return;
    }

    Info_SetValueForStarKey(s, key, value, maxsize);
}

/// `Info_Print`
#[no_mangle]
pub unsafe extern "C" fn Info_Print(s: *const c_char) {
    let mut key = [0 as c_char; MAX_INFO_VALUE];
    let mut value = [0 as c_char; MAX_INFO_VALUE];
    let mut s = s;

    if *s == BACKSLASH {
        s = s.add(1);
    }

    while *s != 0 {
        let mut o = key.as_mut_ptr();
        while *s != 0 && *s != BACKSLASH {
            *o = *s;
            o = o.add(1);
            s = s.add(1);
        }

        let l = o.offset_from(key.as_ptr());
        if l < 20 {
            // Pad the key to 20 columns, then terminate at key[20] rather than
            // at o -- the C writes the terminator there in both branches.
            memset(
                o.cast::<c_void>(),
                b' ' as c_int,
                (20 - l) as usize,
            );
            key[20] = 0;
        } else {
            *o = 0;
        }
        CON_Printf(PRINT_NORMAL, c"%s".as_ptr(), key.as_ptr());

        if *s == 0 {
            CON_Printf(PRINT_NORMAL, c"MISSING VALUE\n".as_ptr());
            return;
        }

        let mut o = value.as_mut_ptr();
        s = s.add(1);
        while *s != 0 && *s != BACKSLASH {
            *o = *s;
            o = o.add(1);
            s = s.add(1);
        }
        *o = 0;

        if *s != 0 {
            s = s.add(1);
        }
        CON_Printf(PRINT_NORMAL, c"%s\n".as_ptr(), value.as_ptr());
    }
}