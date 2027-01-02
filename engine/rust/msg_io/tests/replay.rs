// SPDX-License-Identifier: GPL-2.0-or-later

use msg_io_rs::{msg_io::*, net_message, sizebuf::*};
use std::collections::HashMap;
use std::ffi::CStr;
use std::sync::Mutex;

const FIXTURE: &str = include_str!("fixtures/msg_io.txt");
// All readers share a selected buffer, two string statics and two C globals.
static READERS: Mutex<()> = Mutex::new(());

fn hex(s: &str) -> Vec<u8> {
    if s == "-" {
        return Vec::new();
    }
    assert_eq!(s.len() % 2, 0);
    (0..s.len())
        .step_by(2)
        .map(|i| u8::from_str_radix(&s[i..i + 2], 16).unwrap())
        .collect()
}

fn bits(s: &str) -> u32 {
    u32::from_str_radix(s, 16).unwrap()
}

const CAP: usize = 4096;
const GUARD: usize = 16;

fn buffer(storage: &mut [u8], start: usize, bytes: &[u8]) -> SizeBufC {
    storage.fill(0xa5);
    storage[start..start + bytes.len()].copy_from_slice(bytes);
    SizeBufC {
        allowoverflow: 0,
        overflowed: 0,
        data: storage[start..].as_mut_ptr(),
        maxsize: CAP as i32,
        cursize: bytes.len() as i32,
        name: std::ptr::null(),
    }
}

fn check_buffer(sb: &SizeBufC, storage: &[u8], start: usize, bytes: &[u8], line: usize) {
    assert_eq!((sb.allowoverflow, sb.overflowed), (0, 0), "line {line}");
    assert!(sb.name.is_null());
    assert_eq!(sb.data.cast_const(), storage[start..].as_ptr());
    assert_eq!((sb.maxsize, sb.cursize), (CAP as i32, bytes.len() as i32), "line {line}");
    let end = start + bytes.len();
    assert_eq!(&storage[start..end], bytes, "line {line}");
    assert!(storage[..start].iter().chain(&storage[end..]).all(|&b| b == 0xa5), "line {line}");
}

// The wire can be unaligned, but usercmd_t must be aligned. Access it through
// raw pointers without moving a typed value (which could discard its padding).
#[repr(C, align(4))]
struct Command([u8; GUARD + 28 + GUARD]);

impl Command {
    fn ptr(&mut self) -> *mut UsercmdC {
        assert_eq!(std::mem::size_of::<UsercmdC>(), 28);
        assert_eq!(std::mem::align_of::<UsercmdC>(), 4);
        self.0[GUARD..].as_mut_ptr().cast()
    }

    fn check(&self, expected: &[u8], line: usize) {
        assert_eq!(&self.0[GUARD..GUARD + 28], expected, "line {line}");
        assert_eq!(self.0[..GUARD], [0xa5; GUARD]);
        assert_eq!(self.0[GUARD + 28..], [0xa5; GUARD]);
    }
}

