// SPDX-License-Identifier: GPL-2.0-or-later
//
// rtlights_parse.rs -- realtime lights extracted from a map's entity lump or
// .rtlights sidecar, translated from engine/h2shared/r_rtlights_parse.c.
//
// Copyright (C) 2026  Contributors of the uHexen2 project
// Copyright (C) 2026 Hexenwail contributors.

#![deny(unsafe_op_in_unsafe_fn)]

use core::ffi::{c_char, c_int, CStr};
use core::ptr::addr_of_mut;
use core::slice;

pub use core_parse::{RtLight, RtWorld};

extern "C" {
    fn strtod(nptr: *const c_char, endptr: *mut *mut c_char) -> f64;
    fn strtof(nptr: *const c_char, endptr: *mut *mut c_char) -> f32;
}

fn c_strtod(s: &CStr) -> (f64, usize) {
    let ptr = s.as_ptr();
    let mut end: *mut c_char = core::ptr::null_mut();
    // SAFETY: `s` is NUL-terminated; `strtod` only reads up to the NUL and
    // stores a pointer within `s` into `end`.
    let val = unsafe { strtod(ptr, &mut end) };
    let consumed = if end.is_null() {
        0
    } else {
        // SAFETY: `end` points into the same allocation as `ptr`, at or after `ptr`.
        unsafe { end.offset_from(ptr) as usize }
    };
    (val, consumed)
}

fn c_strtof(s: &CStr) -> (f32, usize) {
    let ptr = s.as_ptr();
    let mut end: *mut c_char = core::ptr::null_mut();
    // SAFETY: `s` is NUL-terminated; `strtof` only reads up to the NUL and
    // stores a pointer within `s` into `end`.
    let val = unsafe { strtof(ptr, &mut end) };
    let consumed = if end.is_null() {
        0
    } else {
        // SAFETY: `end` points into the same allocation as `ptr`, at or after `ptr`.
        unsafe { end.offset_from(ptr) as usize }
    };
    (val, consumed)
}

#[forbid(unsafe_code)]
pub(crate) mod core_parse {
    use core::ffi::{c_char, c_int, CStr};

    use crate::libm_math::{cos, sin, sqrt, sqrtf};

    pub const RTL_MAX_ENTITIES: usize = 8192;
    pub const RTL_NAME: usize = 32;

    pub const RTL_DEFAULT_LIGHT: f32 = 300.0;
    pub const RTL_SCALECOS: f32 = 0.5;
    pub const RTL_SPOT_DEFAULT_HALF: f32 = 20.0;
    pub const RTL_FIRST_SWITCH_STYLE: usize = 32;
    pub const RTL_MAX_STYLE: usize = 255;

    pub const RTL_MAX_SUBMODELS: usize = 4096;
    pub const RTL_MAX_RADIUS: f32 = 4096.0;

    pub const RTL_CORONA_SOURCE: f32 = 1.0;
    pub const RTL_CORONA_SIZE: f32 = 0.25;
    pub const RTL_PFLAGS_NOSHADOW: c_int = 1;
    pub const RTL_PFLAGS_CORONA: c_int = 2;

    pub const RTL_FORMULA_LINEAR: c_int = 0;
    pub const RTL_FORMULA_INVERSE: c_int = 1;
    pub const RTL_FORMULA_INVERSE2: c_int = 2;
    pub const RTL_FORMULA_NONE: c_int = 3;
    pub const RTL_FORMULA_INVERSE2B: c_int = 5;

    pub const RTL_SPOT: c_int = 1;
    pub const RTL_COLORED: c_int = 2;
    pub const RTL_TORCHCOLOR: c_int = 4;
    pub const RTL_DARK: c_int = 8;
    pub const RTL_NOSHADOW: c_int = 32;

    pub const RTW_SUN: c_int = 1;
    pub const RTW_MINLIGHT: c_int = 2;
    pub const RTW_EXTRAS: c_int = 4;
    pub const RTW_MODERN: c_int = 8;
    pub const RTW_TRUNCATED: c_int = 16;
    pub const RTW_STYLE_OVERFLOW: c_int = 32;

    pub const RTL_TOKEN: usize = 1024;
    const M_PI: f64 = 3.14159265358979323846;

    #[repr(C)]
    #[derive(Clone, Copy)]
    pub struct RtLight {
        pub origin: [f32; 3],
        pub light: f32,
        pub radius: f32,
        pub color: [f32; 3],
        pub spotdir: [f32; 3],
        pub spotcos: f32,
        pub anglescale: f32,
        pub atten: f32,
        pub formula: c_int,
        pub style: c_int,
        pub flags: c_int,
        pub entnum: c_int,
        pub leaf: c_int,
        pub corona: f32,
        pub coronasize: f32,
        pub fademin: f32,
        pub fademax: f32,
        pub viewfade: f32,
        pub classname: [c_char; RTL_NAME],
    }

    impl RtLight {
        pub const ZERO: Self = Self {
            origin: [0.0; 3],
            light: 0.0,
            radius: 0.0,
            color: [0.0; 3],
            spotdir: [0.0; 3],
            spotcos: 0.0,
            anglescale: 0.0,
            atten: 0.0,
            formula: 0,
            style: 0,
            flags: 0,
            entnum: 0,
            leaf: 0,
            corona: 0.0,
            coronasize: 0.0,
            fademin: 0.0,
            fademax: 0.0,
            viewfade: 0.0,
            classname: [0; RTL_NAME],
        };
    }

    #[repr(C)]
    #[derive(Clone, Copy)]
    pub struct RtWorld {
        pub numlights: c_int,
        pub numentities: c_int,
        pub overflow: c_int,
        pub badrows: c_int,
        pub firstbad: c_int,
        pub flags: c_int,
        pub numsuns: c_int,
        pub minlight: f32,
        pub minlight_color: [f32; 3],
        pub sunlight: f32,
        pub sun_color: [f32; 3],
        pub sun_dir: [f32; 3],
        pub sun_anglescale: f32,
        pub casters: [u8; RTL_MAX_SUBMODELS / 8],
        pub numcasters: c_int,
    }

