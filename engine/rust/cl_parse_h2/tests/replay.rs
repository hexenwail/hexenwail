// SPDX-License-Identifier: GPL-2.0-or-later
// Copyright (C) 2026 Hexenwail contributors.
// Keep properties in the parser's module: inspect the actual continuations
// without making any more of the shipping API public.
include!("../../src/cl_parse_h2.rs");
#[path = "../../src/brush_types.rs"]
pub mod brush_types;
#[path = "../../src/msg_io.rs"]
pub mod msg_io;
#[path = "../../src/sizebuf.rs"]
pub mod sizebuf;
#[path = "../../src/strlcpy.rs"]
pub mod strlcpy;

use std::{env, ffi::c_void, process::Command};

extern "C" {
    fn ParseTest_Run(out: *mut c_void, mode: i32);
    fn open_memstream(buf: *mut *mut u8, size: *mut usize) -> *mut c_void;
    fn fclose(stream: *mut c_void) -> i32;
    fn free(buf: *mut c_void);
}

// Each run needs fresh C and Rust process globals. In particular the short
// item test must start with the same inventory prefix as the old gate. Time
// only execution, never compilation or linking.
fn isolated(name: &str, run: impl FnOnce()) {
    if env::var_os("H2_PARSE_CASE").as_deref() == Some(name.as_ref()) {
        return run();
    }
    let child = Command::new("timeout").arg("8").arg(env::current_exe().unwrap())
        .args(["--exact", name, "--nocapture"]).env("H2_PARSE_CASE", name)
        .output().unwrap();
    let output = String::from_utf8_lossy(&child.stdout);
    assert!(child.status.success() && output.contains("1 passed"), "{name}: {}\n{output}\n{}",
            child.status, String::from_utf8_lossy(&child.stderr));
}

fn replay(mode: i32) {
    let mut data = ptr::null_mut();
    let mut size = 0;
    unsafe {
        let file = open_memstream(&mut data, &mut size);
        assert!(!file.is_null());
        ParseTest_Run(file, mode);
        assert_eq!(fclose(file), 0);
    }
    let text = unsafe { std::str::from_utf8(std::slice::from_raw_parts(data, size)).unwrap() };
    let mut actual = text.lines();
    let mut expected = FIXTURE.lines();
    let mut statuses = [0; 4];
    for (group, count) in [("inventory", 17), ("p18", 14), ("p19", 14), ("p20", 14),
                           ("p21", 14), ("js19", 15), ("p100", 13), ("commands", 41), ("limits", 8)] {
        for _ in 0..count {
            let row = expected.next().expect("short packet fixture");
            let mut fields = row.split_ascii_whitespace();
            assert_eq!(fields.next(), Some(group));
            statuses[fields.nth(3).unwrap().parse::<usize>().unwrap()] += 1;
            assert_eq!(actual.next(), Some(row), "packet trace mismatch");
        }
        if mode != 0 { break; }
    }
    if mode == 0 {
        assert!(expected.next().is_none());
        assert_eq!(statuses, [89, 58, 2, 1]);
    } else {
        assert_eq!(statuses, [11, 6, 0, 0]);
    }
    if mode == 2 {
        // The C parser never terminates on this input. The C host checks
        // Host_Error's message, the sticky error and the exact final cursor.
        assert!(actual.next().unwrap().starts_with("truncated-item 18 16 "));
    }
    assert!(actual.next().is_none());
    unsafe { free(data.cast()); }
}

#[test]
fn palette() {
    let source: [u8; 64 * 256] = std::array::from_fn(|i| (i % 256 + i / 256) as u8);
    let mut dest = [0u8; 64 * 256];
    let mut data = [255u8; 14 * 256];
    let offsets = [0, 256, 0, 0, 0];
    let masks = &mut data[512..];
    masks[0..2].fill(0);
    masks[257..259].fill(0);
    masks[512..514].fill(73);
    masks[2817..2819].fill(91);
    for (class, colors) in [(2, 0x1a), (2, 0xbf), (2, 0), (6, 0x1a)] {
        unsafe { H2_TranslatePalette(dest.as_mut_ptr(), source.as_ptr(), data.as_ptr(), &offsets, class, colors); }
        for (d, s) in dest.chunks_exact(256).zip(source.chunks_exact(256)) {
            if class == 2 && colors == 0x1a {
                assert_eq!(&d[..3], &[s[73], s[91], s[91]]);
                assert_eq!(&d[3..], &s[3..]);
            } else { assert_eq!(d, s); }
        }
    }
}

