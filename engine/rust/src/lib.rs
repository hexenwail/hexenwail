// SPDX-License-Identifier: GPL-3.0-or-later
//
// engine_rs -- one Rust static library per C engine target. CMake builds a
// target-specific feature set and links exactly one archive into each binary;
// there is no C fallback. Differential harnesses enable their own subsets.
//
// Copyright (C) 2026 Hexenwail contributors.
//
// Every module translated from a C file carries that file's copyright lines,
// and for a non-GPL original (the ISC strlcpy/strlcat, which are distributed
// here under the GPL) its full permission notice, in its own header.  scripts/check-rust-notices.sh enforces it and
// holds the map from each module to its C original; a new port is added there.

#![no_std]
#![forbid(unsafe_op_in_unsafe_fn)]

#[cfg(feature = "audio_runtime")]
extern crate std;

// BEGIN shared replay ABI
#[allow(dead_code)]
#[forbid(unsafe_code)]
pub(crate) fn hex_byte(byte: u8) -> [u8; 2] {
    const HEX: &[u8; 16] = b"0123456789abcdef";
    [HEX[(byte >> 4) as usize], HEX[(byte & 15) as usize]]
}

#[allow(dead_code)]
#[forbid(unsafe_code)]
pub(crate) fn prepend_decimal(dst: &mut [u8], value: impl Into<i64>) -> usize {
    let value = value.into();
    let mut start = dst.len();
    let mut n = value.unsigned_abs();
    loop {
        start -= 1;
        dst[start] = b'0' + (n % 10) as u8;
        n /= 10;
        if n == 0 { break; }
    }
    if value < 0 {
        start -= 1;
        dst[start] = b'-';
    }
    start
}

// engine/h2shared/printsys.h: CON_Printf routing bits shared across H2 and HW.
#[allow(dead_code)]
pub(crate) mod print_flags {
    pub const PRINT_NORMAL: u32 = 0;
    pub const PRINT_TERMONLY: u32 = 1;
    pub const PRINT_DEVEL: u32 = 2;
    pub const PRINT_SAFE: u32 = 4;
    pub const PRINT_NONOTIFY: u32 = 8;
}

// HexenWorld svc_print levels (engine/hexenworld/shared/quakedef.h),
// distinct from the console routing flags above. Taunts start at PRINT_SOUND.
#[allow(dead_code)]
pub(crate) mod hw_print_levels {
    pub const PRINT_HIGH: i32 = 2;
    pub const PRINT_CHAT: i32 = 3;
    pub const PRINT_SOUND: i32 = 4;
}

// game_defs.h class numbers are shared; only HW adds the siege dwarf.
#[allow(dead_code)]
#[forbid(unsafe_code)]
pub(crate) mod player_class {
    pub const CLASS_PALADIN: i32 = 1;
    pub const CLASS_CLERIC: i32 = 2;
    pub const CLASS_NECROMANCER: i32 = 3;
    pub const CLASS_THIEF: i32 = 4;
    pub const CLASS_DEMON: i32 = 5;
    pub const CLASS_DWARF: i32 = 6;

    // H2 and the integrated HW client share the same one-based asset IDs.
    // The siege dwarf is a server class, not another model or palette row.
    #[derive(Clone, Copy)]
    pub struct ClientClass(i32);

    impl ClientClass {
        pub const COUNT: usize = CLASS_DEMON as usize;
        const IDS: core::ops::RangeInclusive<i32> = CLASS_PALADIN..=CLASS_DEMON;

        pub fn all() -> impl Iterator<Item = Self> {
            Self::IDS.map(Self)
        }

        pub fn from_id(id: i32) -> Option<Self> {
            Self::IDS.contains(&id).then_some(Self(id))
        }

        pub fn or_paladin(id: i32) -> Self {
            Self::from_id(id).unwrap_or(Self(CLASS_PALADIN))
        }

        pub fn id(self) -> i32 { self.0 }
        pub fn index(self) -> usize { (self.0 - 1) as usize }
    }
}

// HexenWorld svc_updatedminfo and svc_updatepclass share one scoreboard byte.
#[allow(dead_code)]
#[forbid(unsafe_code)]
pub(crate) mod hw_class_level {
    const LEVEL_BITS: u32 = 5;
    const LEVEL_MASK: i32 = (1 << LEVEL_BITS) - 1;

    // MSG_WriteByte takes the full shifted int, even for out-of-range classes.
    pub fn pack(class: i32, level: i32) -> i32 {
        class.wrapping_shl(LEVEL_BITS) | (level & LEVEL_MASK)
    }

    pub fn unpack(byte: u8) -> (i32, i32) {
        ((byte >> LEVEL_BITS) as i32, byte as i32 & LEVEL_MASK)
    }
}

// HexenWorld has a separate dead state; H2 numbers loading and active
// from zero instead (sv_main_spawn).
#[allow(dead_code)]
pub(crate) mod hw_server_state {
    pub const SS_DEAD: i32 = 0;
    pub const SS_LOADING: i32 = 1;
    pub const SS_ACTIVE: i32 = 2;
}
// HexenWorld server.h client_state_t. A zombie retains its slot but
// no longer has an active connection.
#[allow(dead_code)]
pub(crate) mod hw_client_state {
    pub const CS_FREE: i32 = 0;
    pub const CS_ZOMBIE: i32 = 1;
    pub const CS_CONNECTED: i32 = 2;
    pub const CS_SPAWNED: i32 = 3;
}

// server.h redirect_t.
#[allow(dead_code)]
pub(crate) mod hw_redirect {
    pub const RD_NONE: i32 = 0;
    pub const RD_CLIENT: i32 = 1;
    pub const RD_PACKET: i32 = 2;
}

// Hexen II protocol.h. Raven and jsHexen2 share the version number, not
// the angle encoding or the meaning of entity update bit 20.
#[allow(dead_code)]
pub(crate) mod h2_protocol {
    pub const PROTOCOL_RAVEN_111: i32 = 18;
    pub const PROTOCOL_RAVEN_112: i32 = 19;
    pub const PROTOCOL_UQE_113: i32 = 20;
    pub const PROTOCOL_UH2_114: i32 = 21;
    pub const PROTOCOL_HEXENWAIL_1: i32 = 100;

    pub const fn is_js19(protocol: i32, enabled: i32) -> bool {
        protocol == PROTOCOL_RAVEN_112 && enabled != 0
    }

    // The byte index gained an overflow bit in 1.12, then a short in 1.14.
    pub const fn max_sounds(protocol: i32) -> i32 {
        if protocol <= PROTOCOL_RAVEN_111 { 256 }
        else if protocol < PROTOCOL_UH2_114 { 512 }
        else { crate::shared_consts::H2_MAX_SOUNDS as i32 }
    }
}

// HexenWorld protocol.h. Clients can read legacy v24; servers negotiate v25+.
#[allow(dead_code)]
pub(crate) mod hw_protocol {
    pub const OLD_PROTOCOL_VERSION: i32 = 24;
    pub const PROTOCOL_VERSION: i32 = 25;
    pub const PROTOCOL_VERSION_EXT: i32 = 26;
    pub const PROTOCOL_VERSION_HEXENWAIL_1: i32 = 100;

    pub fn supported(version: i32) -> bool {
        matches!(version, PROTOCOL_VERSION | PROTOCOL_VERSION_EXT | PROTOCOL_VERSION_HEXENWAIL_1)
    }

    pub const PORT_MASTER: i32 = 26900;
    pub const PORT_SERVER: i32 = 26950;
    pub const A2S_ECHO: i32 = b'g' as i32;
    pub const S2C_CONNECTION: i32 = b'j' as i32;
    pub const A2A_PING: i32 = b'k' as i32;
    pub const A2A_ACK: i32 = b'l' as i32;
    pub const A2A_NACK: i32 = b'm' as i32;
    pub const S2M_HEARTBEAT: i32 = b'a' as i32;
    pub const S2M_SHUTDOWN: i32 = b'C' as i32;
    pub const A2C_PRINT: i32 = b'n' as i32;
}
// engine/h2shared/server_defs.h: edict movetype values shared across H2 and HW.
#[allow(dead_code)]
pub(crate) mod movetypes {
    pub const MOVETYPE_NONE: i32 = 0;
    pub const MOVETYPE_WALK: i32 = 3;
    pub const MOVETYPE_STEP: i32 = 4;
    pub const MOVETYPE_FLY: i32 = 5;
    pub const MOVETYPE_TOSS: i32 = 6;
    pub const MOVETYPE_PUSH: i32 = 7;
    pub const MOVETYPE_NOCLIP: i32 = 8;
    pub const MOVETYPE_FLYMISSILE: i32 = 9;
    pub const MOVETYPE_BOUNCE: i32 = 10;
    pub const MOVETYPE_BOUNCEMISSILE: i32 = 11;
    pub const MOVETYPE_FOLLOW: i32 = 12;
    pub const MOVETYPE_PUSHPULL: i32 = 13;
    pub const MOVETYPE_SWIM: i32 = 14;

    // QC stores movetypes as floats. Compare directly: converting the field
    // to an integer would also match fractional values.
    pub mod qc {
        pub const NONE: f32 = super::MOVETYPE_NONE as f32;
        pub const WALK: f32 = super::MOVETYPE_WALK as f32;
        pub const STEP: f32 = super::MOVETYPE_STEP as f32;
        pub const FLY: f32 = super::MOVETYPE_FLY as f32;
        pub const PUSH: f32 = super::MOVETYPE_PUSH as f32;
        pub const NOCLIP: f32 = super::MOVETYPE_NOCLIP as f32;
        pub const FLYMISSILE: f32 = super::MOVETYPE_FLYMISSILE as f32;
        pub const BOUNCE: f32 = super::MOVETYPE_BOUNCE as f32;
        pub const BOUNCEMISSILE: f32 = super::MOVETYPE_BOUNCEMISSILE as f32;
        pub const FOLLOW: f32 = super::MOVETYPE_FOLLOW as f32;
        pub const SWIM: f32 = super::MOVETYPE_SWIM as f32;
    }
}

#[allow(dead_code)]
#[forbid(unsafe_code)]
pub(crate) mod angles {
    // Match C's double arithmetic and round to float before calling libm.
    pub fn radians(degrees: f32) -> f32 {
        (degrees as f64 * core::f64::consts::PI * 2.0 / 360.0) as f32
    }

    // Interpolation corrects at most one turn and keeps the sign of ±180°.
    pub fn half_turn(angle: f32) -> f32 {
        if angle > 180.0 { angle - 360.0 }
        else if angle < -180.0 { angle + 360.0 }
        else { angle }
    }
}

#[allow(dead_code)]
#[forbid(unsafe_code)]
pub(crate) mod vector {
    use crate::Vec3;

    #[inline]
    pub fn add(a: Vec3, b: Vec3) -> Vec3 {
        [a[0] + b[0], a[1] + b[1], a[2] + b[2]]
    }

    #[inline]
    pub fn sub(a: Vec3, b: Vec3) -> Vec3 {
        [a[0] - b[0], a[1] - b[1], a[2] - b[2]]
    }

    #[inline]
    pub fn advance(start: Vec3, scale: f32, delta: Vec3) -> Vec3 {
        core::array::from_fn(|i| start[i] + scale * delta[i])
    }

    #[inline]
    pub fn dot(a: Vec3, b: Vec3) -> f32 {
        a[0] * b[0] + a[1] * b[1] + a[2] * b[2]
    }

    // DotProductDBL promotes before multiplication. Callers apply offsets
    // or take the square root before narrowing back to a float.
    #[inline]
    pub fn dot_f64(a: Vec3, b: Vec3) -> f64 {
        f64::from(a[0]) * f64::from(b[0])
            + f64::from(a[1]) * f64::from(b[1])
            + f64::from(a[2]) * f64::from(b[2])
    }

    // Single-precision BSP tests only. The server hull trace uses DotProductDBL.
    #[inline]
    pub fn plane_distance(point: Vec3, normal: Vec3, dist: f32) -> f32 {
        dot(point, normal) - dist
    }

    #[inline]
    pub fn squared(v: Vec3) -> f32 {
        dot(v, v)
    }

    // Keep the sum in float; callers choose the root (if any).
    #[inline]
    pub fn planar_squared(x: f32, y: f32) -> f32 {
        x * x + y * y
    }

    // C VectorLength rounds the sum in float before taking the double root.
    #[inline]
    pub fn length(v: Vec3) -> f64 {
        crate::libm_math::sqrt(f64::from(squared(v)))
    }

    #[inline]
    pub fn length_f32(v: Vec3) -> f32 {
        length(v) as f32
    }

    #[inline]
    pub fn distance(a: Vec3, b: Vec3) -> f64 {
        length(sub(a, b))
    }

    #[inline]
    pub fn distance_f32(a: Vec3, b: Vec3) -> f32 {
        distance(a, b) as f32
    }

    // VectorNormalize rounds both the length and the reciprocal to float.
    // Spatialization already needs the length before its inaudible early exit.
    #[inline]
    pub fn normalize_with_length(v: &mut Vec3, length: f32) {
        if length != 0.0 {
            let inverse = (1.0 / f64::from(length)) as f32;
            *v = v.map(|x| x * inverse);
        }
    }

    #[inline]
    pub fn normalize(v: &mut Vec3) -> f32 {
        let length = length_f32(*v);
        normalize_with_length(v, length);
        length
    }

    // VectorMA with a double scale rounds only when storing the component.
    #[inline]
    pub fn ma_component(base: f32, scale: f64, delta: f32) -> f32 {
        (f64::from(base) + scale * f64::from(delta)) as f32
    }
}

// Safe libm scalar math wrappers shared across H2 and HW modules.
#[allow(dead_code)]
pub(crate) mod libm_math {
    #[inline]
    pub fn sqrt(x: f64) -> f64 {
        extern "C" { fn sqrt(x: f64) -> f64; }
        // SAFETY: libm's sqrt accepts every f64, including NaNs and infinities.
        unsafe { sqrt(x) }
    }

    #[inline]
    pub fn floor(x: f64) -> f64 {
        extern "C" { fn floor(x: f64) -> f64; }
        // SAFETY: libm's floor accepts every f64, including NaNs and infinities.
        unsafe { floor(x) }
    }

    #[inline]
    pub fn ceil(x: f64) -> f64 {
        extern "C" { fn ceil(x: f64) -> f64; }
        // SAFETY: libm's ceil accepts every f64, including NaNs and infinities.
        unsafe { ceil(x) }
    }

    #[inline]
    pub fn atan2(y: f64, x: f64) -> f64 {
        extern "C" { fn atan2(y: f64, x: f64) -> f64; }
        // SAFETY: libm's atan2 accepts every f64 pair, including NaNs and infinities.
        unsafe { atan2(y, x) }
    }

    #[inline]
    pub fn sin(x: f64) -> f64 {
        extern "C" { fn sin(x: f64) -> f64; }
        // SAFETY: libm's sin accepts every f64, including NaNs and infinities.
        unsafe { sin(x) }
    }

    #[inline]
    pub fn cos(x: f64) -> f64 {
        extern "C" { fn cos(x: f64) -> f64; }
        // SAFETY: libm's cos accepts every f64, including NaNs and infinities.
        unsafe { cos(x) }
    }

    #[inline]
    pub fn exp(x: f64) -> f64 {
        extern "C" { fn exp(x: f64) -> f64; }
        // SAFETY: libm's exp accepts every f64, including NaNs and infinities.
        unsafe { exp(x) }
    }

    #[inline]
    pub fn sqrtf(x: f32) -> f32 {
        extern "C" { fn sqrtf(x: f32) -> f32; }
        // SAFETY: libm's sqrtf accepts every f32, including NaNs and infinities.
        unsafe { sqrtf(x) }
    }

    #[inline]
    pub fn sinf(x: f32) -> f32 {
        extern "C" { fn sinf(x: f32) -> f32; }
        // SAFETY: libm's sinf accepts every f32, including NaNs and infinities.
        unsafe { sinf(x) }
    }

    #[inline]
    pub fn cosf(x: f32) -> f32 {
        extern "C" { fn cosf(x: f32) -> f32; }
        // SAFETY: libm's cosf accepts every f32, including NaNs and infinities.
        unsafe { cosf(x) }
    }

    #[inline]
    pub fn tan(x: f64) -> f64 {
        extern "C" { fn tan(x: f64) -> f64; }
        // SAFETY: libm's tan accepts every f64, including NaNs and infinities.
        unsafe { tan(x) }
    }

    #[inline]
    pub fn pow(base: f64, exponent: f64) -> f64 {
        extern "C" { fn pow(base: f64, exponent: f64) -> f64; }
        // SAFETY: libm's pow accepts every f64 pair, including NaNs and infinities.
        unsafe { pow(base, exponent) }
    }

    #[inline]
    pub fn log(x: f64) -> f64 {
        extern "C" { fn log(x: f64) -> f64; }
        // SAFETY: libm's log accepts every f64, including NaNs and infinities.
        unsafe { log(x) }
    }

    #[inline]
    pub fn floorf(x: f32) -> f32 {
        extern "C" { fn floorf(x: f32) -> f32; }
        // SAFETY: libm's floorf accepts every f32, including NaNs and infinities.
        unsafe { floorf(x) }
    }

    #[inline]
    pub fn powf(x: f32, y: f32) -> f32 {
        extern "C" { fn powf(x: f32, y: f32) -> f32; }
        // SAFETY: libm's powf accepts every f32 pair, including NaNs and infinities.
        unsafe { powf(x, y) }
    }

    #[inline]
    pub fn truncf(x: f32) -> f32 {
        extern "C" { fn truncf(x: f32) -> f32; }
        // SAFETY: libm's truncf accepts every f32, including NaNs and infinities.
        unsafe { truncf(x) }
    }
}

// svc_sound: H2 sends a mask byte; HW embeds its options in the channel
// short. Both send optional bytes in volume, attenuation order.
#[allow(dead_code)]
#[forbid(unsafe_code)]
pub(crate) mod sound_bits {
    pub const DEFAULT_VOLUME: i32 = 255;
    pub const DEFAULT_ATTENUATION: f32 = 1.0;

    pub struct OptionBits {
        volume: i32,
        attenuation: i32,
        units: f32,
    }

    pub enum SoundField {
        Volume,
        Attenuation(f32),
    }

    impl OptionBits {
        pub fn flags(&self, volume: i32, attenuation: f32) -> i32 {
            let mut flags = 0;
            if volume != DEFAULT_VOLUME { flags |= self.volume; }
            if attenuation != DEFAULT_ATTENUATION { flags |= self.attenuation; }
            flags
        }

        // Visit the final mask or packed channel, not the original arguments:
        // an HW entity can itself set an option bit.
        #[inline]
        pub fn visit(&self, field: i32, mut byte: impl FnMut(SoundField)) {
            if field & self.volume != 0 { byte(SoundField::Volume); }
            if field & self.attenuation != 0 { byte(SoundField::Attenuation(self.units)); }
        }
    }

    pub const H2: OptionBits = OptionBits { volume: 1 << 0, attenuation: 1 << 1, units: 64.0 };
    pub const HW: OptionBits = OptionBits { volume: 1 << 15, attenuation: 1 << 14, units: 32.0 };
    // Only HW starts strip the option bits and sign extension of MSG_ReadShort.
    pub const HW_START_KEY: i32 = u16::MAX as i32 & !(HW.volume | HW.attenuation);

