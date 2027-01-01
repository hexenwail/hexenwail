// SPDX-License-Identifier: GPL-2.0-or-later
// Copyright (C) 1996-1997  Id Software, Inc.
// Copyright (C) 1997-1998  Raven Software Corp.
// Copyright (C) 2001 contributors of the Anvil of Thyrion project
// Copyright (C) 2005-2012  O.Sezer <sezero@users.sourceforge.net>
// Copyright (C) 2026 Hexenwail contributors.

#![forbid(unsafe_code)]

use core::ffi::CStr;

pub(crate) struct Tail<'a> {
    pub(crate) body: &'a CStr,
    quoted: bool,
}

/// Skip only the opening quote. HW also checks this suffix for a taunt
/// before deciding whether to print the command text.
pub(crate) fn open(args: &CStr) -> Tail<'_> {
    let quoted = args.to_bytes().first() == Some(&b'"');
    Tail { body: &args[quoted as usize..], quoted }
}

#[derive(PartialEq, Eq)]
pub(crate) enum Ending {
    Host,     // H2 always makes room for a newline and removes trailing CR/LF.
    #[cfg(any(test, feature = "sv_ucmd_hw"))]
    Client,   // HW say appends a newline only if it fits after quote removal.
    Operator, // HW console adds the newline in SV_ClientPrintf, outside text.
}

fn end(mut text: &[u8], mut quoted: bool, trim_lines: bool) -> usize {
    while let Some((&last, rest)) = text.split_last() {
        match last {
            b'\r' | b'\n' if trim_lines => (),
            b'"' if quoted => quoted = false,
            _ => break,
        }
        text = rest;
    }
    text.len()
}

/// Assemble bytes in the caller's local C buffer. Only the written prefix
/// survives a lookup or flood check, never a borrow of a name or command.
pub(crate) struct Message<'a> {
    text: &'a mut [u8],
    len: usize,
}

impl<'a> Message<'a> {
    pub(crate) fn new(text: &'a mut [u8], prefix: &[&[u8]]) -> Self {
        let mut message = Self { text, len: 0 };
        for part in prefix {
            message.push(part);
        }
        message
    }

    fn push(&mut self, bytes: &[u8]) {
        let n = bytes.len().min(self.text.len() - 1 - self.len);
        self.text[self.len..self.len + n].copy_from_slice(&bytes[..n]);
        self.len += n;
    }

    pub(crate) fn finish(mut self, tail: Tail<'_>, ending: Ending) {
        self.push(tail.body.to_bytes());
        // Inspect only the bytes that survived truncation. At exactly 63
        // bytes H2 overwrites the last byte without looking for a quote.
        if ending == Ending::Host && self.len == self.text.len() - 1 {
            self.len -= 1;
        } else {
            self.len = end(&self.text[..self.len], tail.quoted, ending == Ending::Host);
        }
        if ending != Ending::Operator {
            self.push(b"\n");
        }
        self.text[self.len] = 0;
    }

    #[cfg(any(test, feature = "sv_ucmd_hw"))]
    pub(crate) fn speak(mut self) {
        // HW's client name and decorations always fit, including the ": ".
        self.len -= 2;
        self.push(b" speaks!\n");
        self.text[self.len] = 0;
    }
}

#[cfg(test)]
mod tests {
    use super::*;

    fn line<const N: usize>(args: &CStr, ending: Ending, expected: &[u8]) {
        let mut text = [0xff; N];
        Message::new(&mut text, &[b"x", b": "]).finish(open(args), ending);
        assert_eq!(CStr::from_bytes_until_nul(&text).unwrap().to_bytes(), expected);
    }

    #[test]
    fn only_host_strips_line_breaks_around_a_single_closing_quote() {
        line::<64>(c"\"hi\"\r\n", Ending::Host, b"x: hi\n");
        line::<64>(c"\"hi\r\n\"", Ending::Host, b"x: hi\n");
        line::<64>(c"\"hi\"\r\n", Ending::Client, b"x: hi\"\r\n\n");
        line::<64>(c"\"hi\r\n\"", Ending::Operator, b"x: hi\r\n");
        line::<64>(c"hi\"", Ending::Host, b"x: hi\"\n");
        line::<64>(c"\"hi\"\"", Ending::Client, b"x: hi\"\n");
        line::<64>(c"\"unterminated", Ending::Operator, b"x: unterminated");
        line::<64>(c"\"", Ending::Host, b"x: \n");
    }

    #[test]
    fn full_buffers_disagree_on_newline_and_quote_removal() {
        line::<8>(c"\"ab\"c", Ending::Host, b"x: ab\"\n");
        line::<8>(c"\"abcd\"", Ending::Host, b"x: abc\n");
        line::<8>(c"\"abcd\"", Ending::Client, b"x: abcd");
        line::<8>(c"\"abc\"def", Ending::Client, b"x: abc\n");
        line::<8>(c"\"abc\"def", Ending::Operator, b"x: abc");
        line::<8>(c"\"abcd\"", Ending::Operator, b"x: abcd");
    }

    #[test]
    fn host_prefix_can_fill_the_buffer_before_the_body() {
        let mut text = [0; 64];
        Message::new(&mut text, &[b"\x01<", &[0xfe; 70], b"> "])
            .finish(open(c"hello"), Ending::Host);
        assert_eq!(&text[..2], b"\x01<");
        assert_eq!(&text[2..62], &[0xfe; 60]);
        assert_eq!(&text[62..], b"\n\0");
    }

    #[test]
    fn taunt_replaces_only_the_separator_after_the_decorated_name() {
        let mut text = [0xff; 32];
        Message::new(&mut text, &[b"(", b"Ann", b"): "]).speak();
        assert_eq!(&text[..15], b"(Ann) speaks!\n\0");
    }
}
