// SPDX-License-Identifier: GPL-2.0-or-later
// Streaming music registry and file ownership, from engine/h2shared/snd_codec.c.
// Copyright (C) 1999-2005 Id Software, Inc.
// Copyright (C) 2005 Stuart Dalton <badcdev@gmail.com>
// Copyright (C) 2010-2012 O.Sezer <sezero@users.sourceforge.net>
// Copyright (C) 2026 Hexenwail contributors.

#![deny(unsafe_op_in_unsafe_fn)]

use super::{CON_Printf, Codec, Stream};
use core::{
    ffi::{c_char, c_int, c_void},
    mem::{size_of, MaybeUninit},
    ptr,
};
use engine_rs::{
    quakefs::{FS_OpenFileHandle, FS_fclose},
    strlcpy::q_strlcpy,
    zone::{Z_Free, Z_Malloc},
};

extern "C" {
    fn COM_FileGetExtension(path: *const c_char) -> *const c_char;
    fn q_strcasecmp(a: *const c_char, b: *const c_char) -> c_int;
    fn q_snprintf(buf: *mut c_char, len: usize, fmt: *const c_char, ...) -> c_int;
}

// The mixer never touches the registry. Init, open and shutdown run on the
// host thread; decoder callbacks may update their own initialized field.
static mut HEAD: *mut Codec = ptr::null_mut();

/// # Safety
/// Iterate on the host thread only. Until the iterator is dropped, the
/// registry must not be relinked or shut down, including by callbacks.
unsafe fn codecs() -> impl Iterator<Item = *mut Codec> {
    // SAFETY: only the host publishes and traverses the registry head.
    let mut codec = unsafe { HEAD };
    core::iter::from_fn(move || {
        if codec.is_null() {
            return None;
        }
        let current = codec;
        // SAFETY: non-null links point to static descriptors installed by
        // S_CodecInit. Copy the link without borrowing across callbacks.
        codec = unsafe { (*current).next };
        Some(current)
    })
}

#[forbid(unsafe_code)]
fn registration_order() -> impl Iterator<Item = *mut Codec> {
    // Prepend in reverse preference order, including the four FFmpeg
    // extensions that intentionally share one type identifier.
    [
        #[cfg(feature = "ffmpeg")]
        &raw mut super::ffmpeg::WMA,
        #[cfg(feature = "ffmpeg")]
        &raw mut super::ffmpeg::AC3,
        #[cfg(feature = "ffmpeg")]
        &raw mut super::ffmpeg::AAC,
        #[cfg(feature = "ffmpeg")]
        &raw mut super::ffmpeg::M4A,
        &raw mut super::wav_codec,
        #[cfg(feature = "flac")]
        &raw mut super::flac_codec,
        #[cfg(feature = "mp3")]
        &raw mut super::mp3_codec,
        #[cfg(feature = "vorbis")]
        &raw mut super::vorbis_codec,
        #[cfg(feature = "opus")]
        &raw mut super::opus::OPUS,
        #[cfg(feature = "umx")]
        &raw mut super::umx::UMX,
        #[cfg(feature = "xmp")]
        &raw mut super::xmp::XMP,
        #[cfg(feature = "timidity")]
        &raw mut super::timidity::TIMIDITY,
    ]
    .into_iter()
}

/// # Safety
/// The host must have initialized the codec backends' dependencies, and
/// must exclude stream operations and registry reentry during initialization.
#[no_mangle]
unsafe extern "C" fn S_CodecInit() {
    let mut head = ptr::null_mut();
    for codec in registration_order() {
        // SAFETY: each static descriptor occurs exactly once, under exclusive
        // host access; its next link is owned solely by this registry.
        unsafe { (*codec).next = head };
        head = codec;
    }
    // SAFETY: publish the complete chain before invoking any initializer.
    unsafe { HEAD = head };
    // SAFETY: initializers may change availability but never relink the list.
    for codec in unsafe { codecs() } {
        // SAFETY: each link names a static codec with a valid initializer.
        let initialize = unsafe { (*codec).initialize };
        initialize();
    }
}

/// # Safety
/// Run on the host after closing all streams, without any concurrent
/// registry users or reentrant changes to the list from shutdown callbacks.
#[no_mangle]
unsafe extern "C" fn S_CodecShutdown() {
    // SAFETY: shutdown runs exclusively and callbacks preserve the links.
    for codec in unsafe { codecs() } {
        // SAFETY: descriptors are static; take only the callback, not a borrow.
        let shutdown = unsafe { (*codec).shutdown };
        shutdown();
    }
    // SAFETY: iteration is finished and no other registry users are active.
    unsafe { HEAD = ptr::null_mut() };
}

