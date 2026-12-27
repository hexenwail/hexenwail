// SPDX-License-Identifier: GPL-2.0-or-later
// HexenWorld packet compression, from hw_utils/hwrcon/huffman.c.
// Copyright (C) 1997-1998 Raven Software Corp.
// Copyright (C) 2026 Hexenwail contributors.

// From the code records in engine/rust/huffman/tests/fixtures/huffman.txt.
// Reverse each code's significant bits: the tree is traversed MSB first,
// but the first bit sent goes in the low bit of a packet byte.
#[rustfmt::skip]
const CODES: [(u16, u8); 256] = [
    (0x002, 3), (0x03b, 6), (0x09d, 9), (0x004, 5), (0x0d9, 8), (0x014, 5),
    (0x159, 9), (0x061, 9), (0x069, 9), (0x05c, 9), (0x126, 9), (0x013, 8),
    (0x10d, 9), (0x1c9, 9), (0x1fc, 9), (0x01d, 9), (0x11d, 9), (0x1bc, 9),
    (0x0db, 8), (0x07d, 9), (0x0e1, 9), (0x1f3, 9), (0x00d, 9), (0x07c, 9),
    (0x00c, 7), (0x03c, 9), (0x031, 8), (0x1a9, 9), (0x011, 9), (0x1bd, 9),
    (0x0c9, 9), (0x099, 9), (0x00e, 4), (0x00f, 7), (0x088, 8), (0x058, 8),
    (0x018, 8), (0x0a8, 8), (0x008, 8), (0x0ec, 8), (0x06c, 8), (0x038, 8),
    (0x0a6, 8), (0x04b, 7), (0x02c, 8), (0x0cd, 8), (0x02d, 8), (0x06f, 7),
    (0x03d, 8), (0x05d, 8), (0x093, 8), (0x0ab, 8), (0x07f, 8), (0x03f, 8),
    (0x071, 8), (0x0cf, 8), (0x1ac, 9), (0x001, 8), (0x168, 9), (0x00b, 8),
    (0x1dc, 9), (0x081, 9), (0x0e7, 8), (0x14c, 9), (0x067, 8), (0x09c, 8),
    (0x051, 8), (0x0c8, 8), (0x0dc, 9), (0x0f1, 8), (0x0f8, 9), (0x0e3, 8),
    (0x0eb, 8), (0x0c7, 8), (0x028, 9), (0x1cc, 9), (0x02b, 8), (0x0b8, 9),
    (0x0e9, 8), (0x1c1, 9), (0x048, 9), (0x11c, 9), (0x05f, 8), (0x189, 9),
    (0x02f, 8), (0x1d8, 9), (0x0bc, 9), (0x191, 9), (0x119, 9), (0x017, 5),
    (0x1a3, 9), (0x0dd, 9), (0x0fd, 9), (0x089, 9), (0x129, 9), (0x016, 5),
    (0x049, 9), (0x14d, 9), (0x18b, 9), (0x079, 9), (0x11b, 9), (0x091, 9),
    (0x16d, 9), (0x0e6, 9), (0x166, 9), (0x0bf, 8), (0x111, 9), (0x019, 9),
    (0x023, 9), (0x01b, 9), (0x148, 10), (0x0a3, 9), (0x0ad, 9), (0x0d8, 9),
    (0x08d, 8), (0x163, 9), (0x16b, 9), (0x063, 9), (0x1f8, 9), (0x153, 9),
    (0x047, 9), (0x09b, 8), (0x0d3, 9), (0x0f3, 9), (0x068, 9), (0x15c, 9),
    (0x17d, 9), (0x039, 7), (0x000, 4), (0x021, 7), (0x3b8, 10), (0x298, 10),
    (0x005, 4), (0x073, 8), (0x066, 10), (0x266, 10), (0x361, 10), (0x199, 10),
    (0x33c, 10), (0x0cc, 10), (0x09f, 8), (0x226, 10), (0x328, 10), (0x161, 10),
    (0x348, 10), (0x259, 10), (0x1dd, 9), (0x2c1, 10), (0x3e1, 10), (0x283, 10),
    (0x106, 10), (0x2ed, 10), (0x0af, 8), (0x378, 10), (0x28b, 10), (0x08b, 10),
    (0x109, 10), (0x306, 10), (0x04d, 10), (0x0a9, 9), (0x033, 7), (0x14f, 9),
    (0x3d3, 10), (0x398, 10), (0x007, 7), (0x0fc, 10), (0x0df, 8), (0x1d3, 10),
    (0x19d, 9), (0x399, 10), (0x3f9, 10), (0x0ed, 10), (0x11f, 9), (0x0bd, 9),
    (0x1ad, 10), (0x029, 10), (0x309, 10), (0x1f9, 10), (0x37c, 10), (0x1e1, 10),
    (0x0d1, 10), (0x086, 8), (0x0e8, 8), (0x181, 10), (0x143, 9), (0x178, 10),
    (0x2cc, 10), (0x1e6, 10), (0x053, 9), (0x147, 9), (0x24c, 10), (0x13c, 10),
    (0x103, 9), (0x1ed, 9), (0x2fc, 10), (0x05b, 9), (0x027, 8), (0x24d, 10),
    (0x04c, 10), (0x1b8, 10), (0x1ff, 9), (0x06b, 9), (0x0ff, 9), (0x341, 10),
    (0x169, 10), (0x003, 9), (0x078, 9), (0x01f, 9), (0x006, 9), (0x179, 10),
    (0x1a7, 9), (0x1c6, 9), (0x209, 10), (0x0f9, 10), (0x3b1, 10), (0x059, 10),
    (0x0c6, 10), (0x379, 10), (0x2ac, 10), (0x2d1, 10), (0x17c, 10), (0x098, 10),
    (0x046, 8), (0x043, 9), (0x06d, 9), (0x3e6, 10), (0x369, 10), (0x1d1, 10),
    (0x04f, 9), (0x1b1, 10), (0x2c6, 10), (0x009, 10), (0x15b, 9), (0x041, 10),
    (0x241, 10), (0x083, 10), (0x123, 9), (0x381, 10), (0x2f9, 10), (0x0a7, 9),
    (0x0ac, 10), (0x3d1, 10), (0x1fd, 9), (0x128, 10), (0x01c, 10), (0x198, 10),
    (0x141, 10), (0x21c, 10), (0x0c3, 8), (0x3ad, 10), (0x0c1, 10), (0x0b1, 9),
    (0x026, 10), (0x149, 9), (0x229, 10), (0x183, 9),
];

