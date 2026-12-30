// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Hexenwail contributors.

#![forbid(unsafe_code)]

use std::io::Cursor;
use symphonia::core::{
    audio::SampleBuffer,
    codecs::{
        Decoder, CODEC_TYPE_FLAC, CODEC_TYPE_MP1, CODEC_TYPE_MP2, CODEC_TYPE_MP3, CODEC_TYPE_VORBIS,
    },
    errors::Error,
    formats::{FormatReader, SeekMode, SeekTo},
    io::MediaSourceStream,
    probe::Hint,
};
use symphonia::default::{get_codecs, get_probe};

// Symphonia reports a new logical bitstream only during playback, too late
// for the music chooser to fall back. Check the page boundaries at open;
// an embedded cover or comment can itself contain the OggS capture pattern.
#[cfg(feature = "vorbis")]
fn single_stream(mut data: &[u8]) -> bool {
    let mut first = true;
    while !data.is_empty() {
        let Some(header) = data.get(..27) else {
            return false;
        };
        if &header[..5] != b"OggS\0" || (header[5] & 2 != 0) != first {
            return false;
        }
        first = false;
        let end = 27 + header[26] as usize;
        let Some(lacing) = data.get(27..end) else {
            return false;
        };
        let payload: usize = lacing.iter().map(|&n| n as usize).sum();
        let Some(rest) = data.get(end + payload..) else {
            return false;
        };
        data = rest;
    }
    !first
}

pub struct Audio {
    reader: Box<dyn FormatReader>,
    decoder: Box<dyn Decoder>,
    track: u32,
    start: u64,
    pcm: SampleBuffer<i16>,
    offset: usize,
    pub rate: i32,
    pub channels: i32,
}

impl Audio {
    pub fn open(input: Vec<u8>, format: &str) -> Option<Self> {
        #[cfg(feature = "vorbis")]
        if format == "ogg" && !single_stream(&input) {
            return None;
        }
        let mut hint = Hint::new();
        hint.with_extension(format);
        let source = MediaSourceStream::new(Box::new(Cursor::new(input)), Default::default());
        let reader = get_probe()
            .format(&hint, source, &Default::default(), &Default::default())
            .ok()?
            .format;
        let track = reader.default_track()?;
        let params = &track.codec_params;
        // A hint alone doesn't constrain the probe. UMX also forwards Layer II.
        let family = match params.codec {
            CODEC_TYPE_MP1 | CODEC_TYPE_MP2 | CODEC_TYPE_MP3 => "mp3",
            CODEC_TYPE_FLAC => "flac",
            CODEC_TYPE_VORBIS => "ogg",
            _ => "wav",
        };
        if family != format {
            return None;
        }
        let decoder = get_codecs().make(params, &Default::default()).ok()?;
        let rate = i32::try_from(params.sample_rate?).ok()?;
        let channels = params.channels?.count() as i32;
        if rate <= 0 || !(1..=2).contains(&channels) {
            return None;
        }
        let pcm = SampleBuffer::new(
            0,
            symphonia::core::audio::SignalSpec::new(rate as u32, params.channels?),
        );
        let mut audio = Self {
            track: track.id,
            start: params.start_ts,
            reader,
            decoder,
            pcm,
            offset: 0,
            rate,
            channels,
        };
        audio.refill().then_some(audio)
    }

    fn refill(&mut self) -> bool {
        while let Ok(packet) = self.reader.next_packet() {
            if packet.track_id() != self.track {
                continue;
            }
            let decoded = match self.decoder.decode(&packet) {
                Ok(buf) => buf,
                Err(Error::DecodeError(_)) => continue,
                Err(_) => break,
            };
            if decoded.spec().rate != self.rate as u32
                || decoded.spec().channels.count() != self.channels as usize
            {
                break;
            }
            if decoded.frames() == 0 {
                continue;
            }
            if self.pcm.capacity() < decoded.frames() * self.channels as usize {
                self.pcm = SampleBuffer::new(decoded.capacity() as u64, *decoded.spec());
            }
            self.pcm.copy_interleaved_ref(decoded);
            self.offset = 0;
            return true;
        }
        false
    }

    // The mixer requests bytes, not necessarily a whole packet or even a
    // whole frame. Retain unread samples and never return a partial frame.
    // Emit contiguous chunks at byte offsets within the requested buffer.
    pub(super) fn read_frames(&mut self, bytes: usize, mut emit: impl FnMut(usize, &[i16])) -> usize {
        let channels = self.channels as usize;
        let samples = bytes / (channels * 2) * channels;
        let mut done = 0;
        while done < samples {
            if self.offset == self.pcm.len() && !self.refill() {
                break;
            }
            let n = (samples - done).min(self.pcm.len() - self.offset);
            emit(done * 2, &self.pcm.samples()[self.offset..self.offset + n]);
            self.offset += n;
            done += n;
        }
        done * 2
    }

    pub fn rewind(&mut self) -> bool {
        if self
            .reader
            .seek(
                SeekMode::Accurate,
                SeekTo::TimeStamp {
                    ts: self.start,
                    track_id: self.track,
                },
            )
            .is_err()
        {
            return false;
        }
        self.decoder.reset();
        self.offset = self.pcm.len();
        self.refill()
    }
}
