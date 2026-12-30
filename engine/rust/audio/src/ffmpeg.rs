// SPDX-License-Identifier: GPL-2.0-or-later
// Optional streaming music adapter for system libavformat, libavcodec and libswresample.
// Copyright (C) 2026 Hexenwail contributors.

#![deny(unsafe_op_in_unsafe_fn)]

use super::{initialize, shutdown, CON_Printf, Codec, Info, S_CodecUtilClose, Stream};
use engine_rs::quakefs::{FSHandleC, FS_feof, FS_fread, FS_fseek, FS_ftell};
use std::{
    ffi::{c_char, c_int, c_void, CStr},
    ptr::{self, null, null_mut},
};

#[allow(
    non_camel_case_types,
    non_snake_case,
    non_upper_case_globals,
    dead_code,
    improper_ctypes
)]
mod av {
    include!(env!("HW_FFMPEG_BINDINGS"));
}
use av::*;

mod decode {
    #![forbid(unsafe_code)]

    use super::{av::*, CStr, Info};

    pub(super) fn check(rc: i32) -> Result<(), i32> {
        if rc < 0 {
            Err(rc)
        } else {
            Ok(())
        }
    }

    // All four entries have one type, so dispatch from the requested name.
    pub(super) fn input(name: &CStr) -> Option<(&'static CStr, &'static [AVCodecID])> {
        let ext = name.to_bytes().rsplit(|&b| b == b'.').next()?;
        if ext.eq_ignore_ascii_case(b"m4a") {
            Some((c"mov", &[AV_CODEC_ID_AAC]))
        } else if ext.eq_ignore_ascii_case(b"aac") {
            Some((c"aac", &[AV_CODEC_ID_AAC]))
        } else if ext.eq_ignore_ascii_case(b"ac3") {
            Some((c"ac3", &[AV_CODEC_ID_AC3]))
        } else if ext.eq_ignore_ascii_case(b"wma") {
            Some((
                c"asf",
                &[
                    AV_CODEC_ID_WMAV1,
                    AV_CODEC_ID_WMAV2,
                    AV_CODEC_ID_WMAPRO,
                    AV_CODEC_ID_WMALOSSLESS,
                    AV_CODEC_ID_WMAVOICE,
                ],
            ))
        } else {
            None
        }
    }

    pub(super) enum Seek {
        To(i64),
        Return(i64),
    }

    pub(super) fn seek(len: i64, offset: i64, whence: i32, tell: impl FnOnce() -> i64) -> Seek {
        let base = match whence & !(AVSEEK_FORCE as i32) {
            0 => 0,
            1 => tell(),
            2 => len,
            n if n == AVSEEK_SIZE as i32 => return Seek::Return(len),
            _ => return Seek::Return(HW_INVALID as i64),
        };
        match base.checked_add(offset) {
            Some(pos) if (0..=len).contains(&pos) => Seek::To(pos),
            _ => Seek::Return(HW_INVALID as i64),
        }
    }

    pub(super) struct Frame {
        pub stride: i32,
        pub resize: bool,
    }

    pub(super) fn frame(
        info: &mut Info,
        channels: i32,
        rate: i32,
        first: bool,
        capacity: i32,
        samples: i32,
    ) -> Result<Frame, i32> {
        if channels <= 0 || rate <= 0 {
            return Err(HW_BAD_DATA);
        }
        // HE-AAC's first frame, not the container, gives the real rate.
        if first {
            info.rate = rate;
            info.channels = channels.min(2);
            info.bits = 16;
            info.width = 2;
        }
        let stride = info.channels * 2;
        Ok(Frame {
            stride,
            resize: capacity / stride < samples,
        })
    }

    impl Frame {
        pub(super) fn bytes(&self, converted: i32) -> i32 {
            converted * self.stride
        }
    }

    // A negative remainder is sticky. Return any bytes already delivered
    // before exposing an error, and never expose FFmpeg's EOF code.
    pub(super) fn chunk(
        remaining: &mut i32,
        bytes: i32,
        done: &mut i32,
    ) -> Result<(usize, usize), i32> {
        if *remaining < 0 {
            return Err(if *done > 0 || *remaining == HW_EOF {
                *done
            } else {
                *remaining
            });
        }
        let offset = *done;
        let n = (*remaining).min(bytes - offset);
        *remaining -= n;
        *done += n;
        Ok((offset as usize, n as usize))
    }
}
use decode::check;

