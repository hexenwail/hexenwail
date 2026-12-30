// SPDX-License-Identifier: GPL-2.0-or-later
// Linux PCM backend, from engine/h2shared/snd_alsa.c and alsa_funcs.h.
// Copyright (C) 1999,2004  contributors of the QuakeForge project
// Copyright (C) 2005-2012  O.Sezer <sezero@users.sourceforge.net>
// Copyright (C) 2001 Bill Currie <bill@taniwha.org>
// Copyright (C) 2026 Hexenwail contributors.
//
// Only the engine thread calls ALSA. A Device owns one PCM and one reference
// to libasound; no pointer into either survives shutdown. ALSA, not the mixer,
// owns the memory returned by mmap_begin.

#![deny(unsafe_op_in_unsafe_fn)]

use super::*;
use core::ffi::{c_long, c_ulong};

type Frames = c_ulong;
const U8_FORMAT: i32 = 1;
const PLAYBACK: i32 = 0;
const NONBLOCK: i32 = 1;
const MMAP_INTERLEAVED: i32 = 0;
const PREPARED: i32 = 2;
const RUNNING: i32 = 3;

const S16_FORMAT: i32 = if cfg!(target_endian = "little") { 2 } else { 3 };
// Linux dlfcn.h: MIPS uses a different RTLD_GLOBAL bit.
const RTLD_GLOBAL: i32 = if cfg!(any(target_arch = "mips", target_arch = "mips64")) { 4 } else { 0x100 };
const RTLD_NOW: i32 = 2;

// The command-line portion of quakeparms_t. The audio-only replay does not
// include the allocator or any other host subsystem.
#[repr(C)]
struct HostArgs {
    basedir: Text,
    userdir: Text,
    argc: i32,
    argv: *const Text,
}

extern "C" {
    static host_parms: *const HostArgs;
    static MAX_TRYRATES: i32;
    static tryrates: i32;
    static mut paintedtime: i32;
    static mut soundtime: i32;
    fn dlopen(name: Text, flags: i32) -> Handle;
    fn dlerror() -> Text;
    fn dlsym(handle: Handle, symbol: Text) -> Handle;
    fn dlclose(handle: Handle) -> i32;
}

struct Library(Handle);
impl Drop for Library {
    fn drop(&mut self) {
        // SAFETY: One Library per successful dlopen, dropped after the last
        // PCM call or on a failed symbol lookup before any PCM was opened.
        unsafe { dlclose(self.0); }
    }
}

// Preserve the required symbol set and lookup order, even for the unused
// period-size query. A partial table is never published.
macro_rules! bindings {
    ($($([require $check:literal])? $name:ident ($($arg:ty),*) -> $ret:ty;)+) => {
        struct Api {
            _library: Library,
            $($name: unsafe extern "C" fn($($arg),*) -> $ret,)+
        }
        impl Api {
            /// # Safety
            /// Load on the engine thread with the console initialized; the
            /// system library must implement the libasound.so.2 ABI below.
            unsafe fn load() -> Option<Self> {
                // SAFETY: Static soname and the target's native dlfcn flags.
                let handle = unsafe { dlopen(c"libasound.so.2".as_ptr(), RTLD_GLOBAL | RTLD_NOW) };
                if handle.is_null() {
                    // SAFETY: A failed dlopen leaves a C string for dlerror,
                    // consumed before the next loader call on this thread.
                    unsafe { print!(c"Couldn't load libasound.so.2: %s\n", dlerror()); }
                    return None;
                }
                let library = Library(handle);
                let lookup = |name: Text| {
                    // SAFETY: library still owns handle; all invocations below
                    // supply static, NUL-terminated symbol names.
                    let p = unsafe { dlsym(handle, name) };
                    if p.is_null() {
                        // SAFETY: The same static symbol name satisfies %s.
                        unsafe { print!(c"Couldn't load ALSA function %s\n", name); }
                        return None;
                    }
                    Some(p)
                };
                $(
                    $(lookup($check.as_ptr())?;)?
                    let p = lookup(concat!(stringify!($name), "\0").as_ptr().cast())?;
                    // SAFETY: POSIX dlsym returned the named function. Each
                    // declaration below matches its C ABI; Api retains library.
                    let $name = unsafe {
                        core::mem::transmute::<Handle, unsafe extern "C" fn($($arg),*) -> $ret>(p)
                    };
                )+
                Some(Self { _library: library, $($name,)+ })
            }
        }
    };
}

