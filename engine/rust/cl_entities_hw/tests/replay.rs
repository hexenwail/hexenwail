// SPDX-License-Identifier: GPL-2.0-or-later
// Copyright (C) 2026 Hexenwail contributors.

use cl_entities_hw_rs::{
    cl_entities_hw::*,
    msg_io::{msg_badread, msg_readcount, MSG_BeginReading},
    net_message,
};
use std::sync::Mutex;

const FIXTURE: &str = include_str!("fixtures/cl_entities_hw.txt");
const BASIS: u64 = 14695981039346656037;
static READER: Mutex<()> = Mutex::new(());

fn mix(h: u64, word: u32) -> u64 {
    (h ^ u64::from(word)).wrapping_mul(1099511628211)
}

fn words(entity: Entity) -> [u32; 21] {
    // cl_hw_entities.h: 21 consecutive four-byte ints/floats, no padding.
    // Preserve the exact bits, not an approximate comparison of coordinates.
    unsafe { std::mem::transmute(entity) }
}

fn state(mut h: u64, table: &[Entity]) -> u64 {
    for &entity in table {
        h = words(entity).into_iter().fold(h, mix);
    }
    h
}

#[repr(align(4))]
struct Wire([u8; 72]);

// Tests hold READER for the entire sequence. No MSG pointer outlives
// the temporary packet and the guard bytes aren't part of the readable span.
fn read<T>(wire: &[u8], offset: usize, parse: impl FnOnce() -> T) -> (T, i32, i32) {
    let mut storage = Wire([0xa5; 72]);
    let end = offset + wire.len();
    storage.0[offset..end].copy_from_slice(wire);
    let data = storage.0[offset..].as_mut_ptr();
    unsafe {
        net_message.data = data;
        net_message.cursize = wire.len() as i32;
        MSG_BeginReading();
    }
    let result = parse();
    unsafe {
        assert_eq!((net_message.data, net_message.cursize), (data, wire.len() as i32));
        net_message.data = std::ptr::null_mut();
    }
    assert_eq!(&storage.0[offset..end], wire);
    assert!(storage.0[..offset].iter().chain(&storage.0[end..]).all(|&b| b == 0xa5));
    unsafe { (result, msg_readcount, msg_badread) }
}

fn player(players: &mut [Entity; 32], wire: &[u8], offset: usize, h: u64) -> (i32, i32, i32, u64) {
    let mut discard = Entity::default();
    let (slot, count, bad) = read(wire, offset, || unsafe { read_player(players, &mut discard).0 });
    let h = [slot, count, bad].into_iter().fold(h, |h, x| mix(h, x as u32));
    let h = state(h, std::slice::from_ref(&discard));
    (slot, count, bad, state(h, players))
}

fn sweep(players: &mut [Entity; 32], start: usize, offset: usize) -> u64 {
    let mut h = BASIS;
    let mut wire = [0; 64];
    for flags in start..start + 256 {
        wire[0] = if flags % 13 == 0 { 32 } else { (flags & 31) as u8 };
        wire[1..3].copy_from_slice(&(flags as u16).to_le_bytes());
        for (i, byte) in wire.iter_mut().enumerate().skip(3) {
            *byte = (i * 31 + flags) as u8;
        }
        let len = if flags % 3 == 0 { flags % 64 } else { 64 };
        h = player(players, &wire[..len], offset, h).3;
    }
    h
}

