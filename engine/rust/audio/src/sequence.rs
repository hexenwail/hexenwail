// SPDX-License-Identifier: GPL-2.0-or-later
// Windows stream conversion from mid2strm.c, originally (C) Raven Software Corp.
// Few bits from Doom Legacy: Copyright (C) 1998-2000 by DooM Legacy Team.
// Copyright (C) 2006-2012 O.Sezer <sezero@users.sourceforge.net>
// Copyright (C) 2026 Hexenwail contributors.

#![forbid(unsafe_code)]

use midly::{Format, MetaMessage, Timing, TrackEventKind};
use std::cmp::Reverse;
use std::collections::BinaryHeap;

pub(super) const CALLBACK: u32 = 0x4000_0000;
const TEMPO: u32 = 0x0100_0000;
const NOP: u32 = 0x0200_0000;

pub(super) struct Sequence {
    pub division: u32,
    pub events: Vec<[u32; 3]>,
}

// midly owns SMF and RMID parsing, running status, VLQs and channel encoding.
// Merge by (absolute tick, input track) without allocating an event tree.
pub(super) fn decode(data: &[u8]) -> Option<Sequence> {
    let (header, tracks) = midly::parse(data).ok()?;
    let count = tracks.size_hint().1?;
    if !(1..=256).contains(&count)
        || header.format == Format::Sequential
        || (header.format == Format::SingleTrack && count != 1)
    {
        return None;
    }
    let division = match header.timing {
        Timing::Metrical(n) => n.as_int() as u32,
        Timing::Timecode(_, 0) => return None,
        Timing::Timecode(fps, sub) => {
            u16::from_be_bytes([0u8.wrapping_sub(fps.as_int()), sub]) as u32
        }
    };
    if division == 0 {
        return None;
    }
    let mut sources = Vec::with_capacity(count);
    let mut next = BinaryHeap::with_capacity(count);
    for (id, track) in tracks.enumerate() {
        if id >= count {
            return None;
        }
        let mut track = track.ok()?;
        let first = track.next()?.ok()?;
        next.push(Reverse((first.delta.as_int() as u64, id)));
        sources.push((track, first.kind));
    }
    if sources.len() != count {
        return None;
    }
    let mut events = Vec::new();
    let mut last = 0;
    let mut end = 0;
    while let Some(Reverse((tick, id))) = next.pop() {
        end = tick;
        let (track, kind) = &mut sources[id];
        let word = match kind {
            TrackEventKind::Midi { .. } => {
                let mut bytes = [0; 4];
                kind.as_live_event()?.write(&mut &mut bytes[..3]).ok()?;
                let volume = bytes[0] & 0xf0 == 0xb0 && bytes[1] == 7;
                Some(u32::from_le_bytes(bytes) | if volume { CALLBACK } else { 0 })
            }
            TrackEventKind::Meta(MetaMessage::Tempo(t)) => Some(TEMPO | t.as_int()),
            TrackEventKind::Meta(MetaMessage::EndOfTrack) => continue,
            _ => None,
        };
        if let Some(word) = word {
            events.try_reserve(1).ok()?;
            events.push([u32::try_from(tick - last).ok()?, 0, word]);
            last = tick;
        }
        let event = track.next()?.ok()?;
        next.push(Reverse((
            tick.checked_add(event.delta.as_int() as u64)?,
            id,
        )));
        *kind = event.kind;
    }
    if events.is_empty() {
        return None;
    }
    if end != last {
        events.try_reserve(1).ok()?;
        events.push([u32::try_from(end - last).ok()?, 0, NOP]);
    }
    Some(Sequence { division, events })
}

#[cfg(test)]
mod tests {
    use super::*;
    fn smf(format: u16, tracks: &[&[u8]]) -> Vec<u8> {
        let mut data = b"MThd\0\0\0\x06".to_vec();
        data.extend(format.to_be_bytes());
        data.extend((tracks.len() as u16).to_be_bytes());
        data.extend(480u16.to_be_bytes());
        for &track in tracks {
            data.extend(b"MTrk");
            data.extend((track.len() as u32).to_be_bytes());
            data.extend(track);
        }
        data
    }
    #[test]
    fn simultaneous_tracks() {
        let timing = [0, 255, 81, 3, 7, 161, 32, 20, 255, 47, 0];
        let control = [0, 177, 7, 100, 10, 7, 50, 0, 255, 47, 0];
        let data = smf(1, &[&timing, &control]);
        let seq = decode(&data).unwrap();
        assert_eq!(seq.division, 480);
        assert_eq!(
            seq.events,
            [
                [0, 0, TEMPO | 500000],
                [0, 0, CALLBACK | 0x6407b1],
                [10, 0, CALLBACK | 0x3207b1],
                [10, 0, NOP]
            ]
        );
        let mut riff = b"RIFF".to_vec();
        riff.extend((data.len() as u32 + 12).to_le_bytes());
        riff.extend(b"RMIDdata");
        riff.extend((data.len() as u32).to_le_bytes());
        riff.extend(&data);
        assert_eq!(decode(&riff).unwrap().events, seq.events);
        assert!(decode(&smf(0, &[&timing, &control])).is_none());
        assert!(decode(&smf(2, &[&control])).is_none());
        assert!(decode(&smf(1, &[&control[..]; 257])).is_none());
        for n in 0..data.len() {
            assert!(decode(&data[..n]).is_none());
        }
    }
}