bindings! {
    snd_pcm_close(Handle) -> i32;
    snd_pcm_hw_params(Handle, Handle) -> i32;
    snd_pcm_hw_params_any(Handle, Handle) -> i32;
    snd_pcm_hw_params_get_buffer_size(Handle, *mut Frames) -> i32;
    [require c"snd_pcm_hw_params_get_period_size"]
    snd_pcm_hw_params_set_access(Handle, Handle, i32) -> i32;
    snd_pcm_hw_params_set_buffer_size_near(Handle, Handle, *mut Frames) -> i32;
    snd_pcm_hw_params_set_period_size_near(Handle, Handle, *mut Frames, *mut i32) -> i32;
    snd_pcm_hw_params_set_rate_near(Handle, Handle, *mut u32, *mut i32) -> i32;
    snd_pcm_hw_params_set_channels(Handle, Handle, u32) -> i32;
    snd_pcm_hw_params_set_format(Handle, Handle, i32) -> i32;
    snd_pcm_mmap_begin(Handle, *mut *const Handle, *mut Frames, *mut Frames) -> i32;
    snd_pcm_avail_update(Handle) -> c_long;
    snd_pcm_mmap_commit(Handle, Frames, Frames) -> c_long;
    snd_pcm_open(*mut Handle, Text, i32, i32) -> i32;
    snd_pcm_start(Handle) -> i32;
    snd_pcm_state(Handle) -> i32;
    snd_pcm_sw_params(Handle, Handle) -> i32;
    snd_pcm_sw_params_current(Handle, Handle) -> i32;
    snd_pcm_sw_params_set_start_threshold(Handle, Handle, Frames) -> i32;
    snd_pcm_sw_params_set_stop_threshold(Handle, Handle, Frames) -> i32;
    snd_strerror(i32) -> Text;
    snd_pcm_drop(Handle) -> i32;
    snd_pcm_hw_params_malloc(*mut Handle) -> i32;
    snd_pcm_sw_params_malloc(*mut Handle) -> i32;
    snd_pcm_hw_params_free(Handle) -> ();
    snd_pcm_sw_params_free(Handle) -> ();
    snd_pcm_pause(Handle, i32) -> i32;
}

// Constructed only after a successful open; no method may be called after
// close. The library stays resident until all PCM and parameter calls finish.
struct Device {
    api: Api,
    pcm: Handle,
}

static mut DEVICE: Option<Device> = None;
static mut DEVICE_NAME: Text = c"default".as_ptr();

mod pcm {
    #![forbid(unsafe_code)]

    use super::Frames;

    // Nearest power of two to 150 ms, after truncating to frames as in C.
    pub(super) fn buffer_frames(rate: u32) -> Frames {
        let frames = (rate as f32 * 0.15) as u32;
        if frames == 0 { return 0; }
        let base = 1 << frames.ilog2();
        if frames - base >= base >> 1 { (base * 2) as Frames } else { base as Frames }
    }

    pub(super) fn period_frames(frames: Frames) -> Frames { frames / 4 }

    pub(super) fn ring_frames(samples: i32, channels: i32) -> Frames {
        (samples / channels) as Frames
    }

    pub(super) fn sample_position(offset: Frames, channels: i32) -> i32 {
        offset as i32 * channels
    }

    pub(super) fn submission_frames(paintedtime: i32, soundtime: i32, channels: i32) -> Frames {
        ((paintedtime - soundtime) / channels) as Frames
    }
}

