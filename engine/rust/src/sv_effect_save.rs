// SPDX-License-Identifier: GPL-2.0-or-later
//
// Common savegame fields from Hexen II and HexenWorld's sv_effect.c.
//
// Copyright (C) 1996-1997  Id Software, Inc.
// Copyright (C) 1997-1998  Raven Software Corp.
// Copyright (C) 2026 Hexenwail contributors.
//
// Included after each server's effect macros: the same names do not
// imply the same numbers or even the same set of effects. Visit fields in
// file order for both directions, including records with no final newline.

#![deny(unsafe_op_in_unsafe_fn)]

use super::*;

/// `FILE`, only ever passed back to libc.
type File = c_void;

/// stdio's EOF; glibc, musl and the Windows CRT all define it as -1.
const EOF: c_int = -1;

pub(super) use crate::libc_ffi::{feof, fgetc, fprintf, fscanf};
extern "C" {
    fn ungetc(c: c_int, stream: *mut File) -> c_int;
}

// sv_effect_target.h: failed loads leave the stream at the failed record.
// The caller owns the stream and delivers the diagnostic after Rust returns.
#[repr(C)]
pub enum FileStatus {
    Ok,
    BadType,
    MissingCount,
    BadCount,
    MissingIndex,
    BadIndex,
    Malformed,
    #[cfg(feature = "sv_effect_h2")]
    MissingStyle,
    #[cfg(feature = "sv_effect_h2")]
    EarlyHeader,
}

#[must_use]
#[repr(C)]
pub struct FileResult {
    pub status: FileStatus,
    pub index: c_int,
}

impl FileStatus {
    pub(super) fn at(self, index: c_int) -> FileResult {
        FileResult { status: self, index }
    }
}

/// # Safety
/// H2 supplies 128 writable bytes for formatted errors and consumes the
/// result before releasing that buffer. HW uses only static messages.
#[cfg_attr(not(feature = "host_save"), no_mangle)]
pub(crate) unsafe extern "C" fn effect_file_error(
    result: FileResult, writing: c_int, _text: *mut [c_char; 128],
) -> *const c_char {
    use FileStatus::*;
    #[cfg(feature = "sv_effect_h2")]
    use crate::libc_ffi::q_snprintf;
    #[cfg(feature = "sv_effect_h2")]
    let (buf, i) = (_text.cast::<c_char>(), result.index);
    match result.status {
        Ok => return ptr::null(),
        BadType if writing != 0 => return c"SV_SaveEffects: bad type".as_ptr(),
        BadType => return c"SV_LoadEffects: bad type".as_ptr(),
        BadIndex => return c"SV_LoadEffects: bad index".as_ptr(),
        #[cfg(feature = "sv_effect_hw")]
        BadCount => return c"SV_LoadEffects: bad numeffects".as_ptr(),
        #[cfg(feature = "sv_effect_hw")]
        MissingCount | MissingIndex | Malformed => return c"Error while loading effects.".as_ptr(),
        #[cfg(feature = "sv_effect_h2")]
        MissingCount | BadCount => return c"SV_LoadEffects: missing or invalid effect count".as_ptr(),
        #[cfg(feature = "sv_effect_h2")]
        MissingIndex => return c"SV_LoadEffects: bad index".as_ptr(),
        #[cfg(feature = "sv_effect_h2")]
        MissingStyle => {
            // SAFETY: the caller provides 128 bytes and i matches %d.
            unsafe { q_snprintf(buf, 128, c"Truncated savefile: missing light style %d".as_ptr(), i) }
        }
        #[cfg(feature = "sv_effect_h2")]
        EarlyHeader => {
            use crate::shared_consts::JS_MAX_LIGHTSTYLES;
            let suffix = if i == JS_MAX_LIGHTSTYLES as c_int { c" (jsHexen2 layout)" } else { c"" };
            // SAFETY: two C ints and a static NUL-terminated suffix match
            // %d%d%s; q_snprintf is bounded by the caller's storage.
            unsafe {
                q_snprintf(buf, 128, c"Incompatible version-5 save: %d light styles, expected %d%s".as_ptr(),
                           i, H2_MAX_LIGHTSTYLES as c_int, suffix.as_ptr())
            }
        }
        #[cfg(feature = "sv_effect_h2")]
        Malformed => {
            // SAFETY: the caller provides 128 bytes and i matches %d.
            unsafe { q_snprintf(buf, 128, c"SV_LoadEffects: truncated or malformed effect %d".as_ptr(), i) }
        }
    };
    #[cfg(feature = "sv_effect_h2")]
    buf
}