    impl RtWorld {
        pub const ZERO: Self = Self {
            numlights: 0,
            numentities: 0,
            overflow: 0,
            badrows: 0,
            firstbad: 0,
            flags: 0,
            numsuns: 0,
            minlight: 0.0,
            minlight_color: [0.0; 3],
            sunlight: 0.0,
            sun_color: [0.0; 3],
            sun_dir: [0.0; 3],
            sun_anglescale: 0.0,
            casters: [0; RTL_MAX_SUBMODELS / 8],
            numcasters: 0,
        };
    }

    #[derive(Clone, Copy)]
    struct NameSpan {
        start: usize,
        len: usize,
    }

    impl NameSpan {
        const ZERO: Self = Self { start: 0, len: 0 };
    }

    #[derive(Clone, Copy)]
    struct RtlEnt {
        classname: [u8; RTL_NAME],
        target: NameSpan,
        targetname: NameSpan,
        origin: [f32; 3],
        light: f32,
        ulight: f32,
        plight: f32,
        haslight: bool,
        hasulight: bool,
        hasplight: bool,
        wait: f32,
        falloff: f32,
        delay: c_int,
        sun: bool,
        angle: f32,
        mangle: [f32; 3],
        hasmangle: bool,
        color: [f32; 3],
        hascolor: bool,
        anglescale: f32,
        style: c_int,
        surface: bool,
        submodel: c_int,
        shadow: bool,
        corona: f32,
        coronasize: f32,
        hascorona: bool,
        hascoronasize: bool,
        pflags: c_int,
        islight: bool,
    }

    impl RtlEnt {
        const ZERO: Self = Self {
            classname: [0; RTL_NAME],
            target: NameSpan::ZERO,
            targetname: NameSpan::ZERO,
            origin: [0.0; 3],
            light: 0.0,
            ulight: 0.0,
            plight: 0.0,
            haslight: false,
            hasulight: false,
            hasplight: false,
            wait: 0.0,
            falloff: 0.0,
            delay: 0,
            sun: false,
            angle: 0.0,
            mangle: [0.0; 3],
            hasmangle: false,
            color: [0.0; 3],
            hascolor: false,
            anglescale: 0.0,
            style: 0,
            surface: false,
            submodel: 0,
            shadow: false,
            corona: 0.0,
            coronasize: 0.0,
            hascorona: false,
            hascoronasize: false,
            pflags: 0,
            islight: false,
        };
    }

    pub struct ParseScratch {
        ents: [RtlEnt; RTL_MAX_ENTITIES],
        pub tok: [u8; RTL_TOKEN],
        key: [u8; RTL_TOKEN],
        value: [u8; RTL_TOKEN],
    }

    impl ParseScratch {
        pub const ZERO: Self = Self {
            ents: [RtlEnt::ZERO; RTL_MAX_ENTITIES],
            tok: [0; RTL_TOKEN],
            key: [0; RTL_TOKEN],
            value: [0; RTL_TOKEN],
        };
    }

    #[inline]
    fn is_c_space(b: u8) -> bool {
        b == b' ' || (0x09..=0x0d).contains(&b)
    }

    #[inline]
    fn is_row_space(b: u8) -> bool {
        matches!(b, b' ' | b'\t' | 0x0b | 0x0c)
    }

    #[inline]
    fn is_finite_f32(value: f32) -> bool {
        (value.to_bits() & 0x7f80_0000) != 0x7f80_0000
    }

    #[inline]
    fn name_equal(buf: &[u8], a: NameSpan, b: NameSpan) -> bool {
        a.len == b.len && buf[a.start..a.start + a.len] == buf[b.start..b.start + b.len]
    }

    fn copy_name_u8(dst: &mut [u8; RTL_NAME], src: &[u8]) {
        let mut i = 0;
        while i < RTL_NAME - 1 && i < src.len() && src[i] != 0 {
            dst[i] = src[i];
            i += 1;
        }
        dst[i] = 0;
    }

    fn copy_name_cchar(dst: &mut [c_char; RTL_NAME], src: &[u8]) {
        let mut i = 0;
        while i < RTL_NAME - 1 && i < src.len() && src[i] != 0 {
            dst[i] = src[i] as c_char;
            i += 1;
        }
        dst[i] = 0;
    }

    fn cstr_slice(buf: &[u8; RTL_NAME]) -> &[u8] {
        let mut len = 0;
        while len < RTL_NAME && buf[len] != 0 {
            len += 1;
        }
        &buf[..len]
    }

    fn tok_cstr(buf: &[u8], start: usize, len: usize) -> &CStr {
        CStr::from_bytes_until_nul(&buf[start..=len]).unwrap_or(c"")
    }

    /// `COM_Parse`-compatible tokenizer matching `RTL_Token`.
    /// Returns `(next_pos, tok_len, span)` on success, or `None` at EOF.
    fn rtl_token(
        data: &[u8],
        mut pos: usize,
        tok: &mut [u8; RTL_TOKEN],
    ) -> Option<(usize, usize, NameSpan)> {
        tok[0] = 0;
        let len_data = data.len();
        loop {
            while pos < len_data && data[pos] <= b' ' {
                if data[pos] == 0 {
                    return None;
                }
                pos += 1;
            }
            if pos >= len_data {
                return None;
            }
            let c = data[pos];
            if c == b'/' && pos + 1 < len_data && data[pos + 1] == b'/' {
                while pos < len_data && data[pos] != 0 && data[pos] != b'\r' && data[pos] != b'\n'
                {
                    pos += 1;
                }
                continue;
            }
            if c == b'/' && pos + 1 < len_data && data[pos + 1] == b'*' {
                pos += 2;
                while pos < len_data && data[pos] != 0 {
                    if data[pos] == b'*' && pos + 1 < len_data && data[pos + 1] == b'/' {
                        pos += 2;
                        break;
                    }
                    pos += 1;
                }
                continue;
            }
            let span_start = pos + usize::from(c == b'"');
            let mut out_len = 0usize;
            if c == b'"' {
                pos += 1;
                loop {
                    let ch = if pos < len_data { data[pos] } else { 0 };
                    if ch != 0 {
                        pos += 1;
                    }
                    if ch == b'"' || ch == 0 {
                        let span_len = pos - span_start - usize::from(ch != 0);
                        tok[out_len] = 0;
                        return Some((
                            pos,
                            out_len,
                            NameSpan {
                                start: span_start,
                                len: span_len,
                            },
                        ));
                    }
                    if out_len < RTL_TOKEN - 1 {
                        tok[out_len] = ch;
                        out_len += 1;
                    }
                }
            }
            let mut ch = c;
            loop {
                if out_len < RTL_TOKEN - 1 {
                    tok[out_len] = ch;
                    out_len += 1;
                }
                pos += 1;
                ch = if pos < len_data { data[pos] } else { 0 };
                if ch <= b' ' {
                    break;
                }
            }
            let span_len = pos - span_start;
            tok[out_len] = 0;
            return Some((
                pos,
                out_len,
                NameSpan {
                    start: span_start,
                    len: span_len,
                },
            ));
        }
    }

