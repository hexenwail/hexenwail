// SPDX-License-Identifier: GPL-2.0-or-later
//
// Rust replacement for the sound and particle messages of
// engine/hexen2/sv_main.c: SV_StartParticle, SV_StartParticle2..4,
// SV_StopSound, SV_UpdateSoundPos and SV_StartSound, with SV_SoundEntityFits,
// and the per-protocol limits SV_MaxSounds, SV_MaxDatagram and
// SV_MaxReliableMessage.  #469 slice A, of #455.
//
// Copyright (C) 1996-1997  Id Software, Inc.
// Copyright (C) 1997-1998  Raven Software Corp.
// Copyright (C) 2026 Hexenwail contributors.
//
// Each of the message functions appends one message to sv.datagram, the
// unreliable buffer every client gets a copy of this frame, unless the
// buffer is already within the message's size of MAX_DATAGRAM, in which
// case the event is dropped.  The C originals moved verbatim into
// engine/rust/sv_main/tests/sv_main_sound_h2.c.
//
// Hexen II only. HexenWorld's same-named exports send through SV_Multicast
// in sv_multicast_hw.rs instead of appending to sv.datagram.
//
// C SEMANTICS KEPT
//
//   * `(int)` of a float -- SV_StartParticle's dir*16, svc_particle3's box
//     bytes, svc_particle4's radius, svc_sound's attenuation*64 -- goes
//     through c_cast.rs's cvt_c, the target's own conversion: on x86 a
//     NaN or out-of-range value is INT_MIN, whose low byte is 0.
//   * SV_StartSound's range checks are false for a NaN attenuation, as the
//     C's are, so a NaN gets through to the field mask and is sent.
//   * The sound position is origin + 0.5*(mins+maxs): mins+maxs in float,
//     the rest in double, rounded to float for MSG_WriteCoord, as C's usual
//     arithmetic conversions do it.
//   * Validation returns the first failing argument to the shared event driver.

#![deny(unsafe_op_in_unsafe_fn)]

use crate::server_client_h2::{
    map::MAX_SOUNDS, sv, sv_protocol, PROTOCOL_HEXENWAIL_1, PROTOCOL_RAVEN_111, PROTOCOL_UH2_114,
};
use crate::net_loop_h2::{MAX_DATAGRAM, MAX_DATAGRAM_OLD, NET_MAXMESSAGE};

const MAX_SOUNDS_OLD: c_int = 256;
const MAX_SOUNDS_H2MP: c_int = 512;
const MAX_DATAGRAM_114: c_int = 2048;
const MAX_MSGLEN_OLD: c_int = 16384;

use core::ffi::{c_char, c_int, c_uint};

use crate::msg_io::{MSG_WriteByte, MSG_WriteShort};
use crate::sizebuf::SizeBufC;
use crate::sv_event_wire as wire;
use wire::SoundResult;
use crate::edict_h2::Edict;

// Hexen II protocol.h. Protocol 100 adds separate entity and channel fields.
const SVC_SOUND: c_int = 6;
const SVC_STOPSOUND: c_int = 16;
const SVC_PARTICLE: c_int = 18;
const SVC_PARTICLE2: c_int = 34;
const SVC_PARTICLE3: c_int = 38;
const SVC_PARTICLE4: c_int = 39;
const SVC_SOUND_UPDATE_POS: c_int = 53;
const SVC_STOPSOUND_LARGE: c_int = 57;
const SVC_SOUND_UPDATE_POS_LARGE: c_int = 58;

const SND_VOLUME: c_int = 1 << 0;
const SND_ATTENUATION: c_int = 1 << 1;
const SND_OVERFLOW: c_int = 1 << 2;
const SND_OVERFLOW2: c_int = 1 << 3;
const SND_LARGEENTITY: c_int = 1 << 4;
const SND_MAX_PACKED_ENTITY: c_int = 1 << 13;
const DEFAULT_SOUND_PACKET_VOLUME: c_int = 255;
const DEFAULT_SOUND_PACKET_ATTENUATION: f64 = 1.0;

use crate::server_client_h2::{PRINT_DEVEL, PRINT_NORMAL};

extern "C" {
    fn NUM_FOR_EDICT(e: *mut u8) -> c_int;
    fn q_strcasecmp(s1: *const c_char, s2: *const c_char) -> c_int;
    fn strcmp(s1: *const c_char, s2: *const c_char) -> c_int;
    fn CON_Printf(flags: c_uint, fmt: *const c_char, ...);
}

mod packet {
    #![forbid(unsafe_code)]

    use super::*;

    pub(super) fn full(cursize: c_int, room: c_int) -> bool {
        cursize > MAX_DATAGRAM as c_int - room
    }

