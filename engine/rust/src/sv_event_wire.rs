// SPDX-License-Identifier: GPL-2.0-or-later
//
// Sound and particle fields from Hexen II's sv_main.c and HexenWorld's sv_send.c.
// Copyright (C) 1996-1997  Id Software, Inc.
// Copyright (C) 1997-1998  Raven Software Corp.
// Copyright (C) 2026 Hexenwail contributors.
//
// The host owns admission, opcodes and delivery. Keep the individual writes
// in wire order: overflow can reset a sizebuf partway through a vector.

#![deny(unsafe_op_in_unsafe_fn)]

use core::ffi::{c_char, c_int};

use crate::c_cast::cvt_c;
use crate::msg_io::{MSG_WriteByte, MSG_WriteChar, MSG_WriteCoord, MSG_WriteFloat, MSG_WriteShort};
use crate::sizebuf::SizeBufC;

/// sv_sound_target.h. A dropped event is not an error.
#[repr(C)]
pub enum SoundResult {
    Ok,
    BadVolume,
    BadAttenuation,
    BadChannel,
}

#[forbid(unsafe_code)]
mod fields {
    use super::{c_int, cvt_c, SoundResult};

    pub(crate) fn validate_sound(
        channel: c_int, volume: c_int, attenuation: f32, max_channel: c_int,
    ) -> Result<(), SoundResult> {
        if !(0..=255).contains(&volume) {
            return Err(SoundResult::BadVolume);
        }
        // Preserve the C comparisons: NaN passes both.
        if attenuation < 0.0 || attenuation > 4.0 {
            return Err(SoundResult::BadAttenuation);
        }
        if !(0..=max_channel).contains(&channel) {
            return Err(SoundResult::BadChannel);
        }
        Ok(())
    }

    pub(crate) fn packed_channel(entity: c_int, channel: c_int) -> c_int {
        (entity << 3) | channel
    }

    pub(crate) fn sound_center(origin: [f32; 3], mins: [f32; 3], maxs: [f32; 3]) -> [f32; 3] {
        core::array::from_fn(|i| crate::sv_center::center_axis(origin[i], mins[i], maxs[i]))
    }

    // HexenWorld embeds the flags in the packed channel; Hexen II sends a
    // separate mask. Test the final bits, not the original argument values.
    pub(super) fn options(
        field: c_int, volume_bit: c_int, attenuation_bit: c_int,
        volume: c_int, attenuation: f32, scale: f32, mut byte: impl FnMut(c_int),
    ) {
        if field & volume_bit != 0 {
            byte(volume);
        }
        if field & attenuation_bit != 0 {
            byte(cvt_c(attenuation * scale));
        }
    }

    pub(super) fn velocity(component: f32) -> c_int {
        cvt_c(component * 16.0).clamp(-128, 127)
    }
}

pub(crate) use fields::{packed_channel, sound_center, validate_sound};

#[cfg(feature = "sv_main_sound")]
use crate::sv_main_sound::{
    dispatch_particle, dispatch_sound_control, SvMain_TryStartSound as encode_sound,
};
#[cfg(feature = "sv_multicast_hw")]
use crate::sv_multicast_hw::{
    dispatch_particle, dispatch_sound_control, SvMulticastHw_TryStartSound as encode_sound,
};

crate::vm_export!(SV_StartSound, SV_TryStartSound, start_sound(
    entity: *mut u8, channel: c_int, sample: *const c_char, volume: c_int, attenuation: f32,
));

