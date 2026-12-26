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

use super::*;

/// One field of a saved effect: a float or an int, at an offset in the
/// slot, followed by a space or, for the last of some types, a newline.
#[derive(Clone, Copy)]
pub(super) enum Saved {
    Float(usize),
    Int(usize),
    FloatLine(usize),
    IntLine(usize),
    /// The line's last float, then `Tail`'s fields after it when any is
    /// set (#1156, #1173): see save_line_end and load_line_tail.
    End(usize, Tail),
    #[cfg(feature = "sv_effect_h2")]
    Byte(usize),
    #[cfg(feature = "sv_effect_h2")]
    GravityColor(usize),
}

/// What may follow a line's last float; an old save never has it.
#[derive(Clone, Copy)]
pub(super) enum Tail {
    /// CE_TELEPORTERBODY: velocity[0] and the skin, after origin[2].
    Body,
    /// The smokes: the frame, after the frame length.
    Smoke,
}

impl Tail {
    /// The tail's float offsets, and how many there are.
    unsafe fn fields(self) -> ([usize; 4], usize) {
        let f = facts();
        match self {
            Tail::Body => {
                let (_, v, skin) = teleporter_offsets();
                ([v, v + 4, v + 8, skin], 4)
            }
            Tail::Smoke => ([f.smoke_frame, 0, 0, 0], 1),
        }
    }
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

/// The fields SV_SaveEffects writes and SV_LoadEffects reads for a type, in
/// order; false for a type neither handles.
unsafe fn saved_fields(kind: c_int, mut visit: impl FnMut(Saved)) -> bool {
    let f = facts();
    let visit = &mut visit;
    match kind {
        CE_RAIN => {
            floats(visit, f.rain_min_org, 3);
            floats(visit, f.rain_max_org, 3);
            floats(visit, f.rain_e_size, 3);
            floats(visit, f.rain_dir, 3);
            visit(Saved::Int(f.rain_color));
            visit(Saved::Int(f.rain_count));
            visit(Saved::FloatLine(f.rain_wait));
        }
        CE_FOUNTAIN => {
            floats(visit, f.fountain_pos, 3);
            floats(visit, f.fountain_angle, 3);
            floats(visit, f.fountain_movedir, 3);
            visit(Saved::Int(f.fountain_color));
            visit(Saved::IntLine(f.fountain_cnt));
        }
        CE_QUAKE => {
            floats(visit, f.quake_origin, 3);
            visit(Saved::FloatLine(f.quake_radius));
        }
        smoke!() => {
            floats(visit, f.smoke_origin, 3);
            floats(visit, f.smoke_velocity, 3);
            visit(Saved::End(f.smoke_framelength, Tail::Smoke));
        }
        CE_TELEPORTERBODY => {
            let tele_origin = teleporter_offsets().0;
            floats(visit, tele_origin, 2);
            visit(Saved::End(tele_origin + 8, Tail::Body));
        }
        explosion!() | flash!() | CE_RIDER_DEATH | CE_TELEPORTERPUFFS => {
            let origin = match kind {
                explosion!() => f.smoke_origin,
                flash!() => f.flash_origin,
                CE_RIDER_DEATH => f.rd_origin,
                _ => teleporter_offsets().0,
            };
            floats(visit, origin, 2);
            visit(Saved::FloatLine(origin + 8));
        }
        CE_BONESHRAPNEL | OTHER_SPINNING_MISSILE => {
            floats(visit, f.missile_origin, 3);
            floats(visit, f.missile_velocity, 3);
            floats(visit, f.missile_angle, 3);
            floats(visit, f.missile_avelocity, 3);
        }
        _ => return variant_fields(kind, visit),
    }
    true
}

pub(super) fn floats(visit: &mut impl FnMut(Saved), offset: usize, count: usize) {
    for i in 0..count {
        visit(Saved::Float(offset + i * 4));
    }
}

// sv_effect_target.h: failed loads leave the stream at the failed record.
// Only the C owner closes it and delivers the target's diagnostic.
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

pub(super) unsafe fn write(fh: *mut File, kind_offset: usize, expiry: usize, require_frame: bool) -> FileResult {
    let f = facts();
    let mut count: c_int = 0;
    for idx in 0..f.max_effects {
        if *at::<c_int>(slot(idx), kind_offset) != 0 {
            count += 1;
        }
    }
    fprintf(fh, c"Effects: %d\n".as_ptr(), count);

    for idx in 0..f.max_effects {
        let e = slot(idx);
        let kind = *at::<c_int>(e, kind_offset);
        if kind == 0 {
            continue;
        }
        let expire = *at::<c_float>(e, expiry) as c_double;
        fprintf(fh, c"Effect: %d %d %f: ".as_ptr(), idx, kind, expire);
        let known = saved_fields(kind, |field| match field {
            Saved::Float(o) | Saved::FloatLine(o) => {
                fprintf(fh, field.format(), *at::<c_float>(e, o) as c_double);
            }
            Saved::Int(o) | Saved::IntLine(o) => {
                fprintf(fh, field.format(), *at::<c_int>(e, o));
            }
            #[cfg(feature = "sv_effect_h2")]
            Saved::Byte(o) => {
                fprintf(fh, field.format(), *e.add(o) as c_uint);
            }
            #[cfg(feature = "sv_effect_h2")]
            Saved::GravityColor(o) => {
                fprintf(fh, field.format(), *at::<c_int>(e, o));
            }
            Saved::End(o, tail) => save_line_end(fh, e, o, tail, require_frame),
        });
        if !known {
            return FileStatus::BadType.at(idx);
        }
    }
    FileStatus::Ok.at(-1)
}

/// #1156, #1158: not 0 or -0, a NaN included; the C reads the bits too, as
/// -ffast-math may take a NaN for 0 in a comparison.
unsafe fn float_set(e: *mut u8, offset: usize) -> bool {
    (*at::<c_float>(e, offset)).to_bits() & 0x7fff_ffff != 0
}

/// A line's last float, then the tail when any of it is set; without it the
/// line ends at that float, as every save before #1156 and #1173 did.
unsafe fn save_line_end(fh: *mut File, e: *mut u8, last: usize, tail: Tail, require_frame: bool) {
    let (fields, n) = tail.fields();
    let fields = &fields[..n];
    let value = |o: usize| *at::<c_float>(e, o) as c_double;
    // H2 mission-pack saves carry even a zero frame. Earlier protocols and
    // HexenWorld omit the extension when every field is zero.
    let required = require_frame && matches!(tail, Tail::Smoke);
    if required || fields.iter().any(|&o| float_set(e, o)) {
        fprintf(fh, c"%f ".as_ptr(), value(last));
        for (i, &o) in fields.iter().enumerate() {
            let format = if i + 1 < n { c"%f ".as_ptr() } else { c"%f\n".as_ptr() };
            fprintf(fh, format, value(o));
        }
    } else {
        fprintf(fh, c"%f\n".as_ptr(), value(last));
    }
}

/// After a line's last float: the tail when the line goes on, or what the
/// old "%f\n" skipped when it ends there.  Returns the failed scans.
pub(super) unsafe fn load_line_tail(fh: *mut File, e: *mut u8, tail: Tail) -> c_int {
    let mut c = fgetc(fh);
    while c == b' ' as c_int || c == b'\t' as c_int {
        c = fgetc(fh);
    }
    ungetc(c, fh);
    if c == b'\n' as c_int || c == b'\r' as c_int || c == EOF {
        fscanf(fh, c"\n".as_ptr());
        return 0;
    }
    let (fields, n) = tail.fields();
    let mut err = 0;
    for (i, &o) in fields[..n].iter().enumerate() {
        let format = if i + 1 < n { c"%f ".as_ptr() } else { c"%f\n".as_ptr() };
        err += (fscanf(fh, format, e.add(o)) != 1) as c_int;
    }
    err
}

// The two hosts distinguish missing tokens and out-of-range values differently.
pub(super) unsafe fn read(fh: *mut File, kind: usize, expiry: usize) -> FileResult {
    let f = facts();
    let mut total: c_int = -1;
    // A failed %u retains the preceding chunk byte, even across slots.
    #[cfg(feature = "sv_effect_h2")]
    let mut u: c_uint = 0;
    // The map is freshly loaded: clear any effects its spawn functions started.
    ptr::write_bytes(f.effects, 0, f.max_effects as usize * f.effect_size);

    if fscanf(fh, c"Effects: %d\n".as_ptr(), &mut total as *mut c_int) != 1 {
        return FileStatus::MissingCount.at(-1);
    }
    if total < 0 || total > f.max_effects {
        return FileStatus::BadCount.at(-1);
    }

    for _ in 0..total {
        let mut idx: c_int = -1;
        if fscanf(fh, c"Effect: %d ".as_ptr(), &mut idx as *mut c_int) != 1 {
            return FileStatus::MissingIndex.at(-1);
        }
        if idx < 0 || idx >= f.max_effects {
            return FileStatus::BadIndex.at(idx);
        }
        let e = slot(idx);
        // A repeated index starts from a clear slot (#1158, #1173).
        ptr::write_bytes(e, 0, f.effect_size);
        let header = fscanf(fh, c"%d %f: ".as_ptr(), at::<c_int>(e, kind), at::<c_float>(e, expiry));
        // Finish all scans even after a failure. Unknown type takes precedence.
        let mut err = (header != 2) as c_int;
        let known = saved_fields(*at::<c_int>(e, kind), |field| {
            let o = match field {
                Saved::Float(o) | Saved::Int(o) | Saved::FloatLine(o) | Saved::IntLine(o) | Saved::End(o, _) => o,
                #[cfg(feature = "sv_effect_h2")]
                Saved::Byte(o) => {
                    err += (fscanf(fh, field.format(), &mut u as *mut c_uint) != 1) as c_int;
                    *e.add(o) = (u & 0xff) as u8;
                    return;
                }
                #[cfg(feature = "sv_effect_h2")]
                Saved::GravityColor(o) => {
                    // Legacy gravity wells run the fields together. A missing colour is valid.
                    fscanf(fh, field.format(), at::<c_int>(e, o));
                    return;
                }
            };
            err += (fscanf(fh, field.format(), e.add(o)) != 1) as c_int;
            if let Saved::End(_, tail) = field {
                err += match tail {
                    Tail::Body => load_line_tail(fh, e, tail),
                    Tail::Smoke => load_smoke_frame(fh, e),
                };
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
