// SPDX-License-Identifier: GPL-2.0-or-later
// Derived from engine/h2shared/pr_edict.c and common/pr_comp.h.
// Copyright (C) 1996-1997  Id Software, Inc.
// Copyright (C) 1997-1998  Raven Software Corp.
// Copyright (C) 2026 Hexenwail contributors.

//! Map and save dictionaries. COM_Parse and the C number conversions are
//! returning leaves. Yield to pr_edict.c for lookups that can abort, hunk
//! allocation, diagnostics and file I/O, including errors half-way through
//! writing a key/value pair.

use crate::pr_image::Definition as Def;
use core::ffi::{c_char, CStr};
use core::ptr;

#[cfg(feature = "strlcpy")]
use crate::strlcpy::q_strlcpy;
#[cfg(not(feature = "strlcpy"))]
extern "C" {
    fn q_strlcpy(dst: *mut c_char, src: *const c_char, size: usize) -> usize;
}

extern "C" {
    static mut com_token: [c_char; 1024];
    fn COM_Parse(data: *const c_char) -> *const c_char;
    fn VM_TryString(handle: i32) -> *const c_char;
    fn q_snprintf(dst: *mut c_char, size: usize, fmt: *const c_char, ...) -> i32;
    fn atoi(s: *const c_char) -> i32;
    fn atof(s: *const c_char) -> f64;
}

const SAVE: u16 = 1 << 15;
const VOID: u16 = 0;
const STRING: u16 = 1;
const FLOAT: u16 = 2;
const VECTOR: u16 = 3;
const ENTITY: u16 = 4;
const FIELD: u16 = 5;
const FUNCTION: u16 = 6;

// HexenWorld doesn't reserve the Quake image keys at all.
const HW: i32 = -1;
const CROSS: i32 = 1;
const PLAYER: i32 = 2;

#[no_mangle]
pub extern "C" fn VM_SaveImageKey(mode: i32) -> *const c_char {
    match mode {
        CROSS => c"qc.program".as_ptr(),
        PLAYER => c"qc.player".as_ptr(),
        _ => ptr::null(),
    }
}

/// Yield the next saved definition. A null name means the handle must be
/// reported by PR_GetString in C. Check names even on zero-valued fields.
#[no_mangle]
pub unsafe extern "C" fn VM_NextSave(
    defs: *const Def,
    count: i32,
    next: *mut i32,
    words: *const i32,
    globals: i32,
    name: *mut *const c_char,
) -> *const Def {
    while *next < count {
        let def = &*defs.add(*next as usize);
        *next += 1;
        let kind = def.kind & !SAVE;
        if globals != 0 && (def.kind & SAVE == 0 || !matches!(kind, STRING | FLOAT | ENTITY)) {
            continue;
        }
        *name = VM_TryString(def.name);
        if globals == 0 && !(*name).is_null() {
            if matches!(CStr::from_ptr(*name).to_bytes(), [.., b'_', b'x'..=b'z']) {
                continue;
            }
            // Test the bits, not float equality: negative zero is archived.
            let v = words.add(def.ofs as usize);
            if *v == 0 && (kind != VECTOR || (*v.add(1) == 0 && *v.add(2) == 0)) {
                continue;
            }
        }
        return def;
    }
    ptr::null()
}

/// Keep the original 512-byte output limit and libc's %f rounding.
#[no_mangle]
pub unsafe extern "C" fn VM_FormatSave(
    dst: *mut c_char,
    size: usize,
    kind: i32,
    words: *const i32,
    text: *const c_char,
    entity: i32,
    quake_first: i32,
) {
    let number = |i| f32::from_bits(*words.add(i) as u32) as f64;
    match kind as u16 {
        FUNCTION if quake_first >= 0 && *words >= quake_first => {
            q_snprintf(dst, size, c"qc.%s".as_ptr(), text);
        }
        STRING | FIELD | FUNCTION => {
            q_snprintf(dst, size, c"%s".as_ptr(), text);
        }
        ENTITY => {
            q_snprintf(dst, size, c"%i".as_ptr(), entity);
        }
        VOID => {
            q_strlcpy(dst, c"void".as_ptr(), size);
        }
        FLOAT => {
            q_snprintf(dst, size, c"%f".as_ptr(), number(0));
        }
        VECTOR => {
            q_snprintf(dst, size, c"%f %f %f".as_ptr(), number(0), number(1), number(2));
        }
        _ => {
            q_snprintf(dst, size, c"bad type %i".as_ptr(), kind);
        }
    }
}