    // The packed short (ent << 3 | channel) stops at 8191. Only protocol
    // 100 has the large forms; on 18..21 drop the event (#411).
    pub(super) fn sound_entity_fits(ent: c_int, large: &mut bool, protocol: c_int) -> bool {
        *large = ent >= SND_MAX_PACKED_ENTITY;
        !*large || protocol >= PROTOCOL_HEXENWAIL_1
    }

    pub(super) fn max_sounds(protocol: c_int) -> c_int {
        if protocol <= PROTOCOL_RAVEN_111 {
            MAX_SOUNDS_OLD
        } else if protocol < PROTOCOL_UH2_114 {
            MAX_SOUNDS_H2MP
        } else {
            MAX_SOUNDS as c_int
        }
    }

    pub(super) fn max_datagram(protocol: c_int) -> c_int {
        if protocol < PROTOCOL_UH2_114 {
            MAX_DATAGRAM_OLD as c_int
        } else if protocol < PROTOCOL_HEXENWAIL_1 {
            MAX_DATAGRAM_114
        } else {
            MAX_DATAGRAM as c_int
        }
    }

    pub(super) fn max_reliable(protocol: c_int) -> c_int {
        if protocol < PROTOCOL_UH2_114 { MAX_MSGLEN_OLD } else { NET_MAXMESSAGE as c_int }
    }

    pub(super) fn fields(
        large: bool, volume: c_int, attenuation: f32, mut sound_num: c_int,
    ) -> (c_int, c_int) {
        let mut field_mask = if large { SND_LARGEENTITY } else { 0 };
        if volume != DEFAULT_SOUND_PACKET_VOLUME {
            field_mask |= SND_VOLUME;
        }
        if attenuation as f64 != DEFAULT_SOUND_PACKET_ATTENUATION {
            field_mask |= SND_ATTENUATION;
        }
        // Both overflow bits may be set at once on protocol 21 (=> +768).
        if sound_num >= MAX_SOUNDS_H2MP {
            field_mask |= SND_OVERFLOW2;
            sound_num -= MAX_SOUNDS_H2MP;
        }
        if sound_num >= MAX_SOUNDS_OLD {
            field_mask |= SND_OVERFLOW;
            sound_num -= MAX_SOUNDS_OLD;
        }
        (field_mask, sound_num)
    }
}
use packet::sound_entity_fits;

/// # Safety
/// Read the negotiated protocol on the server thread.
#[cfg(any(feature = "sv_main_connect", feature = "sv_main_ents"))]
#[inline]
pub(crate) unsafe fn js_protocol19() -> bool {
    // SAFETY: the server thread owns both protocol selectors.
    unsafe { crate::server_client_h2::is_js19(sv_protocol) }
}

/// # Safety
/// The server thread must own the initialized map datagram.
#[inline(always)]
unsafe fn datagram_full(room: c_int) -> bool {
    // SAFETY: read the current header without borrowing it across a write.
    packet::full(unsafe { sv.map.datagram.cursize }, room)
}

/// `entity->v.origin[i] + 0.5*(entity->v.mins[i]+entity->v.maxs[i])` for
/// each axis, written as coords.
///
/// # Safety
/// `entity` must be a live H2 edict and `msg` an initialized writable buffer.
unsafe fn write_sound_origin(msg: *mut SizeBufC, entity: *mut u8) {
    // SAFETY: read only the fixed edict prefix before any coordinate write.
    let center = unsafe {
        let vars = &raw const (*entity.cast::<Edict>()).v;
        wire::sound_center((*vars).origin, (*vars).mins, (*vars).maxs)
    };
    // SAFETY: the three local floats outlive all writes to this message.
    unsafe { wire::coords(msg, center.as_ptr()) };
}

/// SV_StartParticle: svc_particle with the direction packed into chars.
///
/// # Safety
/// The server owns the live datagram. `org` and `dir` each supply three floats.
#[no_mangle]
pub unsafe extern "C" fn SV_StartParticle(org: *const f32, dir: *const f32, color: c_int, count: c_int) {
    // SAFETY: inspect the server thread's datagram before writing.
    if unsafe { datagram_full(16) } {
        return;
    }
    // SAFETY: the supplied vectors stay readable across the message writes.
    unsafe {
        wire::particle(&raw mut sv.map.datagram, SVC_PARTICLE, org, dir, color, count);
    }
}