impl Device {
    /// # Safety
    /// `hw` must be the live hardware-parameter block for this open PCM.
    /// Call on the engine thread with settings, rate table and console live.
    unsafe fn rate(&self, hw: Handle) -> Option<u32> {
        // SAFETY: The parameter block belongs to this PCM, rate is in/out,
        // and ALSA accepts null for the optional direction.
        let set = |rate: &mut u32| unsafe {
            (self.api.snd_pcm_hw_params_set_rate_near)(self.pcm, hw, rate, null_mut())
        };
        // SAFETY: Engine settings are stable during device negotiation.
        let mut requested = unsafe { desired_speed };
        let mut rate = requested as u32;
        if set(&mut rate) < 0 {
            // SAFETY: The console is live and the literal takes no arguments.
            unsafe { print!(c"Problems setting sample rate, trying alternatives..\n"); }
            // SAFETY: The C symbol names the first entry of the engine's
            // immutable, contiguous MAX_TRYRATES-element int array.
            let rates = unsafe { core::slice::from_raw_parts(&raw const tryrates, MAX_TRYRATES as usize) };
            for &candidate in rates {
                requested = candidate;
                rate = requested as u32;
                if set(&mut rate) >= 0 { break; }
                // SAFETY: requested is an i32 for %d.
                unsafe { CON_Printf(2, c"Unable to set sample rate %d\n".as_ptr(), requested); }
                rate = 0;
            }
            if rate == 0 {
                // SAFETY: The literal takes no arguments.
                unsafe { print!(c"Unable to set any sample rates.\n"); }
                return None;
            }
        }
        if rate != requested as u32 {
            // SAFETY: The actual and requested rates match %u and %d.
            unsafe { print!(c"Warning: Rate set (%u) didn't match requested rate (%d)!\n", rate, requested); }
        }
        Some(rate)
    }