    /// Parse base-10 integer matching `RTL_Integer` (`strtoll(s, NULL, 10)`
    /// clamped by `INT_MIN..=INT_MAX`, returning 0 on out-of-range or no digits).
    pub(crate) fn rtl_integer(value: &[u8]) -> c_int {
        let mut i = 0;
        while i < value.len() && is_c_space(value[i]) {
            i += 1;
        }
        if i >= value.len() {
            return 0;
        }
        let mut neg = false;
        if value[i] == b'-' {
            neg = true;
            i += 1;
        } else if value[i] == b'+' {
            i += 1;
        }
        let limit: u64 = if neg {
            (i32::MAX as u64) + 1
        } else {
            i32::MAX as u64
        };
        let mut acc: u64 = 0;
        let mut any = false;
        while i < value.len() && value[i].is_ascii_digit() {
            any = true;
            let d = (value[i] - b'0') as u64;
            if acc > limit {
                return 0;
            }
            acc = acc.saturating_mul(10).saturating_add(d);
            if acc > limit {
                return 0;
            }
            i += 1;
        }
        if !any {
            return 0;
        }
        if neg {
            if acc == (i32::MAX as u64) + 1 {
                i32::MIN
            } else {
                -(acc as c_int)
            }
        } else {
            acc as c_int
        }
    }

    /// Parse inline brush submodel `"*n"` (`1..RTL_MAX_SUBMODELS`, no zero padding).
    pub(crate) fn rtl_submodel(name: &[u8]) -> c_int {
        if name.len() < 2 || name[0] != b'*' || name[1] == b'0' {
            return 0;
        }
        let mut n: usize = 0;
        for &b in &name[1..] {
            if !b.is_ascii_digit() {
                return 0;
            }
            n = n * 10 + (b - b'0') as usize;
            if n >= RTL_MAX_SUBMODELS {
                return 0;
            }
        }
        n as c_int
    }

    pub(crate) fn parse_c_f64(s: &CStr) -> (f64, usize) {
        super::c_strtod(s)
    }

    pub(crate) fn parse_c_f32(s: &CStr) -> (f32, usize) {
        super::c_strtof(s)
    }

    fn rtl_number(value: &CStr) -> f32 {
        let f = parse_c_f64(value).0 as f32;
        if is_finite_f32(f) {
            f
        } else {
            0.0
        }
    }

    fn rtl_vec3(s: &CStr) -> Option<[f32; 3]> {
        let bytes = s.to_bytes_with_nul();
        let (a, n1) = parse_c_f64(s);
        if n1 == 0 {
            return None;
        }
        let s2 = CStr::from_bytes_with_nul(&bytes[n1..]).ok()?;
        let (b, n2) = parse_c_f64(s2);
        if n2 == 0 {
            return None;
        }
        let s3 = CStr::from_bytes_with_nul(&bytes[n1 + n2..]).ok()?;
        let (c, n3) = parse_c_f64(s3);
        if n3 == 0 {
            return None;
        }
        let (fa, fb, fc) = (a as f32, b as f32, c as f32);
        if !is_finite_f32(fa) || !is_finite_f32(fb) || !is_finite_f32(fc) {
            return None;
        }
        Some([fa, fb, fc])
    }

    fn rtl_color_scale(c: &mut [f32; 3]) {
        if c[0] > 1.0 || c[1] > 1.0 || c[2] > 1.0 {
            c[0] /= 255.0;
            c[1] /= 255.0;
            c[2] /= 255.0;
        }
    }

    fn rtl_mangle_dir(m: [f32; 3]) -> [f32; 3] {
        let y = (m[0] as f64) * (M_PI / 180.0);
        let p = (m[1] as f64) * (M_PI / 180.0);
        [
            (cos(y) * cos(p)) as f32,
            (sin(y) * cos(p)) as f32,
            sin(p) as f32,
        ]
    }

    fn rtl_target_dir(from: [f32; 3], to: [f32; 3]) -> Option<[f32; 3]> {
        let x = (to[0] as f64) - (from[0] as f64);
        let y = (to[1] as f64) - (from[1] as f64);
        let z = (to[2] as f64) - (from[2] as f64);
        let len = sqrt(x * x + y * y + z * z);
        if len == 0.0 {
            return None;
        }
        let scale = 1.0 / len;
        Some([(x * scale) as f32, (y * scale) as f32, (z * scale) as f32])
    }

    fn rtl_key_nonzero(value: &CStr) -> bool {
        rtl_number(value) != 0.0
    }

    fn rtl_torch_class(c: &[u8]) -> bool {
        c.starts_with(b"light_flame")
            || c.starts_with(b"light_torch")
            || c == b"light_gem"
            || c == b"light_candle"
            || c == b"light_lantern"
    }

    fn rtl_corona_class(c: &[u8]) -> bool {
        rtl_torch_class(c) || c == b"light_globe" || c == b"light_newfire"
    }

    fn rtl_clamp01(f: f32) -> f32 {
        if f < 0.0 {
            0.0
        } else if f > 1.0 {
            1.0
        } else {
            f
        }
    }