unsafe fn write(op: &str, arg: &str, sb: &mut SizeBufC, line: usize) {
    match op {
        "char" => MSG_WriteChar(sb, arg.parse().unwrap()),
        "byte" => MSG_WriteByte(sb, arg.parse().unwrap()),
        "short" => MSG_WriteShort(sb, arg.parse().unwrap()),
        "long" => MSG_WriteLong(sb, arg.parse().unwrap()),
        "float" => MSG_WriteFloat(sb, f32::from_bits(bits(arg))),
        "coord" => MSG_WriteCoord(sb, f32::from_bits(bits(arg))),
        "angle" => MSG_WriteAngle(sb, f32::from_bits(bits(arg))),
        "angle16" => MSG_WriteAngle16(sb, f32::from_bits(bits(arg))),
        "string" if arg == "null" => MSG_WriteString(sb, std::ptr::null()),
        "string" => {
            let expected = hex(arg);
            assert_eq!(expected.last(), Some(&0));
            let mut input = vec![0xa5; GUARD + expected.len() + GUARD];
            input[GUARD..GUARD + expected.len()].copy_from_slice(&expected);
            MSG_WriteString(sb, input.as_mut_ptr().add(GUARD).cast());
            assert_eq!(&input[GUARD..GUARD + expected.len()], expected);
            assert_eq!(input[..GUARD], [0xa5; GUARD]);
            assert_eq!(input[GUARD + expected.len()..], [0xa5; GUARD]);
        }
        "cmdshort" | "cmdlong" => {
            let expected = hex(arg);
            let mut cmd = Command([0xa5; GUARD + 28 + GUARD]);
            cmd.0[GUARD..GUARD + 28].copy_from_slice(&expected);
            MSG_WriteUsercmd(sb, cmd.ptr(), (op == "cmdlong") as i32);
            cmd.check(&expected, line);
        }
        "mixed" => {
            MSG_WriteByte(sb, 0x5a);
            MSG_WriteChar(sb, -7);
            MSG_WriteShort(sb, -12345);
            MSG_WriteLong(sb, 0x0badf00d);
            MSG_WriteFloat(sb, 3.5);
            MSG_WriteString(sb, c"hello world".as_ptr());
            for x in [0., 1., -1., 123.5, -123.5] {
                MSG_WriteCoord(sb, x);
            }
            for a in [0., 45., 90., 180., 270., -45.] {
                MSG_WriteAngle(sb, a);
            }
        }
        _ => panic!("line {line}: unknown writer {op}"),
    }
}

unsafe fn read(op: &str, expected: &str, line: usize) {
    match op {
        "char" | "byte" | "short" | "long" => {
            let got = match op {
                "char" => MSG_ReadChar(),
                "byte" => MSG_ReadByte(),
                "short" => MSG_ReadShort(),
                _ => MSG_ReadLong(),
            };
            assert_eq!(got, expected.parse::<i32>().unwrap(), "line {line}");
        }
        "float" | "coord" | "angle" | "angle16" => {
            let got = match op {
                "float" => MSG_ReadFloat(),
                "coord" => MSG_ReadCoord(),
                "angle" => MSG_ReadAngle(),
                _ => MSG_ReadAngle16(),
            };
            assert_eq!(got.to_bits(), bits(expected), "line {line}");
        }
        "string" | "line" => {
            let text = if op == "line" { MSG_ReadStringLine() } else { MSG_ReadString() };
            assert_eq!(CStr::from_ptr(text).to_bytes_with_nul(), hex(expected), "line {line}");
        }
        "cmdshort" | "cmdlong" => {
            let mut cmd = Command([0xa5; GUARD + 28 + GUARD]);
            MSG_ReadUsercmd(cmd.ptr(), (op == "cmdlong") as i32);
            cmd.check(&hex(expected), line);
        }
        "default" => MSG_BeginReading(),
        "rewind" => {
            msg_readcount = 0;
            msg_badread = 0;
        }
        "sticky" => msg_badread = 1,
        _ => panic!("line {line}: unknown reader {op}"),
    }
}