pub(super) use codec::*;

/// # Safety
/// The server thread provides an initialized effect table and a writable
/// FILE that stays open for the operation.
#[no_mangle]
pub unsafe extern "C" fn SvEffect_Save(fh: *mut File) -> FileResult {
    // SAFETY: the caller owns the writable stream and the live table.
    let (output, table) = unsafe { (Output::new(fh), Table::new()) };
    #[cfg(feature = "sv_effect_h2")]
    let require_frame = protocol() > PROTOCOL_RAVEN_111;
    #[cfg(feature = "sv_effect_hw")]
    let require_frame = false;
    codec::write(output, table, require_frame)
}

/// # Safety
/// The server thread has exclusive use of the writable effect table and a
/// readable FILE positioned at the effects header until the operation ends.
#[no_mangle]
pub unsafe extern "C" fn SvEffect_Load(fh: *mut File) -> FileResult {
    // SAFETY: the caller provides a live stream and serialized table access.
    let (input, table) = unsafe { (Input::new(fh), Table::new()) };
    codec::read(input, table)
}

impl Saved {
    fn format(self) -> *const c_char {
        match self {
            Saved::Float(_) => c"%f ".as_ptr(),
            Saved::Int(_) => c"%d ".as_ptr(),
            Saved::FloatLine(_) => c"%f\n".as_ptr(),
            Saved::IntLine(_) => c"%d\n".as_ptr(),
            Saved::End(..) => c"%f".as_ptr(),
            #[cfg(feature = "sv_effect_h2")]
            Saved::Byte(_) => c"%u ".as_ptr(),
            #[cfg(feature = "sv_effect_h2")]
            Saved::GravityColor(_) => c"%d ".as_ptr(),
        }
    }
}

/// Private handles keep the FILE and all variadic calls out of the codec.
/// Neither owns or closes the stream, including on failure.
struct Output(*mut File);

impl Output {
    /// # Safety
    /// The caller provides a writable FILE for the duration of this handle.
    unsafe fn new(fh: *mut File) -> Self {
        Self(fh)
    }

    fn count(&self, count: c_int) {
        // SAFETY: the output stream is live and %d takes a C int.
        unsafe { fprintf(self.0, c"Effects: %d\n".as_ptr(), count) };
    }

    fn header(&self, idx: c_int, kind: c_int, expire: c_float) {
        let expire = expire as c_double;
        // SAFETY: two C ints and a promoted double match the static format.
        unsafe { fprintf(self.0, c"Effect: %d %d %f: ".as_ptr(), idx, kind, expire) };
    }

    fn tail(&self, value: c_float, newline: bool) {
        let format = if newline { c"%f\n" } else { c"%f " };
        // SAFETY: both formats take a single promoted double.
        unsafe { fprintf(self.0, format.as_ptr(), value as c_double) };
    }

    fn field(&self, e: Effect, field: Saved) {
        let format = field.format();
        match field {
            Saved::Float(o) | Saved::FloatLine(o) | Saved::End(o, _) => {
                // SAFETY: all three formats take a promoted double for %f.
                unsafe { fprintf(self.0, format, e.get(o) as c_double) };
            }
            Saved::Int(o) | Saved::IntLine(o) => {
                // SAFETY: the integer formats take a C int for %d.
                unsafe { fprintf(self.0, format, e.get(o)) };
            }
            #[cfg(feature = "sv_effect_h2")]
            Saved::Byte(o) => {
                // SAFETY: %u takes a C unsigned int, not a byte.
                unsafe { fprintf(self.0, format, e.get(o) as c_uint) };
            }
            #[cfg(feature = "sv_effect_h2")]
            Saved::GravityColor(o) => {
                // SAFETY: the legacy colour field is a C int, printed by %d.
                unsafe { fprintf(self.0, format, e.get(o)) };
            }
        }
    }
}

