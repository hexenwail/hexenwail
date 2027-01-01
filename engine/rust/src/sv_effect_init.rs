// SPDX-License-Identifier: GPL-2.0-or-later
//
// Common SV_ParseEffect setup from Hexen II and HexenWorld's sv_effect.c.
//
// Copyright (C) 1996-1997  Id Software, Inc.
// Copyright (C) 1997-1998  Raven Software Corp.
// Copyright (C) 2026 Hexenwail contributors.
//
// Both servers use the same QuakeC call layout but different expiry arithmetic.
// It publishes the type and return value only after accepting the parameters.

#![deny(unsafe_op_in_unsafe_fn)]

use super::*;

// Word offsets in pr_globals, checked by sv_effect_target.h for both targets.
use crate::libc_ffi::pr_globals;
use crate::shared_consts::{OFS_PARM0, OFS_RETURN};

/// Returned to sv_effect_target.h, never delivered from a Rust effect frame.
#[must_use]
#[repr(C)]
pub enum EffectStatus {
    Ok,
    Full,
    BadParse,
    BadSend,
    BadMulti,
}

/// Return a static diagnostic. Only the C caller may raise a QC error,
/// after all Rust frames involved in the effect have returned.
#[no_mangle]
pub extern "C" fn SvEffect_Diagnostic(status: EffectStatus) -> *const c_char {
    match status {
        EffectStatus::Ok => ptr::null(),
        EffectStatus::Full => c"MAX_EFFECTS reached".as_ptr(),
        EffectStatus::BadParse => c"SV_ParseEffect: bad type".as_ptr(),
        EffectStatus::BadSend => c"SV_SendEffect: bad type".as_ptr(),
        EffectStatus::BadMulti => c"SV_ParseMultiEffect: bad type".as_ptr(),
    }
}

/// Proof of access to the active QC call, not a snapshot of its globals.
#[derive(Clone, Copy)]
pub(super) struct Params(());

impl Params {
    /// # Safety
    /// On the server thread, the current VM provides all eight initialized
    /// three-word argument slots and a writable return slot throughout use.
    pub(super) unsafe fn new() -> Self {
        Self(())
    }

    #[inline(always)]
    fn parm(self, n: usize) -> *mut c_float {
        assert!(n < 8);
        let offset = OFS_PARM0 + 3 * n;
        // SAFETY: the selected three-word slot is initialized by new's contract.
        unsafe { pr_globals.add(offset) }
    }

    pub(super) fn float(self, n: usize) -> c_float {
        // SAFETY: the first argument word is initialized and float-aligned.
        unsafe { *self.parm(n) }
    }

    #[cfg(feature = "sv_effect_hw")]
    pub(super) fn int(self, n: usize) -> c_int {
        // SAFETY: QC integers occupy the same aligned 32-bit word as floats.
        unsafe { *self.parm(n).cast::<c_int>() }
    }

    pub(super) fn vector(self, n: usize) -> Vec3 {
        // SAFETY: each parameter reserves three contiguous float words.
        unsafe { *self.parm(n).cast::<Vec3>() }
    }

    pub(super) fn effect_type(self) -> u8 {
        cvt_c(self.float(0)) as u8
    }

    pub(super) fn result(self, value: c_float) {
        // SAFETY: OFS_RETURN is writable in the current globals, reloaded here.
        unsafe { *pr_globals.add(OFS_RETURN) = value }
    }
}

fn now() -> c_double {
    // SAFETY: the target points at the server's static clock. Only the
    // serialized effect adapters use this module; no borrow escapes the read.
    unsafe { *facts().runtime.time }
}

pub(super) use parse::*;

/// # Safety
/// The server thread supplies live QC arguments and return storage, a
/// writable effect table and the target's send buffers and clients. HW
/// bubble and chain owners must be valid program edict offsets.
#[no_mangle]
pub unsafe extern "C" fn SvEffect_Parse(sb: *mut SizeBufC) -> EffectStatus {
    // SAFETY: the caller supplies the current VM and serialized effects.
    let (p, table) = unsafe { (Params::new(), Table::new()) };
    let effect = p.effect_type();
    #[cfg(feature = "sv_effect_hw")]
    if effect as c_int == CE_FLOOR_EXPLOSION3 {
        // #1156: HW has no payload. Drop before scanning for a free slot.
        // SAFETY: serialized server-thread console access.
        unsafe { warn_floor_explosion() };
        p.result(-1.0);
        return EffectStatus::Ok;
    }

    #[cfg(feature = "sv_effect_h2")]
    let fill = logic::fill;
    #[cfg(feature = "sv_effect_hw")]
    // SAFETY: the caller guarantees valid owner offsets for these parameters.
    let fill = |p, e, kind| unsafe { fill_variant(p, e, kind) };
    match parse::start(table, p, effect, fill) {
        // SAFETY: start selected a live slot; the caller supplies the buffers.
        Ok((idx, e)) => unsafe { send_effect(sb, idx, e) },
        Err(status) => status,
    }
}