    /// # Safety
    /// Run during exclusive driver startup with the console/settings live,
    /// `dma` writable through shutdown, and two initially null output slots.
    /// The caller must free any returned parameter handles even on failure.
    unsafe fn configure(&self, dma: *mut Dma, hw_out: &mut Handle, sw_out: &mut Handle) -> Option<()> {
        let a = &self.api;
        let pcm = self.pcm;
        macro_rules! check {
            ($call:expr, $msg:literal $(, $arg:expr)*) => {{
                let err = $call;
                if err < 0 {
                    // SAFETY: snd_strerror supplies the trailing C string;
                    // each invocation pairs any preceding value with its format.
                    unsafe { print!($msg, $($arg,)* (a.snd_strerror)(err)); }
                    return None;
                }
            }};
        }
        // SAFETY: hw_out is a writable pointer slot owned by the caller.
        check!(unsafe { (a.snd_pcm_hw_params_malloc)(hw_out) }, c"ALSA: unable to allocate hardware params. %s\n");
        let hw = *hw_out;
        // SAFETY: Successful allocation produced writable parameter storage.
        check!(unsafe { (a.snd_pcm_hw_params_any)(pcm, hw) }, c"ALSA: unable to init hardware params. %s\n");
        // SAFETY: hw is initialized for this live PCM; require interleaved mmap.
        check!(unsafe { (a.snd_pcm_hw_params_set_access)(pcm, hw, MMAP_INTERLEAVED) },
            c"ALSA: unable to set interleaved access. %s\n");

        let format = |bits| if bits == 8 { U8_FORMAT } else { S16_FORMAT };
        // SAFETY: Engine settings are stable during configuration.
        let (requested_bits, requested_channels) = unsafe { (desired_bits, desired_channels) };
        let mut bits = if requested_bits == 8 { 8 } else { 16 };
        // SAFETY: Both attempts use a native format enum on the same live hw.
        let set_format = |bits| unsafe { (a.snd_pcm_hw_params_set_format)(pcm, hw, format(bits)) };
        if set_format(bits) < 0 {
            // SAFETY: requested_bits is an i32 for %d.
            unsafe { print!(c"Problems setting %d bit format, trying alternatives..\n", requested_bits); }
            bits = if bits == 8 { 16 } else { 8 };
            check!(set_format(bits),
                c"ALSA: Neither 8 nor 16 bit format supported. %s\n");
        }
        let mut channels = requested_channels;
        if channels > 2 {
            // SAFETY: channels is an i32 for %d.
            unsafe { print!(c"ALSA: %d channel output is not supported, using stereo (try -sndsdl)\n", channels); }
            channels = 2;
        }
        // SAFETY: Both channel attempts constrain this PCM's live hw block.
        let set_channels = |n: i32| unsafe { (a.snd_pcm_hw_params_set_channels)(pcm, hw, n as u32) };
        if set_channels(channels) < 0 {
            let alternate = if channels == 2 { 1 } else { 2 };
            // SAFETY: The two layout names are static C strings.
            unsafe {
                print!(c"Problems setting channels to %s, retrying for %s\n",
                    SND_ChannelLayoutName(channels), SND_ChannelLayoutName(alternate));
            }
            channels = alternate;
            check!(set_channels(channels),
                c"ALSA: unable to set desired channels. %s\n");
        }
        // SAFETY: hw remains allocated for this PCM through negotiation.
        let rate = unsafe { self.rate(hw) }?;
        let mut frames = pcm::buffer_frames(rate);
        // SAFETY: frames is a writable snd_pcm_uframes_t for this hw block.
        check!(unsafe { (a.snd_pcm_hw_params_set_buffer_size_near)(pcm, hw, &mut frames) },
            c"ALSA: unable to set buffer size near %lu (%s)\n", frames);
        // SAFETY: Query the resulting size into the same writable slot.
        check!(unsafe { (a.snd_pcm_hw_params_get_buffer_size)(hw, &mut frames) },
            c"ALSA: unable to get buffer size. %s\n");
        if frames & frames.wrapping_sub(1) != 0 {
            // SAFETY: Frames is c_ulong, as required by %lu.
            unsafe {
                print!(c"WARNING: ALSA buffer size (%lu frames) is not a power of two. If audio breaks up, try a plughw or hw device or adjust dmix.\n", frames);
            }
        }
        let mut period = pcm::period_frames(frames);
        // SAFETY: period is a writable frame count and direction is optional.
        check!(unsafe { (a.snd_pcm_hw_params_set_period_size_near)(pcm, hw, &mut period, null_mut()) },
            c"ALSA: unable to set period size near %i. %s\n", period as i32);
        // SAFETY: Install the negotiated parameters on their original PCM.
        check!(unsafe { (a.snd_pcm_hw_params)(pcm, hw) }, c"ALSA: unable to install hardware params. %s\n");
        // SAFETY: sw_out is a distinct writable pointer slot.
        check!(unsafe { (a.snd_pcm_sw_params_malloc)(sw_out) }, c"ALSA: unable to allocate software params. %s\n");
        let sw = *sw_out;
        // SAFETY: Successful allocation produced writable software parameters.
        check!(unsafe { (a.snd_pcm_sw_params_current)(pcm, sw) },
            c"ALSA: unable to determine current software params. %s\n");
        // SAFETY: sw is initialized for this PCM; thresholds are frame counts.
        check!(unsafe { (a.snd_pcm_sw_params_set_start_threshold)(pcm, sw, u32::MAX as Frames) },
            c"ALSA: unable to set playback threshold. %s\n");
        // SAFETY: The same PCM and software parameter storage are still live.
        check!(unsafe { (a.snd_pcm_sw_params_set_stop_threshold)(pcm, sw, u32::MAX as Frames) },
            c"ALSA: unable to set playback stop threshold. %s\n");
        // SAFETY: Install the software parameters on their original PCM.
        check!(unsafe { (a.snd_pcm_sw_params)(pcm, sw) }, c"ALSA: unable to install software params. %s\n");
        // SAFETY: The caller lent the descriptor exclusively; ALSA has no
        // callback. The retained device name is a static or host argv string.
        unsafe {
            install(dma, channels, bits, rate as i32, frames as i32);
            CON_Printf(SND_DIAGNOSTIC, c"Audio backend: ALSA (device: %s, interleaved mmap)\n".as_ptr(), DEVICE_NAME);
        }
        // SAFETY: install initialized the descriptor, still exclusively ours.
        let descriptor = unsafe { &mut *dma };
        self.position(descriptor)?;
        Some(())
    }