    // H2 index bits 8 and 9 occupy mask bits 2 and 3. Both can be set.
    const SND_OVERFLOW: i32 = 1 << 2;
    const SND_OVERFLOW2: i32 = 1 << 3;
    const INDEX_BITS: i32 = SND_OVERFLOW | SND_OVERFLOW2;
    const INDEX_SHIFT: u32 = 8 - 2;
    pub const SND_LARGEENTITY: i32 = 1 << 4;

    pub fn h2_index_flags(index: i32) -> i32 {
        (index >> INDEX_SHIFT) & INDEX_BITS
    }

    pub fn h2_index_base(mask: i32) -> i32 {
        (mask & INDEX_BITS) << INDEX_SHIFT
    }

    const CHANNEL_BITS: u32 = 3;
    pub const CHANNEL_MASK: i32 = (1 << CHANNEL_BITS) - 1;
    pub const SND_MAX_PACKED_ENTITY: i32 = 1 << (16 - CHANNEL_BITS);

    // HW starts remove the routing override before packing. Controls pass
    // the original channel through, as in both C writers.
    pub fn packed_channel(entity: i32, channel: i32) -> i32 {
        (entity << CHANNEL_BITS) | channel
    }

    pub fn unpack_channel(word: i32) -> (i32, i32) {
        (word >> CHANNEL_BITS, word & CHANNEL_MASK)
    }
}

// Client-to-server opcodes. Only the bytes in message_opcodes.h are common;
// in particular, 5 and 6 select different payloads in the two protocols.
#[allow(dead_code)]
pub(crate) mod clc_ops {
    pub const CLC_BAD: u8 = 0;
    pub const CLC_NOP: u8 = 1;
    pub const CLC_MOVE: u8 = 3;
    pub const CLC_STRINGCMD: u8 = 4;

    // Hexen II protocol.h
    pub const CLC_DISCONNECT: u8 = 2;
    pub const CLC_INV_SELECT: u8 = 5;
    pub const CLC_FRAME: u8 = 6;

    // HexenWorld protocol.h
    pub const HW_CLC_DELTA: u8 = 5;
    pub const HW_CLC_TMOVE: u8 = 6;
    pub const HW_CLC_INV_SELECT: u8 = 7;
    pub const HW_CLC_GET_EFFECT: u8 = 8;
}

// Hexen II and HexenWorld move commands carry these actions, not the
// client's per-key down, press and release state.
#[allow(dead_code)]
pub(crate) mod button_bits {
    pub const BUTTON_ATTACK: i32 = 1;
    pub const BUTTON_JUMP: i32 = 2;
    pub const BUTTON_CROUCH: i32 = 4;
}

// Server-to-client opcodes used by both writers and readers. The common
// wire values live in engine/h2shared/message_opcodes.h; others are protocol-specific.
#[allow(dead_code)]
pub(crate) mod svc_ops {
    pub const SVC_NOP: i32 = 1;
    pub const SVC_DISCONNECT: i32 = 2;
    pub const SVC_UPDATESTAT: i32 = 3;
    pub const SVC_SETVIEW: i32 = 5;
    pub const SVC_SOUND: i32 = 6;
    pub const SVC_TIME: i32 = 7;
    pub const SVC_PRINT: i32 = 8;
    pub const SVC_STUFFTEXT: i32 = 9;
    pub const SVC_SETANGLE: i32 = 10;
    pub const SVC_LIGHTSTYLE: i32 = 12;
    pub const SVC_UPDATEFRAGS: i32 = 14;
    pub const SVC_STOPSOUND: i32 = 16;
    pub const SVC_PARTICLE: i32 = 18;
    pub const SVC_DAMAGE: i32 = 19;
    pub const SVC_SPAWNSTATIC: i32 = 20;
    pub const SVC_SPAWNBASELINE: i32 = 22;
    pub const SVC_TEMP_ENTITY: i32 = 23;
    pub const SVC_CENTERPRINT: i32 = 26;
    pub const SVC_KILLEDMONSTER: i32 = 27;
    pub const SVC_FOUNDSECRET: i32 = 28;
    pub const SVC_SPAWNSTATICSOUND: i32 = 29;
    pub const SVC_INTERMISSION: i32 = 30;
    pub const SVC_FINALE: i32 = 31;
    pub const SVC_CDTRACK: i32 = 32;
    pub const SVC_SELLSCREEN: i32 = 33;

    // Hexen II protocol.h. Protocol 100 adds separate entity and channel fields.
    pub const SVC_VERSION: i32 = 4;
    pub const SVC_SERVERINFO: i32 = 11;
    pub const SVC_UPDATENAME: i32 = 13;
    pub const SVC_CLIENTDATA: i32 = 15;
    pub const SVC_UPDATECOLORS: i32 = 17;
    pub const SVC_RAINEFFECT: i32 = 21;
    pub const SVC_SETPAUSE: i32 = 24;
    pub const SVC_SIGNONNUM: i32 = 25;
    pub const SVC_PARTICLE2: i32 = 34;
    pub const SVC_MIDI_NAME: i32 = 36;
    pub const SVC_UPDATECLASS: i32 = 37;
    pub const SVC_PARTICLE3: i32 = 38;
    pub const SVC_PARTICLE4: i32 = 39;
    pub const SVC_SET_VIEW_FLAGS: i32 = 40;
    pub const SVC_CLEAR_VIEW_FLAGS: i32 = 41;
    pub const SVC_START_EFFECT: i32 = 42;
    pub const SVC_END_EFFECT: i32 = 43;
    pub const SVC_PLAQUE: i32 = 44;
    pub const SVC_PARTICLE_EXPLOSION: i32 = 45;
    pub const SVC_SET_VIEW_TINT: i32 = 46;
    pub const SVC_REFERENCE: i32 = 47;
    pub const SVC_CLEAR_EDICTS: i32 = 48;
    pub const SVC_UPDATE_INV: i32 = 49;
    pub const SVC_SETANGLE_INTERPOLATE: i32 = 50;
    pub const SVC_UPDATE_KINGOFHILL: i32 = 51;
    pub const SVC_TOGGLE_STATBAR: i32 = 52;
    pub const SVC_SOUND_UPDATE_POS: i32 = 53;
    pub const SVC_MOD_NAME: i32 = 54;
    pub const SVC_SKYBOX: i32 = 55;
    pub const SVC_FOG: i32 = 56;
    pub const SVC_STOPSOUND_LARGE: i32 = 57;
    pub const SVC_SOUND_UPDATE_POS_LARGE: i32 = 58;

    // HexenWorld shared/protocol.h reuses some H2 bytes for different services.
    pub const HW_SVC_SERVERDATA: i32 = 11;
    pub const HW_SVC_SMALLKICK: i32 = 34;
    pub const HW_SVC_BIGKICK: i32 = 35;
    pub const HW_SVC_UPDATEPING: i32 = 36;
    pub const HW_SVC_UPDATEENTERTIME: i32 = 37;
    pub const HW_SVC_UPDATESTATLONG: i32 = 38;
    pub const HW_SVC_MUZZLEFLASH: i32 = 39;
    pub const HW_SVC_UPDATEUSERINFO: i32 = 40;
    pub const HW_SVC_DOWNLOAD: i32 = 41;
    pub const HW_SVC_PLAYERINFO: i32 = 42;
    pub const HW_SVC_NAILS: i32 = 43;
    pub const HW_SVC_CHOKECOUNT: i32 = 44;
    pub const HW_SVC_MODELLIST: i32 = 45;
    pub const HW_SVC_SOUNDLIST: i32 = 46;
    pub const HW_SVC_PACKETENTITIES: i32 = 47;
    pub const HW_SVC_DELTAPACKETENTITIES: i32 = 48;
    pub const HW_SVC_MAXSPEED: i32 = 49;
    pub const HW_SVC_ENTGRAVITY: i32 = 50;
    pub const HW_SVC_PLAQUE: i32 = 51;
    pub const HW_SVC_PARTICLE_EXPLOSION: i32 = 52;
    pub const HW_SVC_SET_VIEW_TINT: i32 = 53;
    pub const HW_SVC_START_EFFECT: i32 = 54;
    pub const HW_SVC_END_EFFECT: i32 = 55;
    pub const HW_SVC_SET_VIEW_FLAGS: i32 = 56;
    pub const HW_SVC_CLEAR_VIEW_FLAGS: i32 = 57;
    pub const HW_SVC_UPDATE_INV: i32 = 58;
    pub const HW_SVC_PARTICLE2: i32 = 59;
    pub const HW_SVC_PARTICLE3: i32 = 60;
    pub const HW_SVC_PARTICLE4: i32 = 61;
    pub const HW_SVC_TURN_EFFECT: i32 = 62;
    pub const HW_SVC_UPDATE_EFFECT: i32 = 63;
    pub const HW_SVC_MULTIEFFECT: i32 = 64;
    pub const HW_SVC_MIDI_NAME: i32 = 65;
    pub const HW_SVC_RAINEFFECT: i32 = 66;
    pub const HW_SVC_PACKMISSILE: i32 = 67;
    pub const HW_SVC_INDEXED_PRINT: i32 = 68;
    pub const HW_SVC_TARGETUPDATE: i32 = 69;
    pub const HW_SVC_NAME_PRINT: i32 = 70;
    pub const HW_SVC_SOUND_UPDATE_POS: i32 = 71;
    pub const HW_SVC_UPDATE_PIV: i32 = 72;
    pub const HW_SVC_PLAYER_SOUND: i32 = 73;
    pub const HW_SVC_UPDATEPCLASS: i32 = 74;
    pub const HW_SVC_UPDATEDMINFO: i32 = 75;
    pub const HW_SVC_UPDATESIEGEINFO: i32 = 76;
    pub const HW_SVC_UPDATESIEGETEAM: i32 = 77;
    pub const HW_SVC_UPDATESIEGELOSSES: i32 = 78;
    pub const HW_SVC_HASKEY: i32 = 79;
    pub const HW_SVC_NONEHASKEY: i32 = 80;
    pub const HW_SVC_ISDOC: i32 = 81;
    pub const HW_SVC_NODOC: i32 = 82;
    pub const HW_SVC_PLAYERSKIPPED: i32 = 83;
}

// HW crossbow and sheepinator start records carry five possible poses.
// The update command encodes eight indices: the VM supports all eight,
// but the client must reject indices outside its five rendered children.
#[allow(dead_code)]
#[forbid(unsafe_code)]
pub(crate) mod volley_wire {
    pub const BOLTS: usize = 5;
    pub const FULL: i32 = BOLTS as i32;
    pub const MASK: i32 = (1 << BOLTS) - 1;

    pub struct Bolt {
        pub index: usize,
        pub remove: bool,
        // On removal the same bit requests immediate expiry instead.
        pub turn: bool,
    }

    pub fn bolt(cmd: i32) -> Bolt {
        Bolt {
            index: ((cmd >> 4) & 7) as usize,
            remove: cmd & 1 != 0,
            turn: cmd & 128 != 0,
        }
    }
}

// SV_StartParticle through SV_StartParticle4. Only the first opcode is
// common. Hexen II's admission margins are not encoded packet lengths.
#[allow(dead_code)]
#[forbid(unsafe_code)]
pub(crate) mod particle_wire {
    use super::svc_ops::*;

    #[derive(Clone, Copy, PartialEq)]
    pub enum Particle {
        Direction,
        Bounds,
        Box,
        Radius,
    }

    pub struct Layout {
        pub h2: i32,
        pub hw: i32,
        pub h2_room: i32,
    }

    impl Particle {
        pub fn layout(self) -> Layout {
            match self {
                Self::Direction => Layout { h2: SVC_PARTICLE, hw: SVC_PARTICLE, h2_room: 16 },
                Self::Bounds => Layout { h2: SVC_PARTICLE2, hw: HW_SVC_PARTICLE2, h2_room: 36 },
                Self::Box => Layout { h2: SVC_PARTICLE3, hw: HW_SVC_PARTICLE3, h2_room: 15 },
                Self::Radius => Layout { h2: SVC_PARTICLE4, hw: HW_SVC_PARTICLE4, h2_room: 13 },
            }
        }

        pub fn from_opcode(opcode: i32, hw: bool) -> Option<Self> {
            [Self::Direction, Self::Bounds, Self::Box, Self::Radius].into_iter().find(|kind| {
                let layout = kind.layout();
                opcode == if hw { layout.hw } else { layout.h2 }
            })
        }
    }

    const DIRECTION_UNITS: f32 = 16.0;

    // Convert before clamping: the target C cast can return INT_MIN even
    // for a positive component outside the range of int.
    #[cfg(any(feature = "sv_main_sound", feature = "sv_multicast_hw"))]
    pub fn encode_direction(component: f32) -> i32 {
        crate::c_cast::cvt_c(component * DIRECTION_UNITS).clamp(-128, 127)
    }

    pub fn decode_direction(signed: i32) -> f32 {
        signed as f32 / DIRECTION_UNITS
    }
}

// Hexen II svc_clientdata (engine/hexen2/protocol.h). HexenWorld sends
// playerinfo, kicks and stat updates instead of this short mask.
#[allow(dead_code)]
pub(crate) mod clientdata_bits {
    pub const SU_VIEWHEIGHT: i32 = 1 << 0;
    pub const SU_IDEALPITCH: i32 = 1 << 1;
    pub const SU_PUNCH1: i32 = 1 << 2;
    pub const SU_PUNCH2: i32 = 1 << 3;
    pub const SU_PUNCH3: i32 = 1 << 4;
    pub const SU_VELOCITY1: i32 = 1 << 5;
    pub const SU_VELOCITY2: i32 = 1 << 6;
    pub const SU_VELOCITY3: i32 = 1 << 7;
    pub const SU_IDEALROLL: i32 = 1 << 8;
    // Ground and water carry no payload. Only the reader uses SU_INWATER.
    pub const SU_ONGROUND: i32 = 1 << 10;
    pub const SU_INWATER: i32 = 1 << 11;
    pub const SU_WEAPONFRAME: i32 = 1 << 12;
    pub const SU_ARMOR: i32 = 1 << 13;
    pub const SU_WEAPON: i32 = 1 << 14;

    // The payload interleaves punch and velocity, unlike the mask.
    pub const MOTION_BITS: [(i32, i32); 3] = [
        (SU_PUNCH1, SU_VELOCITY1), (SU_PUNCH2, SU_VELOCITY2), (SU_PUNCH3, SU_VELOCITY3),
    ];
    pub const VELOCITY_SCALE: i32 = 16;
}

// ex_item_t and ex_inventory_page_t are shared by the client and server.
#[allow(dead_code)]
#[forbid(unsafe_code)]
pub(crate) mod inventory_h2 {
    pub const INVENTORY_SLOTS: usize = u32::BITS as usize;
    pub const INVENTORY_PAGES: i32 = 8;
    pub const MAX_ITEMS: usize = INVENTORY_SLOTS * INVENTORY_PAGES as usize;

    #[repr(C)]
    pub struct InventoryPage {
        pub id: i32,
        pub client_id: i32,
        pub changed_items: i32,
        pub new_items: i32,
        pub item_id: [i32; INVENTORY_SLOTS],
        pub item_cnt: [i32; INVENTORY_SLOTS],
        inv_order: [i32; INVENTORY_SLOTS],
        item_gettime: [f32; INVENTORY_SLOTS],
        pub next: *mut InventoryPage,
    }

    pub type InventoryPool = [InventoryPage; INVENTORY_PAGES as usize];

    #[repr(C)]
    pub struct Item {
        pub id: i32,
        pub icon: crate::QPath,
    }

    // Artifact IDs are one-based; the initial icon paths start at zero.
    pub fn default_artifacts() -> impl Iterator<Item = (i32, i32)> {
        (0..super::inventory_bits::ARTIFACT_COUNT).map(|index| (index, index + 1))
    }

    // %02d counts the sign toward its minimum width.
    pub fn fmt_02d(buf: &mut [u8], value: i32) -> usize {
        let mut digits = [b'0'; 11];
        let start = crate::prepend_decimal(&mut digits, value).min(digits.len() - 2);
        let len = digits.len() - start;
        buf[..len].copy_from_slice(&digits[start..]);
        len
    }

    pub fn default_icon(buf: &mut [u8; 24], number: i32) -> &[u8] {
        const PREFIX: &[u8] = b"gfx/arti";
        const SUFFIX: &[u8] = b".lmp\0";
        buf[..PREFIX.len()].copy_from_slice(PREFIX);
        let end = PREFIX.len() + fmt_02d(&mut buf[PREFIX.len()..], number);
        buf[end..end + SUFFIX.len()].copy_from_slice(SUFFIX);
        &buf[..end + SUFFIX.len()]
    }

    // Slot 31 is the sign bit of both C change masks.
    pub fn slot_bit(slot: usize) -> i32 {
        (1u32 << slot) as i32
    }
}

// svc_update_inv (engine/h2shared/inventory_delta.h and each protocol.h).
#[allow(dead_code)]
pub(crate) mod inventory_bits {
    pub const SC1_HEALTH: i32 = 1 << 0;
    pub const SC1_LEVEL: i32 = 1 << 1;
    pub const SC1_INTELLIGENCE: i32 = 1 << 2;
    pub const SC1_WISDOM: i32 = 1 << 3;
    pub const SC1_STRENGTH: i32 = 1 << 4;
    pub const SC1_DEXTERITY: i32 = 1 << 5;
    // Bit 6 sends a weapon byte in H2, but only signals a movement lock in HW.
    pub const SC1_WEAPON: i32 = 1 << 6;
    pub const SC1_TELEPORT_TIME: i32 = 1 << 6;
    pub const SC1_BLUEMANA: i32 = 1 << 7;
    pub const SC1_GREENMANA: i32 = 1 << 8;
    pub const SC1_EXPERIENCE: i32 = 1 << 9;
    pub const SC1_CNT_TORCH: i32 = 1 << 10;
    pub const SC1_CNT_H_BOOST: i32 = 1 << 11;
    pub const SC1_CNT_SH_BOOST: i32 = 1 << 12;
    pub const SC1_CNT_MANA_BOOST: i32 = 1 << 13;
    pub const SC1_CNT_TELEPORT: i32 = 1 << 14;
    pub const SC1_CNT_TOME: i32 = 1 << 15;
    pub const SC1_CNT_SUMMON: i32 = 1 << 16;
    pub const SC1_CNT_INVISIBILITY: i32 = 1 << 17;
    pub const SC1_CNT_GLYPH: i32 = 1 << 18;
    pub const SC1_CNT_HASTE: i32 = 1 << 19;
    pub const SC1_CNT_BLAST: i32 = 1 << 20;
    pub const SC1_CNT_POLYMORPH: i32 = 1 << 21;
    pub const SC1_CNT_FLIGHT: i32 = 1 << 22;
    pub const SC1_CNT_CUBEOFFORCE: i32 = 1 << 23;
    pub const SC1_CNT_INVINCIBILITY: i32 = 1 << 24;
    pub const SC1_ARTIFACT_ACTIVE: i32 = 1 << 25;
    pub const SC1_ARTIFACT_LOW: i32 = 1 << 26;
    pub const SC1_MOVETYPE: i32 = 1 << 27;
    pub const SC1_CAMERAMODE: i32 = 1 << 28;
    pub const SC1_HASTED: i32 = 1 << 29;
    pub const SC1_INVENTORY: i32 = 1 << 30;
    pub const SC1_RINGS_ACTIVE: i32 = 1 << 31;