#[test]
fn packets_from_c() {
    let _lock = READERS.lock().unwrap();
    let mut counts = HashMap::new();
    for start in [GUARD, GUARD + 1, GUARD + 3] {
        counts.clear();
        let mut input = [0; CAP + 2 * GUARD];
        let mut alternate = [0; CAP + 2 * GUARD];
        let mut output = [0; CAP + 2 * GUARD];
        let mut packet = Vec::new();
        let mut alt_packet = Vec::new();
        let mut other = buffer(&mut alternate, start, &[]);
        for (i, record) in FIXTURE.lines().enumerate() {
            let line = i + 1;
            let mut fields = record.split_ascii_whitespace();
            let kind = fields.next().unwrap();
            let op = if matches!(kind, "write" | "read") { fields.next().unwrap() } else { "" };
            *counts.entry((kind, op)).or_insert(0) += 1;
            let mut next = || fields.next().unwrap();
            unsafe {
                match kind {
                    "sizebuf" => assert_eq!(SizeBufC_sizeof(), next().parse::<usize>().unwrap()),
                    "layout" => {
                        for value in [
                            UsercmdC_sizeof(), UsercmdC_alignof(), UsercmdC_offsetof_msec(),
                            UsercmdC_offsetof_angles(), UsercmdC_offsetof_forwardmove(),
                            UsercmdC_offsetof_sidemove(), UsercmdC_offsetof_upmove(),
                            UsercmdC_offsetof_buttons(), UsercmdC_offsetof_impulse(),
                            UsercmdC_offsetof_light_level(),
                        ] {
                            assert_eq!(value, next().parse::<usize>().unwrap(), "line {line}");
                        }
                    }
                    "write" => {
                        let mut sb = buffer(&mut output, start, &[]);
                        write(op, next(), &mut sb, line);
                        check_buffer(&sb, &output, start, &hex(next()), line);
                    }
                    "packet" | "read" => {
                        let arg = next();
                        if kind == "packet" {
                            packet = hex(arg);
                            net_message = buffer(&mut input, start, &packet);
                            MSG_BeginReadingFrom(&raw mut net_message);
                        } else if op == "other" {
                            alt_packet = hex(arg);
                            other = buffer(&mut alternate, start, &alt_packet);
                            MSG_BeginReadingFrom(&raw mut other);
                        } else {
                            read(op, arg, line);
                        }
                        let state = (next().parse().unwrap(), next().parse().unwrap());
                        assert_eq!((msg_readcount, msg_badread), state, "line {line}");
                        check_buffer(&*(&raw const net_message), &input, start, &packet, line);
                        check_buffer(&other, &alternate, start, &alt_packet, line);
                    }
                    _ => panic!("line {line}: unknown record {kind}"),
                }
            }
            assert!(fields.next().is_none(), "line {line}");
        }
        unsafe {
            net_message = std::mem::zeroed();
            MSG_BeginReading();
        }
    }
    for (kind, op, floor) in [
        ("sizebuf", "", 1), ("layout", "", 1), ("packet", "", 58),
        ("write", "char", 7), ("write", "byte", 7), ("write", "short", 8),
        ("write", "long", 5), ("write", "float", 10), ("write", "string", 7),
        ("write", "coord", 21), ("write", "angle", 24), ("write", "angle16", 16),
        ("write", "cmdlong", 3), ("write", "cmdshort", 4), ("write", "mixed", 1),
        ("read", "char", 7), ("read", "byte", 19), ("read", "short", 9),
        ("read", "long", 8), ("read", "float", 12), ("read", "string", 8),
        ("read", "coord", 11), ("read", "angle", 11), ("read", "angle16", 4),
        ("read", "line", 7), ("read", "cmdlong", 17), ("read", "cmdshort", 17),
        ("read", "default", 2), ("read", "other", 1), ("read", "sticky", 1), ("read", "rewind", 1),
    ] {
        assert!(counts.get(&(kind, op)).copied().unwrap_or(0) >= floor, "missing {kind} {op}");
    }
}

#[test]
fn scalar_truncation() {
    let _lock = READERS.lock().unwrap();
    let mut data = [0; CAP];
    let mut sb = buffer(&mut data, 0, &[0x55, 0x80, 0xfe, 0xff]);
    // SAFETY: READERS serializes the globals. The selected descriptor and
    // bytes stay live through each read; reset the selection before returning.
    unsafe {
        for remaining in 0..4 {
            sb.cursize = 1 + remaining;
            MSG_BeginReadingFrom(&raw mut sb);
            assert_eq!(MSG_ReadByte(), 0x55);
            assert_eq!(MSG_ReadFloat().to_bits(), 0);
            assert_eq!((msg_readcount, msg_badread), (1, 1));
            assert_eq!(MSG_ReadLong(), -1);
            assert_eq!((msg_readcount, msg_badread), (1, 1));
            if remaining < 2 {
                assert_eq!(MSG_ReadShort(), -1);
                assert_eq!((msg_readcount, msg_badread), (1, 1));
            }
            if remaining > 0 {
                assert_eq!(MSG_ReadChar(), -128);
                assert_eq!((msg_readcount, msg_badread), (2, 1));
            }
        }
        for cursor in [-1, i32::MAX] {
            MSG_BeginReadingFrom(&raw mut sb);
            msg_readcount = cursor;
            assert_eq!(MSG_ReadLong(), -1);
            assert_eq!((msg_readcount, msg_badread), (cursor, 1));
        }
        MSG_BeginReading();
    }
}