#[test]
fn replay_entity_stream() {
    let _guard = READER.lock().unwrap();
    assert_eq!(std::mem::align_of::<Entity>(), 4);
    for offset in [1, 3] {
        let mut baselines = [Entity::default(); 768];
        let mut entities = [Entity::default(); 768];
        let mut players = [Entity::default(); 32];
        let mut sequence = -1;
        let mut baseline_hash = 0;
        let (mut numbered, mut statics, mut full, mut delta, mut flags, mut directed) = (0, 0, 0, 0, 0, 0);
        for line in FIXTURE.lines() {
            let mut fields = line.split_ascii_whitespace();
            let kind = fields.next().unwrap();
            let input = fields.next().unwrap();
            let expected = u64::from_str_radix(fields.next_back().unwrap(), 16).unwrap();
            if kind == "flags" {
                assert_eq!(input.parse::<usize>().unwrap(), flags);
                assert_eq!(sweep(&mut players, flags, offset), expected, "{line}");
                flags += 256;
                continue;
            }
            let mut buffer = [0; 64];
            let wire = if input == "-" {
                &[][..]
            } else {
                assert_eq!(input.len() % 2, 0);
                for i in (0..input.len()).step_by(2) {
                    buffer[i / 2] = u8::from_str_radix(&input[i..i + 2], 16).unwrap();
                }
                &buffer[..input.len() / 2]
            };
            let mut number = || fields.next().unwrap().parse::<i32>().unwrap();
            let cursor = (number(), number());
            let (count, bad, hash) = match kind {
                "baseline" => {
                    numbered += 1;
                    let (_, count, bad) = read(wire, offset, || unsafe {
                        HWCL_ReadBaseline(&mut baselines)
                    });
                    baseline_hash = state(BASIS, &baselines);
                    (count, bad, baseline_hash)
                }
                "static" => {
                    statics += 1;
                    let (entity, count, bad) = read(wire, offset, || unsafe { read_baseline() });
                    (count, bad, state(BASIS, &[entity]))
                }
                "full" | "delta" => {
                    let is_delta = kind == "delta";
                    if is_delta { delta += 1; } else { full += 1; }
                    let incoming = number();
                    let mut clock = Clock::default();
                    let (_, count, bad) = read(wire, offset, || unsafe {
                        HWCL_ReadPacketEntities(&mut entities, &baselines, &mut sequence, incoming,
                                                is_delta as i32, &mut clock, 3.5)
                    });
                    let expected_sequence = number();
                    let stamped = number();
                    assert_eq!((sequence, clock.pending), (expected_sequence, stamped), "{line}");
                    assert_eq!(clock.update_time, 3.5 * f64::from(stamped), "{line}");
                    assert_eq!(state(BASIS, &baselines), baseline_hash, "{line}");
                    (count, bad, state(BASIS, &entities))
                }
                "player" => {
                    directed += 1;
                    let (slot, count, bad, hash) = player(&mut players, wire, offset, BASIS);
                    assert_eq!(slot, number(), "{line}");
                    (count, bad, hash)
                }
                _ => panic!("unknown record: {line}"),
            };
            assert!(fields.next().is_none(), "{line}");
            assert_eq!((count, bad), cursor, "{line}");
            assert_eq!(hash, expected, "{line}");
        }
        assert!(numbered >= 126 && statics >= 19);
        assert!(full >= 35 && delta >= 11);
        assert_eq!(flags, 65536);
        assert!(directed >= 50);
    }
}

#[test]
fn delta_source_and_clock() {
    let _guard = READER.lock().unwrap();
    let baselines = [Entity::default(); 768];
    let mut entities = [Entity::default(); 768];
    // A matching low byte is insufficient before the first full frame. A
    // complete stale frame stamps the clock but never commits its updates.
    for prior in [-1, 0, 255, 256, 511] {
        for source in 0..=255 {
            let mut sequence = prior;
            entities[511] = Entity::default();
            let wire = [source, 255, 33, 88, 0, 0, 9];
            let mut clock = Clock { pending: 1, update_time: 2.5, server_time_offset: -1.0 };
            let result = read(&wire, 1, || unsafe {
                HWCL_ReadPacketEntities(&mut entities, &baselines, &mut sequence, 512, 1, &mut clock, 4.0)
            });
            assert_eq!(result, ((), 6, 0));
            assert_eq!((clock.pending, clock.update_time, clock.server_time_offset), (1, 4.0, -1.0));
            // An incomplete next delta cannot erase the sample awaiting the frame latch.
            let partial = read(&wire[..2], 1, || unsafe {
                HWCL_ReadPacketEntities(&mut entities, &baselines, &mut sequence, 513, 1, &mut clock, 5.0)
            });
            assert_ne!(partial.2, 0);
            assert_eq!((clock.pending, clock.update_time, clock.server_time_offset), (1, 4.0, -1.0));
            let applied = prior >= 0 && prior as u8 == source;
            assert_eq!(sequence, if applied { 512 } else { prior });
            let mut expected = [0; 21];
            if applied {
                expected[0] = 1;
                expected[2] = 88;
            }
            assert_eq!(words(entities[511]), expected);
        }
    }
}

#[test]
fn sparse_pose_axes() {
    let _guard = READER.lock().unwrap();
    let baselines = [Entity::default(); 768];
    let mut entities = [Entity::default(); 768];
    let mut sequence = -1;
    let mut clock = Clock { pending: 0, update_time: 0.0, server_time_offset: 0.0 };
    // Entity 7: only angle X, origin Y and angle Z. Leave the next opcode unread.
    let wire = [7, 0x84, 3, 64, 16, 0, 192, 0, 0, 9];
    let result = read(&wire, 1, || unsafe {
        HWCL_ReadPacketEntities(&mut entities, &baselines, &mut sequence, 5, 0, &mut clock, 1.0)
    });
    assert_eq!(result, ((), 9, 0));
    let fields = words(entities[7]);
    assert_eq!(fields[11..14], [0, 2.0f32.to_bits(), 0]);
    assert_eq!(fields[14..17], [90.0f32.to_bits(), 0, (-90.0f32).to_bits()]);
}