    // The first field of each channel area is addr. The mixer uses the first
    // area for both channels because we require interleaved access above.
    fn begin(&self, mut frames: Frames) -> Option<(*const Handle, Frames, Frames)> {
        let mut areas = null();
        let mut offset = 0;
        // SAFETY: This configured PCM stays open throughout the engine-thread
        // call. Refresh availability before passing three distinct output slots.
        let result = unsafe {
            (self.api.snd_pcm_avail_update)(self.pcm);
            (self.api.snd_pcm_mmap_begin)(self.pcm, &mut areas, &mut offset, &mut frames)
        };
        if result < 0 {
            return None;
        }
        Some((areas, offset, frames))
    }

    fn position(&self, dma: &mut Dma) -> Option<i32> {
        let (areas, offset, frames) = self.begin(pcm::ring_frames(dma.samples, dma.channels))?;
        // SAFETY: Successful mmap_begin supplies at least one channel area.
        // Read its address before commit; the interleaved mapping belongs to
        // the PCM, not the parameter blocks or this temporary area pointer.
        let buffer = unsafe { *areas };
        // SAFETY: Commit the exact returned range on the same PCM, including
        // the initial query before any paint.
        unsafe { (self.api.snd_pcm_mmap_commit)(self.pcm, offset, frames); }
        dma.samplepos = pcm::sample_position(offset, dma.channels);
        dma.buffer = buffer.cast();
        Some(dma.samplepos)
    }

    fn pause(&self, enabled: bool) {
        // SAFETY: The published device holds a live PCM and library. ALSA
        // expects an integer flag, one to pause and zero to resume.
        unsafe { (self.api.snd_pcm_pause)(self.pcm, enabled as i32); }
    }
}

/// # Safety
/// Run on the engine thread with no active driver. Supply an aligned writable
/// descriptor through shutdown, initialized settings/console, stable host
/// arguments and the system libasound.so.2 ABI. ALSA owns the mapped buffer.
#[no_mangle]
pub unsafe extern "C" fn S_ALSA_Init(dma: *mut Dma) -> i32 {
    // SAFETY: The engine uses the system ALSA ABI and a live console.
    let Some(api) = (unsafe { Api::load() }) else { return 0; };
    // SAFETY: Host arguments are initialized; COM_CheckParm returns zero
    // or a positive argument index for this static option name.
    let i = unsafe { COM_CheckParm(c"-alsadev".as_ptr()) };
    if i != 0 {
        // SAFETY: HostArgs describes the initialized prefix of quakeparms_t.
        let args = unsafe { &*host_parms };
        if i < args.argc - 1 {
            // SAFETY: The following argument exists and its NUL-terminated
            // storage outlives this and subsequent engine-thread opens.
            unsafe { DEVICE_NAME = *args.argv.add(i as usize + 1); }
        }
    }
    let mut pcm = null_mut();
    // SAFETY: pcm is a writable handle slot, and DEVICE_NAME is either the
    // static default or a retained command-line C string.
    let err = unsafe { (api.snd_pcm_open)(&mut pcm, DEVICE_NAME, PLAYBACK, NONBLOCK) };
    if err < 0 {
        // SAFETY: Both strings are live until the open error is reported.
        unsafe { print!(c"ALSA: error opening device \"%s\": %s\n", DEVICE_NAME, (api.snd_strerror)(err)); }
        // Unlike the old C early return, dropping api also releases dlopen.
        return 0;
    }
    let device = Device { api, pcm };
    let (mut hw, mut sw) = (null_mut(), null_mut());
    // SAFETY: This thread exclusively owns the open PCM and caller's
    // descriptor; both parameter slots start null.
    let result = unsafe { device.configure(dma, &mut hw, &mut sw) };
    // SAFETY: Each non-null handle came from its corresponding malloc and
    // is no longer in use. Release in hardware/software order before close.
    unsafe {
        if !hw.is_null() { (device.api.snd_pcm_hw_params_free)(hw); }
        if !sw.is_null() { (device.api.snd_pcm_sw_params_free)(sw); }
    }
    if result.is_none() {
        // SAFETY: No active mixer has seen the descriptor. Revoke any
        // partial publication and close the owned PCM before Api drops.
        unsafe {
            shm = null_mut();
            (device.api.snd_pcm_close)(pcm);
        }
        return 0;
    }
    // SAFETY: Exclusive startup guarantees that the device slot is vacant.
    unsafe { DEVICE = Some(device); }
    1
}

