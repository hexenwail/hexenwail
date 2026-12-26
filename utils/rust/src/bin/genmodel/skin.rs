// SPDX-License-Identifier: GPL-2.0-or-later
// GenSkin PCX pages and embedded scale digits, from utils/genmodel/genmodel.c.
// Copyright (C) 1996-1997  Id Software, Inc.
// Copyright (C) 1997-1998  Raven Software Corp.
// Copyright (C) 2026 Hexenwail contributors.

use super::{read_file, Result};

const WIDTH: usize = 640;
const HEIGHT: usize = 480;

// GenSkin writes two three-digit numbers in a 5x5 font at the foot of the page.
const DIGITS: [&[u8; 25]; 10] = [
    b" *** *  *** * ***  * *** ",
    b"   *   **    *    *    * ",
    b"****     * *** *    *****",
    b"****     * ***     ***** ",
    b"  **  * * *  * *****   * ",
    b"**** *    ****     ***** ",
    b" *** *    **** *   * *** ",
    b"*****    *   *   *    *  ",
    b" *** *   * *** *   * *** ",
    b" *** *   * ****    * *** ",
];

fn number(page: &[u8], left: usize) -> Result<i32> {
    let background = page[(HEIGHT - 1) * WIDTH];
    let mut value = 0;
    for x in [left, left + 6, left + 12] {
        let glyph = std::array::from_fn(|i| {
            if page[(475 + i / 5) * WIDTH + x + i % 5] == background {
                b' '
            } else {
                b'*'
            }
        });
        let digit = DIGITS
            .iter()
            .position(|&d| d == &glyph)
            .ok_or("Unable to extract scaling info from skin PCX.")?;
        value = 10 * value + digit as i32;
    }
    Ok(value)
}

pub(super) struct Page {
    pub scale: [i32; 2],
    pixels: Vec<u8>,
}

impl Page {
    pub fn load(path: &str) -> Result<Self> {
        let mut data = read_file(path)?;
        let bad = "Bad PCX skin file.\n";
        if data.len() < 128 {
            data.resize(128, 0);
        }
        let h = &data[..128];
        let short = |i: usize| i16::from_le_bytes([h[i], h[i + 1]]) as i32;
        let width = short(8) - short(4) + 1;
        let height = short(10) - short(6) + 1;
        let stride = short(66);
        if h[..4] != [10, 5, 1, 8]
            || h[65] != 1
            || stride != width
            || width != WIDTH as i32
            || height != HEIGHT as i32
        {
            println!("->tag = {} [10]", h[0]);
            println!("->version = {} [5]", h[1]);
            println!("->encoding = {} [1]", h[2]);
            println!("->pixelBits = {} [8]", h[3]);
            println!("->planes = {} [1]", h[65]);
            println!("->lineBytes = {stride}");
            println!("width = {width} [640]");
            println!("height = {height} [480]");
            return Err(bad.into());
        }

        let mut src = data[128..].iter().copied();
        let mut pixels = Vec::with_capacity(WIDTH * HEIGHT);
        for row in 1..=HEIGHT {
            let end = row * WIDTH;
            while pixels.len() < end {
                let control = src.next().ok_or(bad)?;
                if control < 0xc0 {
                    pixels.push(control);
                } else {
                    let next = pixels.len() + usize::from(control & 63);
                    if next > end {
                        return Err("PCX decompression overflow.\n".into());
                    }
                    pixels.resize(next, src.next().ok_or(bad)?);
                }
            }
        }
        let scale = [number(&pixels, 192)?, number(&pixels, 228)?];
        Ok(Self { scale, pixels })
    }

    pub fn crop(&self, [width, height]: [usize; 2]) -> Result<Vec<u8>> {
        if width > WIDTH || height > HEIGHT {
            return Err("Bad PCX skin file.\n".into());
        }
        let mut pixels = Vec::with_capacity(width * height);
        for row in self.pixels.chunks_exact(WIDTH).take(height) {
            pixels.extend_from_slice(&row[..width]);
        }
        Ok(pixels)
    }
}