const MAX_BITS: u8 = 10;
const OVERSIZED: &str = "Received oversized compressed data!";

// A ten-bit lookahead identifies any symbol. Fill all possible suffixes
// for shorter codes so that one lookup returns both the byte and its size.
static DECODE: [(u8, u8); 1 << MAX_BITS] = {
    let mut table = [(0, 0); 1 << MAX_BITS];
    let mut symbol = 0;
    while symbol < CODES.len() {
        let (bits, len) = CODES[symbol];
        let mut index = bits as usize;
        while index < table.len() {
            table[index] = (symbol as u8, len);
            index += 1 << len;
        }
        symbol += 1;
    }
    table
};

pub struct Codec;

impl Codec {
    pub fn new() -> Self {
        Self
    }

    pub fn encode(&self, input: &[u8]) -> Vec<u8> {
        let bits: usize = input.iter().map(|&b| CODES[b as usize].1 as usize).sum();
        let size = bits.div_ceil(8);
        let mut packet = Vec::with_capacity(1 + size.min(input.len()));
        if size >= input.len() {
            packet.push(0xff);
            packet.extend_from_slice(input);
            return packet;
        }

        packet.push((size * 8 - bits) as u8);
        let mut window = 0u32;
        let mut buffered = 0;
        for &byte in input {
            let (code, len) = CODES[byte as usize];
            window |= u32::from(code) << buffered;
            buffered += len;
            while buffered >= 8 {
                packet.push(window as u8);
                window >>= 8;
                buffered -= 8;
            }
        }
        if buffered != 0 {
            packet.push(window as u8);
        }
        packet
    }