#[test]
fn coordinate_prefixes() {
    let _lock = READERS.lock().unwrap();
    let mut data = [0; CAP];
    let mut sb = buffer(&mut data, 0, &[0x55, 8, 0, 0xf0, 0xff, 42, 0]);
    // SAFETY: the lock owns the cursor; keep the selected buffer live until reset.
    unsafe {
        for remaining in 0..=6 {
            sb.cursize = 1 + remaining;
            MSG_BeginReadingFrom(&raw mut sb);
            assert_eq!(MSG_ReadByte(), 0x55);
            let mut expected = [1.0, -2.0, 5.25];
            expected[(remaining / 2) as usize..].fill(-0.125);
            assert_eq!(read_coords(), expected);
            assert_eq!((msg_readcount, msg_badread), (1 + remaining / 2 * 2, i32::from(remaining < 6)));
            if remaining % 2 != 0 {
                assert_eq!(MSG_ReadByte(), [8, 0xf0, 42][(remaining / 2) as usize]);
                assert_eq!((msg_readcount, msg_badread), (sb.cursize, 1));
            }
        }
        MSG_BeginReadingFrom(&raw mut sb);
        msg_badread = 1;
        msg_readcount = 1;
        assert_eq!(read_coords(), [1.0, -2.0, 5.25]);
        assert_eq!((msg_readcount, msg_badread), (7, 1));
        MSG_BeginReading();
    }
}

#[test]
fn float_prefixes() {
    let _lock = READERS.lock().unwrap();
    let mut data = [0; CAP];
    let bits = [0x8000_0000u32, 0x7fc0_1234, 0x3f80_0000, 0xff80_0000];
    let bytes = bits.map(u32::to_le_bytes);
    let mut sb = buffer(&mut data, 0, bytes.as_flattened());
    // SAFETY: the lock owns the cursor and the selected packet stays live.
    unsafe {
        for size in 0..=16 {
            sb.cursize = size;
            MSG_BeginReadingFrom(&raw mut sb);
            let mut expected = bits;
            expected[size as usize / 4..].fill(0);
            assert_eq!(read_floats::<4>().map(f32::to_bits), expected);
            assert_eq!((msg_readcount, msg_badread), (size / 4 * 4, i32::from(size < 16)));
            for i in size / 4 * 4..size {
                assert_eq!(MSG_ReadByte(), bytes.as_flattened()[i as usize] as i32);
            }
        }
        MSG_BeginReadingFrom(&raw mut sb);
        msg_badread = 1;
        assert_eq!(read_floats::<3>().map(f32::to_bits), bits[..3]);
        assert_eq!((msg_readcount, msg_badread), (12, 1));
        MSG_BeginReading();
    }
}

#[test]
fn signed_wire_grid() {
    let _lock = READERS.lock().unwrap();
    // Each signed short is both an exact eighth-unit coordinate and an exact
    // 16-bit angle. Check both directions against the wire, not just each other.
    let mut data = [0xa5; 9];
    unsafe {
        let mut sb = std::mem::zeroed();
        SZ_Init(&mut sb, data.as_mut_ptr().add(1), 7);
        for n in i16::MIN..=i16::MAX {
            let coord = n as f32 / 8.;
            let angle = n as f32 * 360. / 65536.;
            let angle8 = n as i8 as f32 * 360. / 256.;
            let [lo, hi] = n.to_le_bytes();
            SZ_Clear(&mut sb);
            MSG_WriteShort(&mut sb, n as i32);
            MSG_WriteCoord(&mut sb, coord);
            MSG_WriteAngle16(&mut sb, angle);
            MSG_WriteAngle(&mut sb, angle8);
            assert_eq!(data, [0xa5, lo, hi, lo, hi, lo, hi, lo, 0xa5]);
            MSG_BeginReadingFrom(&raw mut sb);
            assert_eq!(MSG_ReadShort(), n as i32);
            assert_eq!(MSG_ReadCoord().to_bits(), coord.to_bits());
            assert_eq!(MSG_ReadAngle16().to_bits(), angle.to_bits());
            assert_eq!(MSG_ReadAngle().to_bits(), angle8.to_bits());
            assert_eq!((msg_readcount, msg_badread), (7, 0));
        }
        MSG_BeginReading();
    }
}