/// # Safety
/// Run on the server thread with the host's sound buffers and precache
/// initialized, a live edict and a NUL-terminated sample valid through delivery.
pub(crate) unsafe fn start_sound(
    entity: *mut u8, channel: c_int, sample: *const c_char, volume: c_int, attenuation: f32,
) -> crate::vm_callback::VmResult<()> {
    // Preserve printf's float promotion. Dedicated servers terminate; only
    // the listen host needs to retain the diagnostic until Rust returns.
    macro_rules! fail {
        ($format:expr, $value:expr) => {{
            #[cfg(feature = "vm_callbacks")]
            {
                use crate::libc_ffi::q_snprintf;
                let mut text = [0 as c_char; 128];
                // SAFETY: each invocation pairs its literal with a promoted
                // argument. The bounded output is copied by the host before return.
                unsafe {
                    q_snprintf(text.as_mut_ptr(), text.len(), $format.as_ptr(), $value);
                    crate::vm_callback::host_error(text.as_ptr())
                }
            }
            #[cfg(not(feature = "vm_callbacks"))]
            {
                extern "C" {
                    #[cfg_attr(feature = "sv_multicast_hw", link_name = "SV_Error")]
                    fn Host_Error(format: *const c_char, ...) -> !;
                }
                // SAFETY: the literal matches the promoted argument; this host exits.
                unsafe { Host_Error($format.as_ptr(), $value) }
            }
        }};
    }
    // SAFETY: the selected host receives the caller's live edict and sample.
    match unsafe { encode_sound(entity, channel, sample, volume, attenuation) } {
        SoundResult::Ok => Ok(()),
        SoundResult::BadVolume => fail!(c"SV_StartSound: volume = %i", volume),
        SoundResult::BadAttenuation => fail!(c"SV_StartSound: attenuation = %f", attenuation as f64),
        SoundResult::BadChannel => fail!(c"SV_StartSound: channel = %i", channel),
    }
}

/// # Safety
/// `msg` must remain an initialized writable sizebuf and `v` must remain
/// readable for three aligned floats, including after each overflow callback.
pub(crate) unsafe fn coords(msg: *mut SizeBufC, v: *const f32) {
    for i in 0..3 {
        // SAFETY: read only this component before the potentially reentrant write.
        unsafe { MSG_WriteCoord(msg, *v.add(i)) };
    }
}

#[derive(Clone, Copy)]
pub(crate) enum SoundControl {
    Stop,
    Update,
}

/// # Safety
/// The server owns the live edict, message buffers and, for multicast,
/// the loaded world and client slots through delivery.
#[no_mangle]
pub unsafe extern "C" fn SV_StopSound(entity: *mut u8, channel: c_int) {
    // SAFETY: the selected host receives the caller's live server and edict.
    unsafe { dispatch_sound_control(entity, channel, SoundControl::Stop) };
}

/// # Safety
/// Meet `SV_StopSound`'s contract, including readable edict bounds.
#[no_mangle]
pub unsafe extern "C" fn SV_UpdateSoundPos(entity: *mut u8, channel: c_int) {
    // SAFETY: the edict remains readable through the host's position write.
    unsafe { dispatch_sound_control(entity, channel, SoundControl::Update) };
}

/// # Safety
/// `msg` must remain writable across both fields of a large channel.
pub(crate) unsafe fn sound_channel(msg: *mut SizeBufC, ent: c_int, channel: c_int, large: bool) {
    // SAFETY: each field is written separately to the live sizebuf.
    unsafe {
        if large {
            MSG_WriteShort(msg, ent);
            MSG_WriteByte(msg, channel);
        } else {
            MSG_WriteShort(msg, packed_channel(ent, channel));
        }
    }
}

/// # Safety
/// The host keeps `msg` writable through the header and position writes.
/// Hexen II reads the centre after the header; HexenWorld already copied it
/// alongside the multicast origin.
pub(crate) unsafe fn sound_control(
    msg: *mut SizeBufC, kind: SoundControl, opcode: c_int, ent: c_int, channel: c_int,
    large: bool, position: impl FnOnce(*mut SizeBufC),
) {
    // SAFETY: the host retains the buffer even when a field triggers overflow.
    unsafe {
        MSG_WriteByte(msg, opcode);
        sound_channel(msg, ent, channel, large);
    }
    if let SoundControl::Update = kind {
        position(msg);
    }
}

/// # Safety
/// `msg` and `org` must meet `coords`' contract through the opcode write too.
pub(crate) unsafe fn effect_begin(msg: *mut SizeBufC, opcode: c_int, org: *const f32) {
    // SAFETY: the caller supplies a live buffer, including after any reset.
    unsafe { MSG_WriteByte(msg, opcode) };
    // SAFETY: the origin still covers three floats.
    unsafe { coords(msg, org) };
}