    pub fn decode(&self, input: &[u8], max: usize) -> Result<Vec<u8>, String> {
        let Some((&padding, data)) = input.split_first() else {
            return Ok(Vec::new());
        };
        if padding == 0xff {
            if data.len() > max {
                return Err(OVERSIZED.into());
            }
            return Ok(data.to_vec());
        }

        let mut output = Vec::with_capacity(max.min(data.len()));
        let mut bytes = data.iter();
        let mut window = 0u32;
        let mut buffered = 0;
        let mut remaining = data.len() * 8;
        // Like HuffDecode, check padding only before starting a new symbol.
        while remaining > padding as usize {
            while buffered < MAX_BITS {
                let Some(&byte) = bytes.next() else { break };
                window |= u32::from(byte) << buffered;
                buffered += 8;
            }
            let (symbol, len) = DECODE[window as usize & (DECODE.len() - 1)];
            if len > buffered {
                break; // Incomplete final code: never read past the datagram.
            }
            if output.len() == max {
                return Err(OVERSIZED.into());
            }
            output.push(symbol);
            window >>= len;
            buffered -= len;
            remaining -= len as usize;
        }
        Ok(output)
    }
}

#[cfg(test)]
mod tests {
    use super::*;

    const FIXTURE: &str =
        include_str!("../../../../../engine/rust/huffman/tests/fixtures/huffman.txt");

    fn bytes(text: &str) -> Vec<u8> {
        if text == "-" {
            return Vec::new();
        }
        if let Some(rep) = text.strip_prefix("rep:") {
            let (byte, count) = rep.split_once(':').unwrap();
            return vec![u8::from_str_radix(byte, 16).unwrap(); count.parse().unwrap()];
        }
        (0..text.len())
            .step_by(2)
            .map(|i| u8::from_str_radix(&text[i..i + 2], 16).unwrap())
            .collect()
    }

    #[test]
    fn every_code_matches_huff_lookup() {
        let mut codes = FIXTURE.lines().filter_map(|s| s.strip_prefix("code "));
        for (symbol, &(bits, len)) in CODES.iter().enumerate() {
            let tree_bits = bits.reverse_bits() >> (16 - len);
            let expected = format!("{symbol} {len} {tree_bits:x}");
            assert_eq!(codes.next(), Some(expected.as_str()));
        }
        assert!(codes.next().is_none());
    }

    #[test]
    fn frozen_packets() {
        let codec = Codec::new();
        let mut payload = Vec::new();
        let mut packet = Vec::new();
        for line in FIXTURE.lines() {
            let fields: Vec<_> = line.split_ascii_whitespace().collect();
            match fields.as_slice() {
                ["enc", plain, size, encoded] => {
                    payload = bytes(plain);
                    packet = if *encoded == "raw" {
                        [&[0xff][..], &payload].concat()
                    } else {
                        bytes(encoded)
                    };
                    let mut actual = codec.encode(&payload);
                    assert_eq!(actual.len(), size.parse::<usize>().unwrap(), "{line}");
                    // C leaves unused high bits untouched. Its fixture buffer
                    // starts filled with 0xa5, unlike hwterm's zeroed buffer.
                    if (1..=7).contains(&actual[0]) {
                        *actual.last_mut().unwrap() |= 0xa5 & (0xff << (8 - actual[0]));
                    }
                    assert_eq!(actual, packet, "{line}");
                }
                ["decl", max, size] => {
                    let max = max.parse().unwrap();
                    let result = codec.decode(&packet, max);
                    if size.parse::<usize>().unwrap() > max {
                        assert_eq!(result.unwrap_err(), OVERSIZED, "{line}");
                    } else {
                        assert_eq!(result.unwrap(), payload, "{line}");
                    }
                }
                [kind @ ("dec" | "ovr"), max, encoded, size, plain] => {
                    let max = max.parse().unwrap();
                    let result = codec.decode(&bytes(encoded), max);
                    if size.parse::<usize>().unwrap() > max {
                        assert_eq!(result.unwrap_err(), OVERSIZED, "{line}");
                    } else {
                        let mut expected = bytes(plain);
                        if *kind == "ovr" {
                            // C needed bytes past the packet for its last symbol.
                            expected.pop();
                        }
                        assert_eq!(result.unwrap(), expected, "{line}");
                    }
                }
                _ => (),
            }
        }
    }
}