#[test]
fn all_usercmd_masks() {
    let _lock = READERS.lock().unwrap();
    let mut data = [0; CAP + 2 * GUARD];
    let mut expected = Vec::with_capacity(14);
    for mask in 0..=255u8 {
        for long in [false, true] {
            let has = |flag| mask & flag != 0;
            let cmd = UsercmdC {
                msec: if has(128) { 231 } else { 0 },
                angles: [if has(1) { -90. } else { 0. }, 45., if has(2) { 90. } else { 0. }],
                forwardmove: if has(4) { 508 } else { 0 },
                sidemove: if has(8) { -512 } else { 0 },
                upmove: if has(16) { -12 } else { 0 },
                buttons: if has(32) { 129 } else { 0 },
                impulse: if has(64) { 42 } else { 0 },
                light_level: 177,
            };
            expected.clear();
            expected.push(mask);
            if long { expected.push(177); }
            if has(1) { expected.extend([0, 0xc0]); }
            expected.extend([0, 0x20]); // yaw is always present
            if has(2) { expected.extend([0, 0x40]); }
            for (flag, byte) in [(4, 127), (8, 128), (16, 253), (32, 129), (64, 42), (128, 231)] {
                if has(flag) { expected.push(byte); }
            }
            let mut sb = buffer(&mut data, GUARD + 1, &[]);
            unsafe {
                MSG_WriteUsercmd(&mut sb, &cmd, long as i32);
                check_buffer(&sb, &data, GUARD + 1, &expected, mask as usize);
                MSG_BeginReadingFrom(&raw mut sb);
                let mut out = Command([0xa5; GUARD + 28 + GUARD]);
                let decoded = out.ptr();
                MSG_ReadUsercmd(decoded, long as i32);
                assert_eq!((msg_readcount, msg_badread), (expected.len() as i32, 0));
                assert_eq!((*decoded).angles.map(f32::to_bits), cmd.angles.map(f32::to_bits));
                assert_eq!((*decoded).forwardmove, cmd.forwardmove);
                assert_eq!((*decoded).sidemove, cmd.sidemove);
                assert_eq!((*decoded).upmove, cmd.upmove);
                assert_eq!((*decoded).buttons, cmd.buttons);
                assert_eq!((*decoded).impulse, cmd.impulse);
                assert_eq!((*decoded).msec, cmd.msec);
                assert_eq!((*decoded).light_level, if long { 177 } else { 0 });
                MSG_BeginReading();
            }
        }
    }
}

#[test]
fn string_buffers_and_caps() {
    let _lock = READERS.lock().unwrap();
    let mut data = [0; CAP + 2 * GUARD];
    for n in 2046..=2049 {
        let mut bytes = vec![b'X'; n];
        bytes.extend(b"\0Y\n");
        let mut sb = buffer(&mut data, GUARD + 1, &bytes);
        unsafe {
            for reader in [MSG_ReadString, MSG_ReadStringLine] {
                MSG_BeginReadingFrom(&raw mut sb);
                let first = reader();
                assert_eq!(CStr::from_ptr(first).to_bytes(), &bytes[..n.min(2047)]);
                assert_eq!((msg_readcount, msg_badread), ((n + 1).min(2047) as i32, 0));
                if n >= 2047 {
                    assert_eq!(CStr::from_ptr(reader()).to_bytes(), &bytes[2047..n]);
                }
                assert_eq!((msg_readcount, msg_badread), ((n + 1) as i32, 0));
            }
            MSG_BeginReadingFrom(&raw mut sb);
            msg_readcount = (n - 2) as i32;
            let saved = MSG_ReadString();
            assert_eq!(CStr::from_ptr(MSG_ReadStringLine()).to_bytes(), b"Y");
            assert_eq!(CStr::from_ptr(saved).to_bytes(), b"XX");
            MSG_BeginReading();
        }
    }
}
