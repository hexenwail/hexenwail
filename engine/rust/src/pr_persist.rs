// SPDX-License-Identifier: GPL-2.0-or-later
// Derived from engine/h2shared/pr_edict.c and common/pr_comp.h.
// Copyright (C) 1996-1997  Id Software, Inc.
// Copyright (C) 1997-1998  Raven Software Corp.
// Copyright (C) 2026 Hexenwail contributors.

//! Map and save dictionaries. COM_Parse and the C number conversions are
//! returning leaves. Yield to pr_edict.c for lookups that can abort, hunk
//! allocation, diagnostics and file I/O, including errors half-way through
//! writing a key/value pair.

#![deny(unsafe_op_in_unsafe_fn)]

use crate::pr_image::Definition as Def;
use core::ffi::{c_char, CStr};
use core::{ptr, slice};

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
///
/// # Safety
/// `defs` is the current validated table of `count` entries. `next` is a
/// nonnegative cursor and `name` a separate output. The field spans in
/// `words` must be readable. VM_TryString must return normally with null
/// or a stable terminated name, without mutating the table or the words.
#[no_mangle]
pub unsafe extern "C" fn VM_NextSave(
    defs: *const Def,
    count: i32,
    next: *mut i32,
    words: *const i32,
    globals: i32,
    name: *mut *const c_char,
) -> *const Def {
    // SAFETY: the host lends a separate cursor for this iteration.
    let next = unsafe { &mut *next };
    while *next < count {
        // SAFETY: the nonnegative cursor is still inside the loaded table.
        let def = unsafe { &*defs.add(*next as usize) };
        *next += 1;
        if !codec::eligible(def, globals) {
            continue;
        }
        // SAFETY: this returning leaf does not abort on a bad handle.
        let text = unsafe { VM_TryString(def.name) };
        // SAFETY: publish even a failed lookup before yielding to C.
        unsafe { name.write(text) };
        if globals == 0 && !text.is_null() {
            // SAFETY: a successful lookup remains terminated for this call.
            let key = unsafe { CStr::from_ptr(text) };
            if matches!(key.to_bytes(), [.., b'_', b'x'..=b'z']) {
                continue;
            }
            let width = if def.kind & !SAVE == VECTOR { 3 } else { 1 };
            // SAFETY: only borrow the validated span for this field.
            let v = unsafe { slice::from_raw_parts(words.add(def.ofs as usize), width) };
            if codec::zero(v) {
                continue;
            }
        }
        return def;
    }
    ptr::null()
}

