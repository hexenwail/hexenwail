// SPDX-License-Identifier: GPL-2.0-or-later
// Copyright (C) 2026 uHexen2 developers
// Copyright (C) 2026 Hexenwail contributors.

//! Both coordinates and flag values use strtod-style prefixes. In particular,
//! a plane point needn't have whitespace before its closing parenthesis.

use super::space;

fn digits(input: &[u8]) -> usize {
    input.iter().take_while(|c| c.is_ascii_digit()).count()
}

fn sign(input: &[u8]) -> usize {
    usize::from(matches!(input.first(), Some(b'+' | b'-')))
}

fn exponent(input: &[u8], marker: u8) -> usize {
    if !input.first().is_some_and(|c| c.eq_ignore_ascii_case(&marker)) {
        return 0;
    }
    let start = 1 + sign(&input[1..]);
    let len = digits(&input[start..]);
    if len == 0 { 0 } else { start + len }
}

fn hexadecimal(input: &[u8]) -> Option<(f64, usize)> {
    let mut pos = 2;
    let mut point = false;
    let mut any = false;
    let mut power = 0i32;
    let mut mantissa = 0u64;
    while let Some(&c) = input.get(pos) {
        if c == b'.' && !point {
            point = true;
        } else {
            let Some(digit) = char::from(c).to_digit(16) else { break };
            any = true;
            if mantissa <= u64::MAX >> 4 {
                mantissa = (mantissa << 4) | u64::from(digit);
            } else {
                power = power.saturating_add(4);
                mantissa |= u64::from(digit != 0); // sticky bit for rounding
            }
            if point {
                power = power.saturating_sub(4);
            }
        }
        pos += 1;
    }
    if !any {
        return None;
    }
    let len = exponent(&input[pos..], b'p');
    if len != 0 {
        let exp = std::str::from_utf8(&input[pos + 1..pos + len]).ok()?;
        let limit = if exp.starts_with('-') { i32::MIN } else { i32::MAX };
        power = power.saturating_add(exp.parse().unwrap_or(limit));
        pos += len;
    }
    let mut value = mantissa as f64;
    if mantissa != 0 {
        // Keep the scaling factor normal even for subnormal results.
        if power < -1022 {
            value *= f64::MIN_POSITIVE;
            power += 1022;
        }
        value *= 2f64.powi(power.clamp(-1022, 1024));
    }
    Some((value, pos))
}

pub(super) fn number(input: &mut &[u8]) -> Option<f64> {
    let skip = input.iter().take_while(|&&c| space(c)).count();
    let text = &input[skip..];
    let signed = sign(text);
    let body = &text[signed..];
    if body.get(..2).is_some_and(|s| s.eq_ignore_ascii_case(b"0x")) {
        if let Some((value, len)) = hexadecimal(body) {
            *input = &body[len..];
            return Some(if text[0] == b'-' { -value } else { value });
        }
    }
    let mut len = digits(body);
    if body.get(len) == Some(&b'.') {
        len += 1;
        len += digits(&body[len..]);
    }
    if len == 0 {
        let prefix = body.get(..3)?;
        if prefix.eq_ignore_ascii_case(b"inf") {
            len = if body.get(..8).is_some_and(|s| s.eq_ignore_ascii_case(b"infinity")) { 8 } else { 3 };
        } else if prefix.eq_ignore_ascii_case(b"nan") {
            let mut rest = &body[3..];
            if let Some(payload) = rest.strip_prefix(b"(") {
                let n = payload.iter().take_while(|&&c| c.is_ascii_alphanumeric() || c == b'_').count();
                if payload.get(n) == Some(&b')') {
                    rest = &payload[n + 1..];
                }
            }
            *input = rest;
            return Some(if text[0] == b'-' { -f64::NAN } else { f64::NAN });
        } else {
            return None;
        }
    } else {
        len += exponent(&body[len..], b'e');
    }
    let value = std::str::from_utf8(&text[..signed + len]).ok()?.parse().ok()?;
    *input = &body[len..];
    Some(value)
}

pub(super) fn integer(mut text: &[u8]) -> Option<i32> {
    let n = number(&mut text)?;
    if text.iter().all(|c| matches!(c, b' ' | b'\t')) && n.abs() <= i32::MAX as f64 && n.fract() == 0.0 {
        Some(n as i32)
    } else {
        None
    }
}