    pub const SC2_RINGS_LOW: i32 = 1 << 0;
    pub const SC2_AMULET: i32 = 1 << 1;
    pub const SC2_BRACER: i32 = 1 << 2;
    pub const SC2_BREASTPLATE: i32 = 1 << 3;
    pub const SC2_HELMET: i32 = 1 << 4;
    pub const SC2_FLIGHT_T: i32 = 1 << 5;
    pub const SC2_WATER_T: i32 = 1 << 6;
    pub const SC2_TURNING_T: i32 = 1 << 7;
    pub const SC2_REGEN_T: i32 = 1 << 8;
    // Only H2 sends these timers, even when HW sets every bit.
    pub const SC2_HASTE_T: i32 = 1 << 9;
    pub const SC2_TOME_T: i32 = 1 << 10;
    pub const SC2_PUZZLE1: i32 = 1 << 11;
    pub const SC2_PUZZLE2: i32 = 1 << 12;
    pub const SC2_PUZZLE3: i32 = 1 << 13;
    pub const SC2_PUZZLE4: i32 = 1 << 14;
    pub const SC2_PUZZLE5: i32 = 1 << 15;
    pub const SC2_PUZZLE6: i32 = 1 << 16;
    pub const SC2_PUZZLE7: i32 = 1 << 17;
    pub const SC2_PUZZLE8: i32 = 1 << 18;
    pub const SC2_MAXHEALTH: i32 = 1 << 19;
    pub const SC2_MAXMANA: i32 = 1 << 20;
    pub const SC2_FLAGS: i32 = 1 << 21;
    // Objectives follow the common fields in H2 after Raven 1.11.
    pub const SC2_OBJ: i32 = 1 << 22;
    pub const SC2_OBJ2: i32 = 1 << 23;

    // The two SC masks share one header byte. Extended H2 pages use
    // the same low nibble and the next bit for chain continuation.
    pub const MASK_BYTES: usize = core::mem::size_of::<i32>();
    pub const PAGE_MORE: i32 = 1 << MASK_BYTES;
    pub const ITEM_HAS_ID: i32 = 1 << 7;
    pub const ITEM_COUNT_MASK: i32 = ITEM_HAS_ID - 1;

    pub fn mask_slots(header: i32) -> impl Iterator<Item = usize> {
        (0..MASK_BYTES).filter(move |&i| header & (1 << i) != 0)
    }

    // Transmit only changed slots, lowest first, including the sign bit.
    pub fn changed_slots(mask: i32) -> impl Iterator<Item = usize> {
        let mut bits = mask as u32;
        core::iter::from_fn(move || {
            if bits == 0 { return None; }
            let slot = bits.trailing_zeros() as usize;
            bits &= bits - 1;
            Some(slot)
        })
    }

    // H2 redraws the status bar for stats through the counts, or armor.
    pub const SC1_STAT_BAR: i32 = SC1_ARTIFACT_ACTIVE - 1;
    pub const SC2_STAT_BAR: i32 = SC2_AMULET | SC2_BRACER | SC2_BREASTPLATE | SC2_HELMET;
    pub const SC1_INV: i32 = SC1_STAT_BAR & !(SC1_CNT_TORCH - 1);

    // The client QC slots follow bit order up to the separately stored puzzles.
    pub const fn sc_index(bit: i32) -> usize {
        bit.trailing_zeros() as usize
    }

    // SC1 count slots 10..=24 correspond to extended inventory IDs 1..=15.
    pub const fn artifact_id(slot: usize) -> i32 {
        (slot + 1 - sc_index(SC1_CNT_TORCH)) as i32
    }

    pub const ARTIFACT_COUNT: i32 = artifact_id(sc_index(SC1_CNT_INVINCIBILITY));
}

// engine/h2shared/entity_alpha.h and the two server protocol headers.
#[allow(dead_code)]
pub(crate) mod entity_update {
    // Only the negotiated Hexenwail protocols share the alpha flag.
    pub const BIT20: i32 = 1 << 20;
    pub const U_ALPHA: i32 = BIT20;

    pub struct PoseBits([(i32, i32); 3]);

    pub enum PoseField {
        Origin(usize),
        Angle(usize),
    }

    impl PoseBits {
        #[inline]
        pub fn changes(
            &self, old_origin: &crate::Vec3, old_angles: &crate::Vec3,
            origin: &crate::Vec3, angles: &crate::Vec3,
        ) -> i32 {
            let mut bits = 0;
            for (i, &(pos, rot)) in self.0.iter().enumerate() {
                // C subtracts as floats, then compares with unsuffixed double literals.
                let miss = origin[i] - old_origin[i];
                if (miss as f64) < -0.1 || (miss as f64) > 0.1 {
                    bits |= pos;
                }
                if angles[i] != old_angles[i] {
                    bits |= rot;
                }
            }
            bits
        }

        // Visit only transmitted fields, interleaved by axis. Pass indices,
        // not values: a server buffer callback may change the next component.
        #[inline]
        pub fn visit(&self, bits: i32, mut field: impl FnMut(PoseField)) {
            for (i, &(pos, rot)) in self.0.iter().enumerate() {
                if bits & pos != 0 { field(PoseField::Origin(i)); }
                if bits & rot != 0 { field(PoseField::Angle(i)); }
            }
        }
    }

    // The first extension carries the continuation bit for the high byte.
    // HW tests all nine bits reserved for the ID, but transmits only eight.
    pub struct Extensions {
        first: i32,
        shift: u32,
        mask: i32,
        second: i32,
    }

    impl Extensions {
        pub fn mark(&self, mut bits: i32) -> i32 {
            if bits & 0xff0000 != 0 { bits |= self.second; }
            if bits & self.mask != 0 { bits |= self.first; }
            bits
        }

        fn slots(&self) -> [(i32, u32); 2] {
            [(self.first, self.shift), (self.second, 16)]
        }

        // Test each flag only after merging the preceding byte. None stops
        // at the missing byte, leaving all earlier flags in the packet.
        pub fn read(&self, bits: &mut i32, mut byte: impl FnMut() -> Option<i32>) -> bool {
            for (flag, shift) in self.slots() {
                if *bits & flag != 0 {
                    let Some(value) = byte() else { return false; };
                    *bits |= value << shift;
                }
            }
            true
        }

        // H2 passes the entire shifted int to MSG_WriteByte. Only HW masks it.
        pub fn values(&self, bits: i32) -> impl Iterator<Item = i32> {
            self.slots().into_iter().filter_map(move |(flag, shift)| {
                (bits & flag != 0).then(|| bits >> shift)
            })
        }
    }

    // H2 fast updates. HW packetentities use a different header and masks.
    pub mod h2 {
        pub const U_MOREBITS: i32 = 1 << 0;
        pub const U_ORIGIN1: i32 = 1 << 1;
        pub const U_ORIGIN2: i32 = 1 << 2;
        pub const U_ORIGIN3: i32 = 1 << 3;
        pub const U_ANGLE2: i32 = 1 << 4;
        pub const U_NOLERP: i32 = 1 << 5;
        pub const U_FRAME: i32 = 1 << 6;
        pub const U_SIGNAL: i32 = 1 << 7;
        pub const U_ANGLE1: i32 = 1 << 8;
        pub const U_ANGLE3: i32 = 1 << 9;
        pub const U_MODEL: i32 = 1 << 10;
        pub const U_CLEAR_ENT: i32 = 1 << 11;
        pub const U_LONGENTITY: i32 = 1 << 14;
        pub const U_MOREBITS2: i32 = 1 << 15;
        pub const U_SKIN: i32 = 1 << 16;
        pub const U_EFFECTS: i32 = 1 << 17;
        pub const U_SCALE: i32 = 1 << 18;
        pub const U_COLORMAP: i32 = 1 << 19;
        // jsHexen2 sends a deadline before scale, not alpha after it.
        pub const U_LERPFINISH: i32 = super::BIT20;

        #[forbid(unsafe_code)]
        pub mod lerp_finish {
            const TICKS_PER_SECOND: f32 = u8::MAX as f32;

            // Test the full think interval in QC float precision. The usual
            // 100 ms cadence rounds to 25 or 26 ticks and needs no deadline.
            pub fn send_interval(thinktime: f32, next: f32, changed: bool) -> bool {
                let ticks = (next - thinktime) * TICKS_PER_SECOND;
                changed && next > 0.0 && (0.0..TICKS_PER_SECOND + 0.5).contains(&ticks)
                    && !(24.5..26.5).contains(&ticks)
            }

            // The packet clock is double precision. Round only the remaining
            // time, saturating expired or rescheduled thinks at the byte limits.
            pub fn encode(now: f64, next: f32) -> u8 {
                ((next as f64 - now) * TICKS_PER_SECOND as f64 + 0.5) as u8
            }

            // MSG_ReadByte returns -1 on truncation, not 255.
            pub fn decode(msgtime: f64, byte: i32) -> f64 {
                msgtime + byte as f64 / TICKS_PER_SECOND as f64
            }
        }

        pub const EXTENSIONS: super::Extensions = super::Extensions {
            first: U_MOREBITS, shift: 8, mask: 0xff00, second: U_MOREBITS2,
        };

        pub const POSE_BITS: super::PoseBits = super::PoseBits([
            (U_ORIGIN1, U_ANGLE1), (U_ORIGIN2, U_ANGLE2), (U_ORIGIN3, U_ANGLE3),
        ]);
    }

    // HW uses the low nine bits of the first short for the entity number.
    // Extension bytes carry the low and high flag groups, not more ID bits.
    pub mod hw {
        pub const ENTITY_MASK: i32 = (1 << 9) - 1;
        pub const U_ORIGIN1: i32 = 1 << 9;
        pub const U_ORIGIN2: i32 = 1 << 10;
        pub const U_ORIGIN3: i32 = 1 << 11;
        pub const U_ANGLE2: i32 = 1 << 12;
        pub const U_FRAME: i32 = 1 << 13;
        pub const U_REMOVE: i32 = 1 << 14;
        pub const U_MOREBITS: i32 = 1 << 15;
        pub const U_ANGLE1: i32 = 1 << 0;
        pub const U_ANGLE3: i32 = 1 << 1;
        pub const U_SCALE: i32 = 1 << 2;
        pub const U_COLORMAP: i32 = 1 << 3;
        pub const U_SKIN: i32 = 1 << 4;
        pub const U_EFFECTS: i32 = 1 << 5;
        pub const U_MODEL16: i32 = 1 << 6;
        pub const U_MOREBITS2: i32 = 1 << 7;
        pub const U_MODEL: i32 = 1 << 16;
        pub const U_SOUND: i32 = 1 << 17;
        pub const U_DRAWFLAGS: i32 = 1 << 18;
        pub const U_ABSLIGHT: i32 = 1 << 19;

        pub const EXTENSIONS: super::Extensions = super::Extensions {
            first: U_MOREBITS, shift: 0, mask: ENTITY_MASK, second: U_MOREBITS2,
        };

        pub const POSE_BITS: super::PoseBits = super::PoseBits([
            (U_ORIGIN1, U_ANGLE1), (U_ORIGIN2, U_ANGLE2), (U_ORIGIN3, U_ANGLE3),
        ]);

        // Playerinfo is a separate 16-bit record, not an entity delta.
        pub const PF_MSEC: i32 = 1 << 0;
        pub const PF_COMMAND: i32 = 1 << 1;
        pub const PF_VELOCITY1: i32 = 1 << 2;
        pub const PF_VELOCITY2: i32 = 1 << 3;
        pub const PF_VELOCITY3: i32 = 1 << 4;
        pub const PF_MODEL: i32 = 1 << 5;
        pub const PF_SKINNUM: i32 = 1 << 6;
        pub const PF_EFFECTS: i32 = 1 << 7;
        pub const PF_WEAPONFRAME: i32 = 1 << 8;
        pub const PF_DEAD: i32 = 1 << 9;
        pub const PF_CROUCH: i32 = 1 << 10;
        pub const PF_EFFECTS2: i32 = 1 << 11;
        pub const PF_DRAWFLAGS: i32 = 1 << 12;
        pub const PF_SCALE: i32 = 1 << 13;
        pub const PF_ABSLIGHT: i32 = 1 << 14;
        pub const PF_SOUND: i32 = 1 << 15;

        #[forbid(unsafe_code)]
        pub mod playerinfo {
            use super::{PF_EFFECTS, PF_EFFECTS2, PF_VELOCITY1, PF_VELOCITY2, PF_VELOCITY3};
            use core::ffi::c_long;

            const VELOCITY: [i32; 3] = [PF_VELOCITY1, PF_VELOCITY2, PF_VELOCITY3];

            pub fn velocity_flags(velocity: &crate::Vec3) -> i32 {
                let mut flags = 0;
                for (i, bit) in VELOCITY.into_iter().enumerate() {
                    if velocity[i] != 0.0 { flags |= bit; }
                }
                flags
            }

            // Only the flags are frozen. The server loads each component
            // at its wire position, after any earlier buffer callbacks.
            pub fn velocity_axes(flags: i32) -> impl Iterator<Item = usize> {
                (0..VELOCITY.len()).filter(move |&i| flags & VELOCITY[i] != 0)
            }

            // Independently optional bytes, low first even though the flags
            // are not adjacent. Only mask on output: a failed read is -1.
            const EFFECTS: [(i32, u32); 2] = [(PF_EFFECTS, 0), (PF_EFFECTS2, 8)];

            pub fn effect_byte(effects: c_long, shift: u32) -> i32 {
                ((effects >> shift) & 0xff) as i32
            }

            pub fn effect_flags(effects: c_long) -> i32 {
                let mut flags = 0;
                for (bit, shift) in EFFECTS {
                    if effect_byte(effects, shift) != 0 { flags |= bit; }
                }
                flags
            }

            pub fn effect_shifts(flags: i32) -> impl Iterator<Item = u32> {
                EFFECTS.into_iter().filter_map(move |(bit, shift)| (flags & bit != 0).then_some(shift))
            }
        }

        // sv_ents.c MAX_MISSILES is per server list (missile, raven, raven2).
        // The client has one missile pool and one pool for both raven groups.
        pub const MAX_PACKED_PROJECTILES: usize = 32;

        // svc_packmissile: three 12-bit axes and a kind nibble. svc_nails
        // replaces the kind with pitch and appends the yaw/frame byte.
        pub type PackedXyz = [u8; 5];
        pub type PackedRaven = [u8; 6];
        pub const MISSILE_ICE_MACE: i32 = 1;
        pub const MISSILE_MAGIC: i32 = 2;

        #[forbid(unsafe_code)]
        pub mod projectile {
            use super::{PackedRaven, PackedXyz};
            use crate::Vec3;
            #[cfg(feature = "sv_ents_hw")]
            use crate::c_cast::cvt_c;

            const AXIS_BITS: u32 = 12;
            const BIAS: i32 = 1 << AXIS_BITS;
            const UNIT_SHIFT: u32 = 1;
            const NIBBLE: u32 = AXIS_BITS - 8;

            // C narrows only the completed bytes. Out-of-range X can spill
            // into Y, and Z into the missile kind or raven pitch.
            #[cfg(feature = "sv_ents_hw")]
            pub fn pack_xyz(origin: &Vec3, top: i32) -> PackedXyz {
                let [x, y, z] = origin.map(|v| cvt_c(v + BIAS as f32) >> UNIT_SHIFT);
                [
                    x as u8,
                    ((x >> 8) | (y << NIBBLE)) as u8,
                    (y >> NIBBLE) as u8,
                    z as u8,
                    ((z >> 8) | (top << NIBBLE)) as u8,
                ]
            }

            pub fn unpack_xyz([a, b, c, d, e]: PackedXyz) -> (Vec3, i32) {
                let xy = i32::from_le_bytes([a, b, c, 0]);
                let z = i32::from(u16::from_le_bytes([d, e]));
                let origin = [xy, xy >> AXIS_BITS, z].map(|v| {
                    (((v & (BIAS - 1)) << UNIT_SHIFT) - BIAS) as f32
                });
                (origin, i32::from(e >> NIBBLE))
            }

            const PITCH_STEPS: i32 = 1 << NIBBLE;
            const FRAME_SHIFT: u32 = 5;

            // Only the first raven group shares its yaw byte with a frame.
            fn yaw_steps(framed: bool) -> i32 {
                if framed { 1 << FRAME_SHIFT } else { 256 }
            }

            #[cfg(feature = "sv_ents_hw")]
            pub fn pack_raven(origin: &Vec3, angles: &Vec3, frame: Option<f32>) -> PackedRaven {
                // Multiply then divide in f32: a precomputed reciprocal
                // changes the truncation at some step boundaries.
                let pitch = cvt_c(PITCH_STEPS as f32 * angles[0] / 360.0) & (PITCH_STEPS - 1);
                let steps = yaw_steps(frame.is_some());
                let yaw = cvt_c(steps as f32 * angles[1] / 360.0) & (steps - 1);
                let frame = frame.map_or(0, |frame| cvt_c(frame) & 7);
                let [a, b, c, d, e] = pack_xyz(origin, pitch);
                [a, b, c, d, e, (yaw | (frame << FRAME_SHIFT)) as u8]
            }

            pub fn unpack_raven([a, b, c, d, e, last]: PackedRaven, framed: bool) -> (Vec3, Vec3, i32) {
                let (origin, pitch) = unpack_xyz([a, b, c, d, e]);
                let steps = yaw_steps(framed);
                let yaw = i32::from(last) & (steps - 1);
                let frame = if framed { i32::from(last >> FRAME_SHIFT) } else { 0 };
                let angles = [
                    pitch as f32 * (360.0 / PITCH_STEPS as f32),
                    yaw as f32 * (360.0 / steps as f32),
                    0.0,
                ];
                (origin, angles, frame)
            }
        }
    }
}

// entity_t.lerpflags (LERP_* in engine/hexen2/render.h), not wire bits.
// The C renderer owns RESETANIM2 and MUZZLE across client updates.
#[allow(dead_code)]
pub(crate) mod lerp_flags {
    pub const MOVESTEP: i32 = 1 << 0;
    pub const RESETMOVE: i32 = 1 << 1;
    pub const RESETANIM: i32 = 1 << 2;
    pub const RESETANIM2: i32 = 1 << 3;
    pub const FINISH: i32 = 1 << 4;
    pub const MUZZLE: i32 = 1 << 5;
    pub const FLASH_HELD: i32 = 1 << 6;
}

// PVS and PHS rows use the low bit first. Linked edicts already
// store bit indices; BSP queries still count the solid leaf at zero.
#[allow(dead_code)]
#[forbid(unsafe_code)]
pub(crate) mod pvs {
    // Packed BSP rows include the final partial byte, but no solid-leaf bit.
    pub const fn row_bytes(leaves: usize) -> usize {
        leaves.div_ceil(8)
    }

    // Only HW's precomputed PVS/PHS tables pad each row to a 32-bit word.
    // The fat PVS uses a different padding rule.
    pub const fn hw_row_stride(leaves: usize) -> usize {
        super::align_up(row_bytes(leaves), 4)
    }

    #[inline]
    pub fn test(bit: isize, read: impl FnOnce(isize) -> u8) -> bool {
        read(bit >> 3) & (1 << (bit & 7)) != 0
    }

    // No row access for a missing, solid or out-of-range leaf. Checkclient
    // hides it, whereas multicast still delivers to that listener.
    #[inline]
    pub fn leaf(leaf: Option<usize>, count: usize, read: impl FnOnce(isize) -> u8) -> Option<bool> {
        let bit = leaf?.checked_sub(1)?;
        (bit < count).then(|| test(bit as isize, read))
    }
}