/// Each host maps these to its own opcodes and writes the header before
/// invoking the payload writer. Only Hexen II has a datagram admission test.
pub(crate) enum Particle {
    Direction,
    Bounds,
    Box,
    Radius,
}

/// # Safety
/// The server thread owns the event buffers and, for multicast, the loaded
/// world and client slots. Both three-float vectors stay readable through delivery.
#[no_mangle]
pub unsafe extern "C" fn SV_StartParticle(org: *const f32, dir: *const f32, color: c_int, count: c_int) {
    // SAFETY: the host supplies a live buffer; reload each component after
    // the preceding write in case it triggered an overflow callback.
    unsafe {
        dispatch_particle(org, Particle::Direction, |msg| {
            for i in 0..3 {
                MSG_WriteChar(msg, fields::velocity(*dir.add(i)));
            }
            MSG_WriteByte(msg, count);
            MSG_WriteByte(msg, color);
        });
    }
}

/// # Safety
/// `msg` must remain an initialized writable sizebuf through all three writes.
unsafe fn particle_end(msg: *mut SizeBufC, color: c_int, effect: c_int, count: c_int) {
    // SAFETY: the sizebuf is live at the start of the suffix.
    unsafe { MSG_WriteShort(msg, color) };
    for byte in [count, effect] {
        // SAFETY: the caller keeps it live even after a reset.
        unsafe { MSG_WriteByte(msg, byte) };
    }
}

/// # Safety
/// Meet `SV_StartParticle`'s server contract and keep the origin and both
/// three-float bounds readable through delivery.
#[no_mangle]
pub unsafe extern "C" fn SV_StartParticle2(
    org: *const f32, dmin: *const f32, dmax: *const f32, color: c_int, effect: c_int, count: c_int,
) {
    // SAFETY: the host supplies a live buffer and both bounds survive each write.
    unsafe {
        dispatch_particle(org, Particle::Bounds, |msg| {
            for bound in [dmin, dmax] {
                for i in 0..3 {
                    MSG_WriteFloat(msg, *bound.add(i));
                }
            }
            particle_end(msg, color, effect, count);
        });
    }
}

/// # Safety
/// Meet `SV_StartParticle`'s contract with `size` in place of `dir`.
#[no_mangle]
pub unsafe extern "C" fn SV_StartParticle3(
    org: *const f32, size: *const f32, color: c_int, effect: c_int, count: c_int,
) {
    // SAFETY: the host supplies a live buffer and size survives each write.
    unsafe {
        dispatch_particle(org, Particle::Box, |msg| {
            for i in 0..3 {
                MSG_WriteByte(msg, cvt_c(*size.add(i)));
            }
            particle_end(msg, color, effect, count);
        });
    }
}

/// # Safety
/// Meet `SV_StartParticle`'s server contract and keep the three-float
/// origin readable through delivery.
#[no_mangle]
pub unsafe extern "C" fn SV_StartParticle4(
    org: *const f32, radius: f32, color: c_int, effect: c_int, count: c_int,
) {
    // SAFETY: the host keeps the selected buffer live across all writes.
    unsafe {
        dispatch_particle(org, Particle::Radius, |msg| {
            MSG_WriteByte(msg, cvt_c(radius));
            particle_end(msg, color, effect, count);
        });
    }
}

/// # Safety
/// `msg` must remain an initialized writable sizebuf across both writes.
pub(crate) unsafe fn sound_options(
    msg: *mut SizeBufC,
    field: c_int,
    volume_bit: c_int,
    attenuation_bit: c_int,
    volume: c_int,
    attenuation: f32,
    scale: f32,
) {
    fields::options(field, volume_bit, attenuation_bit, volume, attenuation, scale, |byte| {
        // SAFETY: the caller keeps msg writable even if the first byte overflows.
        unsafe { MSG_WriteByte(msg, byte) };
    });
}