/// # Safety
/// Run on the engine thread after ending all borrows of the PCM mapping.
/// Keep the descriptor alive until the driver detaches it.
#[no_mangle]
pub unsafe extern "C" fn S_ALSA_Shutdown() {
    // SAFETY: Only this thread accesses the slot; take prevents double close.
    let active = unsafe { (*(&raw mut DEVICE)).take() };
    if let Some(device) = active {
        // SAFETY: We own the open PCM and library. No mixer is using the
        // mapping, and the published descriptor remains valid after close.
        unsafe {
            CON_Printf(2, c"Shutting down ALSA audio\n".as_ptr());
            (device.api.snd_pcm_drop)(device.pcm);
            (device.api.snd_pcm_close)(device.pcm);
            detach();
        }
    }
}

/// # Safety
/// Run on the engine thread without outstanding borrows of the descriptor
/// or mapping. A live ALSA device must still own `shm`.
#[no_mangle]
pub unsafe extern "C" fn S_ALSA_GetDMAPos() -> i32 {
    // SAFETY: Shutdown cannot run during this engine-thread operation.
    let Some(device) = (unsafe { &*(&raw const DEVICE) }) else { return 0; };
    // SAFETY: Successful startup installed an exclusive, initialized descriptor.
    let descriptor = unsafe { &mut *shm };
    device.position(descriptor).unwrap_or(0)
}

#[no_mangle]
pub extern "C" fn S_ALSA_LockBuffer() { /* No callback thread for mmap. */ }

/// # Safety
/// Run on the engine thread after painting, with no outstanding mapping
/// borrows and with the mixer clocks and active DMA descriptor initialized.
#[no_mangle]
pub unsafe extern "C" fn S_ALSA_Submit() {
    // SAFETY: Only the engine thread installs or removes the device.
    let Some(d) = (unsafe { &*(&raw const DEVICE) }) else { return; };
    // SAFETY: The live device owns the descriptor and the engine owns both clocks.
    let (painted, sound, channels) = unsafe { (paintedtime, soundtime, (*shm).channels) };
    let count = pcm::submission_frames(painted, sound, channels);
    let Some((_, offset, frames)) = d.begin(count) else { return; };
    // SAFETY: The configured PCM remains open throughout submission.
    let state = unsafe { (d.api.snd_pcm_state)(d.pcm) };
    if matches!(state, PREPARED | RUNNING) {
        // SAFETY: Commit the range returned by this PCM's mmap_begin.
        unsafe { (d.api.snd_pcm_mmap_commit)(d.pcm, offset, frames); }
        if state == PREPARED {
            // SAFETY: Only start a configured PCM observed in PREPARED.
            unsafe { (d.api.snd_pcm_start)(d.pcm); }
        }
    }
}

/// # Safety
/// Call on the engine thread, serialized with startup and shutdown.
#[no_mangle]
pub unsafe extern "C" fn S_ALSA_BlockSound() {
    // SAFETY: Only this thread owns the slot; shutdown cannot overlap.
    let active = unsafe { &*(&raw const DEVICE) };
    if let Some(device) = active { device.pause(true); }
}

/// # Safety
/// Call on the engine thread, serialized with startup and shutdown.
#[no_mangle]
pub unsafe extern "C" fn S_ALSA_UnblockSound() {
    // SAFETY: Only this thread owns the slot; shutdown cannot overlap.
    let active = unsafe { &*(&raw const DEVICE) };
    if let Some(device) = active { device.pause(false); }
}