// Shared H2 and HW values from common/bspfile.h and h2shared/{model,server_defs,world}.h.
#[allow(dead_code)]
pub(crate) mod world_consts {
    pub const CONTENTS_SOLID: i32 = -2;
    pub const CONTENTS_EMPTY: i32 = -1;
    pub const CONTENTS_WATER: i32 = -3;
    pub const CONTENTS_SLIME: i32 = -4;
    pub const CONTENTS_LAVA: i32 = -5;

    // QuakeC stores the solid selector as a float on both protocols.
    pub const SOLID_NOT: f32 = 0.0;
    pub const SOLID_TRIGGER: f32 = 1.0;
    pub const SOLID_BBOX: f32 = 2.0;
    pub const SOLID_SLIDEBOX: f32 = 3.0;
    pub const SOLID_BSP: f32 = 4.0;
    pub const SOLID_PHASE: f32 = 5.0;

    pub const FL_FLY: i32 = 1;
    pub const FL_SWIM: i32 = 2;
    pub const FL_CLIENT: i32 = 8;
    pub const FL_MONSTER: i32 = 32;
    pub const FL_GODMODE: i32 = 64;
    pub const FL_NOTARGET: i32 = 128;
    pub const FL_ITEM: i32 = 256;
    pub const FL_ONGROUND: i32 = 512;
    pub const FL2_CROUCHED: i32 = 4096;
    pub const HULL_CROUCH: i32 = 4;
    pub const EF_MUZZLEFLASH: i32 = 2;
    pub const EF_NODRAW: i32 = 0x80;
    pub const FL_PARTIALGROUND: i32 = 1024;
    pub const FL_WATERJUMP: i32 = 2048;
    pub const FL_MOVECHAIN_ANGLE: i32 = 32768;
    pub const FL_CLASS_DEPENDENT: i32 = 1 << 21;

    pub const MOVE_NORMAL: i32 = 0;
    pub const MOVE_NOMONSTERS: i32 = 1;
    pub const MOVE_MISSILE: i32 = 2;
    pub const MOVE_WATER: i32 = 3;
    pub const MOVE_PHASE: i32 = 4;
}

#[allow(dead_code)]
pub(crate) const fn align_up(x: usize, align: usize) -> usize {
    (x + align - 1) & !(align - 1)
}

#[allow(dead_code)]
#[inline(always)]
pub(crate) fn ptr_at<T>(base: *mut u8, offset: usize) -> *mut T {
    base.wrapping_add(offset).cast::<T>()
}

/// Native client_t::edict offset. The target adapter supplies a size_t,
/// not a cached pointer: callbacks can replace the slot's current edict.
#[repr(transparent)]
#[derive(Clone, Copy)]
pub struct ClientEdictOffset(usize);

#[allow(dead_code)]
impl ClientEdictOffset {
    /// # Safety
    /// On the server thread, supply a live client of the matching layout
    /// with an initialized edict field. Reload after client changes.
    #[inline(always)]
    pub(crate) unsafe fn read(self, client: *const u8) -> *mut u8 {
        // SAFETY: the target offset locates the aligned pointer in this slot.
        unsafe { *client.add(self.0).cast::<*mut u8>() }
    }

    /// # Safety
    /// Own the matching client slot and install its server-owned edict.
    #[inline(always)]
    pub(crate) unsafe fn write(self, client: *mut u8, edict: *mut u8) {
        // SAFETY: the slot has one writable pointer at this target offset.
        unsafe { *ptr_at(client, self.0) = edict };
    }
}

/// Transfer the whole spawn block between client_t and the VM. These are
/// raw words despite the float ABI: gamecode can store a string_t in parm3.
///
/// # Safety
/// Supply disjoint, aligned blocks of NUM_SPAWN_PARMS floats, readable at
/// `src` and writable at `dst`. Resolve both after the last VM callback.
#[allow(dead_code)]
#[inline(always)]
pub(crate) unsafe fn copy_spawn_parms(src: *const f32, dst: *mut f32) {
    // SAFETY: the caller supplies both complete blocks for this transfer.
    unsafe { src.copy_to_nonoverlapping(dst, shared_consts::NUM_SPAWN_PARMS) };
}

/// # Safety
/// The supplied target offset must select a live, initialized C int.
#[allow(dead_code)]
#[inline(always)]
pub(crate) unsafe fn int_at(base: *const u8, offset: usize) -> core::ffi::c_int {
    // SAFETY: the caller supplies the matching layout and aligned field.
    unsafe { *base.add(offset).cast() }
}

/// Address a zero-based HexenWorld slot using the host's client_t stride.
/// This neither borrows a client nor checks that the index is in range.
#[allow(dead_code)]
#[inline(always)]
pub(crate) fn hw_client_at(clients: *mut u8, client_size: usize, index: usize) -> *mut u8 {
    ptr_at(clients, index.wrapping_mul(client_size))
}

/// Walk the fixed HW client array in slot order. Only addresses are fixed:
/// read each slot's state after the preceding slot's callbacks.
#[allow(dead_code)]
pub(crate) fn hw_client_slots(clients: *mut u8, client_size: usize) -> impl Iterator<Item = *mut u8> {
    (0..shared_consts::HW_MAX_CLIENTS).map(move |i| hw_client_at(clients, client_size, i))
}

/// HW frame history wraps by the low sequence bits, including for signed
/// sequence values. The caller handles any sentinel before indexing.
#[allow(dead_code)]
#[inline(always)]
pub(crate) fn hw_frame_offset(sequence: i32, stride: usize) -> usize {
    (sequence as usize & (shared_consts::HW_UPDATE_BACKUP - 1)) * stride
}

#[allow(dead_code)]
#[inline(always)]
pub(crate) fn edict_offset(base: *mut u8, edict: *mut u8) -> core::ffi::c_int {
    (edict as isize).wrapping_sub(base as isize) as core::ffi::c_int
}

// Shared engine limits and flags across H2 and HW modules.
#[allow(dead_code)]
pub(crate) mod shared_consts {
    pub const Z_MAINZONE: core::ffi::c_int = 1 << 0;
    pub const OFS_RETURN: usize = 1;
    pub const OFS_PARM0: usize = 4;
    pub const NUM_SPAWN_PARMS: usize = 16;
    // game_defs.h: player name storage including NUL, not the player count.
    pub const MAX_SCOREBOARDNAME: usize = 32;
    pub const H2_MAX_EDICTS: i32 = 32000;
    pub const H2_MAX_CLIENTS: usize = 16;
    pub const HW_MAX_EDICTS: usize = 768;
    pub const HW_MAX_CLIENTS: usize = 32;
    pub const HW_FLOOD_HISTORY: i32 = 10;
    pub const HW_UPDATE_BACKUP: usize = 64;
    pub const HW_MAX_PLAYER_CLASS: usize = 6;
    // The integrated HW client uses the H2 precache storage, not the
    // smaller HW server tables.
    pub const H2_MAX_MODELS: usize = 2048;
    pub const H2_MAX_SOUNDS: usize = 1024;
    pub const H2_MAX_CLIENT_STATES: usize = 8192;
    pub const HW_MAX_MODELS: usize = 512;
    pub const HW_MAX_SOUNDS: usize = 256;
    // H2 and HW both transmit effect indices as a full byte (effect_ids.h).
    pub const MAX_EFFECTS: usize = u8::MAX as usize + 1;
    pub const EFFECT_WORDS: usize = MAX_EFFECTS.div_ceil(u32::BITS as usize);
    // The integrated client uses H2 light pools even on HW connections.
    pub const MAX_DLIGHTS: usize = 128;
    pub const H2_MAX_LIGHTSTYLES: usize = 256;
    pub const HW_MAX_LIGHTSTYLES: usize = 64;
    // jsHexen2 limits the H2 wire prefix, not the map or native save layout.
    pub const JS_MAX_LIGHTSTYLES: usize = 64;
    pub const HW_MAX_DATAGRAM: i32 = 1400;
    pub const HW_MAX_INFO_STRING: usize = 196;
    pub const HW_MAX_SERVERINFO_STRING: usize = 512;
    pub const PTR_SIZE: usize = core::mem::size_of::<*mut core::ffi::c_void>();
    pub const PTR_ALIGN: usize = core::mem::align_of::<*mut core::ffi::c_void>();
    pub const MAX_QPATH: usize = 64;
    pub const WIN_MAX_PATH: usize = 260;

    /// `MAX_OSPATH` from common/q_stdinc.h, which is the C library's PATH_MAX:
    /// 4096 on glibc and emscripten's musl, 260 on mingw-w64, 1024 on Apple
    /// and the BSDs. The Win32 replay also targets the Windows ABI.
    #[cfg(any(windows, feature = "sys_win"))]
    pub const PATH_MAX: usize = WIN_MAX_PATH;
    #[cfg(all(not(feature = "sys_win"), any(target_vendor = "apple", target_os = "freebsd",
              target_os = "netbsd", target_os = "openbsd", target_os = "dragonfly")))]
    pub const PATH_MAX: usize = 1024;
    #[cfg(not(any(windows, feature = "sys_win", target_vendor = "apple", target_os = "freebsd", target_os = "netbsd",
                  target_os = "openbsd", target_os = "dragonfly")))]
    pub const PATH_MAX: usize = 4096;
    pub const HWNET_MAX_MSGLEN: usize = 7500;
    pub const NET_MAXMESSAGE: usize = 32768;
    pub const PITCH: usize = 0;
    pub const YAW: usize = 1;
    pub const ROLL: usize = 2;
    pub const DIST_EPSILON: f64 = 0.03125;
    pub const MAX_MAP_LEAFS: usize = 65535;
    pub const HW_MAX_SIGNON_BUFFERS: i32 = 8;
    pub const MAX_STATICS: i32 = 2048;
    // client.h, checked by the cl_storage pool assertions in cl_entities.h.
    pub const MAX_VISEDICTS: usize = 16384;
    pub const MAX_CL_STATS: usize = 32;
    pub const STAT_WEAPON: usize = 2;
    // game_defs.h: entity draw flags shared by the clients and renderer.
    pub const MLS_ABSLIGHT: i32 = 7;
    pub const SCALE_TYPE_XYONLY: i32 = 8;
    pub const DRF_TRANSLUCENT: i32 = 128;
    pub const MAX_FILES_IN_PACK: usize = 2048;
    // cmd.h: cmd_source_t travels as an int across the ABI.
    pub const SRC_CLIENT: core::ffi::c_int = 0;
    pub const SRC_COMMAND: core::ffi::c_int = 1;
    pub const MAX_MATCHES: core::ffi::c_int = 128;
    pub const PAK_PATH_LENGTH: usize = 56;
    pub const GAME_REGISTERED: u32 = 1 << 4;
    pub const GAME_PORTALS: u32 = 1 << 7;
    pub const CVAR_ARCHIVE: u32 = 1 << 0;
    pub const CVAR_NOTIFY: u32 = 1 << 1;
    pub const CVAR_SERVERINFO: u32 = 1 << 2;
    pub const CVAR_ADVERTISED: u32 = CVAR_NOTIFY | CVAR_SERVERINFO;
}

/// `netadr_t` from engine/hexenworld/shared/net.h, shared across HW modules.
#[repr(C)]
#[derive(Clone, Copy, PartialEq, Eq, Debug)]
pub struct NetAdrC {
    pub ip: [u8; 4],
    /// Network byte order, as the C stores it.
    pub port: u16,
    pub pad: u16,
}

const _: () = {
    assert!(core::mem::offset_of!(NetAdrC, ip) == 0);
    assert!(core::mem::offset_of!(NetAdrC, port) == 4);
    assert!(core::mem::offset_of!(NetAdrC, pad) == 6);
    assert!(core::mem::size_of::<NetAdrC>() == 8);
};

/// `game_defs.h` client stats, shared by H2 and HW independently of player count.
pub type ClientStats = [i32; shared_consts::MAX_CL_STATS];
pub type QPath = [core::ffi::c_char; shared_consts::MAX_QPATH];
pub type OsPath = [core::ffi::c_char; shared_consts::PATH_MAX];

/// Three-component single-precision vector (`vec3_t`) shared across H2 and HW.
pub type Vec3 = [f32; 3];
#[allow(dead_code)]
pub(crate) type ModelPtr = *mut u8;

/// `Sys_FileType` results from engine/h2shared/quakefs.h, not OS attributes.
pub mod file_kind {
    use core::ffi::c_int;

    pub const FS_ENT_NONE: c_int = 0;
    pub const FS_ENT_FILE: c_int = 1 << 0;
    pub const FS_ENT_DIRECTORY: c_int = 1 << 1;
}

/// Byte checks shared by H2 and HW. These are not OS path normalization:
/// even an embedded `..` in a filename is rejected.
#[allow(dead_code)]
pub(crate) mod path_checks {
    #![forbid(unsafe_code)]

    pub fn has_double_dot(name: &[u8]) -> bool {
        name.windows(2).any(|pair| pair == b"..")
    }

    pub fn invalid_dots(name: &[u8]) -> bool {
        name.starts_with(b".") || has_double_dot(name)
    }

    // A drive-relative name such as C:foo is a path too. The fake HW
    // *gamedir permits "" and "."; only real mounts reject those separately.
    pub fn has_path_syntax(name: &[u8]) -> bool {
        has_double_dot(name) || name.iter().any(|&b| matches!(b, b'/' | b'\\' | b':'))
    }

    // Skin names can retain directories. Download destinations additionally
    // require a subdirectory and checks on every filesystem component.
    pub fn valid_asset_name(name: &[u8]) -> bool {
        !name.is_empty() && name.len() < crate::shared_consts::MAX_QPATH
            && !invalid_dots(name)
            && !name.iter().any(|&b| b.is_ascii_control() || b"\\:<>\"|?*".contains(&b))
    }
}

/// C string pointer and opaque libc `FILE` aliases shared across H2 and HW.
pub type Text = *const core::ffi::c_char;
pub type Buf = *mut core::ffi::c_char;
pub type CFile = core::ffi::c_void;
pub type Handle = *mut core::ffi::c_void;

/// sys.h's caller-owned fsfind_t. The Win32 replay uses the Windows
/// capacity even when compiled on a Unix host.
#[repr(C)]
pub struct FileSearch<const N: usize> {
    pub priv_: Handle,
    pub name: [core::ffi::c_char; N],
}

/// Single-threaded engine-thread libc `rand()` shared across H2 and HW.
///
/// # Safety
/// Caller must be on the engine thread with no concurrent libc PRNG access.
#[allow(dead_code)]
#[inline]
pub(crate) unsafe fn c_rand() -> core::ffi::c_int {
    extern "C" { fn rand() -> core::ffi::c_int; }
    // SAFETY: caller upholds engine-thread single-threaded libc PRNG access.
    unsafe { rand() }
}

// Keep mount state and lookup results with the filesystem that produced
// them. Standalone replays supply the same ABI from their C host.
#[cfg(feature = "quakefs")]
#[allow(unused_imports)]
pub(crate) use crate::quakefs as fs_api;
#[cfg(not(feature = "quakefs"))]
#[allow(unused_imports)]
pub(crate) use crate::libc_ffi as fs_api;

// Read the source and arguments from the same dispatcher. Isolated
// replays without the Rust command registry use their C host's state.
#[cfg(feature = "cmd")]
#[allow(unused_imports)]
pub(crate) use crate::cmd as cmd_api;
#[cfg(not(feature = "cmd"))]
#[allow(unused_imports)]
pub(crate) use crate::libc_ffi as cmd_api;

/// Common libc C ABI declarations shared across H2 and HW modules.
#[allow(dead_code)]
pub(crate) mod libc_ffi {
    use core::ffi::{c_char, c_int, c_long, c_void};

    #[cfg(all(feature = "host_string", any(feature = "cl_parse_h2", feature = "sv_main_inv", feature = "sv_spawn_hw")))]
    pub(crate) use crate::host_string::host_string_count;
    #[cfg(not(feature = "host_string"))]
    extern "C" {
        pub(crate) static mut host_string_count: c_int;
    }

    #[cfg(feature = "mathlib")]
    pub(crate) use crate::vec3_origin;
    #[cfg(feature = "sv_main_init")]
    pub(crate) use crate::sv_settings_h2::sv_kingofhill;

    #[cfg(feature = "net_dispatch_h2")]
    pub(crate) use crate::net_state_h2::{net_activeconnections, net_driverlevel, net_message, net_time};
    #[cfg(not(feature = "net_dispatch_h2"))]
    extern "C" {
        pub static mut net_activeconnections: c_int;
        pub static mut net_time: f64;
        pub static mut net_driverlevel: c_int;
    }