    fn rtl_reach(light: f32, formula: c_int, atten: f32) -> f32 {
        let a = light.abs();
        let r = match formula {
            RTL_FORMULA_INVERSE => 64.0f32 * a / atten,
            RTL_FORMULA_INVERSE2 => sqrtf(8192.0f32 * a) / atten,
            RTL_FORMULA_INVERSE2B => {
                let r = (sqrtf(8192.0f32 * a) - 128.0f32) / atten;
                if r < 0.0 {
                    0.0
                } else {
                    r
                }
            }
            RTL_FORMULA_NONE => RTL_MAX_RADIUS,
            _ => a / atten,
        };
        if r < RTL_MAX_RADIUS {
            r
        } else {
            RTL_MAX_RADIUS
        }
    }

    fn rtl_reset_world(world: &mut RtWorld) {
        *world = RtWorld::ZERO;
        world.sun_dir[2] = -1.0;
        world.sun_color = [1.0, 1.0, 1.0];
        world.minlight_color = [1.0, 1.0, 1.0];
    }

    fn rtl_read_entity(
        data: &[u8],
        mut pos: usize,
        e: &mut RtlEnt,
        isworld: bool,
        world: &mut RtWorld,
        world_anglescale: &mut f32,
        modern: &mut bool,
        key_buf: &mut [u8; RTL_TOKEN],
        val_buf: &mut [u8; RTL_TOKEN],
    ) -> Option<usize> {
        *e = RtlEnt::ZERO;
        e.anglescale = -1.0;
        loop {
            let (next_pos, key_len, _) = rtl_token(data, pos, key_buf)?;
            pos = next_pos;
            let key = &key_buf[..key_len];
            if key == b"}" {
                return Some(pos);
            }
            let (next_pos, val_len, span) = rtl_token(data, pos, val_buf)?;
            pos = next_pos;
            let value = &val_buf[..val_len];
            let value_c = tok_cstr(val_buf, 0, val_len);

            if key.first() == Some(&b'_') {
                *modern = true;
            }

            if key == b"classname" {
                copy_name_u8(&mut e.classname, value);
            } else if key == b"target" {
                e.target = span;
            } else if key == b"targetname" {
                e.targetname = span;
            } else if key == b"origin" {
                if let Some(v) = rtl_vec3(value_c) {
                    e.origin = v;
                }
            } else if key == b"style" {
                e.style = rtl_integer(value);
                if e.style < 0 || e.style > RTL_MAX_STYLE as c_int {
                    e.style = 0;
                }
            } else if key == b"angle" {
                e.angle = rtl_number(value_c);
            } else if key == b"mangle" {
                if let Some(v) = rtl_vec3(value_c) {
                    e.mangle = v;
                    e.hasmangle = true;
                } else {
                    e.hasmangle = false;
                }
            } else if key == b"_color" {
                if let Some(v) = rtl_vec3(value_c) {
                    e.color = v;
                    e.hascolor = true;
                }
            } else if key == b"_anglescale" || key == b"_anglesense" {
                e.anglescale = rtl_number(value_c);
            } else if key == b"_surface" {
                e.surface = !value.is_empty();
            } else if key == b"model" {
                e.submodel = rtl_submodel(value);
            } else if key == b"_shadow" {
                e.shadow = rtl_number(value_c) > 0.0;
            } else if key == b"light" {
                e.light = rtl_number(value_c);
                e.haslight = true;
            } else if key == b"_light" {
                e.ulight = rtl_number(value_c);
                e.hasulight = true;
            } else if key.starts_with(b"light") {
                if !e.hasplight {
                    e.plight = rtl_number(value_c);
                    e.hasplight = true;
                }
            } else if key == b"wait" {
                e.wait = rtl_number(value_c);
            } else if key == b"delay" {
                e.delay = rtl_integer(value);
            } else if key == b"_falloff" {
                e.falloff = rtl_number(value_c);
            } else if key == b"_sun" {
                e.sun = rtl_key_nonzero(value_c);
            } else if key == b"_corona" {
                e.corona = rtl_number(value_c);
                e.hascorona = true;
            } else if key == b"_coronasize" {
                e.coronasize = rtl_number(value_c);
                e.hascoronasize = true;
            } else if key == b"pflags" {
                e.pflags = rtl_integer(value);
            }

            if !isworld {
                continue;
            }

            if key == b"_sunlight" {
                world.sunlight = rtl_number(value_c);
            } else if key == b"_sun_mangle" || key == b"_sunlight_mangle" {
                if let Some(v) = rtl_vec3(value_c) {
                    world.sun_dir = rtl_mangle_dir(v);
                }
            } else if key == b"_sunlight_color" {
                if let Some(mut v) = rtl_vec3(value_c) {
                    rtl_color_scale(&mut v);
                    world.sun_color = v;
                }
            } else if key == b"_minlight" {
                world.minlight = rtl_number(value_c);
            } else if key == b"_minlight_color" {
                if let Some(mut v) = rtl_vec3(value_c) {
                    rtl_color_scale(&mut v);
                    world.minlight_color = v;
                }
            } else if key == b"_anglescale" || key == b"_anglesense" {
                *world_anglescale = e.anglescale;
            } else if key == b"_sunlight2" || key == b"_sunlight3" || key == b"_bounce" {
                if rtl_key_nonzero(value_c) {
                    world.flags |= RTW_EXTRAS;
                }
            }
        }
    }