// All reads and seeks stay within the original engine file, even for
// containers that reference other files. Never delegate URL handling.
/// # Safety
/// AVIO must pass the exclusive open file as context and a separate
/// buffer writable for `size` bytes, with a nonnegative size.
unsafe extern "C" fn read_io(context: *mut c_void, buf: *mut u8, size: c_int) -> c_int {
    let fh = context.cast::<FSHandleC>();
    // SAFETY: AVIO lends the requested buffer and file for this synchronous read.
    let n = unsafe { FS_fread(buf.cast(), 1, size as usize, fh) };
    if n > 0 {
        return n as i32;
    }
    // SAFETY: The registry owns the source throughout the callback.
    if unsafe { FS_feof(fh) } != 0 {
        HW_EOF
    } else {
        HW_IO
    }
}
/// # Safety
/// `context` must be the exclusive open file supplied to avio_alloc_context.
unsafe extern "C" fn seek_io(context: *mut c_void, offset: i64, whence: c_int) -> i64 {
    let fh = context.cast::<FSHandleC>();
    // SAFETY: The pinned VFS handle remains live until after AVIO cleanup.
    let len = unsafe { (*fh).length as i64 };
    let pos = match decode::seek(len, offset, whence, || {
        // SAFETY: Only a relative seek needs the live file's current position.
        unsafe { FS_ftell(fh) as i64 }
    }) {
        decode::Seek::Return(result) => return result,
        decode::Seek::To(pos) => pos,
    };
    // SAFETY: The absolute position is within the member's c_long length.
    if unsafe { FS_fseek(fh, pos as _, 0) } != 0 {
        return HW_IO as i64;
    }
    // SAFETY: A successful seek leaves the borrowed file open.
    unsafe { FS_ftell(fh) as i64 }
}
/// # Safety
/// Called via AVFormatContext.io_open. No pointer is inspected or retained.
unsafe extern "C" fn deny_open(
    _: *mut AVFormatContext,
    _: *mut *mut AVIOContext,
    _: *const c_char,
    _: i32,
    _: *mut *mut AVDictionary,
) -> i32 {
    HW_DENIED
}