    #[cfg(all(feature = "engine_storage", any(feature = "host_tick", feature = "sv_main_hw")))]
    pub(crate) use crate::host_state::{host_frametime, host_initialized, host_parms, realtime};
    #[cfg(not(all(feature = "engine_storage", any(feature = "host_tick", feature = "sv_main_hw"))))]
    extern "C" {
        pub static mut host_initialized: c_int;
        pub static mut host_frametime: f64;
        pub static mut realtime: f64;
        #[cfg(any(feature = "zone", feature = "cmd", feature = "quakefs", feature = "platform_alsa",
                  feature = "sv_main_init", feature = "sv_main_hw", feature = "net_lifecycle_h2", feature = "net_win_h2",
                  all(feature = "net_udp_h2", not(windows)), all(feature = "net_udp_hw", any(unix, windows))))]
        pub static mut host_parms: *mut crate::host_args::QuakeParmsC;
    }

    #[cfg(any(feature = "sv_main_init", feature = "sv_main_hw"))]
    /// # Safety
    /// `i` must be a COM_CheckParm result for the live host argument vector.
    pub(crate) unsafe fn option_value(i: c_int) -> Option<c_int> {
        if i == 0 {
            return None;
        }
        // SAFETY: A found switch implies initialized host parameters.
        let argc = unsafe { (*host_parms).argc };
        if i < argc.wrapping_sub(1) {
            // SAFETY: The word following the switch exists and is NUL-terminated.
            Some(unsafe { atoi(*(*host_parms).argv.add(i as usize + 1)) })
        } else {
            None
        }
    }

    #[cfg(all(any(feature = "sys_win", feature = "sys_unix"),
              not(any(feature = "sys_unix_hw", feature = "hwsv_target"))))]
    pub(crate) use crate::sys_start::isDedicated;

    // H2 input and movement own the typed player slot. Standalone H2
    // command and physics hosts supply their own edict pointer in C.
    #[cfg(any(feature = "sv_user_h2", feature = "sv_input_h2"))]
    #[cfg(any(feature = "sv_phys", feature = "host_spawn_replay",
              all(feature = "engine_storage", feature = "sv_main_init")))]
    pub(crate) use crate::player_h2::sv_player;

    #[cfg(feature = "platform_input")]
    pub(crate) use crate::platform_input::IN_GPRumble;

    // Standalone replays can link each client consumer without its Rust owner.
    #[cfg(all(feature = "cl_parse_h2", any(feature = "cl_input",
              all(feature = "net_dgrm_h2", not(feature = "h2ded_target")))))]
    pub(crate) use crate::cl_parse_h2::cl_protocol;
    #[cfg(all(feature = "cl_demo", any(feature = "cl_entities", feature = "cl_parse_h2")))]
    pub(crate) use crate::cl_demo::intro_playing;
    #[cfg(all(feature = "cl_demo", any(feature = "playback_client", feature = "silent_client")))]
    pub(crate) use crate::snd_playback::snd_mute_starts;

    // Host_Error prints a complete console line before shutdown. Sys_Error
    // adds its own line ending on the fatal path.
    pub const HOST_ERROR_LINE: &core::ffi::CStr = c"Host_Error: %s\n";
    pub const HOST_ERROR_MESSAGE: &core::ffi::CStr = c"Host_Error: %s";

    // glibc, musl and Emscripten use __errno_location. Darwin and the
    // BSDs expose two other spellings, and Windows uses the CRT's _errno.
    #[cfg(any(unix, windows))]
    extern "C" {
        #[cfg_attr(any(target_os = "macos", target_os = "ios", target_os = "freebsd",
                       target_os = "dragonfly"), link_name = "__error")]
        #[cfg_attr(any(target_os = "openbsd", target_os = "netbsd"), link_name = "__errno")]
        #[cfg_attr(windows, link_name = "_errno")]
        fn __errno_location() -> *mut c_int;
    }

    /// Capture immediately after a failed call, before libc can overwrite it.
    #[cfg(any(unix, windows))]
    #[inline]
    pub(crate) fn errno() -> c_int {
        // SAFETY: libc returns this thread's initialized errno slot.
        unsafe { *__errno_location() }
    }

    #[cfg(any(unix, windows))]
    #[inline]
    pub(crate) fn set_errno(value: c_int) {
        // SAFETY: libc returns this thread's writable errno slot.
        unsafe { *__errno_location() = value };
    }

    // Engine paths are UTF-8. On Windows only Sys_fopen may fall back to
    // the narrow CRT; elsewhere standalone replays link libc directly.
    #[allow(unused_imports)]
    #[cfg(windows)]
    pub use self::Sys_fopen as fs_fopen;
    #[allow(unused_imports)]
    #[cfg(not(windows))]
    pub use self::fopen as fs_fopen;

    // Both servers export the same C names, but only HW passes a client
    // pointer and a print level. The integrated HW client still hosts H2.
    #[cfg(not(any(feature = "sv_main_hw", feature = "sv_send_hw",
                  feature = "sv_ucmd_hw", feature = "sv_ccmds_hw")))]
    pub mod h2_print {
        use core::ffi::{c_char, c_uint};
        extern "C" {
            pub fn SV_ClientPrintf(flags: c_uint, fmt: *const c_char, ...);
            pub fn SV_BroadcastPrintf(fmt: *const c_char, ...);
        }
    }

    #[cfg(any(feature = "sv_main_hw", feature = "sv_send_hw",
              feature = "sv_ucmd_hw", feature = "sv_ccmds_hw"))]
    pub mod hw_print {
        use core::ffi::{c_char, c_int};
        extern "C" {
            pub fn SV_ClientPrintf(cl: *mut u8, level: c_int, fmt: *const c_char, ...);
            pub fn SV_BroadcastPrintf(level: c_int, fmt: *const c_char, ...);
            pub fn SV_BroadcastCommand(fmt: *const c_char, ...);
            pub fn SV_EndRedirect();
        }
    }

    // model.h: GLOW_SETTINGS_COUNT floats in both model and override records.
    pub type Glow = [f32; 10];

    // Only contents is common to the client and dedicated mleaf_t layouts.
    // Use the target's sizeof(mleaf_t), never this prefix, for array strides.
    #[repr(C)]
    pub struct LeafPrefix {
        pub contents: c_int,
    }

    // r_part.h: decal_kind_t and its renderer entry point are GL-only.
    #[cfg(not(feature = "platform_web_soft"))]
    pub mod decal {
        pub const IMPACT: i32 = 0;
        pub const BLOOD: i32 = 1;
        pub const SCORCH: i32 = 2;

        extern "C" {
            pub fn R_AddDecal(origin: &crate::Vec3, kind: i32);
        }
    }

    #[cfg(not(feature = "quakefs"))]
    extern "C" {
        pub static mut fs_gamedir_nopath: [c_char; crate::shared_consts::MAX_QPATH];
        pub static mut gameflags: core::ffi::c_uint;
        pub static mut fs_filesize: c_long;
        pub fn FS_GetBasedir() -> *const c_char;
        pub fn FS_GetUserbase() -> *const c_char;
        pub fn FS_GetGamedirPathID() -> u32;
        pub fn FS_QuakeModeForGame(dir: *const c_char) -> c_int;
    }

    extern "C" {
        pub fn atoi(s: *const c_char) -> c_int;
        pub fn atof(s: *const c_char) -> f64;
        pub fn strlen(s: *const c_char) -> usize;
        pub fn strcmp(a: *const c_char, b: *const c_char) -> c_int;
        pub fn q_strcasecmp(a: *const c_char, b: *const c_char) -> c_int;
        pub fn q_strncasecmp(a: *const c_char, b: *const c_char, n: usize) -> c_int;
        pub fn q_strlcpy(dst: *mut c_char, src: *const c_char, size: usize) -> usize;
        pub fn q_strlcat(dst: *mut c_char, src: *const c_char, size: usize) -> usize;
        pub fn strcpy(dst: *mut c_char, src: *const c_char) -> *mut c_char;
        pub fn strncpy(dst: *mut c_char, src: *const c_char, n: usize) -> *mut c_char;
        pub fn strncmp(a: *const c_char, b: *const c_char, n: usize) -> c_int;
        pub fn q_snprintf(dst: *mut c_char, size: usize, fmt: *const c_char, ...) -> c_int;
        pub fn va(format: *const c_char, ...) -> *mut c_char;
        pub fn COM_CheckParm(parm: *const c_char) -> c_int;
        pub fn Sys_Error(fmt: *const c_char, ...) -> !;
        pub fn CON_Printf(flags: u32, fmt: *const c_char, ...);
        pub fn Sys_DoubleTime() -> f64;
        pub fn Sys_mkdir(path: *const c_char, crash: c_int) -> c_int;
        pub fn Sys_unlink(path: *const c_char) -> c_int;
        pub fn Sys_filesize(path: *const c_char) -> core::ffi::c_long;
        pub fn Sys_FileType(path: *const c_char) -> c_int;
        pub fn Sys_rename(from: *const c_char, to: *const c_char) -> c_int;
        pub fn FS_QuakeMode() -> c_int;
        pub fn FS_GetUserdir() -> *const c_char;
        pub fn Sys_Quit() -> !;
        pub fn PR_GetString(num: c_int) -> *const c_char;
        // Unlike PR_GetString, this returns null rather than aborting through a Rust frame.
        pub fn VM_TryString(num: c_int) -> *const c_char;
        pub fn EDICT_NUM(n: c_int) -> *mut u8;
        pub fn World_SvTime() -> f64;
        pub fn World_GlobalSelf() -> *mut c_int;
        pub fn World_GlobalOther() -> *mut c_int;
        pub fn World_GlobalTime() -> *mut f32;
        pub fn World_SvWorldModel() -> *mut u8;
        pub fn World_SvEdicts() -> *mut u8;
        pub fn World_SvModels() -> *mut *mut u8;
        pub fn Phys_NumEdicts() -> c_int;
        pub fn Phys_FrameTimeGlobal() -> *mut f32;
        pub fn NUM_FOR_EDICT(ent: *mut u8) -> c_int;
        pub fn GetEdictFieldValue(ed: *mut u8, field: *const c_char) -> *mut f32;
        pub fn PR_SetEngineString(s: *const c_char) -> c_int;
        pub fn ED_ClearEdict(e: *mut u8);
        pub fn Sys_fopen(path: *const c_char, mode: *const c_char) -> *mut crate::CFile;
        pub fn Mod_ForName(name: *const c_char, crash: c_int) -> *mut u8;
        pub fn Mod_PointInLeaf(point: *const crate::Vec3, world: crate::ModelPtr) -> *const LeafPrefix;
        pub fn Mod_LeafPVS(leaf: *mut u8, model: *mut u8) -> *mut u8;
        pub fn Host_Error(fmt: *const c_char, ...) -> !;
        pub fn SV_Error(fmt: *const c_char, ...) -> !;
        pub fn COM_Parse(data: *const c_char) -> *const c_char;
        pub fn Host_GetString(idx: c_int) -> *const c_char;
        pub fn PR_LoadProgs();
        pub fn ED_LoadFromFile(data: *const c_char);
        pub fn Cmd_Argc() -> c_int;
        pub fn Cmd_Argv(arg: c_int) -> *const c_char;
        pub fn Cmd_AddCommand(cmd_name: *const c_char, function: Option<unsafe extern "C" fn()>);
        pub fn Cbuf_AddText(text: *const c_char);
        pub fn Cmd_Args() -> *const c_char;
        pub fn Cmd_TokenizeString(text: *const c_char);
        pub fn Cvar_Set(var_name: *const c_char, value: *const c_char);
        pub fn Cvar_SetValue(var_name: *const c_char, value: f32);
        pub fn Cvar_VariableValue(var_name: *const c_char) -> f32;
        pub fn Cvar_VariableString(var_name: *const c_char) -> *const c_char;
        pub fn Info_Print(s: *const c_char);
        pub fn Info_SetValueForKey(s: *mut c_char, key: *const c_char, value: *const c_char, maxsize: usize);
        pub fn Info_SetValueForStarKey(s: *mut c_char, key: *const c_char, value: *const c_char, maxsize: usize);
        pub fn Info_ValueForKey(s: *const c_char, key: *const c_char) -> *const c_char;
        pub fn Hunk_AllocName(size: c_int, name: *const c_char) -> *mut c_void;
        pub fn Hunk_LowMark() -> c_int;
        pub fn Hunk_FreeToLowMark(mark: c_int);
        pub fn FS_FileExists(filename: *const c_char, path_id: *mut u32) -> c_int;
        pub fn FS_LoadHunkFile(path: *const c_char, path_id: *mut u32) -> *mut u8;
        pub fn FS_LoadHunkFileFromOSPath(ospath: *const c_char) -> *mut u8;
        pub fn FS_MakePath_BUF(base: c_int, error: *mut c_int, buf: *mut c_char, size: usize, name: *const c_char) -> *mut c_char;
        pub fn FS_MakePath(base: c_int, error: *mut c_int, path: *const c_char) -> *mut c_char;
        pub fn COM_SkipPath(pathname: *const c_char) -> *const c_char;
        pub fn COM_FileBase(input: *const c_char, out: *mut c_char, size: usize);
        pub fn FS_GetGamedir() -> *const c_char;
        #[cfg(not(feature = "cl_parse_h2"))]
        pub static mut cl_protocol: c_int;
        #[cfg(not(feature = "cl_demo"))]
        pub static mut intro_playing: c_int;
        pub fn Key_GetDest() -> c_int;
        pub fn Key_SetDest(dest: c_int);
        pub fn Key_IsDown(key: c_int) -> c_int;
        pub fn VID_MenuGetVSync() -> c_int;
        #[cfg(not(feature = "platform_input"))]
        pub fn IN_GPRumble(low: f32, high: f32, duration: u32);
        pub fn HWCL_Active() -> c_int;
        pub fn CL_Disconnect();
        pub fn CL_PrecacheTEntSounds();
        pub fn CL_ShutdownCSProgs();
        pub fn D_ShowLoadingSize();
        pub fn SCR_EndLoadingPlaque();
        pub fn Host_TryWaitingForServer() -> c_int;
        pub fn Host_TryHWCancelDownload() -> c_int;
        pub fn Host_TryHWDisconnect() -> c_int;
        pub fn Host_TryPacketPrint(text: *const c_char) -> c_int;
        pub fn Host_TryLoadModel(name: *const c_char, model: *mut *mut u8) -> c_int;
        pub fn SV_ModelIndex(name: *const c_char) -> c_int;
        pub fn SV_GetLevelname() -> *const c_char;
        pub fn Sys_PrintTerm(text: *const c_char);
        pub fn SDL_GetError() -> *const c_char;
        pub fn Sys_DateTimeString(buf: *mut c_char) -> *mut c_char;
        pub fn Sys_ConsoleInput() -> *const c_char;
        pub fn SV_UserInit();
        pub fn Host_TryPacketDebug(text: *const c_char) -> c_int;
        pub fn BGM_Stop();
        pub fn FS_LoadMallocFile(path: *const c_char, path_id: *mut u32) -> *mut u8;
        pub fn Host_LoadStrings();
        pub fn V_StopPitchDrift();
        pub fn SCR_BeginLoadingPlaque();
        pub fn R_ClearParticles();
        pub fn R_ParticleExplosion(origin: *const crate::Vec3);
        pub fn R_GetPimpFlags(ent: *mut u8, glow: *mut *const Glow) -> c_int;
        pub fn CDAudio_Stop();
        pub fn Host_TryLoadingStatus(text: *const c_char) -> c_int;
        pub fn MSG_ReadByte() -> c_int;
        pub fn NET_GetMessage(sock: *mut u8) -> c_int;
        pub fn NET_CanSendMessage(sock: *mut u8) -> c_int;
        #[cfg(feature = "msg_io")]
        pub fn NET_SendMessage(sock: *mut u8, msg: *mut crate::sizebuf::SizeBufC) -> c_int;
        #[cfg(feature = "msg_io")]
        pub fn NET_SendUnreliableMessage(sock: *mut u8, msg: *mut crate::sizebuf::SizeBufC) -> c_int;
        pub fn NET_IsLocalConnection(sock: *mut u8) -> c_int;
        pub fn NET_MaxUnreliableMessage(sock: *mut u8) -> c_int;
        pub fn Netchan_Transmit(chan: *mut u8, length: c_int, data: *mut u8) -> c_int;
        pub fn Sys_CheckSDL();
        pub fn COM_ValidateByteorder();
        pub fn SV_Frame(dt: f32);
        pub fn NET_CheckReadTimeout(sec: core::ffi::c_long, usec: core::ffi::c_long) -> c_int;
        pub fn SCR_LoadingTick();
        pub fn Host_TryPrecacheSound(name: *const c_char, out: *mut *mut u8) -> c_int;
        pub fn Host_TrySound(ent: c_int, channel: c_int, sound: *mut u8, org: *mut f32,
                             volume: f32, attenuation: f32) -> c_int;
        pub fn Host_ClearMemory();
        pub fn Host_RecordError(message: *const c_char);
        pub fn SCR_SetLoadingStatus(fmt: *const c_char, ...);
        pub fn Host_ShutdownServer(crash: c_int);
        pub fn Cmd_TryInvoke(callback: unsafe extern "C" fn()) -> c_int;
        pub fn SDL_free(ptr: *mut c_void);
        pub fn SDL_InitSubSystem(flags: u32) -> bool;
        pub fn SDL_QuitSubSystem(flags: u32);
        pub fn SDL_WasInit(flags: u32) -> u32;
        pub fn calloc(count: usize, size: usize) -> *mut c_void;
        pub fn anglemod(a: f32) -> f32;
        pub fn getenv(name: *const c_char) -> *mut c_char;
        pub fn AngleVectors(angles: *const crate::Vec3, forward: *mut crate::Vec3, right: *mut crate::Vec3, up: *mut crate::Vec3);
        #[cfg(any(not(any(feature = "sys_win", feature = "sys_unix")),
                  feature = "sys_unix_hw", feature = "hwsv_target"))]
        pub static mut isDedicated: c_int;
        pub static mut loading_stage: c_int;
        pub static mut total_loading_size: c_int;
        pub static mut current_loading_size: c_int;
        pub static mut r_origin: crate::Vec3;
        pub static mut safemode: c_int;
        #[cfg(not(feature = "cmd"))]
        pub static mut cmd_source: c_int;
        #[cfg(not(any(feature = "playback_client", feature = "silent_client")))]
        pub static mut snd_mute_starts: c_int;
        #[cfg(not(feature = "sv_main_init"))]
        pub static mut sv_kingofhill: c_int;
        pub static mut pr_globals: *mut f32;
        pub static mut pr_edict_size: c_int;
        #[cfg(not(feature = "mathlib"))]
        pub static mut vec3_origin: crate::Vec3;
        pub static mut com_token: [c_char; 1024];
        #[cfg(not(any(feature = "sv_user_h2", feature = "sv_input_h2")))]
        #[cfg(any(all(feature = "sv_phys", not(feature = "world_trace_hw")),
                  feature = "host_spawn_replay", all(feature = "engine_storage", feature = "sv_main_init")))]
        pub static mut sv_player: *mut u8;
        #[cfg(feature = "cl_entities")]
        pub static mut gl_missile_glows: crate::cvar::CvarC;
        #[cfg(not(feature = "net_dispatch_h2"))]
        #[cfg(any(feature = "msg_io", feature = "net_loop_h2", feature = "net_dgrm_h2"))]
        pub static mut net_message: crate::sizebuf::SizeBufC;
        pub fn SV_ClearWorld();
        pub fn SV_BeginRedirect(rd: c_int);
        pub fn SV_CalcPing(cl: *mut u8) -> c_int;
        #[cfg(feature = "msg_io")]
        pub fn SV_FullClientUpdate(client: *mut u8, buf: *mut crate::sizebuf::SizeBufC);
        pub fn COM_Init();
        pub fn PR_Init();
        pub fn Mod_Init();
        #[cfg(any(feature = "sv_main_init", feature = "sv_main_hw"))]
        pub fn SV_DebugMoveStep_Changed(var: *mut crate::cvar::CvarC);
        pub fn Host_Init();
        pub fn SV_Init();
        pub fn Host_WaitForSaveThread();
        pub fn Host_Frame(dt: f32);
        pub fn FS_GetPortalsPathID() -> u32;
        pub fn Cvar_LockVar(var_name: *const c_char);
        pub fn CL_DemoKeys_Clear();
        pub fn sprintf(dst: *mut c_char, fmt: *const c_char, ...) -> c_int;
        pub fn fprintf(stream: *mut crate::CFile, fmt: *const c_char, ...) -> c_int;
        pub fn fscanf(stream: *mut crate::CFile, fmt: *const c_char, ...) -> c_int;
        pub fn fgetc(stream: *mut crate::CFile) -> c_int;
        pub fn feof(stream: *mut crate::CFile) -> c_int;
        pub fn ferror(stream: *mut crate::CFile) -> c_int;
        pub fn memset(dst: *mut c_void, c: c_int, n: usize) -> *mut c_void;
        pub fn memcpy(dst: *mut c_void, src: *const c_void, n: usize) -> *mut c_void;
        pub fn malloc(size: usize) -> *mut c_void;
        pub fn free(ptr: *mut c_void);
        pub fn realloc(ptr: *mut c_void, size: usize) -> *mut c_void;
        pub fn fopen(path: *const c_char, mode: *const c_char) -> *mut crate::CFile;
        pub fn fread(ptr: *mut c_void, size: usize, n: usize, stream: *mut crate::CFile) -> usize;
        pub fn fwrite(ptr: *const c_void, size: usize, n: usize, stream: *mut crate::CFile) -> usize;
        pub fn fseek(stream: *mut crate::CFile, off: c_long, whence: c_int) -> c_int;
        pub fn ftell(stream: *mut crate::CFile) -> c_long;
        pub fn fclose(stream: *mut crate::CFile) -> c_int;
        pub fn fflush(stream: *mut crate::CFile) -> c_int;
        pub fn strtol(s: *const c_char, end: *mut *mut c_char, base: c_int) -> c_long;
        pub fn abort() -> !;
        pub fn exit(status: c_int) -> !;
    }
}