    pub fn parse_entities(
        ents: Option<&[u8]>,
        litcolors: bool,
        out: &mut [RtLight],
        world: &mut RtWorld,
        scratch: &mut ParseScratch,
    ) -> c_int {
        let mut switchnames = [NameSpan::ZERO; RTL_MAX_STYLE + 1];
        let mut world_anglescale = RTL_SCALECOS;
        let mut sun_anglescale = -1.0f32;
        let mut n = 0usize;
        let mut nswitch = 0usize;
        let mut modern = false;

        rtl_reset_world(world);

        let ents = match ents {
            Some(mut b) => {
                if b.starts_with(b"\xEF\xBB\xBF") {
                    b = &b[3..];
                }
                Some(b)
            }
            None => None,
        };

        let mut pos = 0usize;
        let mut ents_active = ents;

        // Pass 1: every entity, in lump order.
        while let Some(data) = ents_active {
            if n >= RTL_MAX_ENTITIES {
                break;
            }
            let Some((next_pos, tok_len, _)) = rtl_token(data, pos, &mut scratch.tok) else {
                ents_active = None;
                break;
            };
            if &scratch.tok[..tok_len] != b"{" {
                ents_active = Some(data);
                pos = next_pos;
                break;
            }
            pos = next_pos;
            let mut entity_modern = false;
            let Some(after_ent) = rtl_read_entity(
                data,
                pos,
                &mut scratch.ents[n],
                n == 0,
                world,
                &mut world_anglescale,
                &mut entity_modern,
                &mut scratch.key,
                &mut scratch.value,
            ) else {
                if n == 0 {
                    rtl_reset_world(world);
                    world_anglescale = RTL_SCALECOS;
                }
                ents_active = None;
                break;
            };
            pos = after_ent;
            modern |= entity_modern;
            let e = &mut scratch.ents[n];
            e.islight = e.classname.starts_with(b"light");
            if e.shadow && e.submodel != 0 {
                let sub = e.submodel as usize;
                let byte = &mut world.casters[sub >> 3];
                let mask = 1u8 << (sub & 7);
                if (*byte & mask) == 0 {
                    *byte |= mask;
                    world.numcasters += 1;
                }
            }
            n += 1;
        }
        world.numentities = n as c_int;
        if n == RTL_MAX_ENTITIES {
            if let Some(data) = ents_active {
                if let Some((_, tok_len, _)) = rtl_token(data, pos, &mut scratch.tok) {
                    if &scratch.tok[..tok_len] == b"{" {
                        world.flags |= RTW_TRUNCATED;
                    }
                }
            }
        }
        if modern {
            world.flags |= RTW_MODERN;
        }

        let buf = ents.unwrap_or(&[]);

        // Intensity (needs dialect) and LightStyleForTargetname, in entity order.
        for i in 0..n {
            let e = &mut scratch.ents[i];
            if i == 0 && cstr_slice(&e.classname) == b"worldspawn" {
                if e.haslight && world.minlight == 0.0 {
                    world.minlight = e.light;
                }
            }
            if !e.islight {
                continue;
            }
            if !e.haslight {
                if e.hasulight {
                    e.light = e.ulight;
                } else if e.hasplight && !modern {
                    e.light = e.plight;
                }
            }
            if e.light == 0.0 {
                e.light = RTL_DEFAULT_LIGHT;
            }
            if e.targetname.len != 0 && e.style == 0 {
                let mut j = 0;
                while j < nswitch {
                    if name_equal(buf, switchnames[j], e.targetname) {
                        break;
                    }
                    j += 1;
                }
                if j == nswitch && RTL_FIRST_SWITCH_STYLE + nswitch <= RTL_MAX_STYLE {
                    switchnames[nswitch] = e.targetname;
                    nswitch += 1;
                }
                if j < nswitch {
                    e.style = (RTL_FIRST_SWITCH_STYLE + j) as c_int;
                } else {
                    world.flags |= RTW_STYLE_OVERFLOW;
                }
            }
        }

        // Pass 2: match targets in entity order, then emit each light.
        world.numlights = 0;
        for i in 0..n {
            let target = scratch.ents[i].target;
            let mut j = n;
            if target.len != 0 {
                j = 0;
                while j < n {
                    if name_equal(buf, scratch.ents[j].targetname, target) {
                        break;
                    }
                    j += 1;
                }
                if j < n && scratch.ents[j].style != 0 {
                    scratch.ents[i].style = scratch.ents[j].style;
                }
            }
            let e = scratch.ents[i];
            if !e.islight {
                continue;
            }
            if e.surface {
                world.flags |= RTW_EXTRAS;
                continue;
            }

            let mut dir = [0.0f32; 3];
            let mut aimed = false;
            if j < n {
                if let Some(d) = rtl_target_dir(e.origin, scratch.ents[j].origin) {
                    dir = d;
                    aimed = true;
                }
            }
            if !aimed && e.hasmangle {
                dir = rtl_mangle_dir(e.mangle);
                aimed = true;
            }

            if modern && e.sun {
                world.numsuns += 1;
                if world.sunlight == 0.0 {
                    world.sunlight = e.light;
                    if aimed {
                        world.sun_dir = dir;
                    }
                    if e.hascolor {
                        let mut c = e.color;
                        rtl_color_scale(&mut c);
                        world.sun_color = c;
                    }
                    sun_anglescale = e.anglescale;
                }
                continue;
            }

            if (world.numlights as usize) >= out.len() {
                world.overflow += 1;
                continue;
            }
            let slot = world.numlights as usize;
            world.numlights += 1;
            let l = &mut out[slot];
            *l = RtLight::ZERO;
            l.origin = e.origin;
            l.light = e.light;
            l.style = e.style;
            l.entnum = i as c_int;
            copy_name_cchar(&mut l.classname, &e.classname);
            l.anglescale = rtl_clamp01(if e.anglescale >= 0.0 {
                e.anglescale
            } else {
                world_anglescale
            });
            if e.light < 0.0 {
                l.flags |= RTL_DARK;
            }
            if (e.pflags & RTL_PFLAGS_NOSHADOW) != 0 {
                l.flags |= RTL_NOSHADOW;
            }
            let cname = cstr_slice(&e.classname);
            if e.hascorona {
                l.corona = if e.corona > 0.0 { e.corona } else { 0.0 };
            } else if (e.pflags & RTL_PFLAGS_CORONA) != 0 {
                l.corona = 1.0;
            } else {
                l.corona = if rtl_corona_class(cname) {
                    RTL_CORONA_SOURCE
                } else {
                    0.0
                };
            }
            l.coronasize = if e.hascoronasize && e.coronasize > 0.0 {
                e.coronasize
            } else {
                RTL_CORONA_SIZE
            };

            l.formula = RTL_FORMULA_LINEAR;
            l.atten = 1.0;
            if modern {
                if e.delay == RTL_FORMULA_INVERSE
                    || e.delay == RTL_FORMULA_INVERSE2
                    || e.delay == RTL_FORMULA_NONE
                    || e.delay == RTL_FORMULA_INVERSE2B
                {
                    l.formula = e.delay;
                }
                if e.wait > 0.0 {
                    l.atten = e.wait;
                }
                if l.formula == RTL_FORMULA_LINEAR && e.falloff > 0.0 {
                    l.atten = e.light.abs() / e.falloff;
                }
            }
            l.radius = rtl_reach(l.light, l.formula, l.atten);

            l.color = [1.0, 1.0, 1.0];
            if e.hascolor {
                l.color = e.color;
                rtl_color_scale(&mut l.color);
                l.flags |= RTL_COLORED;
            } else if litcolors && rtl_torch_class(cname) {
                l.color[0] = 1.0;
                l.color[1] = 128.0 / 255.0;
                l.color[2] = 64.0 / 255.0;
                l.flags |= RTL_TORCHCOLOR;
            }

            if aimed {
                l.spotdir = dir;
                let half = if e.angle != 0.0 {
                    e.angle * 0.5
                } else {
                    RTL_SPOT_DEFAULT_HALF
                };
                l.spotcos = cos((half as f64) * (M_PI / 180.0)) as f32;
                l.flags |= RTL_SPOT;
            }
        }

        world.sun_anglescale = rtl_clamp01(if sun_anglescale >= 0.0 {
            sun_anglescale
        } else {
            world_anglescale
        });
        if world.sunlight != 0.0 {
            world.flags |= RTW_SUN;
        }
        if world.minlight != 0.0 {
            world.flags |= RTW_MINLIGHT;
        }
        world.numlights
    }