#[forbid(unsafe_code)]
mod parse {
    use super::*;

    /// HW multieffects publish each index before clearing its slot. A full
    /// table leaves the message prefix and any earlier allocations intact.
    pub(in super::super) fn take_slot(table: Table, multi: Option<Message>) -> Option<(c_int, Effect)> {
        let f = &facts().fields;
        let (idx, e) = table.iter().find(|&(_, e)| {
            let expire = e.get(f.expire_time);
            e.kind() == 0 || (expire != 0.0 && expire as c_double <= now())
        })?;
        if let Some(msg) = multi {
            msg.byte(idx);
        }
        e.clear();
        Some((idx, e))
    }

    pub(super) fn start(
        table: Table,
        p: Params,
        effect: u8,
        variant: impl FnOnce(Params, Effect, c_int) -> bool,
    ) -> Result<(c_int, Effect), EffectStatus> {
        let (idx, e) = take_slot(table, None).ok_or(EffectStatus::Full)?;
        let kind = c_int::from(effect);
        if !fill(p, e, kind, || variant(p, e, kind)) {
            return Err(EffectStatus::BadParse);
        }
        // A rejected type must neither claim the slot nor change OFS_RETURN.
        e.set_kind(kind);
        p.result(idx as c_float);
        Ok((idx, e))
    }

    pub(in super::super) fn expire_in(e: Effect, seconds: c_double) {
        let now = now();
        let deadline = (now + seconds) as c_float;
        // Only HW prevents a rounded deadline from freeing the slot immediately.
        #[cfg(feature = "sv_effect_hw")]
        let deadline = if deadline as c_double <= now { logic::next_up(deadline) } else { deadline };
        e.set(facts().fields.expire_time, deadline);
    }

    pub(in super::super) fn motion(p: Params, e: Effect, origin: Field<Vec3>, velocity: Field<Vec3>) {
        e.set(origin, p.vector(1));
        e.set(velocity, p.vector(2));
    }

    fn fill(p: Params, e: Effect, kind: c_int, variant: impl FnOnce() -> bool) -> bool {
        let f = &facts().fields;
        match kind {
            CE_RAIN => {
                e.set(f.rain_min_org, p.vector(1));
                e.set(f.rain_max_org, p.vector(2));
                e.set(f.rain_e_size, p.vector(3));
                e.set(f.rain_dir, p.vector(4));
                e.set(f.rain_color, cvt_c(p.float(5)));
                e.set(f.rain_count, cvt_c(p.float(6)));
                e.set(f.rain_wait, p.float(7));
                e.set(f.rain_next_time, 0.0);
            }
            CE_FOUNTAIN => {
                e.set(f.fountain_pos, p.vector(1));
                e.set(f.fountain_angle, p.vector(2));
                e.set(f.fountain_movedir, p.vector(3));
                e.set(f.fountain_color, cvt_c(p.float(4)));
                e.set(f.fountain_cnt, cvt_c(p.float(5)));
            }
            CE_QUAKE => {
                e.set(f.quake_origin, p.vector(1));
                e.set(f.quake_radius, p.float(2));
            }
            smoke_qc!() => {
                motion(p, e, f.smoke_origin, f.smoke_velocity);
                e.set(f.smoke_framelength, p.float(3));
                expire_in(e, 1.0);
            }
            smoke_mp!() => {
                motion(p, e, f.smoke_origin, f.smoke_velocity);
                e.set(f.smoke_framelength, 0.05);
                e.set(f.smoke_frame, p.float(3));
                expire_in(e, 1.0);
            }
            CE_TELEPORTERBODY => {
                motion(p, e, f.teleporter_origin, f.teleporter_velocity);
                e.set(f.teleporter_skinnum, p.float(3));
                expire_in(e, 1.0);
            }
            missile!() => {
                motion(p, e, f.missile_origin, f.missile_velocity);
                if matches!(kind, spinning_missile!()) {
                    e.set(f.missile_angle, p.vector(3));
                    // Stock spin is the velocity (PARM2), not PARM4 (#1201).
                    e.set(f.missile_avelocity, p.vector(2));
                }
                expire_in(e, 10.0);
            }
            _ => {
                let Some(origin) = f.point_origin(kind) else {
                    return variant();
                };
                e.set(origin, p.vector(1));
                if kind != CE_RIDER_DEATH {
                    expire_in(e, 1.0);
                }
            }
        }
        true
    }
}