// Network and shutdown replays can link the C message cursor and writers
// instead of the Rust port. Both implementations use the same sizebuf ABI.
#[cfg(all(not(feature = "msg_io"), any(feature = "net_dgrm_control",
          feature = "net_chan", feature = "sv_main_init")))]
#[allow(dead_code)]
pub(crate) mod msg_io {
    #[cfg(feature = "net_dgrm_control")]
    pub use crate::libc_ffi::MSG_ReadByte;
    use crate::sizebuf::SizeBufC;
    use core::ffi::{c_char, c_int};

    extern "C" {
        pub fn MSG_BeginReading();
        pub fn MSG_BeginReadingFrom(buf: *mut SizeBufC);
        pub fn MSG_ReadLong() -> c_int;
        pub fn MSG_ReadString() -> *const c_char;
        pub fn MSG_WriteByte(buf: *mut SizeBufC, value: c_int);
        pub fn MSG_WriteShort(buf: *mut SizeBufC, value: c_int);
        pub fn MSG_WriteLong(buf: *mut SizeBufC, value: c_int);
        pub fn MSG_WriteString(buf: *mut SizeBufC, value: *const c_char);
    }
}

// Standalone command and early-config replays supply the redirect in C.
#[cfg(all(any(feature = "cmd", feature = "cfgfile"),
          not(all(feature = "quakefs", feature = "engine_storage"))))]
mod cfgshare {
    use core::ffi::{c_char, c_int};

    extern "C" {
        fn FS_SharedConfigPath(name: *const c_char, write: c_int, path: *mut c_char, size: usize) -> c_int;
    }

    /// # Safety
    /// `name` is a live terminated filename disjoint from the output slice.
    pub(crate) unsafe fn shared_config_path(name: *const c_char, write: bool, out: &mut crate::OsPath) -> bool {
        // SAFETY: the host consumes the name synchronously and receives the
        // full writable extent. A successful redirect includes the terminator.
        unsafe { FS_SharedConfigPath(name, write.into(), out.as_mut_ptr(), out.len()) != 0 }
    }
}

// Isolated client replays supply the config reader instead of linking quakefs.
#[cfg(not(feature = "cfgfile"))]
#[allow(dead_code)]
pub(crate) mod cfgfile {
    use crate::Text;

    extern "C" {
        pub fn CFG_OpenConfig(name: Text) -> i32;
        pub fn CFG_CloseConfig();
        pub fn CFG_ReadCvars(vars: *const Text, count: i32);
        #[cfg(feature = "playback_client")]
        pub fn CFG_ReadCvarOverrides(vars: *const Text, count: i32);
    }
}

/// Read only the open config; command-line overrides are a separate step.
///
/// # Safety
/// On the engine thread, pass at most i32::MAX stable C strings. Setters
/// must not close or replace the config stream during this read.
#[allow(dead_code)]
pub(crate) unsafe fn read_config_cvars(vars: &[Text]) {
    // SAFETY: both readers consume the caller's names synchronously.
    unsafe { cfgfile::CFG_ReadCvars(vars.as_ptr(), vars.len() as i32) }
}
// END shared replay ABI

// engine/h2shared/host_state.h. Each executable has one host thread and
// one clock pair. Detached replays supply these same globals from C.
#[cfg(all(feature = "engine_storage", any(feature = "host_tick", feature = "sv_main_hw")))]
mod host_state {
    use core::ffi::c_int;

    #[no_mangle]
    pub static mut host_parms: *mut crate::host_args::QuakeParmsC = core::ptr::null_mut();
    #[no_mangle]
    pub static mut host_initialized: c_int = 0;
    #[no_mangle]
    pub static mut realtime: f64 = 0.0;
    #[no_mangle]
    pub static mut host_frametime: f64 = 0.0;
}

// When both ports are present, pass VmResult directly. An isolated
// differential harness instead supplies the legacy or checked C callee.
#[macro_export]
macro_rules! vm_import {
    ($guard:meta, $module:ident::$body:ident, $legacy:ident, $checked:ident,
     ($($arg:ident: $ty:ty),* $(,)?) $(-> $ret:ty)?) => {
        #[cfg($guard)]
        use $crate::$module::$body;

        #[cfg(not($guard))]
        /// # Safety
        #[doc = concat!("Uphold `", stringify!($legacy), "`'s engine and argument contracts, including reentrant access to host state.")]
        #[deny(unsafe_op_in_unsafe_fn)]
        unsafe fn $body($($arg: $ty),*) -> $crate::vm_callback::VmResult<$crate::vm_import!(@ret $($ret)?)> {
            #[cfg(not(feature = "vm_callbacks"))]
            {
                extern "C" {
                    fn $legacy($($arg: $ty),*) $(-> $ret)?;
                }
                // SAFETY: the isolated host implements the same legacy ABI and
                // receives the caller's arguments unchanged.
                Ok(unsafe { $legacy($($arg),*) })
            }
            #[cfg(feature = "vm_callbacks")]
            {
                extern "C" {
                    fn $checked($($arg: $ty,)* $(out: *mut $ret)?) -> core::ffi::c_int;
                }
                $crate::vm_import!(@checked $checked($($arg),*) $(-> $ret)?)
            }
        }
    };
    (@ret) => { () };
    (@ret $ret:ty) => { $ret };
    (@checked $checked:ident($($arg:ident),*)) => {
        // SAFETY: the checked callback takes the same arguments; cancellation
        // is returned to the caller rather than propagated across Rust.
        $crate::vm_callback::status(unsafe { $checked($($arg),*) })
    };
    (@checked $checked:ident($($arg:ident),*) -> $ret:ty) => {{
        let mut out = <$ret>::default();
        // SAFETY: out is private writable storage for the duration of the call.
        // Do not publish it if the checked callback reports cancellation.
        $crate::vm_callback::status(unsafe { $checked($($arg,)* &mut out) })?;
        Ok(out)
    }};
}

#[cfg(feature = "byteorder")]
pub mod byteorder;
#[cfg(feature = "bspx")]
pub mod bspx;
#[cfg(feature = "cl_inlude")]
pub mod cl_inlude;
#[cfg(feature = "debuglog")]
pub mod debuglog;
#[cfg(feature = "lightmap_policy")]
pub mod lightmap_policy;
#[cfg(feature = "draw_charset")]
pub mod draw_charset;
#[cfg(any(feature = "sys_unix", all(not(windows), any(feature = "sys_files", feature = "quakefs"))))]
mod fs_unix;
#[cfg(feature = "sys_files")]
pub mod sys_files;
#[cfg(feature = "host_string")]
pub mod host_string;
#[cfg(feature = "cl_string")]
pub mod cl_string;
#[cfg(feature = "cfgfile")]
pub mod cfgfile;
#[cfg(feature = "localization")]
pub mod localization;
#[cfg(feature = "texteff")]
pub mod texteff;
#[cfg(feature = "game_rules")]
pub mod game_rules;
#[cfg(feature = "reflection")]
pub mod reflection;
#[cfg(feature = "gl_matrix")]
pub mod gl_matrix;
#[cfg(feature = "rtlights_parse")]
pub mod rtlights_parse;
#[cfg(feature = "mod_placeholder")]
pub mod mod_placeholder;
#[cfg(feature = "md3mesh")]
pub mod md3mesh;
#[cfg(feature = "md5mesh")]
pub mod md5mesh;

#[cfg(any(feature = "hashindex", feature = "quakefs"))]
#[path = "../hashindex/src/ffi.rs"]
pub mod hashindex;

// world_trace shares mathlib's mplane_t, so a harness that links only the
// trace still gets the type (and mathlib's exports, which it does not define).
#[cfg(any(feature = "mathlib", feature = "world_trace"))]
#[path = "../mathlib/src/ffi.rs"]
pub mod mathlib;

// msg_io reads and writes through the sizebuf ABI, so it needs SizeBufC even
// in a harness build that leaves the sizebuf functions to the C original.  The
// layout lives in one place; which half of sizebuf.rs is compiled is decided
// there.
#[cfg(any(feature = "quakefs", feature = "sv_main_sound", feature = "sv_main_spawn", feature = "sv_main_init", feature = "net_main_h2", feature = "sv_user_h2", feature = "sizebuf", feature = "msg_io", feature = "cmd", feature = "net_udp_hw", feature = "net_chan", feature = "net_loop_h2", feature = "net_bsd_h2", feature = "net_dgrm_h2"))]
pub mod sizebuf;

// Standalone info_str builds use the registry for
// `sv_highchars.integer` through Cvar_FindVar, so it needs cvar_t even in a
// build that links only that port (the info-str-rs test crate).  Same split as sizebuf/msg_io: the
// layout is unconditional in cvar.rs and the functions are behind
// `feature = "cvar"`.  sv_main_init registers cvars by pointer, so it needs
// the type the same way.
#[cfg(any(feature = "sv_phys", feature = "sv_ents_hw", feature = "pr_exec_live", feature = "pr_client",
    feature = "sv_effect_h2", feature = "sv_effect_hw", feature = "sv_multicast_hw", feature = "sv_send_hw", feature = "render_frame", feature = "host_spawn_replay", all(feature = "host_save", feature = "sv_main_inv"), feature = "sv_main_spawn", feature = "sv_main_ents", feature = "sv_main_connect", feature = "sv_user_h2", feature = "net_loop_h2", feature = "playback_client", feature = "snd_mix", feature = "engine_storage", feature = "cl_string", feature = "cl_entities", feature = "lightmap_policy", feature = "sys_win", feature = "sys_unix", feature = "platform_input", feature = "cvar", feature = "info_str", feature = "cmd", feature = "quakefs", feature = "net_chan", feature = "sv_main_init", feature = "sv_input_h2", feature = "sv_user_hw", feature = "sv_spawn_hw", feature = "sv_ucmd_hw", feature = "sv_ccmds_hw", feature = "net_dgrm_control"))]
pub mod cvar;

// Dedicated binaries have no client zone or UI commands. A graphical
// binary started with -dedicated still has those commands.
#[cfg(any(feature = "zone", feature = "cmd", feature = "quakefs"))]
const HWSV: bool = cfg!(any(feature = "hwsv_target", feature = "sys_unix_hw"));
#[cfg(any(feature = "zone", feature = "cmd", feature = "quakefs"))]
const CLIENT: bool = !HWSV && !cfg!(feature = "h2ded_target");
#[cfg(feature = "quakefs")]
const H2W_INTEGRATED: bool = cfg!(feature = "cl_hw_serverdata");
#[cfg(feature = "cmd")]
const MUSIC: bool = CLIENT && cfg!(feature = "snd_mix");
#[cfg(any(feature = "zone", feature = "cmd", feature = "quakefs"))]
pub mod zone;

// cmd is the Phase 6 command/registry port.  It needs cvar_t (Cmd_CheckCommand
// walks the list directly), SizeBufC (cmd_text), QuakeParmsC (com_argc/com_argv
// are macros over host_parms) and the archive target above.
#[cfg(feature = "cmd")]
pub mod cmd;

#[cfg(feature = "crc")]
pub mod crc;

#[cfg(feature = "link_ops")]
pub mod link_ops;

#[cfg(any(feature = "host_spawn_replay", feature = "pr_exec", feature = "sv_main_init", feature = "sv_main_spawn"))]
pub mod pr_records;
#[cfg(all(feature = "engine_storage", feature = "sv_main_init", not(feature = "sv_main_hw")))]
mod pr_mod_cvars;

#[cfg(feature = "pr_exec")]
pub mod pr_exec;
#[cfg(feature = "pr_exec")]
pub mod pr_image;
#[cfg(feature = "pr_exec")]
pub mod pr_animation;
#[cfg(feature = "pr_exec_live")]
pub mod pr_validate;
#[cfg(feature = "pr_exec_live")]
pub mod pr_strings;
#[cfg(feature = "pr_exec_live")]
pub mod pr_persist;
#[cfg(feature = "pr_exec_live")]
pub mod pr_builtins;
#[cfg(feature = "pr_exec_live")]
pub mod pr_movement;
#[cfg(feature = "pr_exec_live")]
pub mod pr_network;
#[cfg(any(feature = "sv_effect_h2", feature = "sv_effect_hw", feature = "sv_ucmd_hw", feature = "pr_exec_live"))]
mod sv_effect_pool;
#[cfg(feature = "pr_exec_live")]
pub mod pr_effects;
#[cfg(any(feature = "pr_client", all(feature = "pr_exec_live", feature = "vm_callbacks")))]
pub mod pr_client;

#[cfg(feature = "msg_io")]
pub mod msg_io;

// info_str is the one port whose C original lives in hexenworld/shared rather
// than h2shared, and the one whose only compiled variant is hwsv's (H2W plus
// SERVERONLY).  It reads the cvar table rather than a global; see the module
// comment.
#[cfg(feature = "info_str")]
pub mod info_str;

#[cfg(feature = "strlcpy")]
pub mod strlcpy;

#[cfg(feature = "strlcat")]
pub mod strlcat;

// huffman is the second port of a file in hexenworld/shared, and the first
// whose C original is compiled into two targets with a different allocation
// strategy per target -- hwsv allocates the tree from the hunk, the
// integrated client must not.  The archive is built once and linked into
// both, so this module uses malloc for both; see the module comment.
#[cfg(feature = "huffman")]
pub mod huffman;

// wad is the only port whose C original is compiled into a single target:
// wad.c is in COMMON_SOURCES and is removed again for h2ded, and HWSV_SOURCES
// never lists it.  It also owns three exported globals (wad_numlumps,
// wad_lumps, wad_base) and edits the mapped wad in place; see the module
// comment.
#[cfg(feature = "wad")]
pub mod wad;

// Prediction and server features also build independently of the world ABI.
#[cfg(any(
    feature = "cl_inlude",
    feature = "pr_exec",
    feature = "world_hull",
    feature = "sv_main_sound",
    feature = "pmove",
    feature = "sv_multicast_hw",
    feature = "sv_spawn_hw",
    feature = "sv_main_hw",
    feature = "sv_send_hw",
    feature = "sv_ccmds_hw",
    feature = "sv_ucmd_hw",
    feature = "sv_effect_h2",
    feature = "sv_effect_hw"
))]
mod c_cast;

// The hull-trace core of both world.c files (#455).  The module header says
// where its code came from.
#[cfg(feature = "world_trace")]
pub mod world_trace;

// world.c's hull selection, reading the target's layouts through
// engine/rust/world_target.c (#455).
#[cfg(feature = "world_hull")]
pub mod world_hull;

// Callback cancellation is independent of the world/physics feature set:
// command and loading harnesses link just their own port.
#[macro_export]
macro_rules! vm_call {
    ($live:ident, $checked:ident $(, $arg:expr)* $(,)?) => {{
        #[cfg(feature = "vm_callbacks")]
        { $crate::vm_callback::status($checked($($arg),*)) }
        #[cfg(not(feature = "vm_callbacks"))]
        {
            $live($($arg),*);
            $crate::vm_callback::VmResult::Ok(())
        }
    }};
}

pub mod vm_callback {
    #![deny(unsafe_op_in_unsafe_fn)]

    use core::ffi::{c_char, c_int};

    // The C driver owns the first diagnostic. Cancellation is not a
    // blocked step, a false QC return value or a command lookup miss.
    #[cfg(feature = "vm_callbacks")]
    pub struct Cancelled;
    #[cfg(not(feature = "vm_callbacks"))]
    pub type Cancelled = core::convert::Infallible;
    pub type VmResult<T> = Result<T, Cancelled>;

    /// Restore spatial links without firing triggers during load or teleport.
    ///
    /// # Safety
    /// Pass a live writable edict in the current server's arena. Release all
    /// borrows of the slot and area links before calling.
    #[cfg(any(feature = "sv_ucmd_hw", all(feature = "host_save", feature = "sv_main_inv")))]
    pub(crate) unsafe fn link_without_touch(ent: *mut u8) -> VmResult<()> {
        #[cfg(feature = "world_link")]
        // SAFETY: the caller owns the slot and linking state on this thread.
        unsafe { crate::world_link::link_edict(ent, 0) }

        #[cfg(not(feature = "world_link"))]
        {
            extern "C" {
                fn SV_LinkEdict(ent: *mut u8, touch_triggers: c_int);
            }
            // SAFETY: detached hosts link the same slot synchronously. With
            // touches disabled they cannot enter a trigger's VM callback.
            unsafe { SV_LinkEdict(ent, 0) };
            Ok(())
        }
    }

    // HW startup and map changes use SV_Error, not the listen host's
    // Host_Error. Checked callers must return immediately after recording.
    #[cfg(all(feature = "vm_callbacks", any(feature = "sv_main_hw", feature = "sv_spawn_hw")))]
    extern "C" {
        pub(crate) fn VM_RecordHostError(fmt: *const c_char, ...);
    }

    #[cfg(any(feature = "sv_main_hw", feature = "sv_spawn_hw"))]
    macro_rules! spawn_error {
        ($($args:expr),+) => {{
            #[cfg(not(feature = "vm_callbacks"))]
            // SAFETY: callers supply static formats and matching C arguments.
            unsafe { $crate::libc_ffi::SV_Error($($args),+); }
            #[cfg(feature = "vm_callbacks")]
            {
                // SAFETY: the recorder consumes the same arguments synchronously.
                unsafe { $crate::vm_callback::VM_RecordHostError($($args),+); }
                return Err($crate::vm_callback::Cancelled);
            }
        }};
    }
    #[cfg(any(feature = "sv_main_hw", feature = "sv_spawn_hw"))]
    pub(crate) use spawn_error;

    /// Only the listen host can recover. Record its diagnostic before returning
    /// through Rust; the outer C driver will perform the non-local exit.
    ///
    /// # Safety
    /// Pass a readable terminated message on the host thread. Without checked
    /// callbacks the error handler must terminate, not jump over Rust frames.
    #[cfg(any(
        feature = "cl_input",
        feature = "sv_main_spawn",
        all(feature = "host_save", feature = "sv_main_inv"),
        feature = "sv_main_connect",
        all(feature = "vm_callbacks", any(feature = "sv_main_sound", feature = "sv_multicast_hw")),
    ))]
    pub unsafe fn host_error(message: *const c_char) -> VmResult<()> {
        #[cfg(feature = "vm_callbacks")]
        {
            use crate::libc_ffi::Host_RecordError;
            // SAFETY: the host copies the message before returning.
            unsafe { Host_RecordError(message) };
            Err(Cancelled)
        }
        #[cfg(not(feature = "vm_callbacks"))]
        {
            extern "C" { fn Host_Error(format: *const c_char, ...) -> !; }
            // SAFETY: the fixed format consumes exactly the caller's string.
            unsafe { Host_Error(c"%s".as_ptr(), message) };
        }
    }

    #[cfg(feature = "vm_callbacks")]
    pub fn status(value: c_int) -> VmResult<()> {
        if value == 0 { Ok(()) } else { Err(Cancelled) }
    }
    // Loading and game switches also call back into the listen host.
    // Keep the recovery target in C, below the current Rust frame.
    #[cfg(all(feature = "pr_exec_live", feature = "vm_callbacks"))]
    /// # Safety
    /// Meet the callback's preconditions and release any references to state
    /// that the callback can mutate or free before invoking it.
    pub unsafe fn invoke(callback: unsafe extern "C" fn()) -> VmResult<()> {
        use crate::libc_ffi::Cmd_TryInvoke;
        // SAFETY: the C trampoline catches non-local exits below this frame.
        status(unsafe { Cmd_TryInvoke(callback) })
    }

    #[cfg(not(all(feature = "pr_exec_live", feature = "vm_callbacks")))]
    /// # Safety
    /// Meet the callback's preconditions with no conflicting borrows. Without
    /// a trampoline the callback must return normally or terminate the process.
    pub unsafe fn invoke(callback: unsafe extern "C" fn()) -> VmResult<()> {
        // SAFETY: the caller establishes the direct callback contract above.
        unsafe { callback() };
        Ok(())
    }

    /// # Safety
    /// Run on the VM thread with a loaded program and the argument globals set.
    /// Provide the host's diagnostic name pointer and allow reentrant access
    /// to edicts and globals. Do not retain borrows into that state.
    #[inline]
    pub unsafe fn execute(fnum: c_int, name: *const c_char) -> VmResult<()> {
        extern "C" {
            #[cfg(not(feature = "vm_callbacks"))]
            fn PR_ExecuteProgram(fnum: c_int, funcname: *const c_char);
            #[cfg(feature = "vm_callbacks")]
            fn PR_TryExecuteProgram(fnum: c_int, funcname: *const c_char) -> c_int;
        }
        // SAFETY: the selected VM entry uses the caller's live program and
        // arguments. Checked hosts return cancellation before Rust unwinds.
        unsafe { vm_call!(PR_ExecuteProgram, PR_TryExecuteProgram, fnum, name) }
    }
}