/// SV_StartParticle2: svc_particle2, a box of velocities as floats.
///
/// # Safety
/// The server owns the live datagram. Each vector supplies three floats.
#[no_mangle]
pub unsafe extern "C" fn SV_StartParticle2(
    org: *const f32,
    dmin: *const f32,
    dmax: *const f32,
    color: c_int,
    effect: c_int,
    count: c_int,
) {
    // SAFETY: inspect the server thread's datagram before writing.
    if unsafe { datagram_full(36) } {
        return;
    }
    // SAFETY: the three vectors stay readable across the message writes.
    unsafe {
        wire::particle2(&raw mut sv.map.datagram, SVC_PARTICLE2, org, [dmin, dmax], color, effect, count);
    }
}

/// SV_StartParticle3: svc_particle3, the box's size in bytes.
///
/// # Safety
/// The server owns the live datagram. `org` and `bx` each supply three floats.
#[no_mangle]
pub unsafe extern "C" fn SV_StartParticle3(
    org: *const f32,
    bx: *const f32,
    color: c_int,
    effect: c_int,
    count: c_int,
) {
    // SAFETY: inspect the server thread's datagram before writing.
    if unsafe { datagram_full(15) } {
        return;
    }
    // SAFETY: both vectors stay readable across the message writes.
    unsafe {
        wire::particle3(&raw mut sv.map.datagram, SVC_PARTICLE3, org, bx, color, effect, count);
    }
}

/// SV_StartParticle4: svc_particle4, a radius in a byte.
///
/// # Safety
/// The server owns the live datagram. `org` supplies three floats.
#[no_mangle]
pub unsafe extern "C" fn SV_StartParticle4(
    org: *const f32,
    radius: f32,
    color: c_int,
    effect: c_int,
    count: c_int,
) {
    // SAFETY: inspect the server thread's datagram before writing.
    if unsafe { datagram_full(13) } {
        return;
    }
    // SAFETY: the origin stays readable across the message writes.
    unsafe {
        wire::particle4(&raw mut sv.map.datagram, SVC_PARTICLE4, org, radius, color, effect, count);
    }
}

/// SV_StopSound.
///
/// # Safety
/// `entity` is in the current edict arena. The server thread owns the datagram.
#[no_mangle]
pub unsafe extern "C" fn SV_StopSound(entity: *mut u8, channel: c_int) {
    // SAFETY: the server thread owns this map's message and edict table.
    if unsafe { datagram_full(4) } {
        return;
    }
    // SAFETY: the entity belongs to this map. Read the protocol after lookup.
    let (ent, protocol) = unsafe { (NUM_FOR_EDICT(entity), sv_protocol) };
    let mut large = false;
    if !sound_entity_fits(ent, &mut large, protocol) {
        return;
    }
    // SAFETY: append the selected record to the server-owned buffer.
    unsafe {
        let msg = &raw mut sv.map.datagram;
        if large {
            MSG_WriteByte(msg, SVC_STOPSOUND_LARGE);
            MSG_WriteShort(msg, ent);
            MSG_WriteByte(msg, channel);
        } else {
            MSG_WriteByte(msg, SVC_STOPSOUND);
            MSG_WriteShort(msg, wire::packed_channel(ent, channel));
        }
    }
}

/// SV_UpdateSoundPos: a playing sound follows its entity's centre.
///
/// # Safety
/// The server owns the datagram and `entity` stays live in its edict arena.
#[no_mangle]
pub unsafe extern "C" fn SV_UpdateSoundPos(entity: *mut u8, channel: c_int) {
    // SAFETY: preserve the server's four-byte admission check even though
    // coordinates follow the header; the sizebuf enforces actual capacity.
    if unsafe { datagram_full(4) } {
        return;
    }
    // SAFETY: the entity belongs to this map. Read the protocol after lookup.
    let (ent, protocol) = unsafe { (NUM_FOR_EDICT(entity), sv_protocol) };
    let mut large = false;
    if !sound_entity_fits(ent, &mut large, protocol) {
        return;
    }
    // SAFETY: the datagram is initialized and the edict outlives the writes.
    unsafe {
        let msg = &raw mut sv.map.datagram;
        if large {
            MSG_WriteByte(msg, SVC_SOUND_UPDATE_POS_LARGE);
            MSG_WriteShort(msg, ent);
            MSG_WriteByte(msg, channel);
        } else {
            MSG_WriteByte(msg, SVC_SOUND_UPDATE_POS);
            MSG_WriteShort(msg, wire::packed_channel(ent, channel));
        }
        write_sound_origin(msg, entity);
    }
}

/// SV_MaxSounds: sound indices this protocol can express in svc_sound.
///
/// # Safety
/// Run on the server thread with exclusive access to the protocol setting.
#[no_mangle]
pub unsafe extern "C" fn SV_MaxSounds() -> c_int {
    // SAFETY: the server owns the protocol selector.
    packet::max_sounds(unsafe { sv_protocol })
}

