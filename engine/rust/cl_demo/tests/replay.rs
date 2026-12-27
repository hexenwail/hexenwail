// SPDX-License-Identifier: GPL-2.0-or-later
// Copyright (C) 2026 Hexenwail contributors.
use std::ffi::{c_char, c_void, CString};

extern "C" {
    fn DemoTest_Run(file: i32, scenario: *const c_char, data: *const u8, n: usize, len: *mut usize) -> *mut u8;
    fn DemoTest_Bench() -> f64;
    fn free(p: *mut c_void);
}

// open_memstream's buffer is owned by libc. Observe it in place, including
// binary packets, then release it before opening the next trace.
fn run(file: i32, scenario: &str, input: &[u8], packets: Option<usize>) -> (usize, u64) {
    let name = CString::new(scenario).unwrap();
    let mut len = 0;
    unsafe {
        let buf = DemoTest_Run(file, name.as_ptr(), input.as_ptr(), input.len(), &mut len);
        let log = std::slice::from_raw_parts(buf, len);
        if let Some(count) = packets {
            assert!(log.ends_with(format!("packets {count}\n").as_bytes()), "cut {}", input.len());
        }
        if scenario == "negative" {
            assert!(log.windows(8).any(|s| s == b"error 1\n"));
        }
        let digest = log.iter().fold(0xcbf29ce484222325u64, |h, &b| {
            (h ^ u64::from(b)).wrapping_mul(0x100000001b3)
        });
        free(buf.cast());
        (len, digest)
    }
}

fn hex(s: &str) -> u64 {
    u64::from_str_radix(s, 16).unwrap()
}

// Model the outer framing independently of the parser. FS_fread counts a
// partially present item as one, even for a truncated payload; an entirely
// absent payload is the first cut at which its packet does not arrive.
fn payloads(bytes: &[u8]) -> [usize; 3] {
    assert_eq!(&bytes[..3], b"-1\n");
    let mut pos = 3;
    let starts = std::array::from_fn(|_| {
        let len = u32::from_le_bytes(bytes[pos..pos + 4].try_into().unwrap()) as usize;
        let body = pos + 16;
        assert!(len != 0);
        pos = body + len;
        body
    });
    assert_eq!(pos, bytes.len());
    starts
}

// The diagnostic message count is process-global and spans all playbacks.
// Keep the fixture order and both backends in this one test per layout.
#[test]
fn demo_transcript() {
    let mut lines = include_str!("fixtures/demo.txt").lines();
    let mut prefixes = 0;
    for file in 0..=1 {
        for kind in ["commands", "record", "18", "19", "20", "21", "100", "js19", "js19deadline",
                     "limits", "clocks", "seek", "oversize", "layout"] {
            let mut fields = lines.next().expect("truncated demo fixture").split_ascii_whitespace();
            let tag = fields.next().unwrap();
            assert_eq!(fields.next().unwrap().parse::<i32>().unwrap(), file);
            assert_eq!(fields.next().unwrap(), kind);
            match tag {
                "movie" => {
                    let wire = fields.next().unwrap();
                    assert_eq!(wire.len() % 2, 0);
                    let mut bytes = vec![0xa5];
                    bytes.extend((0..wire.len()).step_by(2).map(|i| hex(&wire[i..i+2]) as u8));
                    bytes.push(0x5a);
                    let original = bytes.clone();
                    let data = &bytes[1..bytes.len()-1];
                    let starts = payloads(data);
                    for cut in 0..=data.len() {
                        let packets = starts.iter().filter(|&&pos| pos < cut).count();
                        let (_, actual) = run(file, "prefix", &data[..cut], Some(packets));
                        assert_eq!(actual, hex(fields.next().unwrap()), "file {file}, {kind} cut {cut}");
                        prefixes += 1;
                    }
                    assert_eq!(bytes, original);
                }
                "run" => {
                    let len = fields.next().unwrap().parse().unwrap();
                    let digest = hex(fields.next().unwrap());
                    assert_eq!(run(file, kind, &[], None), (len, digest), "file {file}, {kind}");
                }
                _ => panic!("unknown demo fixture {tag}"),
            }
            assert!(fields.next().is_none());
        }
        // Do not ask vanilla C to issue a SIZE_MAX read. The Rust dispatcher
        // must diagnose a negative length before requesting a packet body.
        run(file, "negative", &[], None);
    }
    assert!(lines.next().is_none());
    assert!(prefixes >= 1804);
    eprintln!("H2 demo: {prefixes} prefixes; 200k clock + poll CPU: Rust {:.3} ms",
              unsafe { DemoTest_Bench() } * 1000.0);
}