// The listen host owns the void ABI: C propagates aborts only after the
// checked Rust entry returns. Dedicated hosts have no recoverable error.
#[macro_export]
macro_rules! vm_export {
    ($old:ident, $checked:ident, $body:ident($($arg:ident: $ty:ty),* $(,)?) $(-> $ret:ty)?) => {
        #[cfg(not(all(feature = "pr_exec_live", feature = "vm_callbacks")))]
        /// # Safety
        #[doc = concat!("Call on the engine thread with the live state and pointer guarantees required by `", stringify!($body), "`.")]
        /// The host must not unwind or jump through this Rust frame.
        #[no_mangle]
        pub unsafe extern "C" fn $old($($arg: $ty),*) $(-> $ret)? {
            // SAFETY: the legacy entry forwards the caller's arguments unchanged.
            match unsafe { $body($($arg),*) } {
                Ok(value) => value,
                Err(_) => panic!("failed callback reached legacy wrapper"),
            }
        }

        #[cfg(feature = "vm_callbacks")]
        /// # Safety
        #[doc = concat!("Uphold `", stringify!($body), "`'s engine state and pointer requirements through all callbacks.")]
        /// If present, `out` must remain aligned and writable for one result until return.
        #[no_mangle]
        pub unsafe extern "C" fn $checked($($arg: $ty,)* $(out: *mut $ret)?) -> core::ffi::c_int {
            // SAFETY: the checked entry has the same input contract as the body.
            match unsafe { $body($($arg),*) } {
                Err(_) => 1,
                Ok(value) => {
                    $crate::vm_export!(@publish value $(, out, $ret)?);
                    0
                }
            }
        }
    };
    (@publish $value:ident) => { let () = $value; };
    (@publish $value:ident, $out:ident, $ret:ty) => {
        // SAFETY: the caller provides a live output slot even after callbacks.
        // Publish only on success, without reading its previous contents.
        unsafe { $out.write($value) };
    };
}

// world.c's area linking: the area nodes, link/unlink, the touch and leaf
// walks (#455).
#[cfg(feature = "world_link")]
pub mod world_link;
#[cfg(any(feature = "world_link", feature = "sv_user_hw"))]
pub(crate) mod world_area;

// SV_Move and the rest of world.c (#455).
#[cfg(feature = "world_move")]
pub mod world_move;

// sv_move.c's monster movement: SV_CheckBottom, SV_movestep, movetogoal
// (#455).
#[cfg(feature = "sv_move")]
pub mod sv_move;

// sv_phys.c's base helpers: velocity bounds, think, impact, the fly-move
// slide, gravity and SV_PushEntity (#455).
#[cfg(feature = "sv_phys")]
pub mod sv_phys;

// sv_phys.c's pushers: SV_PushMove, SV_Push, SV_PushRotate, SV_Physics_Pusher
// (#455).
#[cfg(feature = "sv_phys_push")]
pub mod sv_phys_push;

// sv_phys.c's client movement: SV_WalkMove, SV_Physics_Client and their
// helpers (#455).
#[cfg(feature = "sv_phys_walk")]
pub mod sv_phys_walk;

// sv_phys.c's movetype dispatch and the frame's entity walk, SV_Physics
// (#455).
#[cfg(feature = "sv_phys_move")]
pub mod sv_phys_move;

// ED_Alloc stamps new edicts with H2's active walk. HW leaves it zero.
#[cfg(all(feature = "engine_storage", feature = "sv_phys_move"))]
#[no_mangle]
pub static mut sv_physics_walk: core::ffi::c_int = 0;
#[cfg(not(all(feature = "engine_storage", feature = "sv_phys_move")))]
#[cfg(any(feature = "sv_main_spawn", all(feature = "sv_phys_move", not(feature = "world_trace_hw"))))]
extern "C" {
    static mut sv_physics_walk: core::ffi::c_int;
}

#[cfg(any(
    feature = "pr_exec_live",
    feature = "sv_move",
    all(feature = "sv_phys_walk", not(feature = "world_trace_hw")),
    feature = "sv_main_sound",
    feature = "sv_multicast_hw",
    feature = "sv_main_datagram",
    feature = "sv_send_hw"
))]
mod sv_center;

#[cfg(any(feature = "sv_main_datagram", feature = "sv_send_hw"))]
mod sv_clientdata;

#[cfg(any(feature = "sv_main_sound", feature = "sv_multicast_hw"))]
mod sv_event_wire;

#[cfg(any(
    feature = "sv_main_sound",
    feature = "sv_multicast_hw",
    feature = "sv_main_connect",
    feature = "sv_spawn_hw"
))]
mod sv_precache_index;

#[cfg(any(feature = "sv_main_datagram", feature = "sv_ents_hw"))]
mod sv_artifacts;

#[cfg(any(
    feature = "pr_exec_live",
    feature = "sv_main_connect",
    feature = "sv_main_ents",
    feature = "sv_ents_hw",
    feature = "sv_spawn_hw"
))]
mod sv_appearance;

#[cfg(any(feature = "pr_exec_live", feature = "sv_main_connect", feature = "sv_spawn_hw"))]
mod sv_baseline;

#[cfg(any(all(feature = "host_save", feature = "sv_main_inv"), feature = "sv_main_spawn", feature = "sv_main_ents", feature = "sv_main_init", feature = "sv_main_connect"))]
pub mod sv_settings_h2;

#[cfg(any(feature = "sv_main_spawn", feature = "sv_main_ents", feature = "sv_main_inv", feature = "sv_main_connect"))]
pub mod sv_model_h2;

// Hexen II's sv_main.c sound and particle messages and protocol limits
// (#469 slice A).
#[cfg(feature = "sv_main_sound")]
pub mod sv_main_sound;

#[cfg(any(feature = "sv_main_ents", feature = "sv_send_hw"))]
mod sv_cleanup;

// Hexen II's sv_main.c entity updates (#469 slice B).
#[cfg(feature = "sv_main_ents")]
pub mod sv_main_ents;

// Hexen II's sv_main.c client data and datagrams (#469 slice C):
// SV_ClearDatagram, SV_WriteClientdataToMessage, SV_SendClientDatagram,
// SV_UpdateToReliableMessages, SV_SendNop and SV_SendClientMessages.
#[cfg(feature = "sv_main_datagram")]
pub mod sv_main_datagram;

// Hexen II's sv_main.c connect and signon (#469 slice D).
#[cfg(feature = "sv_main_connect")]
pub mod sv_main_connect;

// E1 / slice E: Hexen II's sv_main.c extended inventory, worldspawn sky,
// level name and savegame helpers (#469 slice E, unit E1).
#[cfg(feature = "sv_main_inv")]
pub mod sv_main_inv;
// E2 / slice E of #469: Hexen II's SV_SpawnServer and the map_checks readout.
#[cfg(feature = "sv_main_spawn")]
pub mod sv_main_spawn;
#[cfg(any(feature = "engine_storage", feature = "sv_main_sound", feature = "sv_main_init",
          feature = "sv_main_spawn", feature = "sv_main_hw", feature = "sv_spawn_hw"))]
mod sv_localmodels;
// Slice F of #469: Hexen II's SV_Init, its console verbs and SV_Edicts.
#[cfg(feature = "sv_main_init")]
pub mod sv_main_init;
// The combined ABI probe also links HexenWorld's incompatible SV_DropClient.
#[cfg(all(feature = "sv_main_init", not(feature = "sv_main_hw")))]
mod host_shutdown;
// Slice G1 of #469: HexenWorld's sv_ents.c fat PVS and packed missile and
// raven updates; slice G2, its packet entities; slice G3, its inventory
// update; slice G4, its player and entity frame, the last of it (hwsv only).
#[cfg(feature = "sv_ents_hw")]
pub mod sv_ents_hw;
// Slice H1 of #469: HexenWorld's sv_main.c scoreboard and userinfo
// functions, SV_CalcPing, SV_FullClientUpdate, SV_ExtractFromUserinfo; slice
// H2, its packet filtering, the addip, removeip, listip and writeip commands,
// SV_SendBan, SV_FilterPacket, the filter list and the filterban cvar; slice
// H3, its connectionless packet handlers, SV_ConnectionlessPacket and the
// replies it dispatches to, SV_CheckLog and the rcon_password cvar; slice
// H4a, its client drop and frame helpers, SV_DropClient, SV_CheckTimeouts,
// SV_GetConsoleCommands, SV_CheckVars and the timeout, zombietime, password
// and spectator_password cvars; slice H4b, its connection request,
// SVC_DirectConnect; slice H4c, its packet reader and server frame,
// SV_ReadPackets and SV_Frame (hwsv only).
#[cfg(feature = "sv_main_hw")]
pub mod sv_main_hw;

// HW startup records the low mark that map changes rewind to.
#[cfg(all(feature = "engine_storage", feature = "sv_main_hw"))]
static mut HOST_HUNKLEVEL: core::ffi::c_int = 0;
#[cfg(all(any(feature = "sv_main_hw", feature = "sv_spawn_hw"),
          not(all(feature = "engine_storage", feature = "sv_main_hw"))))]
extern "C" {
    #[link_name = "host_hunklevel"]
    static mut HOST_HUNKLEVEL: core::ffi::c_int;
}

#[cfg(any(feature = "chase", feature = "sv_user_h2", feature = "pmovetst",
          feature = "world_move", feature = "sv_ucmd_hw"))]
mod movement;
#[cfg(any(feature = "sv_main_sound", feature = "sv_main_spawn", feature = "sv_main_init", feature = "net_main_h2", feature = "net_dgrm_h2", feature = "net_loop_h2", feature = "net_dispatch_h2", feature = "sv_user_h2", feature = "sv_input_h2"))]
pub mod edict_h2;
#[cfg(any(feature = "sv_user_h2", feature = "sv_input_h2"))]
pub mod player_h2;
#[cfg(any(feature = "sv_user_hw", feature = "sv_send_hw", feature = "sv_spawn_hw",
          feature = "sv_ucmd_hw", feature = "sv_ccmds_hw"))]
mod player_hw;
#[cfg(any(feature = "sv_main_sound", feature = "sv_main_spawn", feature = "sv_main_init", feature = "net_main_h2", feature = "net_dgrm_h2", feature = "net_loop_h2", feature = "net_dispatch_h2", feature = "sv_user_h2", feature = "sv_input_h2"))]
pub mod server_client_h2;
#[cfg(feature = "sv_user_h2")]
pub mod sv_user_h2;

// Only the target descriptor is immutable. Its raw pointers address live
// engine state and must never be borrowed across callbacks.
#[allow(unused_macros)]
macro_rules! server_facts {
    ($table:ident $(, $layout:ident, $a:ident, $b:ident, $c:ident, $d:ident)?) => {
        extern "C" {
            static $table: TargetFacts;
        }

        #[inline(always)]
        fn facts() -> &'static TargetFacts {
            // SAFETY: The matching C adapter provides a process-lifetime
            // const table with this module's repr(C) layout.
            unsafe { &$table }
        }

        $(
            #[cfg(feature = "server_layout")]
            #[no_mangle]
            pub static $layout: [usize; 6] = [
                core::mem::size_of::<TargetFacts>(), core::mem::align_of::<TargetFacts>(),
                core::mem::offset_of!(TargetFacts, $a), core::mem::offset_of!(TargetFacts, $b),
                core::mem::offset_of!(TargetFacts, $c), core::mem::offset_of!(TargetFacts, $d),
            ];
        )?
    };
}

// #1152: Hexen II's sv_effect.c, the server side of the client effects.
#[cfg(feature = "sv_effect_h2")]
pub mod sv_effect_h2;
#[cfg(any(feature = "sv_input_h2", feature = "sv_user_hw"))]
mod sv_buttons;
#[cfg(feature = "sv_input_h2")]
pub mod sv_input_h2;
#[cfg(feature = "host_tick")]
mod host_tick;
#[cfg(all(feature = "host_tick", not(feature = "engine_storage")))]
#[path = "../host_tick/src/trace.rs"]
mod tick_trace;
#[cfg(all(feature = "engine_storage", feature = "host_tick", not(feature = "h2ded_target")))]
mod host_render;
#[cfg(all(feature = "engine_storage", feature = "host_tick", not(feature = "h2ded_target")))]
mod host_recovery;
#[cfg(all(feature = "engine_storage", feature = "host_tick"))]
mod host_frame;
#[cfg(all(feature = "engine_storage", feature = "host_tick"))]
mod host_boot;
#[cfg(all(feature = "engine_storage", feature = "sv_main_init"))]
mod host_rules;
#[cfg(any(feature = "sv_main_hw", all(feature = "engine_storage", feature = "sv_main_init")))]
mod ping;
#[cfg(all(feature = "engine_storage", feature = "sv_main_init", not(feature = "h2ded_target")))]
mod host_stats;
#[cfg(all(feature = "engine_storage", feature = "sv_main_init", not(feature = "h2ded_target")))]
mod host_config;
#[cfg(all(feature = "engine_storage", feature = "host_save", feature = "sv_main_inv", not(feature = "h2ded_target")))]
mod host_autosave;
#[cfg(all(feature = "engine_storage", feature = "sv_main_init"))]
mod host_commands;
#[cfg(all(feature = "engine_storage", feature = "sv_main_init", not(feature = "h2ded_target")))]
mod host_client_commands;
#[cfg(all(feature = "engine_storage", feature = "sv_main_init", not(feature = "h2ded_target")))]
mod client_print;
#[cfg(all(feature = "engine_storage", feature = "sv_main_init", not(feature = "h2ded_target")))]
mod cl_init;
#[cfg(all(feature = "engine_storage", feature = "sv_main_init", not(feature = "h2ded_target")))]
mod cl_view;
#[cfg(all(feature = "engine_storage", feature = "sv_main_init", not(feature = "h2ded_target")))]
mod cl_muzzle;
#[cfg(all(feature = "engine_storage", feature = "sv_main_init", not(feature = "h2ded_target")))]
mod cl_punch;
#[cfg(all(feature = "engine_storage", feature = "sv_main_init", not(feature = "h2ded_target")))]
mod host_view;
#[cfg(any(
    all(feature = "engine_storage", feature = "sv_main_init"),
    feature = "sv_ccmds_hw",
    feature = "sv_ucmd_hw"
))]
mod chat_tail;
#[cfg(any(
    all(feature = "engine_storage", feature = "sv_main_init"),
    feature = "sv_ccmds_hw",
    feature = "sv_ucmd_hw"
))]
mod player_commands;
#[cfg(all(feature = "engine_storage", feature = "sv_main_init"))]
mod host_cheats;
#[cfg(all(feature = "engine_storage", feature = "sv_main_init"))]
mod host_chat;
#[cfg(all(feature = "engine_storage", feature = "sv_main_init"))]
mod host_kill;
#[cfg(all(feature = "engine_storage", feature = "sv_main_init"))]
mod host_class;
#[cfg(all(feature = "engine_storage", feature = "sv_main_init"))]
mod host_identity;
#[cfg(all(feature = "engine_storage", feature = "sv_main_init"))]
mod host_map;
#[cfg(any(feature = "host_spawn_replay", all(feature = "engine_storage", feature = "sv_main_init")))]
mod host_spawn;
#[cfg(any(feature = "host_spawn_replay", all(feature = "engine_storage", feature = "sv_main_init")))]
mod host_restart;
#[cfg(all(not(feature = "h2ded_target"), any(feature = "host_spawn_replay", all(feature = "engine_storage", feature = "sv_main_init"))))]
mod host_create;
#[cfg(any(feature = "host_spawn_replay", all(feature = "host_save", feature = "sv_main_inv")))]
mod host_reentry;
#[cfg(all(feature = "engine_storage", feature = "h2ded_target", feature = "host_tick"))]
mod host_dedicated;
#[cfg(all(feature = "engine_storage", feature = "h2ded_target", feature = "host_tick"))]
mod host_fatal;
// The server publishes each recipient before writing its message. Detached
// replay hosts observe the same slot during overflow callbacks.
#[cfg(all(feature = "sv_multicast_hw", feature = "engine_storage"))]
static mut HW_RECIPIENTS: core::ffi::c_uint = 0;
#[cfg(all(any(feature = "sv_multicast_hw", feature = "sv_effect_hw"),
          not(all(feature = "sv_multicast_hw", feature = "engine_storage"))))]
extern "C" {
    #[link_name = "clients_multicast"]
    static mut HW_RECIPIENTS: core::ffi::c_uint;
}

#[cfg(feature = "sv_multicast_hw")]
pub mod sv_multicast_hw;
#[cfg(feature = "sv_send_hw")]
pub mod sv_send_hw;
// #1136: HexenWorld's sv_init.c map spawn (hwsv only).
#[cfg(feature = "sv_spawn_hw")]
pub mod sv_spawn_hw;
// #1153: HexenWorld's sv_effect.c effect encoding (hwsv only).
#[cfg(feature = "sv_effect_hw")]
pub mod sv_effect_hw;
#[cfg(any(feature = "sv_effect_hw", all(feature = "engine_storage", feature = "cl_entities", feature = "cl_parse_h2")))]
mod effect_seed;
// Operator commands set the flood policy that client chat enforces. The
// detached command hosts each supply their own copy of these server slots.
#[cfg(any(feature = "sv_ccmds_hw", feature = "sv_ucmd_hw"))]
mod hw_flood {
    use core::ffi::{c_char, c_int};

    pub const FP_MSG_SIZE: usize = 255;
    #[cfg(feature = "engine_storage")]
    pub static mut FP_MESSAGES: c_int = 4;
    #[cfg(feature = "engine_storage")]
    pub static mut FP_PERSECOND: c_int = 4;
    #[cfg(feature = "engine_storage")]
    pub static mut FP_SECONDSDEAD: c_int = 10;
    #[cfg(feature = "engine_storage")]
    pub static mut FP_MSG: [c_char; FP_MSG_SIZE] = [0; FP_MSG_SIZE];

    #[cfg(not(feature = "engine_storage"))]
    extern "C" {
        #[link_name = "fp_messages"]
        pub static mut FP_MESSAGES: c_int;
        #[link_name = "fp_persecond"]
        pub static mut FP_PERSECOND: c_int;
        #[link_name = "fp_secondsdead"]
        pub static mut FP_SECONDSDEAD: c_int;
        #[link_name = "fp_msg"]
        pub static mut FP_MSG: [c_char; FP_MSG_SIZE];
    }
}