    fn is_fte_option_prefix(tok: &[u8]) -> bool {
        tok.starts_with(b"fademin=")
            || tok.starts_with(b"fademax=")
            || tok.starts_with(b"nearclip=")
            || tok.starts_with(b"fov=")
            || tok.starts_with(b"nostencil=")
            || tok.starts_with(b"crepuscular=")
            || tok.starts_with(b"ortho=")
            || tok.starts_with(b"stylestring=")
            || tok.starts_with(b"rotx=")
            || tok.starts_with(b"roty=")
            || tok.starts_with(b"rotz=")
    }

    fn rtl_file_light(row: &[u8], l: &mut RtLight, tok_buf: &mut [u8; RTL_TOKEN]) -> c_int {
        const X: usize = 0;
        const RADIUS: usize = 3;
        const RED: usize = 4;
        const STYLE: usize = 7;
        const CUBE: usize = 8;
        const CORONA: usize = 9;
        const PITCH: usize = 10;
        const YAW: usize = 11;
        const SIZE: usize = 13;
        const MODES: usize = 17;
        const COLUMNS: usize = 18;

        let mut v: [f32; COLUMNS] = [
            0.0,
            0.0,
            0.0,
            0.0,
            1.0,
            1.0,
            1.0,
            0.0,
            0.0,
            0.0,
            0.0,
            0.0,
            0.0,
            RTL_CORONA_SIZE,
            0.0,
            1.0,
            1.0,
            2.0,
        ];
        let mut fov: f32 = 0.0;

        let mut pos = 0usize;
        while pos < row.len() && is_row_space(row[pos]) {
            pos += 1;
        }
        l.flags = RTL_COLORED;
        if pos < row.len() && row[pos] == b'!' {
            l.flags |= RTL_NOSHADOW;
            pos += 1;
        }

        let mut cur = rtl_token(row, pos, tok_buf);
        let mut i = 0usize;
        while i < COLUMNS {
            let Some((next_pos, tok_len, span)) = cur else {
                break;
            };
            let token = &tok_buf[..tok_len];
            if (i == CUBE || i == SIZE) && is_fte_option_prefix(token) {
                break;
            }
            if i == CUBE {
                i += 1;
                cur = rtl_token(row, next_pos, tok_buf);
                continue;
            }
            if span.len >= RTL_TOKEN {
                return 0;
            }
            let token_c = tok_cstr(tok_buf, 0, tok_len);
            if i == STYLE || i == MODES {
                let (value, end) = parse_c_f64(token_c);
                if end == 0
                    || end != tok_len
                    || !(value >= 0.0 && value <= 1e7)
                    || value != (value as c_int) as f64
                {
                    return 0;
                }
                v[i] = value as f32;
                i += 1;
                cur = rtl_token(row, next_pos, tok_buf);
                continue;
            }
            let (fval, end) = parse_c_f32(token_c);
            if end == 0 || end != tok_len || !is_finite_f32(fval) || fval.abs() > 1e7f32 {
                return 0;
            }
            v[i] = fval;
            i += 1;
            cur = rtl_token(row, next_pos, tok_buf);
        }

        if i < RED || v[RADIUS] <= 0.0 || v[STYLE] > RTL_MAX_STYLE as f32 {
            return 0;
        }

        copy_name_cchar(&mut l.classname, b".rtlights");
        for k in 0..3 {
            l.origin[k] = v[X + k];
            l.color[k] = v[RED + k];
        }
        let rad = if v[RADIUS] < RTL_MAX_RADIUS {
            v[RADIUS]
        } else {
            RTL_MAX_RADIUS
        };
        l.radius = rad;
        l.light = rad;
        l.atten = 1.0;
        l.anglescale = RTL_SCALECOS;
        l.style = v[STYLE] as c_int;
        l.corona = if v[CORONA] < 0.0 { 0.0 } else { v[CORONA] };
        l.coronasize = if v[SIZE] < 0.0 { 0.0 } else { v[SIZE] };

        while let Some((next_pos, tok_len, span)) = cur {
            let token = &tok_buf[..tok_len];
            if token.starts_with(b"fov=") {
                let arg_c = tok_cstr(tok_buf, 4, tok_len);
                let (val, end) = parse_c_f32(arg_c);
                fov = val;
                if span.len >= RTL_TOKEN
                    || end == 0
                    || end != tok_len - 4
                    || !is_finite_f32(fov)
                    || fov < 0.0
                    || fov >= 180.0
                {
                    return 0;
                }
            } else if token.starts_with(b"fademin=") || token.starts_with(b"fademax=") {
                let arg_c = tok_cstr(tok_buf, 8, tok_len);
                let (dist, end) = parse_c_f32(arg_c);
                if span.len >= RTL_TOKEN
                    || end == 0
                    || end != tok_len - 8
                    || !is_finite_f32(dist)
                    || dist < 0.0
                {
                    return 0;
                }
                if token.starts_with(b"fademin=") {
                    l.fademin = dist;
                } else {
                    l.fademax = dist;
                }
            }
            cur = rtl_token(row, next_pos, tok_buf);
        }

        if l.fademax != 0.0 && l.fademin > l.fademax {
            return 0;
        }
        if ((v[MODES] as c_int) & 2) == 0 {
            return -1;
        }
        if fov > 0.0 {
            let mangle = [v[YAW], -v[PITCH], 0.0];
            l.spotdir = rtl_mangle_dir(mangle);
            l.spotcos = cos((fov as f64) * (M_PI / 360.0)) as f32;
            l.flags |= RTL_SPOT;
        }
        1
    }

