// SPDX-License-Identifier: GPL-2.0-or-later
// Optional streaming music adapter for system libavformat, libavcodec and libswresample.
// Copyright (C) 2026 Hexenwail contributors.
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

// All reads and seeks stay within the original engine file, even for
// containers that reference other files. Never delegate URL handling.
unsafe extern "C" fn read_io(context: *mut c_void, buf: *mut u8, size: c_int) -> c_int {
    let fh = context.cast::<FSHandleC>();
    let n = FS_fread(buf.cast(), 1, size as usize, fh);
    if n > 0 {
        n as i32
    } else if FS_feof(fh) != 0 {
        HW_EOF
    } else {
        HW_IO
    }
}
unsafe extern "C" fn seek_io(context: *mut c_void, offset: i64, whence: c_int) -> i64 {
    let fh = context.cast::<FSHandleC>();
    let len = (*fh).length as i64;
    let base = match whence & !(AVSEEK_FORCE as i32) {
        0 => 0,
        1 => FS_ftell(fh) as i64,
        2 => len,
        n if n == AVSEEK_SIZE as i32 => return len,
        _ => return HW_INVALID as i64,
    };
    let Some(pos) = base.checked_add(offset).filter(|p| (0..=len).contains(p)) else {
        return HW_INVALID as i64;
    };
    if FS_fseek(fh, pos as _, 0) != 0 {
        return HW_IO as i64;
    }
    FS_ftell(fh) as i64
}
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
        unsafe {
            swr_free(&mut self.swr);
            av_frame_free(&mut self.pcm);
            av_frame_free(&mut self.frame);
            av_packet_free(&mut self.packet);
            avcodec_free_context(&mut self.decoder);
            avformat_close_input(&mut self.format);
            if !self.io.is_null() {
                av_free((*self.io).buffer.cast());
                avio_context_free(&mut self.io);
            }
        }
    }
}
fn check(rc: i32) -> Result<(), i32> {
    if rc < 0 {
        Err(rc)
    } else {
        Ok(())
    }
}
impl Decoder {
    unsafe fn start(
        &mut self,
        s: *mut Stream,
        demuxer: &CStr,
        allowed: &[AVCodecID],
    ) -> Result<(), i32> {
        let input = av_find_input_format(demuxer.as_ptr());
        if input.is_null() {
            return Err(HW_DEMUXER);
        }
        const BUFFER: i32 = 32768;
        let buf = av_malloc(BUFFER as usize);
        if buf.is_null() {
            return Err(HW_NOMEM);
        }
        self.io = avio_alloc_context(
            buf.cast(),
            BUFFER,
            0,
            (&raw mut (*s).fh).cast(),
            Some(read_io),
            None,
            Some(seek_io),
        );
        if self.io.is_null() {
            av_free(buf);
            return Err(HW_NOMEM);
        }
        let f = avformat_alloc_context();
        if f.is_null() {
            return Err(HW_NOMEM);
        }
        self.format = f;
        (*f).pb = self.io;
        (*f).flags |= AVFMT_FLAG_CUSTOM_IO as i32;
        (*f).io_open = Some(deny_open);
        (*f).protocol_whitelist = av_strdup(c"".as_ptr());
        if (*f).protocol_whitelist.is_null() {
            return Err(HW_NOMEM);
        }
        check(avformat_open_input(
            &mut self.format,
            null(),
            input,
            null_mut(),
        ))?;
        let f = self.format;
        let mut selected = None;
        for i in 0..(*f).nb_streams as usize {
            let st = *(*f).streams.add(i);
            let params = (*st).codecpar;
            if selected.is_none()
                && (*params).codec_type == AVMEDIA_TYPE_AUDIO
                && allowed.contains(&(*params).codec_id)
            {
                selected = Some(st)
            } else {
                (*st).discard = AVDISCARD_ALL;
            }
        }
        let st = selected.ok_or(HW_STREAM)?;
        self.audio = (*st).index;
        let codec = avcodec_find_decoder((*(*st).codecpar).codec_id);
        if codec.is_null() {
            return Err(HW_DECODER);
        }
        self.decoder = avcodec_alloc_context3(codec);
        if self.decoder.is_null() {
            return Err(HW_NOMEM);
        }
        check(avcodec_parameters_to_context(self.decoder, (*st).codecpar))?;
        (*self.decoder).pkt_timebase = (*st).time_base;
        check(avcodec_open2(self.decoder, codec, null_mut()))?;
        self.packet = av_packet_alloc();
        self.frame = av_frame_alloc();
        self.pcm = av_frame_alloc();
        self.swr = swr_alloc();
        if self.packet.is_null() || self.frame.is_null() || self.pcm.is_null() || self.swr.is_null()
        {
            return Err(HW_NOMEM);
        }
        self.remaining = self.fill(&mut (*s).info)?;
        Ok(())
    }
    unsafe fn send(&mut self) -> Result<(), i32> {
        loop {
            let rc = av_read_frame(self.format, self.packet);
            if rc == HW_EOF {
                return check(avcodec_send_packet(self.decoder, null()));
            }
            check(rc)?;
            let selected = (*self.packet).stream_index == self.audio;
            let rc = if selected {
                avcodec_send_packet(self.decoder, self.packet)
            } else {
                0
            };
            av_packet_unref(self.packet);
            if selected {
                return check(rc);
            }
        }
    }
    unsafe fn fill(&mut self, info: &mut Info) -> Result<i32, i32> {
        let input = self.frame;
        let output = self.pcm;
        loop {
            let rc = avcodec_receive_frame(self.decoder, input);
            if rc == HW_AGAIN {
                self.send()?;
                continue;
            }
            check(rc)?;
            if (*input).nb_samples <= 0 {
                continue;
            }
            let channels = (*input).ch_layout.nb_channels;
            if channels <= 0 || (*input).sample_rate <= 0 {
                return Err(HW_BAD_DATA);
            }
            // HE-AAC's first frame, not the container, gives the real rate.
            if (*output).sample_rate == 0 {
                info.rate = (*input).sample_rate;
                info.channels = channels.min(2);
                info.bits = 16;
                info.width = 2;
            }
            if (*input).ch_layout.order == AV_CHANNEL_ORDER_UNSPEC {
                av_channel_layout_default(&mut (*input).ch_layout, channels);
            }
            let size = info.channels * 2;
            if (*output).linesize[0] / size < (*input).nb_samples {
                av_frame_unref(output);
                (*output).format = AV_SAMPLE_FMT_S16 as i32;
                (*output).sample_rate = info.rate;
                av_channel_layout_default(&mut (*output).ch_layout, info.channels);
            }
            (*output).nb_samples = (*input).nb_samples;
            check(swr_convert_frame(self.swr, output, input))?;
            if (*output).nb_samples > 0 {
                self.next = (*output).data[0];
                return Ok((*output).nb_samples * size);
            }
        }
    }
}
unsafe extern "C" fn open(s: *mut Stream) -> i32 {
    // All four entries have one type, so dispatch from the requested name.
    let name = CStr::from_ptr((*s).name.as_ptr());
    let Some(ext) = name.to_bytes().rsplit(|&b| b == b'.').next() else {
        return 0;
    };
    let (demuxer, ids): (&CStr, &[AVCodecID]) = if ext.eq_ignore_ascii_case(b"m4a") {
        (c"mov", &[AV_CODEC_ID_AAC])
    } else if ext.eq_ignore_ascii_case(b"aac") {
        (c"aac", &[AV_CODEC_ID_AAC])
    } else if ext.eq_ignore_ascii_case(b"ac3") {
        (c"ac3", &[AV_CODEC_ID_AC3])
    } else if ext.eq_ignore_ascii_case(b"wma") {
        (
            c"asf",
            &[
                AV_CODEC_ID_WMAV1,
                AV_CODEC_ID_WMAV2,
                AV_CODEC_ID_WMAPRO,
                AV_CODEC_ID_WMALOSSLESS,
                AV_CODEC_ID_WMAVOICE,
            ],
        )
    } else {
        return 0;
    };
    let mut decoder = Decoder::default();
    if let Err(rc) = decoder.start(s, demuxer, ids) {
        let mut text = [0; 64];
        av_strerror(rc, text.as_mut_ptr(), text.len());
        CON_Printf(
            0,
            c"FFmpeg: could not open %s: %s\n".as_ptr(),
            name.as_ptr(),
            text.as_ptr(),
        );
        return 0;
    }
    (*s).private = Box::into_raw(Box::new(decoder)).cast();
    1
}
unsafe extern "C" fn read(s: *mut Stream, bytes: i32, buffer: *mut c_void) -> i32 {
    let d = &mut *(*s).private.cast::<Decoder>();
    let mut done = 0;
    while done < bytes {
        if d.remaining == 0 {
            d.remaining = d.fill(&mut (*s).info).unwrap_or_else(|e| e);
        }
        if d.remaining < 0 {
            return if done > 0 || d.remaining == HW_EOF {
                done
            } else {
                d.remaining
            };
        }
        let n = d.remaining.min(bytes - done);
        ptr::copy_nonoverlapping(d.next, buffer.cast::<u8>().add(done as usize), n as usize);
        d.next = d.next.add(n as usize);
        d.remaining -= n;
        done += n;
    }
    done
}
unsafe fn clear(s: *mut Stream) {
    if !(*s).private.is_null() {
        drop(Box::from_raw((*s).private.cast::<Decoder>()));
        (*s).private = null_mut();
    }
}
unsafe extern "C" fn close(mut s: *mut Stream) {
    clear(s);
    S_CodecUtilClose(&mut s);
}
unsafe extern "C" fn rewind(s: *mut Stream) -> i32 {
    clear(s);
    if FS_fseek(&raw mut (*s).fh, 0, 0) != 0 || open(s) == 0 {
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