// vm_dict_t in pr_edict.c. No edict, server or model layout crosses the ABI.
#[repr(C)]
pub struct Dictionary {
    data: *const c_char,
    error: *const c_char,
    fallback: *const c_char,
    midi: *mut c_char,
    midi_size: usize,
    cd: *mut u8,
    sounds: *mut i32,
    worldtype: *mut i32,
    message: *mut c_char,
    message_size: usize,
    mode: i32,
    crc: u32,
    cross_crc: u32,
    globals: i32,
    world: i32,
    quake_map: i32,
    fixture: i32,
    active: i32,
    init: i32,
    image_seen: i32,
    optional: i32,
    angle: i32,
    key: [c_char; 256],
}

impl Dictionary {
    unsafe fn image(&mut self, value: *const c_char, required: i32) {
        if self.mode != required {
            self.error = if required == CROSS {
                c"This save is from the Quake crossover mode (Mods > Quake, or -quakecross)"
            } else {
                c"This save is from the Quake player mode (Mods > Quake > Reverse crossover, or -quakeplayer)"
            }.as_ptr();
            return;
        }
        let mut expected = [0; 32];
        q_snprintf(expected.as_mut_ptr(), expected.len(), c"%u:%u".as_ptr(), self.crc, self.cross_crc);
        if CStr::from_ptr(value) != CStr::from_ptr(expected.as_ptr()) {
            self.error = if required == CROSS {
                c"Crossover save requires matching Hexen II and Quake gamecode"
            } else {
                c"Quake player save requires matching Hexen II and Quake gamecode"
            }.as_ptr();
        }
        self.image_seen = 1;
    }

    unsafe fn entity_key(&mut self, value: *const c_char) -> bool {
        let key = CStr::from_ptr(self.key.as_ptr()).to_bytes();
        if key.starts_with(b"_") {
            return false;
        }
        if key.eq_ignore_ascii_case(b"MIDI") {
            q_strlcpy(self.midi, value, self.midi_size);
            return false;
        }
        if key.eq_ignore_ascii_case(b"CD") {
            *self.cd = atoi(value) as u8;
            return false;
        }
        // A Quake map's music belongs to the map, in every game mode. The
        // sounds key still goes to the progs unless we're translating it.
        if self.world != 0 && self.quake_map != 0 {
            match key {
                b"sounds" => *self.cd = atoi(value) as u8,
                b"worldtype" => *self.worldtype = atoi(value),
                _ => {}
            }
        }
        if key == b"message" && (self.active != 0 || (self.fixture != 0 && self.mode == CROSS)) {
            q_strlcpy(self.message, value, self.message_size);
        }
        if self.active != 0 {
            match key {
                b"sounds" => {
                    *self.sounds = atoi(value);
                    return false;
                }
                b"message" | b"worldtype" => return false,
                _ => {}
            }
        }
        self.fallback = if self.mode == CROSS && key == b"sounds" {
            c"qc.sounds".as_ptr()
        } else {
            ptr::null()
        };
        // Only suppress the unknown-key warning. Mods can declare these.
        self.optional = (self.world != 0 && matches!(key,
            b"sky" | b"skyname" | b"qlsky" | b"skyfog" | b"fog" | b"wad" | b"mapversion"
        )) as i32;
        true
    }