    fn find_block_end(buf: &[u8]) -> Option<usize> {
        let mut i = 0;
        while i + 1 < buf.len() {
            if buf[i] == b'*' && buf[i + 1] == b'/' {
                return Some(i);
            }
            i += 1;
        }
        None
    }

    /// Strip comments in-place on one physical row and reject unterminated quotes.
    /// Returns `(ok, effective_len)` where `row[effective_len]` is NUL if truncated.
    fn rtl_prepare_file_row(row: &mut [u8], inblock: &mut bool) -> (bool, usize) {
        let mut eff_len = row.len();
        if !*inblock && !row.iter().any(|&b| b == b'"' || b == b'/' || b == b'#') {
            return (true, eff_len);
        }
        let mut i = 0;
        while i < eff_len {
            if *inblock {
                if let Some(off) = find_block_end(&row[i..eff_len]) {
                    let end = i + off + 2;
                    row[i..end].fill(b' ');
                    i = end;
                    *inblock = false;
                    continue;
                }
                row[i] = 0;
                eff_len = i;
                return (true, eff_len);
            }
            while i < eff_len && is_row_space(row[i]) {
                i += 1;
            }
            if i >= eff_len {
                break;
            }
            if row[i] == b'#' || (i + 1 < eff_len && row[i] == b'/' && row[i + 1] == b'/') {
                row[i] = 0;
                eff_len = i;
                break;
            }
            if i + 1 < eff_len && row[i] == b'/' && row[i + 1] == b'*' {
                row[i] = b' ';
                row[i + 1] = b' ';
                i += 2;
                *inblock = true;
            } else if row[i] == b'"' {
                i += 1;
                while i < eff_len && row[i] != b'"' {
                    i += 1;
                }
                if i >= eff_len {
                    return (false, eff_len);
                }
                i += 1;
            } else {
                while i < eff_len && !is_row_space(row[i]) {
                    i += 1;
                }
            }
        }
        (true, eff_len)
    }

    pub fn import_lights(
        mut text: &mut [u8],
        out: &mut [RtLight],
        world: &mut RtWorld,
        tok_buf: &mut [u8; RTL_TOKEN],
    ) -> c_int {
        let mut n = 0usize;
        let mut valid: c_int = 0;
        let mut overflow: c_int = 0;
        let mut line: c_int = 0;
        let mut inblock = false;

        world.badrows = 0;
        world.firstbad = 0;
        if text.starts_with(b"\xEF\xBB\xBF") {
            text = &mut text[3..];
        }

        let mut pos = 0usize;
        while pos < text.len() && text[pos] != 0 {
            let row_start = pos;
            while pos < text.len() && text[pos] != 0 && text[pos] != b'\r' && text[pos] != b'\n' {
                pos += 1;
            }
            let row_end = pos;
            if pos < text.len() && text[pos] == b'\r' {
                text[pos] = 0;
                pos += 1;
            }
            if pos < text.len() && text[pos] == b'\n' {
                text[pos] = 0;
                pos += 1;
            }
            line += 1;

            let row = &mut text[row_start..row_end];
            let (ok, eff_len) = rtl_prepare_file_row(row, &mut inblock);
            let mut l = RtLight::ZERO;
            let status = if ok {
                rtl_file_light(&row[..eff_len], &mut l, tok_buf)
            } else {
                0
            };
            if status == 0 {
                let mut sp = 0;
                while sp < eff_len && is_row_space(row[sp]) {
                    sp += 1;
                }
                if sp < eff_len && row[sp] != 0 {
                    if world.badrows == 0 {
                        world.firstbad = line;
                    }
                    world.badrows += 1;
                }
                continue;
            }
            valid = 1;
            if status < 0 {
                continue;
            }
            l.entnum = line;
            if n < out.len() {
                out[n] = l;
                n += 1;
            } else {
                overflow += 1;
            }
        }

        if valid != 0 {
            world.numlights = n as c_int;
            world.overflow = overflow;
        }
        valid
    }

    pub fn contribution(l: &RtLight, p: [f32; 3], n: [f32; 3]) -> f32 {
        let d = [
            l.origin[0] - p[0],
            l.origin[1] - p[1],
            l.origin[2] - p[2],
        ];
        if d[0] * n[0] + d[1] * n[1] + d[2] * n[2] <= 0.0 {
            return 0.0;
        }
        let dist = sqrtf(d[0] * d[0] + d[1] * d[1] + d[2] * d[2]);
        if dist >= l.radius {
            return 0.0;
        }
        let inv = 1.0f32 / dist;
        if (l.flags & RTL_SPOT) != 0 {
            let c = -(l.spotdir[0] * d[0] + l.spotdir[1] * d[1] + l.spotdir[2] * d[2]) * inv;
            if c < l.spotcos {
                return 0.0;
            }
        }
        let cosang = (d[0] * n[0] + d[1] * n[1] + d[2] * n[2]) * inv;
        let x = dist * l.atten;
        let add = match l.formula {
            RTL_FORMULA_INVERSE => l.light * 128.0f32 / x,
            RTL_FORMULA_INVERSE2 => l.light * 16384.0f32 / (x * x),
            RTL_FORMULA_INVERSE2B => l.light * 16384.0f32 / ((x + 128.0f32) * (x + 128.0f32)),
            RTL_FORMULA_NONE => l.light,
            _ => {
                if l.light >= 0.0 {
                    l.light - x
                } else {
                    l.light + x
                }
            }
        };
        add * ((1.0f32 - l.anglescale) + l.anglescale * cosang)
    }

