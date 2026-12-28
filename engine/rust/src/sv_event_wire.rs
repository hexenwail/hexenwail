// SPDX-License-Identifier: GPL-2.0-or-later
//
// Sound and particle fields from Hexen II's sv_main.c and HexenWorld's sv_send.c.
// Copyright (C) 1996-1997  Id Software, Inc.
// Copyright (C) 1997-1998  Raven Software Corp.
// Copyright (C) 2026 Hexenwail contributors.
//
// The host owns admission, opcodes and delivery. Keep the individual writes
// in wire order: overflow can reset a sizebuf partway through a vector.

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

#[cfg(feature = "sv_main_sound")]
use crate::sv_main_sound::SvMain_TryStartSound as encode_sound;
#[cfg(feature = "sv_multicast_hw")]
use crate::sv_multicast_hw::SvMulticastHw_TryStartSound as encode_sound;

crate::vm_export!(SV_StartSound, SV_TryStartSound, start_sound(
    entity: *mut u8, channel: c_int, sample: *const c_char, volume: c_int, attenuation: f32,
));

pub(crate) unsafe fn start_sound(
    entity: *mut u8, channel: c_int, sample: *const c_char, volume: c_int, attenuation: f32,
) -> crate::vm_callback::VmResult<()> {
    // Preserve printf's float promotion. Dedicated servers terminate; only
    // the listen host needs to retain the diagnostic until Rust returns.
    macro_rules! fail {
        ($format:expr, $value:expr) => {{
            #[cfg(feature = "vm_callbacks")]
            {
                extern "C" {
                    fn q_snprintf(dst: *mut c_char, len: usize, fmt: *const c_char, ...) -> c_int;
                }
                let mut text = [0 as c_char; 128];
                q_snprintf(text.as_mut_ptr(), text.len(), $format.as_ptr(), $value);
                crate::vm_callback::host_error(text.as_ptr())
            }
            #[cfg(not(feature = "vm_callbacks"))]
            {
                extern "C" {
                    #[cfg_attr(feature = "sv_multicast_hw", link_name = "SV_Error")]
                    fn Host_Error(format: *const c_char, ...) -> !;
                }
                Host_Error($format.as_ptr(), $value)
            }
        }};
    }
    match encode_sound(entity, channel, sample, volume, attenuation) {
        SoundResult::Ok => Ok(()),
        SoundResult::BadVolume => fail!(c"SV_StartSound: volume = %i", volume),
        SoundResult::BadAttenuation => fail!(c"SV_StartSound: attenuation = %f", attenuation as f64),
        SoundResult::BadChannel => fail!(c"SV_StartSound: channel = %i", channel),
    }
}

pub(crate) unsafe fn coords(msg: *mut SizeBufC, v: *const f32) {
    for i in 0..3 {
        MSG_WriteCoord(msg, *v.add(i));
    }
}

pub(crate) unsafe fn effect_begin(msg: *mut SizeBufC, opcode: c_int, org: *const f32) {
    MSG_WriteByte(msg, opcode);
    coords(msg, org);
}

pub(crate) unsafe fn particle(
    msg: *mut SizeBufC,
    opcode: c_int,
    org: *const f32,
    dir: *const f32,
    color: c_int,
    count: c_int,
) {
    effect_begin(msg, opcode, org);
    for i in 0..3 {
        MSG_WriteChar(msg, cvt_c(*dir.add(i) * 16.0).clamp(-128, 127));
    }
    MSG_WriteByte(msg, count);
    MSG_WriteByte(msg, color);
}

unsafe fn particle_end(msg: *mut SizeBufC, color: c_int, effect: c_int, count: c_int) {
    MSG_WriteShort(msg, color);
    MSG_WriteByte(msg, count);
    MSG_WriteByte(msg, effect);
}

pub(crate) unsafe fn particle2(
    msg: *mut SizeBufC,
    opcode: c_int,
    org: *const f32,
    bounds: [*const f32; 2],
    color: c_int,
    effect: c_int,
    count: c_int,
) {
    effect_begin(msg, opcode, org);
    for bound in bounds {
        for i in 0..3 {
            MSG_WriteFloat(msg, *bound.add(i));
        }
    }
    particle_end(msg, color, effect, count);
}

pub(crate) unsafe fn particle3(
    msg: *mut SizeBufC,
    opcode: c_int,
    org: *const f32,
    size: *const f32,
    color: c_int,
    effect: c_int,
    count: c_int,
) {
    effect_begin(msg, opcode, org);
    for i in 0..3 {
        MSG_WriteByte(msg, cvt_c(*size.add(i)));
    }
    particle_end(msg, color, effect, count);
}

pub(crate) unsafe fn particle4(
    msg: *mut SizeBufC,
    opcode: c_int,
    org: *const f32,
    radius: f32,
    color: c_int,
    effect: c_int,
    count: c_int,
) {
    effect_begin(msg, opcode, org);
    MSG_WriteByte(msg, cvt_c(radius));
    particle_end(msg, color, effect, count);
}

pub(crate) fn packed_channel(entity: c_int, channel: c_int) -> c_int {
    (entity << 3) | channel
}

pub(crate) fn sound_center(origin: [f32; 3], mins: [f32; 3], maxs: [f32; 3]) -> [f32; 3] {
    core::array::from_fn(|i| crate::sv_center::center_axis(origin[i], mins[i], maxs[i]))
}

// HexenWorld embeds the flags in the packed channel; Hexen II sends a
// separate mask. Test the final bits, not the original argument values.
pub(crate) unsafe fn sound_options(
    msg: *mut SizeBufC,
    field: c_int,
    volume_bit: c_int,
    attenuation_bit: c_int,
    volume: c_int,
    attenuation: f32,
    scale: f32,
) {
    if field & volume_bit != 0 {
        MSG_WriteByte(msg, volume);
    }
    if field & attenuation_bit != 0 {
        MSG_WriteByte(msg, cvt_c(attenuation * scale));
    }
}