    unsafe fn next(&mut self) -> bool {
        let token = (&raw mut com_token).cast::<c_char>();
        let globals = self.globals != 0;
        let eof = if globals {
            c"ED_ParseGlobals: EOF without closing brace"
        } else {
            c"ED_ParseEdict: EOF without closing brace"
        };
        loop {
            self.data = COM_Parse(self.data);
            if *token == b'}' as c_char {
                if globals && self.image_seen == 0 {
                    self.error = match self.mode {
                        CROSS => c"Not a crossover save; load it outside the Quake crossover mode".as_ptr(),
                        PLAYER => c"Not a Quake player save; load it outside the Quake player mode".as_ptr(),
                        _ => ptr::null(),
                    };
                }
                return false;
            }
            if self.data.is_null() {
                self.error = eof.as_ptr();
                return false;
            }
            if globals {
                q_strlcpy(self.key.as_mut_ptr(), token, 64);
            } else {
                // Apply aliases before trimming, exactly as QuakeEd did.
                let key = CStr::from_ptr(token).to_bytes();
                self.angle = (key == b"angle") as i32;
                let src = match key {
                    b"angle" => c"angles".as_ptr(),
                    b"light" => c"light_lev".as_ptr(),
                    _ => token,
                };
                let mut len = q_strlcpy(self.key.as_mut_ptr(), src, self.key.len()).min(self.key.len() - 1);
                while len > 0 && self.key[len - 1] == b' ' as c_char {
                    len -= 1;
                    self.key[len] = 0;
                }
            }
            self.data = COM_Parse(self.data);
            if self.data.is_null() {
                self.error = eof.as_ptr();
                return false;
            }
            if *token == b'}' as c_char {
                self.error = if globals {
                    c"ED_ParseGlobals: closing brace without data"
                } else {
                    c"ED_ParseEdict: closing brace without data"
                }.as_ptr();
                return false;
            }
            self.init = 1;
            if !globals {
                if self.entity_key(token) {
                    return true;
                }
                continue;
            }
            if self.mode == HW {
                return true;
            }
            match CStr::from_ptr(self.key.as_ptr()).to_bytes() {
                b"qc.program" => self.image(token, CROSS),
                b"qc.player" => self.image(token, PLAYER),
                _ => return true,
            }
            if !self.error.is_null() {
                return false;
            }
        }
    }
}

#[no_mangle]
pub unsafe extern "C" fn VM_NextPair(dict: *mut Dictionary) -> i32 {
    (*dict).next() as i32
}

/// PR_AllocString provides strlen + 1 zeroed bytes. A trailing backslash
/// consumes the terminator; other unknown escapes discard the escaped byte.
#[no_mangle]
pub unsafe extern "C" fn VM_Unescape(mut dst: *mut c_char, src: *const c_char, len: usize) {
    let mut i = 0;
    while i < len {
        let mut ch = *src.add(i);
        i += 1;
        if ch == b'\\' as c_char && i < len {
            if *src.add(i) == b'n' as c_char {
                ch = b'\n' as c_char;
            }
            i += 1;
        }
        *dst = ch;
        dst = dst.add(1);
    }
}

// The host completes only operations which can error or need engine storage.
#[repr(C)]
pub enum Store {
    Done,
    String,
    Entity,
    Field,
    Function,
    QuakeFunction,
    ShortVector,
}

#[no_mangle]
pub unsafe extern "C" fn VM_ParseValue(
    dict: *const Dictionary,
    def: *const Def,
    dst: *mut i32,
    number: *mut i32,
) -> Store {
    let value = (&raw mut com_token).cast::<c_char>();
    if (*dict).angle != 0 {
        let mut angle = [0; 32];
        q_strlcpy(angle.as_mut_ptr(), value, angle.len());
        q_snprintf(value, 1024, c"0 %s 0".as_ptr(), angle.as_ptr());
    }
    match (*def).kind & !SAVE {
        STRING => return Store::String,
        FLOAT => *dst.cast::<f32>() = atof(value) as f32,
        VECTOR => {
            // One literal space separates components. Empty components count;
            // neither collapsing whitespace nor splitting on tabs is equivalent.
            let mut buf = [0; 128];
            let len = q_strlcpy(buf.as_mut_ptr(), value, buf.len()).min(buf.len() - 1);
            let mut start = 0;
            for i in 0..3 {
                if start > len {
                    ptr::write_bytes(dst.add(i), 0, 3 - i);
                    return Store::ShortVector;
                }
                let mut end = start;
                while end < len && buf[end] != b' ' as c_char {
                    end += 1;
                }
                buf[end] = 0;
                *dst.cast::<f32>().add(i) = atof(buf.as_ptr().add(start)) as f32;
                start = end + 1;
            }
        }
        ENTITY => {
            *number = atoi(value);
            return Store::Entity;
        }
        FIELD => return Store::Field,
        FUNCTION => {
            if (*dict).mode > 0 && CStr::from_ptr(value).to_bytes().starts_with(b"qc.") {
                return Store::QuakeFunction;
            }
            return Store::Function;
        }
        _ => {}
    }
    Store::Done
}