struct Input {
    fh: *mut File,
    // A failed %u retains the preceding chunk byte, even across slots.
    #[cfg(feature = "sv_effect_h2")]
    u: c_uint,
}

impl Input {
    /// # Safety
    /// The caller supplies a readable FILE for the duration of this handle.
    unsafe fn new(fh: *mut File) -> Self {
        Self {
            fh,
            #[cfg(feature = "sv_effect_h2")]
            u: 0,
        }
    }

    fn get(&self) -> c_int {
        // SAFETY: new requires an open, readable FILE.
        unsafe { fgetc(self.fh) }
    }

    fn unget(&self, c: c_int) {
        // SAFETY: the stream remains open; ungetc also accepts EOF (fails).
        unsafe { ungetc(c, self.fh) };
    }

    #[cfg(feature = "sv_effect_h2")]
    fn eof(&self) -> bool {
        // SAFETY: the stream stays open across the lookahead.
        unsafe { feof(self.fh) != 0 }
    }

    #[cfg(feature = "sv_effect_h2")]
    fn scan_frame(&self, e: Effect) -> c_int {
        let frame = e.ptr(facts().fields.smoke_frame);
        // SAFETY: %f writes to the live slot's aligned float field.
        (unsafe { fscanf(self.fh, c" %f\n".as_ptr(), frame) } != 1) as c_int
    }

    fn skip_space(&self) {
        // SAFETY: whitespace-only scanf consumes no pointer argument.
        unsafe { fscanf(self.fh, c"\n".as_ptr()) };
    }

    fn count(&self) -> Option<c_int> {
        let mut total = -1;
        // SAFETY: the live stream scans %d into a local C int.
        let scanned = unsafe { fscanf(self.fh, c"Effects: %d\n".as_ptr(), &raw mut total) };
        (scanned == 1).then_some(total)
    }

    fn index(&self) -> Option<c_int> {
        let mut idx = -1;
        // SAFETY: the live stream scans %d into a local C int.
        let scanned = unsafe { fscanf(self.fh, c"Effect: %d ".as_ptr(), &raw mut idx) };
        (scanned == 1).then_some(idx)
    }

    fn header(&self, e: Effect) -> c_int {
        let f = &facts().fields;
        // SAFETY: the slot provides distinct writable int and float fields
        // matching %d and %f. A short scan must leave partial writes in place.
        unsafe { fscanf(self.fh, c"%d %f: ".as_ptr(), e.kind_ptr(), e.ptr(f.expire_time)) }
    }

    fn tail(&self, e: Effect, field: Field<c_float>, newline: bool) -> c_int {
        let format = if newline { c"%f\n" } else { c"%f " };
        // SAFETY: both formats scan %f into the selected writable float.
        (unsafe { fscanf(self.fh, format.as_ptr(), e.ptr(field)) } != 1) as c_int
    }

    fn field(&mut self, e: Effect, field: Saved) -> c_int {
        let format = field.format();
        let scanned = match field {
            Saved::Float(o) | Saved::FloatLine(o) | Saved::End(o, _) => {
                // SAFETY: these formats scan %f into a writable float.
                unsafe { fscanf(self.fh, format, e.ptr(o)) }
            }
            Saved::Int(o) | Saved::IntLine(o) => {
                // SAFETY: these formats scan %d into a writable C int.
                unsafe { fscanf(self.fh, format, e.ptr(o)) }
            }
            #[cfg(feature = "sv_effect_h2")]
            Saved::Byte(o) => {
                // SAFETY: %u requires an unsigned int, never the byte field.
                let scanned = unsafe { fscanf(self.fh, format, &raw mut self.u) };
                e.set(o, (self.u & 0xff) as u8);
                scanned
            }
            #[cfg(feature = "sv_effect_h2")]
            Saved::GravityColor(o) => {
                // SAFETY: %d writes a C int. A legacy run-together gravity
                // well can omit the colour, so this one failure is ignored.
                unsafe { fscanf(self.fh, format, e.ptr(o)) };
                return 0;
            }
        };
        (scanned != 1) as c_int
    }
}