// HW operator settings persist across maps. The server thread writes them
// through localinfo and reads them on a world infokey miss. Detached command
// and VM hosts each supply the original C array.
#[cfg(any(feature = "sv_ccmds_hw", all(feature = "pr_exec_live", feature = "info_str")))]
mod hw_localinfo {
    use core::ffi::c_char;

    pub const MAX_LOCALINFO_STRING: usize = 32768;
    #[cfg(feature = "engine_storage")]
    pub static mut LOCALINFO: [c_char; MAX_LOCALINFO_STRING + 1] = [0; MAX_LOCALINFO_STRING + 1];
    #[cfg(not(feature = "engine_storage"))]
    extern "C" {
        #[link_name = "localinfo"]
        pub static mut LOCALINFO: [c_char; MAX_LOCALINFO_STRING + 1];
    }
}

// #1151: HexenWorld's client string commands and message execution (hwsv only).
#[cfg(feature = "sv_ucmd_hw")]
pub mod sv_ucmd_hw;
// #1171: HexenWorld's operator console commands (hwsv only).
#[cfg(feature = "sv_ccmds_hw")]
pub mod sv_ccmds_hw;
#[cfg(any(feature = "cl_parse_h2", feature = "cl_hw_serverdata", feature = "cl_demo",
          feature = "pr_client", all(feature = "pr_exec_live", feature = "vm_callbacks"),
          all(feature = "net_chan", feature = "sizebuf", not(any(feature = "hwsv_target", feature = "sys_unix_hw"))),
          all(feature = "net_dispatch_h2", not(feature = "h2ded_target"))))]
mod packet_error;

#[cfg(any(feature = "cl_parse_h2", feature = "cl_hw_serverdata",
          all(feature = "net_dgrm_control", not(feature = "h2ded_target")),
          all(feature = "engine_storage", feature = "sv_main_init"),
          feature = "host_spawn_replay", all(feature = "host_save", feature = "sv_main_inv")))]
mod cl_colors;
#[cfg(feature = "cl_hw_serverdata")]
pub mod cl_hw_serverdata;
#[cfg(feature = "cl_hw_serverdata")]
mod cl_join;
#[cfg(feature = "cl_entities_hw")]
pub mod cl_entities_hw;
#[cfg(feature = "cl_entities_hw")]
mod cl_packed_hw;
#[cfg(any(feature = "cl_parse_h2", feature = "cl_entities",
          all(feature = "engine_storage", feature = "sv_main_init", not(feature = "h2ded_target"))))]
mod cl_clock;
#[cfg(feature = "cl_parse_h2")]
pub mod cl_parse_h2;
#[cfg(feature = "cl_parse_h2")]
pub mod cl_tent;
#[cfg(feature = "cl_parse_h2")]
mod stream_kind;
#[cfg(feature = "cl_predict_hw")]
pub mod cl_predict_hw;
#[cfg(any(feature = "cl_entities", all(feature = "cl_parse_h2", feature = "cl_hw_serverdata")))]
mod cl_debris;
#[cfg(any(feature = "render_frame", feature = "render_vis", feature = "cl_entities", feature = "cl_entities_hw",
          all(feature = "cl_parse_h2", feature = "cl_hw_serverdata")))]
mod cl_visible;
#[cfg(feature = "cl_entities")]
pub mod cl_entities;
#[cfg(any(feature = "cl_entities", feature = "pr_exec_live",
          all(feature = "cl_parse_h2", feature = "cl_hw_serverdata")))]
mod orientation;
#[cfg(all(feature = "engine_storage", feature = "cl_entities", feature = "cl_parse_h2"))]
mod cl_storage;
#[cfg(all(feature = "engine_storage", feature = "cl_entities", feature = "cl_parse_h2"))]
mod cl_stream;
#[cfg(any(all(feature = "engine_storage", feature = "cl_entities", feature = "cl_parse_h2"),
          all(not(feature = "engine_storage"), feature = "cl_entities_hw", feature = "cl_hw_serverdata")))]
mod cl_effect;
#[cfg(any(all(feature = "quakefs", not(feature = "engine_storage")), all(feature = "host_save", feature = "sv_main_inv", not(feature = "h2ded_target")), feature = "cl_demo", feature = "net_loop_h2", all(feature = "net_dgrm_h2", not(feature = "h2ded_target"))))]
pub mod client_static;

#[cfg(feature = "cl_demo")]
pub mod cl_demo;
#[cfg(feature = "cl_input")]
mod cl_input;
#[cfg(all(feature = "cl_input", feature = "platform_input"))]
mod cl_buttons;
#[cfg(all(feature = "cl_input", feature = "platform_input"))]
mod cl_motion;
#[cfg(feature = "host_save")]
pub mod host_save;
#[cfg(feature = "host_save")]
mod host_copy;
#[cfg(all(feature = "host_save", feature = "engine_storage", not(feature = "h2ded_target"), not(target_arch = "wasm32")))]
mod host_async;
#[cfg(feature = "cl_content")]
pub mod cl_content;
#[cfg(feature = "chase")]
pub mod chase;
#[cfg(feature = "cdaudio")]
pub mod cdaudio;
#[cfg(any(
    feature = "sv_main_connect",
    feature = "sv_main_datagram",
    feature = "sv_send_hw",
    feature = "sv_main_hw",
    feature = "sv_ucmd_hw",
    feature = "host_spawn_replay",
    all(feature = "engine_storage", feature = "sv_main_init")
))]
mod sv_signon;
#[cfg(any(
    feature = "sv_main_connect",
    feature = "sv_main_init",
    feature = "sv_main_datagram",
    feature = "sv_main_hw",
    feature = "pr_exec_live",
    feature = "sv_send_hw",
    feature = "sv_ucmd_hw",
    feature = "host_spawn_replay"
))]
mod sv_stats;
#[cfg(feature = "sv_quakestats")]
pub mod sv_quakestats;
#[cfg(feature = "sv_redirect_hw")]
pub mod sv_redirect_hw;
#[cfg(any(feature = "lightmap_policy", feature = "cl_parse_h2", feature = "cl_entities", feature = "cl_content", feature = "render_vis"))]
pub mod brush_types;
#[cfg(any(feature = "snd_mix", feature = "snd_playback"))]
pub mod snd_types;
#[cfg(feature = "render_frame")]
pub mod render_frame;
#[cfg(any(feature = "render_frame", all(feature = "engine_storage", feature = "sv_main_init", not(feature = "h2ded_target"))))]
mod cl_palette;
#[cfg(any(feature = "render_frame", all(feature = "engine_storage", feature = "sv_main_init", not(feature = "h2ded_target"))))]
mod cl_gun;
#[cfg(feature = "render_vis")]
pub mod render_vis;
#[cfg(feature = "render_state")]
pub mod render_state;
#[cfg(any(feature = "snd_mix", feature = "playback_client"))]
pub mod snd_mix;
#[cfg(feature = "snd_playback")]
pub mod snd_playback;
#[cfg(feature = "platform_input")]
pub mod platform_input;
#[cfg(feature = "platform_window")]
pub mod platform_window;
#[cfg(feature = "net_win_h2")]
pub mod net_win_h2;
#[cfg(feature = "sys_win")]
pub mod sys_win;
#[cfg(any(feature = "sys_win", all(windows, feature = "sys_files")))]
mod win_path;
#[cfg(any(feature = "sys_win", feature = "sys_unix"))]
mod sys_start;
#[cfg(feature = "sys_unix")]
pub mod sys_unix;
#[cfg(feature = "platform_web")]
pub mod platform_web;

#[cfg(all(feature = "launcher_env", unix, not(target_os = "emscripten")))]
mod launcher_env;
#[cfg(feature = "platform_loader")]
pub mod platform_loader;
#[cfg(feature = "platform_audio")]
pub mod platform_audio;
#[cfg(feature = "sv_user_hw")]
pub mod sv_user_hw;

/// There is exactly one panic handler for every combination of Rust ports.
/// Panics must never unwind through a C caller.
#[cfg(not(feature = "audio_runtime"))]
#[panic_handler]
fn panic(_info: &core::panic::PanicInfo) -> ! {
    unsafe { abort() }
}

/// `compiler_builtins` emits a relocation for this symbol even with
/// `panic = "abort"`. Each target links one staticlib with this definition,
/// rather than multiple per-subsystem archives with duplicate runtimes.
#[cfg(not(feature = "audio_runtime"))]
#[no_mangle]
pub extern "C" fn rust_eh_personality() {}

/// The engine's C callers link against this existing global symbol.
#[cfg(feature = "mathlib")]
#[no_mangle]
pub static mut vec3_origin: mathlib::Vec3 = [0.0, 0.0, 0.0];

#[cfg(all(target_family = "wasm", feature = "platform_web_soft"))]
include!(concat!(env!("OUT_DIR"), "/sincos.rs"));

#[cfg(not(feature = "audio_runtime"))]
extern "C" {
    fn abort() -> !;
}

#[cfg(any(feature = "host_save", feature = "cmd", feature = "quakefs", feature = "sv_main_init",
          feature = "sv_main_hw", feature = "sv_ccmds_hw"))]
pub mod fs_bases;

#[cfg(feature = "quakefs")]
pub mod quakefs;
#[cfg(feature = "quakefs")]
mod lookup_batch;
#[cfg(all(feature = "quakefs", feature = "engine_storage"))]
mod cfgshare;
#[cfg(all(any(feature = "playback_client", any(all(feature = "host_save", feature = "sv_main_inv", not(feature = "h2ded_target")), feature = "net_loop_h2", all(feature = "net_dgrm_h2", not(feature = "h2ded_target")))), not(feature = "quakefs")))]
#[path = "fs_handle.rs"]
pub mod quakefs;

// Steam, GOG and Epic Quake installs for the Quake modes (#1186), searched
// when quake_path is unset.
#[cfg(any(feature = "host_save", feature = "sv_main_sound", feature = "sv_main_spawn", feature = "sv_main_init", feature = "engine_storage", feature = "quakefs", feature = "sys_unix", feature = "host_string", feature = "sys_files"))]
pub mod quakestore;

#[cfg(any(feature = "zone", feature = "cmd", feature = "quakefs", feature = "platform_alsa",
          feature = "sv_main_hw", all(feature = "engine_storage", feature = "host_tick"),
          feature = "sv_main_init", feature = "net_lifecycle_h2", feature = "net_win_h2",
          all(feature = "net_udp_h2", not(windows)), all(feature = "net_udp_hw", any(unix, windows))))]
pub mod host_args;

#[cfg(any(feature = "net_win_h2", feature = "net_udp_h2", all(feature = "net_udp_hw", any(unix, windows))))]
mod net_ipv4;

// net_udp_hw is HexenWorld's transport in hexenwail and hwsv only.
// The integrated client exports its storage as hw_net_* alongside H2.
#[cfg(feature = "net_udp_hw")]
pub mod net_udp_hw;

#[cfg(any(feature = "sv_main_hw", feature = "sv_ents_hw", feature = "sv_send_hw",
          feature = "sv_ucmd_hw", feature = "sv_ccmds_hw", feature = "pr_exec_live"))]
mod hw_score {
    #[cfg(any(feature = "sv_main_hw", feature = "sv_send_hw", feature = "pr_exec_live"))]
    use crate::{c_cast::cvt_c, msg_io::MSG_WriteByte, sizebuf::SizeBufC};

    pub(super) const DM_SIEGE: i32 = 3;

    /// # Safety
    /// The server thread owns the mode and the live defLosses binding slot.
    #[cfg(any(feature = "sv_main_hw", feature = "sv_ents_hw", feature = "sv_send_hw",
              feature = "sv_ucmd_hw", feature = "sv_ccmds_hw"))]
    pub(super) unsafe fn siege(def_losses: *const *mut f32) -> bool {
        // SAFETY: older progs leave the slot null. Never follow its value here.
        unsafe { crate::cvar::hw_game::dmMode.integer == DM_SIEGE && !(*def_losses).is_null() }
    }

    #[cfg(any(feature = "sv_main_hw", feature = "sv_send_hw", feature = "pr_exec_live"))]
    pub(super) fn class_level(class: i32, level: f32) -> i32 {
        crate::hw_class_level::pack(class, cvt_c(level))
    }

    /// Append a scoreboard opcode and two byte fields. A write can roll the
    /// buffer over and run host code, so sample each field only on its turn.
    ///
    /// # Safety
    /// The server thread must keep `msg` live and writable across all three
    /// writes. The field readers must not retain borrows of host state.
    #[cfg(any(feature = "sv_main_hw", feature = "sv_send_hw", feature = "pr_exec_live"))]
    pub(super) unsafe fn write_pair(
        msg: *mut SizeBufC, opcode: i32, first: impl FnOnce() -> i32, second: impl FnOnce() -> i32,
    ) {
        // SAFETY: each write uses the same live sizebuf, not a cached data pointer.
        unsafe {
            crate::sv_stats::write_prefix(|| msg, opcode, first);
            MSG_WriteByte(msg, second());
        }
    }

    /// # Safety
    /// The message is writable and siege progs bind both loss counters.
    #[cfg(any(feature = "sv_main_hw", feature = "sv_send_hw"))]
    pub(super) unsafe fn write_losses(
        msg: *mut SizeBufC, def_losses: *const *mut f32, att_losses: *const *mut f32,
    ) {
        // SAFETY: resolve each live counter after the preceding message write.
        unsafe {
            write_pair(msg, crate::svc_ops::HW_SVC_UPDATESIEGELOSSES,
                || cvt_c(**def_losses), || cvt_c(**att_losses))
        }
    }
}

// Operator commands update these slots between packets. Never borrow a
// master across a send: the transport can change the next destination.
#[cfg(any(feature = "sv_main_hw", feature = "sv_ccmds_hw"))]
mod hw_server {
    use crate::{CFile, NetAdrC};
    pub const MAX_MASTERS: usize = 8;
    pub const STATFRAMES: i32 = 100;

    #[cfg(feature = "engine_storage")]
    pub static mut MASTERS: [NetAdrC; MAX_MASTERS] = [NetAdrC { ip: [0; 4], port: 0, pad: 0 }; MAX_MASTERS];
    // sv_send.c writes console text; pr_cmds.c writes frag records.
    #[cfg(feature = "engine_storage")]
    #[no_mangle]
    pub static mut sv_logfile: *mut CFile = core::ptr::null_mut();
    #[cfg(feature = "engine_storage")]
    #[no_mangle]
    pub static mut sv_fraglogfile: *mut CFile = core::ptr::null_mut();

    #[cfg(not(feature = "engine_storage"))]
    extern "C" {
        #[link_name = "master_adr"]
        pub static mut MASTERS: [NetAdrC; MAX_MASTERS];
        pub static mut sv_logfile: *mut CFile;
        pub static mut sv_fraglogfile: *mut CFile;
    }
}

// The integrated transport exports HWNET_*; isolated hwsv hosts supply
// the original NET_* symbols, distinct from the H2 socket interface.
#[cfg(any(feature = "sv_main_hw", feature = "sv_ccmds_hw"))]
#[cfg(all(feature = "net_udp_hw", any(unix, windows)))]
mod hw_transport {
    pub use crate::net_udp_hw::{HWNET_AdrToString as NET_AdrToString, HWNET_SendPacket as NET_SendPacket};
    #[cfg(feature = "sv_main_hw")]
    pub(crate) use crate::net_udp_hw::{FROM, MESSAGE};
    #[cfg(feature = "sv_ccmds_hw")]
    pub(crate) use crate::net_udp_hw::LOCAL;
    #[cfg(feature = "sv_main_hw")]
    pub use crate::net_udp_hw::{HWNET_CompareAdr as NET_CompareAdr, HWNET_GetPacket as NET_GetPacket,
        HWNET_Init as NET_Init, HWNET_Shutdown as NET_Shutdown};
    #[cfg(feature = "sv_ccmds_hw")]
    pub use crate::net_udp_hw::{HWNET_BaseAdrToString as NET_BaseAdrToString, HWNET_StringToAdr as NET_StringToAdr};
}
#[cfg(any(feature = "sv_main_hw", feature = "sv_ccmds_hw"))]
#[cfg(not(all(feature = "net_udp_hw", any(unix, windows))))]
mod hw_transport {
    use crate::NetAdrC;
    use core::ffi::{c_char, c_int, c_void};
    extern "C" {
        pub fn NET_SendPacket(length: c_int, data: *mut c_void, to: *const NetAdrC);
        pub fn NET_AdrToString(a: *const NetAdrC) -> *const c_char;
    }
    #[cfg(feature = "sv_main_hw")]
    extern "C" {
        #[link_name = "net_from"]
        pub static mut FROM: NetAdrC;
        #[link_name = "net_message"]
        pub static mut MESSAGE: crate::sizebuf::SizeBufC;
        pub fn NET_Init(port: c_int);
        pub fn NET_Shutdown();
        pub fn NET_CompareAdr(a: *const NetAdrC, b: *const NetAdrC) -> c_int;
        pub fn NET_GetPacket() -> c_int;
    }
    #[cfg(feature = "sv_ccmds_hw")]
    extern "C" {
        #[link_name = "net_local_adr"]
        pub static mut LOCAL: NetAdrC;
        pub fn NET_StringToAdr(s: *const c_char, a: *mut NetAdrC) -> c_int;
        pub fn NET_BaseAdrToString(a: *const NetAdrC) -> *const c_char;
    }
}

// HexenWorld's channel layer: the packet header, the reliable queue and the
// bandwidth choke above the transport.  It shares the sizebuf ABI (net_message
// and the channel's own buffers) and the cvar ABI (its two cvars), and like the
// transport it is built into hexenwail and hwsv only.
#[cfg(feature = "net_chan")]
pub mod net_chan;

#[cfg(feature = "net_dgrm_h2")]
pub mod net_dgrm_h2;

#[cfg(any(feature = "pmovetst", feature = "cl_predict_hw"))]
mod physent;
#[cfg(feature = "pmovetst")]
pub mod pmovetst;
#[cfg(feature = "pmove")]
pub mod pmove;
#[cfg(feature = "net_main_h2")]
pub mod net_main_h2;
#[cfg(feature = "net_dispatch_h2")]
pub mod net_dispatch_h2;
#[cfg(feature = "net_dispatch_h2")]
pub mod net_state_h2;
#[cfg(feature = "net_lifecycle_h2")]
pub mod net_lifecycle_h2;

#[cfg(any(feature = "sv_main_sound", feature = "sv_main_spawn", feature = "sv_main_init", feature = "sv_user_h2", feature = "sv_input_h2", feature = "net_win_h2", feature = "net_loop_h2", feature = "net_bsd_h2", feature = "net_udp_h2", feature = "net_dgrm_h2", feature = "net_main_h2"))]
pub mod net_loop_h2;
#[cfg(any(feature = "net_win_h2", feature = "net_bsd_h2", feature = "net_dgrm_h2"))]
pub mod net_bsd_h2;
#[cfg(any(feature = "net_dgrm_control", feature = "net_win_h2", all(feature = "net_udp_h2", not(windows)), all(feature = "net_udp_hw", any(unix, windows))))]
mod net_udp_socket;
#[cfg(any(feature = "net_win_h2", all(feature = "net_udp_h2", not(windows))))]
pub mod net_udp_h2;