#[derive(Default)]
struct Decoder {
    io: *mut AVIOContext,
    format: *mut AVFormatContext,
    decoder: *mut AVCodecContext,
    audio: i32,
    packet: *mut AVPacket,
    frame: *mut AVFrame,
    swr: *mut SwrContext,
    pcm: *mut AVFrame,
    next: *const u8,
    remaining: i32,
}
impl Drop for Decoder {
    fn drop(&mut self) {
        // SAFETY: Each slot starts null and owns at most one corresponding
        // allocation. The release calls accept null, including on partial start.
        unsafe {
            swr_free(&mut self.swr);
            av_frame_free(&mut self.pcm);
            av_frame_free(&mut self.frame);
            av_packet_free(&mut self.packet);
            avcodec_free_context(&mut self.decoder);
            avformat_close_input(&mut self.format);
        }
        if !self.io.is_null() {
            // SAFETY: CUSTOM_IO leaves the context to us. AVIO may replace
            // its buffer, so free the current allocation before the context.
            unsafe {
                av_free((*self.io).buffer.cast());
                avio_context_free(&mut self.io);
            }
        }
    }
}
impl Decoder {
    /// # Safety
    /// `self` must be fresh. `s` must be an exclusive registry stream with
    /// an open file pinned at this address until the decoder is dropped.
    unsafe fn start(
        &mut self,
        s: *mut Stream,
        demuxer: &CStr,
        allowed: &[AVCodecID],
    ) -> Result<(), i32> {
        // SAFETY: The demuxer name is terminated; the returned descriptor is static.
        let input = unsafe { av_find_input_format(demuxer.as_ptr()) };
        if input.is_null() {
            return Err(HW_DEMUXER);
        }
        const BUFFER: i32 = 32768;
        // SAFETY: av_malloc accepts the fixed nonzero buffer length.
        let buf = unsafe { av_malloc(BUFFER as usize) };
        if buf.is_null() {
            return Err(HW_NOMEM);
        }
        // SAFETY: AVIO gets exactly BUFFER writable bytes and a pinned,
        // borrowed fh. It can invoke these read-only callbacks until drop.
        self.io = unsafe {
            avio_alloc_context(
                buf.cast(),
                BUFFER,
                0,
                (&raw mut (*s).fh).cast(),
                Some(read_io),
                None,
                Some(seek_io),
            )
        };
        if self.io.is_null() {
            // SAFETY: Failed construction did not take ownership of buf.
            unsafe { av_free(buf) };
            return Err(HW_NOMEM);
        }
        // SAFETY: No inputs; success transfers a fresh context to this decoder.
        let f = unsafe { avformat_alloc_context() };
        if f.is_null() {
            return Err(HW_NOMEM);
        }
        self.format = f;
        // SAFETY: This is the unshared context just allocated. It borrows
        // self.io but owns the av_strdup copy, even if opening later fails.
        let whitelist = unsafe {
            (*f).pb = self.io;
            (*f).flags |= AVFMT_FLAG_CUSTOM_IO as i32;
            (*f).io_open = Some(deny_open);
            (*f).protocol_whitelist = av_strdup(c"".as_ptr());
            (*f).protocol_whitelist
        };
        if whitelist.is_null() {
            return Err(HW_NOMEM);
        }
        // SAFETY: The explicit demuxer and custom IO need no URL or options.
        // FFmpeg updates the owning slot, clearing it on failure.
        let rc = unsafe { avformat_open_input(&mut self.format, null(), input, null_mut()) };
        check(rc)?;
        let f = self.format;
        let mut selected = None;
        // SAFETY: Open populated nb_streams pointers. No demuxer call can
        // change the table during selection.
        let (streams, count) = unsafe { ((*f).streams, (*f).nb_streams as usize) };
        for i in 0..count {
            // SAFETY: Each in-range entry owns live stream parameters. Read
            // only the identifying fields, without borrowing the entire table.
            let (st, kind, id) = unsafe {
                let st = *streams.add(i);
                let params = (*st).codecpar;
                (st, (*params).codec_type, (*params).codec_id)
            };
            if selected.is_none() && kind == AVMEDIA_TYPE_AUDIO && allowed.contains(&id) {
                selected = Some(st)
            } else {
                // SAFETY: Only this decoder controls the demuxer's discard policy.
                unsafe { (*st).discard = AVDISCARD_ALL };
            }
        }
        let st = selected.ok_or(HW_STREAM)?;
        // SAFETY: The selected stream still belongs to the open format.
        // Decoder lookup borrows its ID and returns a static descriptor or null.
        let codec = unsafe {
            self.audio = (*st).index;
            avcodec_find_decoder((*(*st).codecpar).codec_id)
        };
        if codec.is_null() {
            return Err(HW_DECODER);
        }
        // SAFETY: The non-null codec descriptor outlives the new context.
        self.decoder = unsafe { avcodec_alloc_context3(codec) };
        if self.decoder.is_null() {
            return Err(HW_NOMEM);
        }
        // SAFETY: Both contexts are live. Copy parameters and timing from
        // the selected stream before opening its matching decoder.
        let rc = unsafe { avcodec_parameters_to_context(self.decoder, (*st).codecpar) };
        check(rc)?;
        // SAFETY: The private decoder is configured and accepts null options.
        let rc = unsafe {
            (*self.decoder).pkt_timebase = (*st).time_base;
            avcodec_open2(self.decoder, codec, null_mut())
        };
        check(rc)?;
        // SAFETY: Each constructor returns a distinct allocation or null;
        // store all results in Drop-managed slots before testing for failure.
        unsafe {
            self.packet = av_packet_alloc();
            self.frame = av_frame_alloc();
            self.pcm = av_frame_alloc();
            self.swr = swr_alloc();
        }
        if self.packet.is_null() || self.frame.is_null() || self.pcm.is_null() || self.swr.is_null()
        {
            return Err(HW_NOMEM);
        }
        // SAFETY: All contexts are ready. The exclusive metadata field is
        // disjoint from the file borrowed by the demuxer.
        self.remaining = unsafe { self.fill(&mut (*s).info)? };
        Ok(())
    }
    /// # Safety
    /// The format, codec and packet must be initialized, with no outstanding
    /// packet reference and the callback source still open.
    unsafe fn send(&mut self) -> Result<(), i32> {
        loop {
            // SAFETY: The demuxer owns its input and packet is available for reuse.
            let rc = unsafe { av_read_frame(self.format, self.packet) };
            if rc == HW_EOF {
                // SAFETY: A null packet signals end of input to the opened codec.
                let rc = unsafe { avcodec_send_packet(self.decoder, null()) };
                return check(rc);
            }
            check(rc)?;
            // SAFETY: A successful read initialized packet until unref below.
            let selected = unsafe { (*self.packet).stream_index == self.audio };
            let rc = if selected {
                // SAFETY: This packet belongs to the configured stream. Send
                // retains its own reference if it needs the data after return.
                unsafe { avcodec_send_packet(self.decoder, self.packet) }
            } else {
                0
            };
            // SAFETY: Release each successful read once, even on send failure.
            unsafe { av_packet_unref(self.packet) };
            if selected {
                return check(rc);
            }
        }
    }
    /// # Safety
    /// All decoder resources and the callback source must be live. Any PCM
    /// from the previous call must be consumed before reusing the frames.
    unsafe fn fill(&mut self, info: &mut Info) -> Result<i32, i32> {
        let input = self.frame;
        let output = self.pcm;
        loop {
            // SAFETY: The opened codec may unref and reuse its exclusive input frame.
            let rc = unsafe { avcodec_receive_frame(self.decoder, input) };
            if rc == HW_AGAIN {
                // SAFETY: Receive requested another packet; none is held across send.
                unsafe { self.send()? };
                continue;
            }
            check(rc)?;
            // SAFETY: Successful receive populated input until the next receive.
            let samples = unsafe { (*input).nb_samples };
            if samples <= 0 {
                continue;
            }
            // SAFETY: The received frame and our initialized output frame
            // remain exclusively held until conversion or reset below.
            let (channels, rate, unspecified, first, capacity) = unsafe {
                (
                    (*input).ch_layout.nb_channels,
                    (*input).sample_rate,
                    (*input).ch_layout.order == AV_CHANNEL_ORDER_UNSPEC,
                    (*output).sample_rate == 0,
                    (*output).linesize[0],
                )
            };
            let frame = decode::frame(info, channels, rate, first, capacity, samples)?;
            if unspecified {
                // SAFETY: An unspecified layout owns no map. Channels is positive.
                unsafe { av_channel_layout_default(&mut (*input).ch_layout, channels) };
            }
            if frame.resize {
                // SAFETY: No unread output remains. Unref clears the old layout
                // and storage before configuring packed mono/stereo S16.
                unsafe {
                    av_frame_unref(output);
                    (*output).format = AV_SAMPLE_FMT_S16 as i32;
                    (*output).sample_rate = info.rate;
                    av_channel_layout_default(&mut (*output).ch_layout, info.channels);
                }
            }
            // SAFETY: Frames are distinct. The output has capacity for samples
            // or has been reset for swr_convert_frame to allocate its storage.
            let rc = unsafe {
                (*output).nb_samples = samples;
                swr_convert_frame(self.swr, output, input)
            };
            check(rc)?;
            // SAFETY: Successful conversion reports the actual packed frame count.
            let converted = unsafe { (*output).nb_samples };
            if converted > 0 {
                // SAFETY: Plane zero now owns converted complete interleaved
                // frames; fill will not run again until they are consumed.
                self.next = unsafe { (*output).data[0] };
                return Ok(frame.bytes(converted));
            }
        }
    }
}
/// # Safety
/// `s` must be an exclusive decoder-free registry stream with a terminated
/// name and its open file pinned through decoder destruction.
unsafe extern "C" fn open(s: *mut Stream) -> i32 {
    // SAFETY: The registry name is terminated and disjoint from the file and info.
    let name = unsafe { CStr::from_ptr((*s).name.as_ptr()) };
    let Some((demuxer, ids)) = decode::input(name) else {
        return 0;
    };
    let mut decoder = Decoder::default();
    // SAFETY: The fresh decoder borrows fh until dropped on error or clear.
    if let Err(rc) = unsafe { decoder.start(s, demuxer, ids) } {
        let mut text = [0; 64];
        // SAFETY: av_strerror terminates the bounded writable buffer, and
        // both strings are live through the variadic diagnostic.
        unsafe {
            av_strerror(rc, text.as_mut_ptr(), text.len());
            CON_Printf(
                0,
                c"FFmpeg: could not open %s: %s\n".as_ptr(),
                name.as_ptr(),
                text.as_ptr(),
            );
        }
        return 0;
    }
    // SAFETY: Transfer the only Box owner to the previously empty private slot.
    unsafe { (*s).private = Box::into_raw(Box::new(decoder)).cast() };
    1
}
/// # Safety
/// `s` must be exclusive with a successfully opened or rewound decoder.
/// For positive requests `buffer` must be disjoint and writable for `bytes`.
unsafe extern "C" fn read(s: *mut Stream, bytes: i32, buffer: *mut c_void) -> i32 {
    // SAFETY: Open published a unique Decoder box. Borrow only info alongside
    // it; AVIO may still access fh while filling frames.
    let (d, info) = unsafe { (&mut *(*s).private.cast::<Decoder>(), &mut (*s).info) };
    let mut done = 0;
    while done < bytes {
        if d.remaining == 0 {
            // SAFETY: The previous output is exhausted and all resources are live.
            d.remaining = unsafe { d.fill(info) }.unwrap_or_else(|e| e);
        }
        let (offset, n) = match decode::chunk(&mut d.remaining, bytes, &mut done) {
            Ok(chunk) => chunk,
            Err(result) => return result,
        };
        // SAFETY: n is bounded both by the unread packed plane and the
        // remaining disjoint output. next may advance exactly one past it.
        unsafe {
            ptr::copy_nonoverlapping(d.next, buffer.cast::<u8>().add(offset), n);
            d.next = d.next.add(n);
        }
    }
    done
}
/// # Safety
/// `s` must exclusively own its decoder box, or have an empty private slot
/// after a failed rewind. The underlying file must still be open.
unsafe fn clear(s: *mut Stream) {
    // SAFETY: AVIO borrows only fh, never this owner slot.
    let slot = unsafe { &mut (*s).private };
    if !slot.is_null() {
        // SAFETY: The non-null slot came from Box::into_raw in open and
        // cannot be observed by another stream callback during destruction.
        unsafe { drop(Box::from_raw(slot.cast::<Decoder>())) };
        *slot = null_mut();
    }
}
/// # Safety
/// `s` must transfer sole ownership of the stream, even after failed rewind.
unsafe extern "C" fn close(mut s: *mut Stream) {
    // SAFETY: Release AVIO and its callbacks before closing their source.
    unsafe { clear(s) };
    // SAFETY: The decoder no longer borrows any registry storage.
    unsafe { S_CodecUtilClose(&mut s) };
}
/// # Safety
/// `s` must be an exclusive, pinned registry stream with a live file.
unsafe extern "C" fn rewind(s: *mut Stream) -> i32 {
    // SAFETY: Drop any existing decoder before touching its borrowed file.
    unsafe { clear(s) };
    // SAFETY: The file now belongs solely to the registry; only successful
    // repositioning permits opening a new decoder in the empty slot.
    if unsafe { FS_fseek(&raw mut (*s).fh, 0, 0) != 0 || open(s) == 0 } {
        -1
    } else {
        0
    }
}
const fn codec(ext: &'static CStr) -> Codec {
    Codec {
        kind: 1 << 8,
        initialized: 1,
        ext: ext.as_ptr(),
        initialize,
        shutdown,
        open,
        read,
        rewind,
        jump: None,
        close,
        next: null_mut(),
    }
}
pub(super) static mut M4A: Codec = codec(c"m4a");
pub(super) static mut AAC: Codec = codec(c"aac");
pub(super) static mut AC3: Codec = codec(c"ac3");
pub(super) static mut WMA: Codec = codec(c"wma");