#[forbid(unsafe_code)]
mod codec {
    use super::*;

    /// One field of a saved effect: a float or an int, at an offset in the
    /// slot, followed by a space or, for the last of some types, a newline.
    #[derive(Clone, Copy)]
    pub(in super::super) enum Saved {
        Float(Field<c_float>),
        Int(Field<c_int>),
        FloatLine(Field<c_float>),
        IntLine(Field<c_int>),
        /// The line's last float, then `Tail`'s fields after it when any is
        /// set (#1156, #1173): see save_line_end and load_line_tail.
        End(Field<c_float>, Tail),
        #[cfg(feature = "sv_effect_h2")]
        Byte(Field<u8>),
        #[cfg(feature = "sv_effect_h2")]
        GravityColor(Field<c_int>),
    }

    /// What may follow a line's last float; an old save never has it.
    #[derive(Clone, Copy)]
    pub(in super::super) enum Tail {
        /// CE_TELEPORTERBODY: velocity[0] and the skin, after origin[2].
        Body,
        /// The smokes: the frame, after the frame length.
        Smoke,
    }

    impl Tail {
        /// The tail's float offsets, and how many there are.
        fn fields(self) -> ([Field<c_float>; 4], usize) {
            let f = &facts().fields;
            match self {
                Tail::Body => {
                    let v = f.teleporter_velocity;
                    ([v.element(0), v.element(1), v.element(2), f.teleporter_skinnum], 4)
                }
                Tail::Smoke => ([f.smoke_frame; 4], 1),
            }
        }
    }

    /// The fields SV_SaveEffects writes and SV_LoadEffects reads for a type, in
    /// order; false for a type neither handles.
    fn saved_fields(kind: c_int, mut visit: impl FnMut(Saved)) -> bool {
        let f = &facts().fields;
        let visit = &mut visit;
        match kind {
            CE_RAIN => {
                floats(visit, f.rain_min_org);
                floats(visit, f.rain_max_org);
                floats(visit, f.rain_e_size);
                floats(visit, f.rain_dir);
                visit(Saved::Int(f.rain_color));
                visit(Saved::Int(f.rain_count));
                visit(Saved::FloatLine(f.rain_wait));
            }
            CE_FOUNTAIN => {
                floats(visit, f.fountain_pos);
                floats(visit, f.fountain_angle);
                floats(visit, f.fountain_movedir);
                visit(Saved::Int(f.fountain_color));
                visit(Saved::IntLine(f.fountain_cnt));
            }
            CE_QUAKE => {
                floats(visit, f.quake_origin);
                visit(Saved::FloatLine(f.quake_radius));
            }
            smoke!() => {
                floats(visit, f.smoke_origin);
                floats(visit, f.smoke_velocity);
                visit(Saved::End(f.smoke_framelength, Tail::Smoke));
            }
            CE_TELEPORTERBODY => {
                let tele_origin = f.teleporter_origin;
                visit(Saved::Float(tele_origin.element(0)));
                visit(Saved::Float(tele_origin.element(1)));
                visit(Saved::End(tele_origin.element(2), Tail::Body));
            }
            missile!() => {
                floats(visit, f.missile_origin);
                floats(visit, f.missile_velocity);
                if matches!(kind, spinning_missile!()) {
                    floats(visit, f.missile_angle);
                    floats(visit, f.missile_avelocity);
                }
            }
            _ => {
                let Some(origin) = f.point_origin(kind) else {
                    return variant_fields(kind, visit);
                };
                visit(Saved::Float(origin.element(0)));
                visit(Saved::Float(origin.element(1)));
                visit(Saved::FloatLine(origin.element(2)));
            }
        }
        true
    }

    pub(in super::super) fn floats(visit: &mut impl FnMut(Saved), field: Field<Vec3>) {
        for i in 0..3 {
            visit(Saved::Float(field.element(i)));
        }
    }