/// # Safety
/// Only the host may search the registry, outside changes to the links.
unsafe fn find(kind: u32) -> Option<*mut Codec> {
    // SAFETY: the host keeps the chain stable until the search ends.
    let mut registered = unsafe { codecs() };
    registered.find(|&c| {
        // SAFETY: the iterator yields live descriptors, in preference order.
        unsafe { (*c).kind == kind }
    })
}

/// # Safety
/// Run on the host with no concurrent registry or availability changes.
#[no_mangle]
unsafe extern "C" fn S_CodecIsAvailable(kind: u32) -> c_int {
    // SAFETY: host-only lookup and read of the selected static descriptor.
    let codec = unsafe { find(kind) };
    codec.map_or(-1, |c| {
        // SAFETY: the descriptor remains live and initialization is serialized.
        unsafe { (*c).initialized }
    })
}

/// # Safety
/// On the host, `name` must be a live C path and `codec` a registered
/// descriptor. The VFS and main zone must be live; callbacks may not relink
/// the registry or retain the stream if they report failure.
unsafe fn open(name: *const c_char, codec: *mut Codec, looping: c_int) -> *mut Stream {
    let mut fh = MaybeUninit::uninit();
    // SAFETY: name is terminated; fh is writable, and path ID is optional.
    if unsafe { FS_OpenFileHandle(name, fh.as_mut_ptr(), ptr::null_mut()) } < 0 {
        // SAFETY: name is a live C string matching the single %s.
        unsafe { CON_Printf(2, c"Couldn't open %s\n".as_ptr(), name) };
        return ptr::null_mut();
    }
    // SAFETY: a successful VFS open initializes all handle fields.
    let fh = unsafe { fh.assume_init() };
    // SAFETY: Z_MAINZONE returns aligned, zeroed storage or terminates.
    let mut s = unsafe { Z_Malloc(size_of::<Stream>() as c_int, 1) }.cast::<Stream>();
    // SAFETY: this fresh stream is exclusive. Name storage is disjoint
    // from the input and q_strlcpy always terminates a nonempty buffer.
    unsafe {
        (*s).codec = codec;
        (*s).looping = looping;
        (*s).pak = fh.pak;
        (*s).fh = fh;
        let dest = &mut (*s).name;
        q_strlcpy(dest.as_mut_ptr(), name, dest.len());
    }
    // SAFETY: codec is registered and receives sole use of the stream.
    // UMX can replace the descriptor; only success transfers ownership.
    if unsafe { ((*codec).open)(s) } != 0 {
        // SAFETY: successful open leaves the stream live for publication.
        unsafe { (*s).status = 2 };
    } else {
        // SAFETY: failure leaves only the zone allocation and file to release.
        unsafe { S_CodecUtilClose(&mut s) };
    }
    s
}

/// # Safety
/// `name` is a live C path; call on the host with the registry, VFS and
/// zone ready. The caller owns any returned stream until close.
#[no_mangle]
unsafe extern "C" fn S_CodecOpenStreamType(
    name: *const c_char,
    kind: u32,
    looping: c_int,
) -> *mut Stream {
    // SAFETY: the host keeps the registry stable throughout lookup and open.
    if let Some(codec) = unsafe { find(kind) } {
        // SAFETY: find selected a registered descriptor for this live path.
        return unsafe { open(name, codec, looping) };
    }
    let msg = if kind == 0 {
        c"Bad type for %s\n"
    } else {
        c"Unknown type for %s\n"
    };
    // SAFETY: both formats expect exactly the supplied C string.
    unsafe { CON_Printf(0, msg.as_ptr(), name) };
    ptr::null_mut()
}

/// # Safety
/// `name` is a live C path; call on the host with the registry, VFS and
/// zone ready. The caller owns any returned stream until close.
#[no_mangle]
unsafe extern "C" fn S_CodecOpenStreamExt(name: *const c_char, looping: c_int) -> *mut Stream {
    // SAFETY: the terminated path yields a terminated extension, possibly empty.
    let ext = unsafe { COM_FileGetExtension(name) };
    // SAFETY: the first byte is readable even for the empty extension.
    let message = if unsafe { *ext } == 0 {
        c"No extension for %s\n"
    } else {
        // SAFETY: the host excludes registry mutations during the search.
        let mut registered = unsafe { codecs() };
        if let Some(codec) = registered.find(|&c| {
            // SAFETY: both the path suffix and descriptor extension are C strings.
            unsafe { q_strcasecmp(ext, (*c).ext) == 0 }
        }) {
            // SAFETY: the selected descriptor and original path are still live.
            return unsafe { open(name, codec, looping) };
        }
        c"Unknown extension for %s\n"
    };
    // SAFETY: both messages expect one terminated path.
    unsafe { CON_Printf(0, message.as_ptr(), name) };
    ptr::null_mut()
}