    pub fn brush_casts(world: &RtWorld, name: Option<&[u8]>) -> c_int {
        let Some(name) = name else {
            return 0;
        };
        let n = rtl_submodel(name);
        if n == 0 {
            return 0;
        }
        let idx = n as usize;
        c_int::from((world.casters[idx >> 3] >> (idx & 7)) & 1)
    }
}

static mut SCRATCH: core_parse::ParseScratch = core_parse::ParseScratch::ZERO;

/// Parse a BSP entity lump into realtime lights and worldspawn settings.
///
/// # Safety
/// - `ents` must be null or point to a valid NUL-terminated C string.
/// - `world` must be a valid, aligned, writable pointer to `RtWorld`.
/// - When `maxlights > 0`, `out` must point to at least `maxlights` writable
///   `RtLight` elements and must not alias `world` or `ents`.
/// - Callers must serialize calls with respect to other calls using this
///   module's static scratch buffer (single-threaded map load path).
#[no_mangle]
pub unsafe extern "C" fn RTL_ParseEntities(
    ents: *const c_char,
    litcolors: c_int,
    out: *mut RtLight,
    maxlights: c_int,
    world: *mut RtWorld,
) -> c_int {
    // SAFETY: Caller contract guarantees `ents` is null or NUL-terminated.
    let ents_bytes = if ents.is_null() {
        None
    } else {
        Some(unsafe { CStr::from_ptr(ents) }.to_bytes())
    };
    // SAFETY: Caller contract guarantees `world` is a valid writable pointer.
    let world_ref = unsafe { &mut *world };
    // SAFETY: Caller contract guarantees `out` has `maxlights` writable slots when > 0.
    let out_slice = if maxlights > 0 && !out.is_null() {
        unsafe { slice::from_raw_parts_mut(out, maxlights as usize) }
    } else {
        &mut []
    };
    // SAFETY: Map-load / parser calls are serialized on the main thread.
    let scratch = unsafe { &mut *addr_of_mut!(SCRATCH) };
    core_parse::parse_entities(ents_bytes, litcolors != 0, out_slice, world_ref, scratch)
}

/// Parse a writable `.rtlights` sidecar buffer line by line in place.
///
/// # Safety
/// - `text` must point to a valid, writable, NUL-terminated C string.
/// - `world` must be a valid, aligned, writable pointer to `RtWorld`.
/// - When `maxlights > 0`, `out` must point to at least `maxlights` writable
///   `RtLight` elements and must not alias `world` or `text`.
/// - Callers must serialize calls with respect to this module's static scratch
///   buffer.
#[no_mangle]
pub unsafe extern "C" fn RTL_ImportLights(
    text: *mut c_char,
    out: *mut RtLight,
    maxlights: c_int,
    world: *mut RtWorld,
) -> c_int {
    // SAFETY: Caller contract guarantees `world` is a valid writable pointer.
    let world_ref = unsafe { &mut *world };
    if text.is_null() {
        world_ref.badrows = 0;
        world_ref.firstbad = 0;
        return 0;
    }
    // SAFETY: Caller contract guarantees `text` is a writable NUL-terminated string.
    let len = unsafe { CStr::from_ptr(text) }.to_bytes().len();
    // SAFETY: `text` is valid for `len` writable bytes up to its NUL terminator.
    let text_bytes = unsafe { slice::from_raw_parts_mut(text.cast::<u8>(), len) };
    // SAFETY: Caller contract guarantees `out` has `maxlights` writable slots when > 0.
    let out_slice = if maxlights > 0 && !out.is_null() {
        unsafe { slice::from_raw_parts_mut(out, maxlights as usize) }
    } else {
        &mut []
    };
    // SAFETY: Parser calls are serialized on the main thread.
    let scratch = unsafe { &mut *addr_of_mut!(SCRATCH) };
    core_parse::import_lights(text_bytes, out_slice, world_ref, &mut scratch.tok)
}

/// Compute a single light's scalar contribution at surface point `p` with unit normal `n`.
///
/// # Safety
/// - `l` must be a valid, aligned, readable pointer to `RtLight`.
/// - `p` and `n` must each point to 3 readable `f32` elements.
#[no_mangle]
pub unsafe extern "C" fn RTL_Contribution(
    l: *const RtLight,
    p: *const f32,
    n: *const f32,
) -> f32 {
    // SAFETY: Caller contract guarantees `l`, `p`, and `n` are valid readable pointers.
    let light = unsafe { &*l };
    let pos = unsafe { *p.cast::<[f32; 3]>() };
    let normal = unsafe { *n.cast::<[f32; 3]>() };
    core_parse::contribution(light, pos, normal)
}

/// Return 1 if brush submodel `name` (`"*n"`) is marked as a shadow caster in `world`, else 0.
///
/// # Safety
/// - `world` must be a valid, aligned, readable pointer to `RtWorld`.
/// - `name` must be null or point to a valid NUL-terminated C string.
#[no_mangle]
pub unsafe extern "C" fn RTL_BrushCasts(world: *const RtWorld, name: *const c_char) -> c_int {
    // SAFETY: Caller contract guarantees `world` is a valid readable pointer.
    let world_ref = unsafe { &*world };
    // SAFETY: Caller contract guarantees `name` is null or NUL-terminated.
    let name_bytes = if name.is_null() {
        None
    } else {
        Some(unsafe { CStr::from_ptr(name) }.to_bytes())
    };
    core_parse::brush_casts(world_ref, name_bytes)
}