/// SV_MaxDatagram: the largest unreliable message the client can receive,
/// which is each engine's own compile-time MAX_DATAGRAM.  See protocol.h.
///
/// # Safety
/// Run on the server thread with exclusive access to the protocol setting.
#[no_mangle]
pub unsafe extern "C" fn SV_MaxDatagram() -> c_int {
    // SAFETY: the server owns the protocol selector.
    packet::max_datagram(unsafe { sv_protocol })
}

/// SV_MaxReliableMessage: the largest reliable message the client can
/// reassemble without overrunning its socket structure.
///
/// # Safety
/// Run on the server thread with exclusive access to the protocol setting.
#[no_mangle]
pub unsafe extern "C" fn SV_MaxReliableMessage() -> c_int {
    // SAFETY: the server owns the protocol selector.
    packet::max_reliable(unsafe { sv_protocol })
}

/// SV_StartSound: eight sound channels per entity; channel 0 auto-allocates
/// and the others override.  An attenuation of 0 plays everywhere.
///
/// # Safety
/// `entity` stays live in the server's edict arena; `sample` and populated
/// precache entries are C strings. The server thread owns the map datagram.
#[cfg_attr(not(feature = "engine_storage"), no_mangle)]
pub unsafe extern "C" fn SvMain_TryStartSound(
    entity: *mut u8,
    channel: c_int,
    sample: *const c_char,
    volume: c_int,
    attenuation: f32,
) -> SoundResult {
    // SAFETY: both names are terminated strings, including for stop requests.
    if unsafe { q_strcasecmp(sample, c"misc/null.wav".as_ptr()) } == 0 {
        // SAFETY: the same server and entity contract applies to stop events.
        unsafe { SV_StopSound(entity, channel) };
        return SoundResult::Ok;
    }
    if let Err(status) = wire::validate_sound(channel, volume, attenuation, 7) {
        return status;
    }
    // SAFETY: inspect the server thread's datagram before precache lookup.
    if unsafe { datagram_full(16) } {
        return SoundResult::Ok;
    }

    let sound = (1..MAX_SOUNDS).map_while(|i| {
        // SAFETY: these are the fixed precache bounds. Stop at its first hole.
        let name = unsafe { sv.map.sound_precache[i] };
        (!name.is_null()).then_some((i, name))
    }).find(|&(_, name)| {
        // SAFETY: both names are live C strings.
        unsafe { strcmp(sample, name) == 0 }
    });
    let Some((index, _)) = sound else {
        // SAFETY: the two %s arguments are terminated strings.
        unsafe {
            CON_Printf(
                PRINT_NORMAL,
                c"%s: %s not precached\n".as_ptr(),
                c"SV_StartSound".as_ptr(),
                sample,
            );
        }
        return SoundResult::Ok;
    };

    // SAFETY: the entity belongs to this map. Read the protocol after lookup.
    let (ent, protocol) = unsafe { (NUM_FOR_EDICT(entity), sv_protocol) };
    let mut large = false;
    if !sound_entity_fits(ent, &mut large, protocol) {
        return SoundResult::Ok;
    }
    let sound_num = index as c_int;
    let limit = packet::max_sounds(protocol);
    if sound_num >= limit {
        // The protocol changed after precaching.
        // SAFETY: terminated names and C ints match the diagnostic's format.
        unsafe {
            CON_Printf(
                PRINT_DEVEL,
                c"%s: protocol %i violation: %s sound_num == %i >= %i\n".as_ptr(),
                c"SV_StartSound".as_ptr(),
                protocol,
                sample,
                sound_num,
                limit,
            );
        }
        return SoundResult::Ok;
    }
    let (field_mask, low) = packet::fields(large, volume, attenuation, sound_num);
    // SAFETY: each writer uses the initialized server datagram, retaining
    // no borrow of it or the edict while the sizebuf handles overflow.
    unsafe {
        let msg = &raw mut sv.map.datagram;
        MSG_WriteByte(msg, SVC_SOUND);
        MSG_WriteByte(msg, field_mask);
        wire::sound_options(msg, field_mask, SND_VOLUME, SND_ATTENUATION, volume, attenuation, 64.0);
        if field_mask & SND_LARGEENTITY != 0 {
            MSG_WriteShort(msg, ent);
            MSG_WriteByte(msg, channel);
        } else {
            MSG_WriteShort(msg, wire::packed_channel(ent, channel));
        }
        MSG_WriteByte(msg, low);
        write_sound_origin(msg, entity);
    }
    SoundResult::Ok
}