/// # Safety
/// `name` is a live C path; call on the host with the registry, VFS and
/// zone ready. The caller owns any returned stream until close.
#[no_mangle]
unsafe extern "C" fn S_CodecOpenStreamAny(name: *const c_char, looping: c_int) -> *mut Stream {
    // SAFETY: the terminated path always yields at least a readable NUL.
    if unsafe { *COM_FileGetExtension(name) } != 0 {
        // SAFETY: the same path and registry contract applies to explicit suffixes.
        return unsafe { S_CodecOpenStreamExt(name, looping) };
    }
    let mut path = [0; 64];
    // SAFETY: opens cannot relink the host-owned registry while we traverse it.
    for codec in unsafe { codecs() } {
        // SAFETY: both %s arguments are terminated; the bounded destination
        // is disjoint and q_snprintf terminates it even on truncation.
        unsafe {
            q_snprintf(
                path.as_mut_ptr(),
                path.len(),
                c"%s.%s".as_ptr(),
                name,
                (*codec).ext,
            );
        }
        // SAFETY: the candidate is registered; open copies the path before return.
        let s = unsafe { open(path.as_ptr(), codec, looping) };
        if !s.is_null() {
            return s;
        }
    }
    ptr::null_mut()
}

/// # Safety
/// During UMX open on the host, `s` is an exclusive, decoder-free stream
/// positioned at the embedded member; `kind` must name a non-UMX format.
#[cfg(feature = "umx")]
pub(super) unsafe fn forward(s: *mut Stream, kind: u32) -> c_int {
    // SAFETY: nested lookup does not change the registry during open.
    let Some(codec) = (unsafe { find(kind) }) else {
        return 0;
    };
    // SAFETY: UMX still exclusively owns the stream; switch before dispatch
    // so subsequent reads and close use the matching decoder.
    unsafe { (*s).codec = codec };
    // SAFETY: the selected callback receives the narrowed, unopened stream.
    unsafe { ((*codec).open)(s) }
}

/// # Safety
/// Transfer sole ownership of a live registry stream on the host; no
/// further use is permitted, including after this callback returns.
#[no_mangle]
unsafe extern "C" fn S_CodecCloseStream(s: *mut Stream) {
    // SAFETY: the stream remains valid until the consuming callback.
    unsafe { (*s).status = -1 };
    // SAFETY: successful open installed the matching codec and private state.
    unsafe { ((*(*s).codec).close)(s) };
}

/// # Safety
/// The host must have exclusive access to the live, successfully opened `s`.
#[no_mangle]
unsafe extern "C" fn S_CodecRewindStream(s: *mut Stream) -> c_int {
    // SAFETY: open paired this stream with the registered rewind callback.
    unsafe { ((*(*s).codec).rewind)(s) }
}

/// # Safety
/// The host must have exclusive access to the live, successfully opened `s`.
#[no_mangle]
unsafe extern "C" fn S_CodecJumpToOrder(s: *mut Stream, to: c_int) -> c_int {
    // SAFETY: the open stream retains its static codec descriptor.
    let jump = unsafe { (*(*s).codec).jump };
    jump.map_or(-1, |jump| {
        // SAFETY: dispatch only to this stream's own optional order callback.
        unsafe { jump(s, to) }
    })
}

/// # Safety
/// The host must have exclusive access to the live, successfully opened `s`.
/// `out` must provide `bytes` writable bytes, disjoint from the stream and
/// decoder and aligned for the codec's output (at least i16 for Opus).
#[no_mangle]
unsafe extern "C" fn S_CodecReadStream(s: *mut Stream, bytes: c_int, out: *mut c_void) -> c_int {
    // SAFETY: the registered read callback receives its own live state and
    // the caller's suitably sized and aligned exclusive output buffer.
    unsafe { ((*(*s).codec).read)(s, bytes, out) }
}

/// # Safety
/// On the host, `slot` is a writable pointer outside the allocation and
/// uniquely owns an open VFS handle in a main-zone stream. Any private
/// decoder must already have been released or never installed.
#[no_mangle]
pub(super) unsafe extern "C" fn S_CodecUtilClose(slot: *mut *mut Stream) {
    // SAFETY: the caller transfers ownership through this separate slot.
    let s = unsafe { *slot };
    // SAFETY: FS_fclose releases either the FILE or the inflated PK3 buffer.
    unsafe { FS_fclose(&raw mut (*s).fh) };
    // SAFETY: the file is closed; s is the original Z_Malloc allocation.
    unsafe { Z_Free(s.cast()) };
    // SAFETY: the caller's slot outlives the freed stream.
    unsafe { *slot = ptr::null_mut() };
}
