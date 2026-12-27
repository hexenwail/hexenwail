// SPDX-License-Identifier: GPL-2.0-or-later
// Unreal music packages, from engine/h2shared/snd_umx.c, based on Unreal
// Media Ripper v0.3 by Andy Ward, with updates by O. Sezer.
// Copyright (C) 2013-2021 O. Sezer <sezero@users.sourceforge.net>
// Copyright (C) 2026 Hexenwail contributors.

use super::{CON_Printf, Codec, Stream};
use core::{
    ffi::{c_int, c_long},
    ptr,
};
use engine_rs::quakefs::{FSHandleC, FS_fread, FS_fseek};

// Only the open operation runs as UMX. It hands ownership to the decoder
// identified by the first serialized music export, never to a second UMX.
pub(super) static mut UMX: Codec = super::codec(1 << 7, c"umx", open);

struct Package<'a>(&'a mut FSHandleC);
impl Package<'_> {
    fn read<const N: usize>(&mut self, offset: usize) -> Option<[u8; N]> {
        if offset.checked_add(N)? > self.0.length as usize {
            return None;
        }
        let mut buf = [0; N];
        unsafe {
            if FS_fseek(self.0, offset as c_long, 0) != 0
                || FS_fread(buf.as_mut_ptr().cast(), 1, N, self.0) != N
            {
                return None;
            }
        }
        Some(buf)
    }
    fn name(&mut self, mut pos: usize, version: i32, index: usize) -> Option<[u8; 4]> {
        for i in 0..=index {
            let size = if version >= 64 {
                let [len] = self.read(pos)?;
                if !(1..=127).contains(&len) {
                    return None;
                }
                pos += 1;
                len as usize
            } else {
                let mut len = 0;
                loop {
                    let [byte] = self.read(pos + len)?;
                    len += 1;
                    if byte == 0 {
                        break;
                    }
                    if len >= 64 {
                        return None;
                    }
                }
                len
            };
            if i == index {
                if size > 4 || self.read::<1>(pos + size - 1)? != [0] {
                    return None;
                }
                let mut name = self.read::<4>(pos)?;
                name[size - 1..].fill(0);
                name.make_ascii_uppercase();
                return Some(name);
            }
            pos = pos.checked_add(size + 4)?;
        }
        None
    }
    fn music(&mut self) -> Option<(usize, usize, u32)> {
        let header = self.read::<64>(0)?;
        let field = |n: usize| i32::from_le_bytes(header[4 * n..4 * n + 4].try_into().unwrap());
        if field(0) as u32 != 0x9e2a83c1 || field(3) < 0 || field(5) < 0 || field(7) < 0 {
            return None;
        }
        let len = self.0.length as usize;
        for n in [4, 6, 8] {
            if field(n) < 36 || field(n) as usize >= len {
                return None;
            }
        }
        let version = field(1);
        let mut table = field(6) as usize;
        self.index(&mut table)?;
        self.index(&mut table)?;
        if version >= 60 {
            table += 4;
        }
        self.index(&mut table)?;
        table += 4;
        if self.index(&mut table)? <= 0 {
            return None;
        }
        let mut pos = usize::try_from(self.index(&mut table)?).ok()?;
        if version < 40 {
            pos += 8;
        }
        if version < 60 {
            pos += 16;
        }
        self.index(&mut pos)?;
        let index = self.index(&mut pos)?;
        if !(0..field(3)).contains(&index) {
            return None;
        }
        if version > 61 {
            pos += 4;
        }
        let size = usize::try_from(self.index(&mut pos)?).ok()?;
        if size == 0 || pos.checked_add(size)? > len {
            return None;
        }
        let name = self.name(field(4) as usize, version, index as usize)?;
        let mut sig = |at: usize, bytes: &[u8]| -> bool {
            if at + bytes.len() > size {
                return false;
            }
            let mut buf = [0u8; 17];
            unsafe {
                FS_fseek(self.0, (pos + at) as c_long, 0) == 0
                    && FS_fread(buf.as_mut_ptr().cast(), 1, bytes.len(), self.0) == bytes.len()
                    && buf[..bytes.len()] == *bytes
            }
        };
        let kind = match &name {
            b"WAV\0" if sig(0, b"RIFF") && sig(8, b"WAVE") => 1 << 3,
            b"IT\0\0" if sig(0, b"IMPM") => 1 << 1,
            // Two Return to Na Pali packages label an IT track as S3M.
            b"S3M\0" if sig(44, b"SCRM") || sig(0, b"IMPM") => 1 << 1,
            b"XM\0\0" if sig(0, b"Extended Module: ") && sig(37, &[0x1a]) => 1 << 1,
            b"MOD\0" if sig(1080, b"M.K.") || sig(1080, b"M!K!") => 1 << 1,
            b"MP2\0"
                if size >= 2 && matches!(self.read(pos)?, [0xff, 0xfc | 0xfd | 0xf4 | 0xf5]) =>
            {
                1 << 4
            }
            _ => return None,
        };
        Some((pos, size, kind))
    }
    // FCompactIndex uses a sign bit, six initial magnitude bits and up to
    // four continuation bytes. Reject out-of-range offsets before seeking.
    fn index(&mut self, offset: &mut usize) -> Option<i32> {
        let [first] = self.read(*offset)?;
        *offset += 1;
        let mut value = i64::from(first & 63);
        if first & 64 != 0 {
            for shift in [6, 13, 20, 27] {
                let [byte] = self.read(*offset)?;
                *offset += 1;
                value |= i64::from(byte & 127) << shift;
                if byte & 128 == 0 {
                    break;
                }
                if shift == 27 {
                    return None;
                }
            }
        }
        i32::try_from(if first & 128 != 0 { -value } else { value }).ok()
    }
}

unsafe extern "C" fn open(stream: *mut Stream) -> c_int {
    let fh = &mut (*stream).fh;
    let Some((pos, size, kind)) = Package(fh).music() else {
        CON_Printf(
            2,
            c"%s: unrecognized umx\n".as_ptr(),
            (*stream).name.as_ptr(),
        );
        return 0;
    };
    if fh.data.is_null() {
        fh.start += pos as c_long;
    } else {
        // Memory-backed handles index from data, not start. Retain the
        // allocation base required by FS_fclose when narrowing the window.
        ptr::copy(fh.data.add(pos), fh.data, size);
    }
    fh.length = size as c_long;
    if FS_fseek(fh, 0, 0) != 0 {
        return 0;
    }
    super::registry::forward(stream, kind)
}
