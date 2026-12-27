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
    fn drop(&mut self) { unsafe { dlclose(self.0); } }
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
            unsafe fn load() -> Option<Self> {
                let handle = dlopen(c"libasound.so.2".as_ptr(), RTLD_GLOBAL | RTLD_NOW);
                if handle.is_null() {
                    print!(c"Couldn't load libasound.so.2: %s\n", dlerror());
                    return None;
                }
                let library = Library(handle);
                let lookup = |name: Text| {
                    let p = dlsym(handle, name);
                    if p.is_null() {
                        print!(c"Couldn't load ALSA function %s\n", name);
                        return None;
                    }
                    Some(p)
                };
                $(
                    $(lookup($check.as_ptr())?;)?
                    let p = lookup(concat!(stringify!($name), "\0").as_ptr().cast())?;
                    let $name = core::mem::transmute::<Handle, unsafe extern "C" fn($($arg),*) -> $ret>(p);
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

struct Device {
    api: Api,
    pcm: Handle,
}

static mut DEVICE: Option<Device> = None;
static mut DEVICE_NAME: Text = c"default".as_ptr();

// Nearest power of two to 150 ms, after truncating to frames as in C.
fn buffer_frames(rate: u32) -> Frames {
    let frames = (rate as f32 * 0.15) as u32;
    if frames == 0 { return 0; }
    let base = 1 << frames.ilog2();
    if frames - base >= base >> 1 { (base * 2) as Frames } else { base as Frames }
}

impl Device {
    unsafe fn rate(&self, hw: Handle) -> Option<u32> {
        let set = |rate: &mut u32| (self.api.snd_pcm_hw_params_set_rate_near)(self.pcm, hw, rate, null_mut());
        let mut requested = desired_speed;
        let mut rate = requested as u32;
        if set(&mut rate) < 0 {
            print!(c"Problems setting sample rate, trying alternatives..\n");
            for &candidate in core::slice::from_raw_parts(&raw const tryrates, MAX_TRYRATES as usize) {
                requested = candidate;
                rate = requested as u32;
                if set(&mut rate) >= 0 { break; }
                CON_Printf(2, c"Unable to set sample rate %d\n".as_ptr(), requested);
                rate = 0;
            }
            if rate == 0 {
                print!(c"Unable to set any sample rates.\n");
                return None;
            }
        }
        if rate != requested as u32 {
            print!(c"Warning: Rate set (%u) didn't match requested rate (%d)!\n", rate, requested);
        }
        Some(rate)
    }

    unsafe fn configure(&self, dma: *mut Dma, hw_out: &mut Handle, sw_out: &mut Handle) -> Option<()> {
        let a = &self.api;
        let pcm = self.pcm;
        macro_rules! check {
            ($call:expr, $msg:literal $(, $arg:expr)*) => {{
                let err = $call;
                if err < 0 {
                    print!($msg, $($arg,)* (a.snd_strerror)(err));
                    return None;
                }
            }};
        }
        check!((a.snd_pcm_hw_params_malloc)(hw_out), c"ALSA: unable to allocate hardware params. %s\n");
        let hw = *hw_out;
        check!((a.snd_pcm_hw_params_any)(pcm, hw), c"ALSA: unable to init hardware params. %s\n");
        check!((a.snd_pcm_hw_params_set_access)(pcm, hw, MMAP_INTERLEAVED),
            c"ALSA: unable to set interleaved access. %s\n");

        let format = |bits| if bits == 8 { U8_FORMAT } else { S16_FORMAT };
        let mut bits = if desired_bits == 8 { 8 } else { 16 };
        if (a.snd_pcm_hw_params_set_format)(pcm, hw, format(bits)) < 0 {
            print!(c"Problems setting %d bit format, trying alternatives..\n", desired_bits);
            bits = if bits == 8 { 16 } else { 8 };
            check!((a.snd_pcm_hw_params_set_format)(pcm, hw, format(bits)),
                c"ALSA: Neither 8 nor 16 bit format supported. %s\n");
        }
        let mut channels = desired_channels;
        if channels > 2 {
            print!(c"ALSA: %d channel output is not supported, using stereo (try -sndsdl)\n", channels);
            channels = 2;
        }
        if (a.snd_pcm_hw_params_set_channels)(pcm, hw, channels as u32) < 0 {
            let alternate = if channels == 2 { 1 } else { 2 };
            print!(c"Problems setting channels to %s, retrying for %s\n",
                SND_ChannelLayoutName(channels), SND_ChannelLayoutName(alternate));
            channels = alternate;
            check!((a.snd_pcm_hw_params_set_channels)(pcm, hw, channels as u32),
                c"ALSA: unable to set desired channels. %s\n");
        }
        let rate = self.rate(hw)?;
        let mut frames = buffer_frames(rate);
        check!((a.snd_pcm_hw_params_set_buffer_size_near)(pcm, hw, &mut frames),
            c"ALSA: unable to set buffer size near %lu (%s)\n", frames);
        check!((a.snd_pcm_hw_params_get_buffer_size)(hw, &mut frames),
            c"ALSA: unable to get buffer size. %s\n");
        if frames & frames.wrapping_sub(1) != 0 {
            print!(c"WARNING: ALSA buffer size (%lu frames) is not a power of two. If audio breaks up, try a plughw or hw device or adjust dmix.\n", frames);
        }
        let mut period = frames / 4;
        check!((a.snd_pcm_hw_params_set_period_size_near)(pcm, hw, &mut period, null_mut()),
            c"ALSA: unable to set period size near %i. %s\n", period as i32);
        check!((a.snd_pcm_hw_params)(pcm, hw), c"ALSA: unable to install hardware params. %s\n");
        check!((a.snd_pcm_sw_params_malloc)(sw_out), c"ALSA: unable to allocate software params. %s\n");
        let sw = *sw_out;
        check!((a.snd_pcm_sw_params_current)(pcm, sw),
            c"ALSA: unable to determine current software params. %s\n");
        check!((a.snd_pcm_sw_params_set_start_threshold)(pcm, sw, u32::MAX as Frames),
            c"ALSA: unable to set playback threshold. %s\n");
        check!((a.snd_pcm_sw_params_set_stop_threshold)(pcm, sw, u32::MAX as Frames),
            c"ALSA: unable to set playback stop threshold. %s\n");
        check!((a.snd_pcm_sw_params)(pcm, sw), c"ALSA: unable to install software params. %s\n");
        install(dma, channels, bits, rate as i32, frames as i32);
        CON_Printf(SND_DIAGNOSTIC, c"Audio backend: ALSA (device: %s, interleaved mmap)\n".as_ptr(), DEVICE_NAME);
        self.position()?;
        Some(())
    }

    // The first field of each channel area is addr. The mixer uses the first
    // area for both channels because we require interleaved access above.
    unsafe fn begin(&self, mut frames: Frames) -> Option<(*const Handle, Frames, Frames)> {
        let mut areas = null();
        let mut offset = 0;
        (self.api.snd_pcm_avail_update)(self.pcm);
        if (self.api.snd_pcm_mmap_begin)(self.pcm, &mut areas, &mut offset, &mut frames) < 0 {
            return None;
        }
        Some((areas, offset, frames))
    }

    unsafe fn position(&self) -> Option<i32> {
        let (areas, offset, frames) = self.begin(((*shm).samples / (*shm).channels) as Frames)?;
        // The initial commit is needed even before the first paint.
        (self.api.snd_pcm_mmap_commit)(self.pcm, offset, frames);
        (*shm).samplepos = offset as i32 * (*shm).channels;
        (*shm).buffer = (*areas).cast();
        Some((*shm).samplepos)
    }
}

#[no_mangle]
pub unsafe extern "C" fn S_ALSA_Init(dma: *mut Dma) -> i32 {
    let Some(api) = Api::load() else { return 0; };
    let i = COM_CheckParm(c"-alsadev".as_ptr());
    if i != 0 && i < (*host_parms).argc - 1 {
        DEVICE_NAME = *(*host_parms).argv.add(i as usize + 1);
    }
    let mut pcm = null_mut();
    let err = (api.snd_pcm_open)(&mut pcm, DEVICE_NAME, PLAYBACK, NONBLOCK);
    if err < 0 {
        print!(c"ALSA: error opening device \"%s\": %s\n", DEVICE_NAME, (api.snd_strerror)(err));
        // Unlike the old C early return, dropping api also releases dlopen.
        return 0;
    }
    let device = Device { api, pcm };
    let (mut hw, mut sw) = (null_mut(), null_mut());
    let result = device.configure(dma, &mut hw, &mut sw);
    if !hw.is_null() { (device.api.snd_pcm_hw_params_free)(hw); }
    if !sw.is_null() { (device.api.snd_pcm_sw_params_free)(sw); }
    if result.is_none() {
        shm = null_mut();
        (device.api.snd_pcm_close)(pcm);
        return 0;
    }
    DEVICE = Some(device);
    1
}

#[no_mangle]
pub unsafe extern "C" fn S_ALSA_Shutdown() {
    if let Some(device) = (*(&raw mut DEVICE)).take() {
        CON_Printf(2, c"Shutting down ALSA audio\n".as_ptr());
        (device.api.snd_pcm_drop)(device.pcm);
        (device.api.snd_pcm_close)(device.pcm);
        detach();
    }
}

#[no_mangle]
pub unsafe extern "C" fn S_ALSA_GetDMAPos() -> i32 {
    (*(&raw const DEVICE)).as_ref().and_then(|d| d.position()).unwrap_or(0)
}

#[no_mangle]
pub extern "C" fn S_ALSA_LockBuffer() { /* No callback thread for mmap. */ }

#[no_mangle]
pub unsafe extern "C" fn S_ALSA_Submit() {
    let Some(d) = &*(&raw const DEVICE) else { return; };
    let count = (paintedtime - soundtime) / (*shm).channels;
    let Some((_, offset, frames)) = d.begin(count as Frames) else { return; };
    let state = (d.api.snd_pcm_state)(d.pcm);
    if matches!(state, PREPARED | RUNNING) {
        (d.api.snd_pcm_mmap_commit)(d.pcm, offset, frames);
        if state == PREPARED { (d.api.snd_pcm_start)(d.pcm); }
    }
}

unsafe fn pause(enable: i32) {
    if let Some(d) = &*(&raw const DEVICE) { (d.api.snd_pcm_pause)(d.pcm, enable); }
}
#[no_mangle]
pub unsafe extern "C" fn S_ALSA_BlockSound() { pause(1); }
#[no_mangle]
pub unsafe extern "C" fn S_ALSA_UnblockSound() { pause(0); }