#[test]
fn step_interval() {
    const TICK: f64 = 1.0 / 72.0;
    let mut last = 0.0;
    assert_eq!(think_interval(&mut last, 0.0, 5.0), 0.1);
    assert_eq!(last, 5.0);
    // Army walk includes a stationary animation frame. The next move must
    // blend over one think, not the time since the last position change.
    let walk = [1, 1, 1, 1, 2, 3, 4, 4, 2, 2, 2, 1, 0, 1, 1, 1, 3, 3, 3, 3, 2, 1, 1, 1];
    for ticks in [8, 4] {
        let interval = ticks as f64 * TICK;
        let mut window = 0.1;
        last = 0.0;
        let mut last_move = 0.0;
        let mut widened = false;
        for (i, &distance) in walk.iter().cycle().take(3 * walk.len()).enumerate() {
            let time = 10.0 + i as f64 * interval;
            window = think_interval(&mut last, window, time);
            if distance == 0 { continue; }
            if i != 0 {
                assert_eq!(window, interval as f32);
                widened |= time - last_move > 1.5 * interval;
            }
            last_move = time;
        }
        assert!(widened);
    }
    last = 1.0;
    assert_eq!(think_interval(&mut last, 0.1111, 3.0), 0.1111);
    assert_eq!(last, 3.0);
    assert_eq!(think_interval(&mut last, 0.1111, 3.0), 0.1111);
    assert_eq!(think_interval(&mut last, 0.1111, 3.0 + TICK), TICK as f32);
    last = 4.0;
    let pain = think_interval(&mut last, 0.1, 4.0 + 3.0 * TICK);
    assert_eq!(think_interval(&mut last, pain, 4.0 + 11.0 * TICK), (8.0 * TICK) as f32);
    last = 6.0;
    assert_eq!(think_interval(&mut last, 0.1, 6.5), 0.5);
    assert_eq!(think_interval(&mut last, 0.1, 7.01), 0.1);
}

#[test]
fn packets() { isolated("packets", || replay(0)); }
#[test]
fn inventory() { isolated("inventory", || replay(1)); }
#[test]
fn truncated_item() { isolated("truncated_item", || replay(2)); }

// Direct H2_ParseNext tests: no C dispatch or fixture, only the layout
// exported by the client. Every action is a return to the caller, including
// those between individual inventory updates and the following signon.
unsafe fn begin(bytes: &mut [u8]) -> Packet {
    net_message.data = bytes.as_mut_ptr();
    net_message.cursize = bytes.len() as i32;
    net_message.maxsize = net_message.cursize;
    let mut p: Packet = std::mem::zeroed();
    assert!(H2_ParseNext(&mut p) == PacketStart);
    p
}

#[test]
fn packed_channels() {
    isolated("packed_channels", || unsafe {
        for word in 0..=u16::MAX {
            let [lo, hi] = word.to_le_bytes();
            let mut wire = [0xa5, 16, lo, hi, 1, 0x5a];
            let original = wire;
            let mut p = begin(&mut wire[1..5]);
            assert!(H2_ParseNext(&mut p) == StopSound);
            assert_eq!((p.x, p.y), ((word / 8) as i32, (word % 8) as i32));
            assert_eq!((msg_readcount, msg_badread), (3, 0));
            assert!(H2_ParseNext(&mut p) == End);
            assert_eq!((msg_readcount, msg_badread), (4, 1));
            assert_eq!(wire, original);
        }
    });
}

#[test]
fn inventory_pages() {
    isolated("inventory_pages", || unsafe {
        // Encode one selected slot in each page, then change only its count.
        // The reader must drain excess pages, not steal the next opcode or
        // let the discarded pages overwrite the last available slot.
        cl_protocol = 21;
        EXTENDED = true;
        let mut wire = Vec::with_capacity(104);
        for pages in 1..=24 {
            for slot in 0..32 {
                ptr::write_bytes(F.pages, 0, 8);
                *F.next_page = 0;
                for replace in [true, false] {
                    wire.clear();
                    wire.extend([0xa5, 49, 0]);
                    for i in 0..pages {
                        let more = if i + 1 < pages { 16 } else { 0 };
                        wire.extend([more | (1 << (slot / 8)), 1 << (slot % 8)]);
                        if replace { wire.extend([128 + i, 255 - i]); }
                        else { wire.push(127 - i); }
                    }
                    *F.signon = 0;
                    let cursor = wire.len() - 1;
                    wire.extend([25, 3, 0x5a]);
                    let mut p = begin(&mut wire[1..cursor + 3]);
                    assert!(H2_ParseNext(&mut p) == InventoryChanged);
                    assert_eq!((msg_readcount, msg_badread, *F.signon), (cursor as i32, 0, 0));
                    let stored = i32::from(pages.min(8));
                    assert_eq!(*F.next_page, stored);
                    let mut page = F.pages;
                    for i in 0..stored {
                        assert_eq!(page, F.pages.add(i as usize));
                        assert_eq!((*page).id, i + 1);
                        assert_eq!((*page).item[slot], 255 - i);
                        assert_eq!((*page).count[slot], if replace { i } else { 127 - i });
                        page = (*page).next;
                    }
                    assert!(page.is_null());
                    assert!(H2_ParseNext(&mut p) == Signon);
                    assert_eq!((*F.signon, msg_readcount), (3, cursor as i32 + 2));
                    assert!(H2_ParseNext(&mut p) == End);
                    assert_eq!((wire[0], wire[cursor + 3]), (0xa5, 0x5a));
                }
            }
        }
    });
}