    pub(super) fn write(output: Output, table: Table, require_frame: bool) -> FileResult {
        let f = &facts().fields;
        output.count(table.occupied().count() as c_int);
        for (idx, e, kind) in table.occupied() {
            output.header(idx, kind, e.get(f.expire_time));
            let known = saved_fields(kind, |field| match field {
                Saved::End(o, tail) => save_line_end(&output, e, o, tail, require_frame),
                _ => output.field(e, field),
            });
            if !known {
                return FileStatus::BadType.at(idx);
            }
        }
        FileStatus::Ok.at(-1)
    }

    /// #1156, #1158: not 0 or -0, a NaN included; the C reads the bits too, as
    /// -ffast-math may take a NaN for 0 in a comparison.
    fn float_set(e: Effect, field: Field<c_float>) -> bool {
        e.get(field).to_bits() & 0x7fff_ffff != 0
    }

    fn save_line_end(output: &Output, e: Effect, last: Field<c_float>, tail: Tail, require_frame: bool) {
        let (fields, n) = tail.fields();
        let fields = &fields[..n];
        // H2 mission-pack saves carry even a zero frame. Earlier protocols and
        // HexenWorld omit the extension when every field is zero.
        let required = require_frame && matches!(tail, Tail::Smoke);
        if required || fields.iter().any(|&o| float_set(e, o)) {
            output.tail(e.get(last), false);
            for (i, &o) in fields.iter().enumerate() {
                output.tail(e.get(o), i + 1 == n);
            }
        } else {
            output.tail(e.get(last), true);
        }
    }

    /// After a line's last float: the tail when the line goes on, or what the
    /// old "%f\n" skipped when it ends there. Returns the failed scans.
    fn load_line_tail(input: &Input, e: Effect, tail: Tail) -> c_int {
        let mut c = input.get();
        // H2 smoke treats only an immediate line break as an omitted frame.
        // Otherwise the first character was the separator, even at EOF.
        #[cfg(feature = "sv_effect_h2")]
        if matches!(tail, Tail::Smoke) {
            if c != b'\n' as c_int && c != b'\r' as c_int {
                return input.scan_frame(e);
            }
            e.set(facts().fields.smoke_frame, 0.0);
            while !input.eof() && (c == b'\n' as c_int || c == b'\r' as c_int) {
                c = input.get();
            }
            if !input.eof() {
                input.unget(c);
            }
            return 0;
        }

        while c == b' ' as c_int || c == b'\t' as c_int {
            c = input.get();
        }
        input.unget(c);
        if c == b'\n' as c_int || c == b'\r' as c_int || c == EOF {
            input.skip_space();
            return 0;
        }
        let (fields, n) = tail.fields();
        let mut err = 0;
        for (i, &o) in fields[..n].iter().enumerate() {
            err += input.tail(e, o, i + 1 == n);
        }
        err
    }

    pub(super) fn read(mut input: Input, table: Table) -> FileResult {
        // Clear any effects started by the freshly loaded map's spawn functions.
        table.clear();
        let Some(total) = input.count() else {
            return FileStatus::MissingCount.at(-1);
        };
        if !(0..=Table::CAPACITY).contains(&total) {
            return FileStatus::BadCount.at(-1);
        }
        for _ in 0..total {
            let Some(idx) = input.index() else {
                return FileStatus::MissingIndex.at(-1);
            };
            let Some(e) = table.get(idx) else {
                return FileStatus::BadIndex.at(idx);
            };
            // A repeated index starts from a clear slot (#1158, #1173).
            e.clear();
            let header = input.header(e);
            // Finish all scans even after a failure. Unknown type takes precedence.
            let mut err = (header != 2) as c_int;
            let known = saved_fields(e.kind(), |field| {
                err += input.field(e, field);
                if let Saved::End(_, tail) = field {
                    err += load_line_tail(&input, e, tail);
                }
            });
            if !known {
                return FileStatus::BadType.at(idx);
            }
            if err != 0 {
                return FileStatus::Malformed.at(idx);
            }
        }
        FileStatus::Ok.at(-1)
    }
}
