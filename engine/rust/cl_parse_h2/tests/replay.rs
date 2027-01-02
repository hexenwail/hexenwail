// SPDX-License-Identifier: GPL-2.0-or-later
// Copyright (C) 2026 Hexenwail contributors.
// Keep properties in the parser's module: inspect the actual continuations
// without making any more of the shipping API public.
include!(concat!(env!("OUT_DIR"), "/shared_abi.rs"));
#[path = "../../src/packet_error.rs"]
mod packet_error;
#[path = "../../src/cl_clock.rs"]
mod cl_clock;
#[path = "../../src/cl_colors.rs"]
mod cl_colors;
#[path = "../../src/stream_kind.rs"]
mod stream_kind;
#[path = "../../src/cl_tent.rs"]
mod cl_tent;
#[path = "../../src/brush_types.rs"]
pub mod brush_types;
#[path = "../../src/msg_io.rs"]
pub mod msg_io;
#[path = "../../src/sizebuf.rs"]
pub mod sizebuf;
#[path = "../../src/strlcpy.rs"]
pub mod strlcpy;
mod replay_suite {
use crate::{cl_tent, FIXTURE};
include!("../../src/cl_parse_h2.rs");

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
    let exact = format!("replay_suite::{name}");
    let child = Command::new("timeout").arg("8").arg(env::current_exe().unwrap())
        .args(["--exact", &exact, "--nocapture"]).env("H2_PARSE_CASE", name)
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
                           ("p21", 14), ("js19", 15), ("p100", 13), ("commands", 41), ("limits", 8),
                           ("baseline", 3)] {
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
        assert_eq!(statuses, [89, 61, 2, 1]);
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
    let offsets = [256, 256, 0, 0, 256];
    let masks = &mut data[512..];
    masks[0..2].fill(0);
    masks[257..259].fill(0);
    masks[512..514].fill(73);
    masks[2817..2819].fill(91);
    // Raw invalid H2 scores keep the source palette, even though HW player
    // presentation falls back to the Paladin (which has a nonempty ramp).
    for (class, colors) in [(2, 0x1a), (2, -230), (2, 0xbf), (2, 0), (5, 0x1a),
                            (6, 0x1a), (0, 0x1a), (i32::MIN, 0x1a)] {
        unsafe {
            translate_palette(dest.as_mut_ptr(), source.as_ptr(), data.as_ptr(), &offsets,
                class, color_components(colors));
        }
        for (d, s) in dest.chunks_exact(256).zip(source.chunks_exact(256)) {
            if matches!(class, 2 | 5) && matches!(colors, 0x1a | -230) {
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

#[test]
fn temporary_effects() {
    use cl_tent::{sound, Action::*, Effect, decode};
    isolated("temporary_effects", || unsafe {
        let mut e = Effect::default();
        let mut data = [8, 0, 240, 255, 4, 0, 0x5a];
        for id in 0..=255 {
            begin(&mut data);
            MSG_BeginReading();
            let action = decode(id, &mut e);
            let quake = matches!(id, 128 | 129 | 131 | 132 | 135 | 136);
            assert_eq!(e.quake != 0, quake);
            if quake || matches!(id, 0..=4 | 7 | 8 | 10 | 11) {
                assert_eq!(e.pos, [1.0, -2.0, 0.5]);
                assert_eq!(byte(), 0x5a);
                if id == 132 { assert_eq!(e.kind, 4); }
            } else if id >= 128 {
                assert_eq!(action, Unknown);
                assert_eq!(byte(), 8);
            }
        }
        begin(&mut data[..5]);
        MSG_BeginReading();
        assert_eq!(decode(132, &mut e), Skip);
        assert_eq!((msg_badread, msg_readcount), (1, 4));
        for id in 24..=32 {
            let mut wire = [0; 18];
            wire[..5].copy_from_slice(&[255, 255, 19, 5, 70]);
            wire[16 + usize::from(id == 29)] = 0x5a;
            begin(&mut wire);
            MSG_BeginReading();
            assert_eq!(decode(id, &mut e), Stream);
            assert_eq!((e.entity, e.flags, e.duration), (-1, 19, 0.25));
            assert_eq!(e.skin, if id == 29 { 70 } else { 0 });
            if id == 26 || id == 27 {
                let first = if id == 26 { c"models/stsunsf1.mdl" } else { c"models/stsunsf5.mdl" };
                assert_eq!(e.models, [Some(first), (id == 26).then_some(c"models/stsunsf2.mdl"),
                    Some(c"models/stsunsf3.mdl"), Some(c"models/stsunsf4.mdl")]);
            } else {
                let model = match id {
                    24 => c"models/stltng2.mdl", 25 => c"models/stchain.mdl",
                    28 => c"models/stlghtng.mdl", 29 => c"models/stclrbm.mdl",
                    30 => c"models/stice.mdl", 31 => c"models/stmedgaz.mdl",
                    32 => c"models/fambeam.mdl", _ => unreachable!(),
                };
                assert_eq!(e.models, [Some(model), None, None, None]);
            }
            assert_eq!(byte(), 0x5a);
        }
        let mut ids = [0u8; 12];
        let bank: [*mut u8; 12] = core::array::from_fn(|i| ids.as_mut_ptr().add(i));
        for (kind, index) in [(0,0), (1,0), (3,4), (4,4), (7,5), (8,6)] {
            let h2 = if index < 5 { bank[index+7] } else { ptr::null_mut() };
            assert_eq!(sound(&bank, kind, false, || 1), h2);
            assert_eq!(sound(&bank, kind, true, || 1), bank[index]);
            let mut missing = bank;
            missing[index] = ptr::null_mut();
            assert_eq!(sound(&missing, kind, true, || 1), h2);
        }
        for (roll, index) in [(0,3), (1,1), (2,2), (3,3)] {
            let mut random = [5, roll].into_iter();
            assert_eq!(sound(&bank, 0, true, || random.next().unwrap()), bank[index]);
        }
    });
}

// Direct advance tests: no C dispatch or fixture, only the layout
// exported by the client. Every action is a return to the caller, including
// those between individual inventory updates and the following signon.
unsafe fn begin(bytes: &mut [u8]) -> Packet {
    net_message.data = bytes.as_mut_ptr();
    net_message.cursize = bytes.len() as i32;
    net_message.maxsize = net_message.cursize;
    let mut p: Packet = std::mem::zeroed();
    assert!(advance(&mut p) == PacketStart);
    p
}

#[test]
fn js19_deadline() {
    use lerp_finish::{encode, send_interval};

    // Both edges of the implicit 100 ms window, and the first unencodable
    // interval. The last product is 255.5 in f32 but just below it in f64.
    assert!(!send_interval(0.0, 24.5 / 255.0, true));
    assert!(send_interval(0.0, 26.5 / 255.0, true));
    assert!(send_interval(1.0, 2.0, true));
    assert!(!send_interval(1.0, 2.0 + 0.5 / 255.0, true));

    // One small shift of the packet clock must cross the half-tick boundary.
    assert_eq!(encode(20.0, 20.5), 128);
    assert_eq!(encode(20.0 + 1e-9, 20.5), 127);
    assert_eq!(encode(20.0, 19.5), 0);
    assert_eq!(encode(20.0, 21.5), 255);

    isolated("js19_deadline", || unsafe {
        cl_protocol = 19;
        *F.js.cast_mut() = 1;
        (*F.mtime)[0] = 12.5;
        // Bit 20 with no deadline byte: publish the signed read before
        // reporting the sticky packet error, without advancing past EOF.
        let mut wire = [0x81, 0x80, 0x10, 1];
        let mut packet = begin(&mut wire);
        assert!(advance(&mut packet) == BadRead);
        assert_eq!((msg_readcount, msg_badread), (4, 1));
        let e = entity(1);
        assert_ne!(field!(e, lerpflags, i32) & FINISH, 0);
        assert_eq!(field!(e, lerpfinish, f64), 12.5 - 1.0 / 255.0);
    });
}

#[test]
fn truncated_entity_header() {
    isolated("truncated_entity_header", || unsafe {
        // U_SIGNAL | U_MOREBITS, then U_MOREBITS2 | U_MODEL.
        let mut wire = [0x81, 0x84];
        for (len, flags) in [(1, 1), (2, 0x8401)] {
            let mut packet = begin(&mut wire[..len]);
            assert!(advance(&mut packet) == Truncated);
            assert_eq!((packet.bits, msg_readcount, msg_badread), (flags, len as i32, 1));
        }
    });
}

#[test]
fn truncated_lightstyle() {
    isolated("truncated_lightstyle", || unsafe {
        let mut wire = [svc::LIGHT_STYLE as u8, 255, b'a', b'z'];
        let mut packet = begin(&mut wire[..1]);
        assert!(advance(&mut packet) == BadStyle);
        assert_eq!((msg_readcount, msg_badread), (1, 1));

        // A missing terminator is a packet error, not a bad index. Both
        // clients still apply the received frames before reporting it.
        let mut packet = begin(&mut wire);
        assert!(advance(&mut packet) == BadRead);
        assert_eq!((msg_readcount, msg_badread), (4, 1));
        let style = &(*F.styles)[255];
        assert_eq!(style.len, 2);
        assert_eq!((style.average as u8, style.peak as u8), (b'm', b'z'));
    });
}

#[test]
fn sparse_clientdata() {
    isolated("sparse_clientdata", || unsafe {
        // Complementary wire masks: a full update cannot catch permuted bits.
        // Height, roll, X/Z velocity, Y punch, water and armor.
        let mut first = [15, 0xa9, 0x29, 23, 0xfd, 0xfe, 5, 7, 222];
        let mut packet = begin(&mut first);
        assert!(advance(&mut packet) == End);
        assert_eq!((*F.ground, *F.water), (0, 1));
        assert_eq!((*F.viewheight, *F.roll), (23.0, -3.0));
        assert_eq!((*F.stats)[4], 222);

        // Pitch, X/Z punch, Y velocity, ground, frame and weapon. Omitted
        // payloads persist, but absent status bits clear and history advances.
        let mut second = [15, 0x56, 0x54, 4, 9, 0xfc, 6, 171, 0x26, 2];
        let mut packet = begin(&mut second);
        assert!(advance(&mut packet) == End);
        assert_eq!((*F.ground, *F.water), (1, 0));
        assert_eq!((*F.viewheight, *F.pitch, *F.roll), (23.0, 4.0, -3.0));
        assert_eq!(*F.punch, [9.0, 5.0, 6.0]);
        assert_eq!(*F.velocity, [[-32.0, -64.0, 112.0], [-32.0, 0.0, 112.0]]);
        assert_eq!(((*F.stats)[2], (*F.stats)[4], (*F.stats)[5]), (550, 222, 171));
    });
}

#[test]
fn sparse_inventory_masks() {
    isolated("sparse_inventory_masks", || unsafe {
        for groups in 0..=u8::MAX {
            let mut wire = [1u8; 10]; // trailing svc_nop
            wire[0] = groups;
            let mut expected = [0u8; 8];
            let mut n = 1;
            for (i, value) in expected.iter_mut().enumerate() {
                if groups & (1 << i) == 0 { continue; }
                *value = 0x80 + i as u8;
                wire[n] = *value;
                n += 1;
            }
            for cut in 0..n {
                begin(&mut wire[..cut]);
                MSG_BeginReading();
                inventory_masks();
                assert_eq!((msg_readcount, msg_badread), (cut as i32, 1));
            }
            begin(&mut wire[..=n]);
            MSG_BeginReading();
            let (lo, hi) = inventory_masks();
            assert_eq!(lo.to_le_bytes(), expected[..4]);
            assert_eq!(hi.to_le_bytes(), expected[4..]);
            assert_eq!((msg_readcount, msg_badread), (n as i32, 0));
            assert_eq!(byte(), 1);
        }
    });
}

#[test]
fn packed_channels() {
    isolated("packed_channels", || unsafe {
        // The same all-ones short names different entities. H2 uses a
        // separate mask (including both index extensions); HW strips flags.
        let mut h2 = [6, 0x0f, 128, 48, 0xff, 0xff, 255, 0, 0, 0, 0, 0, 0];
        let mut p = begin(&mut h2);
        assert!(advance(&mut p) == Sound);
        assert_eq!((p.sound.entity, p.sound.channel, p.sound.index), (8191, 7, 1023));
        assert_eq!((p.sound.volume, p.sound.attenuation), (128.0 / 255.0, 0.75));
        assert_eq!((msg_readcount, msg_badread), (13, 0));

        let mut hw = [0xff, 0xff, 128, 48, 255, 0, 0, 0, 0, 0, 0];
        let mut p = begin(&mut hw);
        MSG_BeginReading();
        assert!(p.sound.read(svc::SOUND, true) == Sound);
        assert_eq!((p.sound.entity, p.sound.channel, p.sound.index), (2047, 7, 255));
        assert_eq!((p.sound.volume, p.sound.attenuation), (128.0 / 255.0, 1.5));
        assert_eq!((msg_readcount, msg_badread), (11, 0));

        // Each flag alone consumes one byte and leaves the other option
        // at its default. HW puts volume above attenuation, unlike H2.
        for (h2_mask, hw_high, volume, h2_attenuation, hw_attenuation) in [
            (1, 0x80, 96.0 / 255.0, 1.0, 1.0),
            (2, 0x40, 1.0, 1.5, 3.0),
        ] {
            let mut h2 = [6, h2_mask, 96, 0, 0, 123, 0, 0, 0, 0, 0, 0];
            let mut p = begin(&mut h2);
            assert!(advance(&mut p) == Sound);
            assert_eq!((p.sound.index, p.sound.volume, p.sound.attenuation), (123, volume, h2_attenuation));
            assert_eq!((msg_readcount, msg_badread), (12, 0));

            let mut hw = [0, hw_high, 96, 123, 0, 0, 0, 0, 0, 0];
            let mut p = begin(&mut hw);
            MSG_BeginReading();
            assert!(p.sound.read(svc::SOUND, true) == Sound);
            assert_eq!((p.sound.index, p.sound.volume, p.sound.attenuation), (123, volume, hw_attenuation));
            assert_eq!((msg_readcount, msg_badread), (10, 0));
        }

        // Protocol 100's explicit channel follows the entity short.
        let mut large = [6, 0x10, 0, 32, 5, 123, 0, 0, 0, 0, 0, 0];
        let mut p = begin(&mut large);
        assert!(advance(&mut p) == Sound);
        assert_eq!((p.sound.entity, p.sound.channel, p.sound.index), (8192, 5, 123));
        assert_eq!((p.sound.volume, p.sound.attenuation), (1.0, 1.0));
        assert_eq!((msg_readcount, msg_badread), (12, 0));

        for word in 0..=u16::MAX {
            let [lo, hi] = word.to_le_bytes();
            let mut wire = [0xa5, 16, lo, hi, 1, 0x5a];
            let original = wire;
            let mut p = begin(&mut wire[1..5]);
            assert!(advance(&mut p) == StopSound);
            assert_eq!((p.sound.entity, p.sound.channel), ((word / 8) as i32, (word % 8) as i32));
            assert_eq!((msg_readcount, msg_badread), (3, 0));
            assert!(advance(&mut p) == End);
            assert_eq!((msg_readcount, msg_badread), (4, 1));
            assert_eq!(wire, original);

            // The same stop key in HW has a signed entity field.
            let mut hw = begin(&mut wire[2..5]);
            MSG_BeginReading();
            assert!(hw.sound.read(svc::STOP_SOUND, true) == StopSound);
            assert_eq!((hw.sound.entity, hw.sound.channel),
                       ((word as i16 as i32).div_euclid(8), (word % 8) as i32));
            assert_eq!((msg_readcount, msg_badread), (2, 0));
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
                    assert!(advance(&mut p) == InventoryChanged);
                    assert_eq!((msg_readcount, msg_badread, *F.signon), (cursor as i32, 0, 0));
                    let stored = i32::from(pages.min(8));
                    assert_eq!(*F.next_page, stored);
                    let mut page = F.pages;
                    for i in 0..stored {
                        assert_eq!(page, F.pages.add(i as usize));
                        assert_eq!((*page).id, i + 1);
                        assert_eq!((*page).item_id[slot], 255 - i);
                        assert_eq!((*page).item_cnt[slot], if replace { i } else { 127 - i });
                        page = (*page).next;
                    }
                    assert!(page.is_null());
                    assert!(advance(&mut p) == Signon);
                    assert_eq!((*F.signon, msg_readcount), (3, cursor as i32 + 2));
                    assert!(advance(&mut p) == End);
                    assert_eq!((wire[0], wire[cursor + 3]), (0xa5, 0x5a));
                }
            }
        }
    });
}
}