/// Keep the original 512-byte output limit and libc's %f rounding.
///
/// # Safety
/// `dst` is a separate writable buffer of `size` bytes. Supply a terminated
/// `text` for string, field and function values and readable `words` for
/// function and float values (three consecutive words for vectors).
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
    // SAFETY: the numeric arms below read just their declared word spans.
    let number = |i| f32::from_bits(unsafe { *words.add(i) } as u32) as f64;
    match kind as u16 {
        FUNCTION if quake_first >= 0 && unsafe { *words } >= quake_first => {
            // SAFETY: function names are terminated, and dst is disjoint.
            unsafe { q_snprintf(dst, size, c"qc.%s".as_ptr(), text) };
        }
        STRING | FIELD | FUNCTION => {
            // SAFETY: text is the host-resolved name, not a format string.
            unsafe { q_snprintf(dst, size, c"%s".as_ptr(), text) };
        }
        ENTITY => {
            // SAFETY: %i takes the supplied C int; size bounds dst.
            unsafe { q_snprintf(dst, size, c"%i".as_ptr(), entity) };
        }
        VOID => {
            // SAFETY: the literal cannot overlap the writable destination.
            unsafe { q_strlcpy(dst, c"void".as_ptr(), size) };
        }
        FLOAT => {
            // SAFETY: %f takes a promoted double; size bounds dst.
            unsafe { q_snprintf(dst, size, c"%f".as_ptr(), number(0)) };
        }
        VECTOR => {
            // SAFETY: the format consumes three promoted doubles.
            unsafe { q_snprintf(dst, size, c"%f %f %f".as_ptr(), number(0), number(1), number(2)) };
        }
        _ => {
            // SAFETY: %i takes the supplied C int; size bounds dst.
            unsafe { q_snprintf(dst, size, c"bad type %i".as_ptr(), kind) };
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

fn terminated(buf: &[c_char]) -> &CStr {
    // SAFETY: c_char and u8 have identical layout and all byte values are valid.
    let bytes = unsafe { slice::from_raw_parts(buf.as_ptr().cast(), buf.len()) };
    CStr::from_bytes_until_nul(bytes).expect("terminated dictionary buffer")
}

fn copy(dst: &mut [c_char], text: &CStr) -> usize {
    // SAFETY: the output slice bounds the copy and cannot alias the input.
    unsafe { q_strlcpy(dst.as_mut_ptr(), text.as_ptr(), dst.len()) }.min(dst.len() - 1)
}

fn decimal(value: &CStr) -> f32 {
    // SAFETY: atof only reads the supplied terminated token.
    unsafe { atof(value.as_ptr()) as f32 }
}

fn checksum(crc: u32, cross: u32, expected: &mut [c_char; 32]) -> &CStr {
    // SAFETY: two unsigned C ints match the format and fit with ':' and NUL.
    unsafe { q_snprintf(expected.as_mut_ptr(), expected.len(), c"%u:%u".as_ptr(), crc, cross) };
    terminated(expected)
}

mod codec {
    #![forbid(unsafe_code)]
    use super::*;

    pub(super) fn eligible(def: &Def, globals: i32) -> bool {
        let kind = def.kind & !SAVE;
        !(globals != 0 && (def.kind & SAVE == 0 || !matches!(kind, STRING | FLOAT | ENTITY)))
    }

    pub(super) fn zero(v: &[i32]) -> bool {
        // Test bits, not float equality: negative zero is archived.
        v[0] == 0 && (v.len() == 1 || (v[1] == 0 && v[2] == 0))
    }

    pub(super) enum Target {
        Midi,
        Cd,
        Worldtype,
        Message,
        Sounds,
    }

}

use codec::Target;

#[forbid(unsafe_code)]
impl Dictionary {
    fn image(&mut self, value: &CStr, required: i32) {
        if self.mode != required {
            self.error = if required == CROSS {
                c"This save is from the Quake crossover mode (Mods > Quake, or -quakecross)"
            } else {
                c"This save is from the Quake player mode (Mods > Quake > Reverse crossover, or -quakeplayer)"
            }.as_ptr();
            return;
        }
        let mut expected = [0; 32];
        if value != checksum(self.crc, self.cross_crc, &mut expected) {
            self.error = if required == CROSS {
                c"Crossover save requires matching Hexen II and Quake gamecode"
            } else {
                c"Quake player save requires matching Hexen II and Quake gamecode"
            }.as_ptr();
        }
        self.image_seen = 1;
    }

    fn entity_key(&mut self, mut write: impl FnMut(Target)) -> bool {
        let key = terminated(&self.key).to_bytes();
        if key.starts_with(b"_") {
            return false;
        }
        if key.eq_ignore_ascii_case(b"MIDI") {
            write(Target::Midi);
            return false;
        }
        if key.eq_ignore_ascii_case(b"CD") {
            write(Target::Cd);
            return false;
        }
        // A Quake map's music belongs to the map, in every game mode. The
        // sounds key still goes to the progs unless we're translating it.
        if self.world != 0 && self.quake_map != 0 {
            match key {
                b"sounds" => write(Target::Cd),
                b"worldtype" => write(Target::Worldtype),
                _ => {}
            }
        }
        if key == b"message" && (self.active != 0 || (self.fixture != 0 && self.mode == CROSS)) {
            write(Target::Message);
        }
        if self.active != 0 {
            match key {
                b"sounds" => {
                    write(Target::Sounds);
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

    fn set_key(&mut self, token: &CStr) {
        if self.globals != 0 {
            copy(&mut self.key[..64], token);
            return;
        }
        // Apply aliases before trimming, exactly as QuakeEd did.
        let key = token.to_bytes();
        self.angle = (key == b"angle") as i32;
        let src = match key {
            b"angle" => c"angles",
            b"light" => c"light_lev",
            _ => token,
        };
        let mut len = copy(&mut self.key, src);
        while len > 0 && self.key[len - 1] == b' ' as c_char {
            len -= 1;
            self.key[len] = 0;
        }
    }
}

mod values {
    #![forbid(unsafe_code)]
    use super::*;

    pub(super) fn unescape(dst: &mut [c_char], src: &[c_char]) {
        let mut bytes = src.iter().copied();
        for out in dst {
            let Some(mut ch) = bytes.next() else { break };
            if ch == b'\\' as c_char && bytes.next() == Some(b'n' as c_char) {
                ch = b'\n' as c_char;
            }
            *out = ch;
        }
    }

    pub(super) fn vector(dst: &mut [f32; 3], value: &CStr) -> Store {
        // One literal space separates components. Empty components count;
        // neither collapsing whitespace nor splitting on tabs is equivalent.
        let mut buf = [0; 128];
        let len = copy(&mut buf, value);
        let mut start = 0;
        for i in 0..3 {
            if start > len {
                dst[i..].fill(0.0);
                return Store::ShortVector;
            }
            let mut end = start;
            while end < len && buf[end] != b' ' as c_char {
                end += 1;
            }
            buf[end] = 0;
            dst[i] = decimal(terminated(&buf[start..=end]));
            start = end + 1;
        }
        Store::Done
    }
}

impl Dictionary {
    /// # Safety
    /// The host grants exclusive parser and dictionary output access as for
    /// VM_NextPair. Only returning leaves run before the next yield.
    unsafe fn next(&mut self) -> bool {
        let token = (&raw mut com_token).cast::<c_char>();
        let globals = self.globals != 0;
        let eof = if globals {
            c"ED_ParseGlobals: EOF without closing brace"
        } else {
            c"ED_ParseEdict: EOF without closing brace"
        };
        loop {
            // SAFETY: the current cursor is in the terminated input. No
            // reference to the previous com_token survives this call.
            self.data = unsafe { COM_Parse(self.data) };
            // SAFETY: COM_Parse initializes the token's first byte even at EOF.
            if unsafe { *token } == b'}' as c_char {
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
            // SAFETY: the successful key parse left a terminated token;
            // set_key copies it before COM_Parse overwrites the buffer.
            self.set_key(unsafe { CStr::from_ptr(token) });
            // SAFETY: data is the non-null continuation of the key parse.
            self.data = unsafe { COM_Parse(self.data) };
            if self.data.is_null() {
                self.error = eof.as_ptr();
                return false;
            }
            // SAFETY: a successful parse initializes at least the first byte.
            if unsafe { *token } == b'}' as c_char {
                self.error = if globals {
                    c"ED_ParseGlobals: closing brace without data"
                } else {
                    c"ED_ParseEdict: closing brace without data"
                }.as_ptr();
                return false;
            }
            self.init = 1;
            if !globals {
                let (midi, midi_size, cd) = (self.midi, self.midi_size, self.cd);
                let (message, message_size) = (self.message, self.message_size);
                let (worldtype, sounds) = (self.worldtype, self.sounds);
                if self.entity_key(|target| {
                    // SAFETY: entity keys select only bound outputs. HW never
                    // selects crossover targets. The token is separate and
                    // terminated; the copy sizes come from the host arrays.
                    match target {
                        Target::Midi => unsafe { q_strlcpy(midi, token, midi_size); },
                        Target::Cd => unsafe { *cd = atoi(token) as u8 },
                        Target::Worldtype => unsafe { *worldtype = atoi(token) },
                        Target::Message => unsafe { q_strlcpy(message, token, message_size); },
                        Target::Sounds => unsafe { *sounds = atoi(token) },
                    }
                }) {
                    return true;
                }
                continue;
            }
            if self.mode == HW {
                return true;
            }
            let required = match terminated(&self.key).to_bytes() {
                b"qc.program" => CROSS,
                b"qc.player" => PLAYER,
                _ => return true,
            };
            // SAFETY: only image markers need the full terminated token.
            // Consume it here, before the next COM_Parse.
            self.image(unsafe { CStr::from_ptr(token) }, required);
            if !self.error.is_null() {
                return false;
            }
        }
    }
}

/// # Safety
/// `dict` is exclusive with a terminated map/save cursor. Entity dictionaries
/// provide separate MIDI and CD outputs, plus message, sounds and worldtype
/// for the modes that use them. The engine serializes access to com_token;
/// COM_Parse and the conversion leaves must return normally without reentry.
#[no_mangle]
pub unsafe extern "C" fn VM_NextPair(dict: *mut Dictionary) -> i32 {
    // SAFETY: the exclusive dictionary and token are released before C
    // performs lookups, allocations, or diagnostics that can abort the parse.
    let dict = unsafe { &mut *dict };
    unsafe { dict.next() as i32 }
}

/// PR_AllocString provides strlen + 1 zeroed bytes. A trailing backslash
/// consumes the terminator; other unknown escapes discard the escaped byte.
///
/// # Safety
/// `src` contains `len` bytes including the terminator, and `dst` is a
/// separate zeroed allocation of the same length.
#[no_mangle]
pub unsafe extern "C" fn VM_Unescape(dst: *mut c_char, src: *const c_char, len: usize) {
    // SAFETY: the host provides disjoint input and output of equal length.
    let src = unsafe { slice::from_raw_parts(src, len) };
    let dst = unsafe { slice::from_raw_parts_mut(dst, len) };
    values::unescape(dst, src);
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

/// # Safety
/// `dict` and `def` describe the current parsed pair; com_token is exclusive
/// and terminated. `dst` is the validated writable field (three initialized
/// words for vectors), and `number` is a separate output for entity indices.
#[no_mangle]
pub unsafe extern "C" fn VM_ParseValue(
    dict: *const Dictionary,
    def: *const Def,
    dst: *mut i32,
    number: *mut i32,
) -> Store {
    let value = (&raw mut com_token).cast::<c_char>();
    // SAFETY: the parsed dictionary and definition are live for this call.
    let (dict, def) = unsafe { (&*dict, &*def) };
    if dict.angle != 0 {
        let mut angle = [0; 32];
        // SAFETY: snapshot the token into a separate, bounded, terminated
        // buffer before rewriting com_token using that copy as the %s source.
        unsafe { q_strlcpy(angle.as_mut_ptr(), value, angle.len()) };
        unsafe { q_snprintf(value, 1024, c"0 %s 0".as_ptr(), angle.as_ptr()) };
    }
    match def.kind & !SAVE {
        STRING => return Store::String,
        // SAFETY: atof reads the terminated token and dst is the float slot.
        FLOAT => unsafe { *dst.cast::<f32>() = atof(value) as f32 },
        VECTOR => {
            // SAFETY: the vector spans three initialized words separate
            // from com_token, which is no longer modified during this call.
            let lanes = unsafe { &mut *dst.cast::<[f32; 3]>() };
            let token = unsafe { CStr::from_ptr(value) };
            return values::vector(lanes, token);
        }
        ENTITY => {
            // SAFETY: number is writable and atoi reads the current token.
            unsafe { *number = atoi(value) };
            return Store::Entity;
        }
        FIELD => return Store::Field,
        FUNCTION => {
            // SAFETY: the current token remains terminated until we return.
            if dict.mode > 0 && unsafe { CStr::from_ptr(value) }.to_bytes().starts_with(b"qc.") {
                return Store::QuakeFunction;
            }
            return Store::Function;
        }
        _ => {}
    }
    Store::Done
}
