// SPDX-License-Identifier: GPL-2.0-or-later
// Client sound control from engine/h2shared/snd_dma.c.
// Copyright (C) 1996-2001 Id Software, Inc.
// Copyright (C) 2010-2011 O. Sezer <sezero@users.sourceforge.net>
// Copyright (C) 2026 Hexenwail contributors.
//
// Main-thread state. The driver publishes sn through shm and owns its buffer.
// Keep references to channels and the listener local to policy calls: loading
// a sound, changing a cvar or painting can re-enter the engine.

#![deny(unsafe_op_in_unsafe_fn)]

use super::*;
use crate::{
    cvar::CvarC,
    hashindex::HashIndexC,
    snd_mix::Cache,
    host_args::QuakeParmsC,
    zone::CacheUserC,
};
use core::{
    ffi::{c_char, c_void, CStr},
    mem::{size_of, zeroed},
    ptr::{self, null, null_mut},
    slice,
    sync::atomic::{AtomicI32, Ordering},
};

type Text = *const c_char;

extern "C" {
    static host_parms: *mut QuakeParmsC;
    static safemode: i32;
    static mut host_frametime: f64;
    static mut vec3_origin: Vector;
    fn hw_snd_viewentity() -> i32;
    fn COM_CheckParm(name: Text) -> i32;
    fn CON_Printf(flags: u32, format: Text, ...);
    fn Con_ShowReport(category: i32);
    fn Sys_Error(format: Text, ...) -> !;
    fn Cmd_AddCommand(name: Text, callback: Option<unsafe extern "C" fn()>);
    fn Cmd_Argc() -> i32;
    fn Cmd_Argv(index: i32) -> Text;
    fn Cvar_RegisterVariable(var: *mut CvarC);
    fn Cvar_SetCallback(var: *mut CvarC, callback: Option<unsafe extern "C" fn(*mut CvarC)>);
    fn Cvar_SetQuick(var: *mut CvarC, value: Text);
    fn Cvar_SetValueQuick(var: *mut CvarC, value: f32);
    fn Cvar_Set(name: Text, value: Text);
    fn Cvar_SetValue(name: Text, value: f32);
    fn Cvar_FindVar(name: Text) -> *mut CvarC;
    fn Cvar_LockVar(name: Text);
    fn Cvar_UnlockVar(name: Text);
    fn CFG_ReadCvars(vars: *const Text, count: i32);
    fn CFG_ReadCvarOverrides(vars: *const Text, count: i32);
    fn Hunk_AllocName(size: i32, name: Text) -> *mut c_void;
    fn Cache_Check(cache: *mut CacheUserC) -> *mut c_void;
    fn Cache_Free(cache: *mut CacheUserC);
    fn Hash_Allocate(index: *mut HashIndexC, size: i32);
    fn Hash_Clear(index: *mut HashIndexC);
    fn Hash_Add(index: *mut HashIndexC, key: i32, slot: i32);
    fn atof(value: Text) -> f64;
    fn S_DriversInit();
    fn S_GetDriverList(out: *mut *mut Driver);
    fn S_GetNullDriver(out: *mut *mut Driver);
    fn SND_InitScaletable();
    fn S_CodecInit();
    fn S_CodecShutdown();
    fn S_SetUnderwaterIntensity(intensity: f32);
    fn IN_GPRumble(low: f32, high: f32, duration: u32);
}

extern "C-unwind" {
    fn S_LoadSound(sfx: *mut Sfx) -> *const Cache;
    fn S_PaintChannels(endtime: i32);
    fn hw_snd_ambient_leaf(
        origin: *mut f32,
        enabled: i32,
        levels: *mut *const u8,
        contents: *mut i32,
    ) -> i32;
}

const REPORT_SND: i32 = 3;
pub(crate) use crate::print_flags::PRINT_DEVEL;
pub(crate) const PRINT_INFO_SND: u32 = (REPORT_SND as u32) << 8 | 4 | 8;
pub(crate) const PRINT_DIAG_SND: u32 = PRINT_INFO_SND | PRINT_DEVEL;

macro_rules! print {
    ($fmt:literal $(, $arg:expr)* $(,)?) => { CON_Printf(0, $fmt.as_ptr(), $($arg),*) };
}

#[no_mangle]
pub static mut qsnd_driver: *mut Driver = null_mut();
#[no_mangle]
// SAFETY: Dma contains only integers and a nullable raw buffer pointer.
pub static mut sn: Dma = unsafe { zeroed() };
#[no_mangle]
pub static mut shm: *mut Dma = null_mut();
#[no_mangle]
pub static mut snd_initialized: i32 = 0;
#[no_mangle]
pub static mut sound_started: i32 = 0;
#[no_mangle]
pub static mut snd_mute_starts: i32 = 0;
#[no_mangle]
// SAFETY: zero gains, positions and a null effect are valid for every Channel.
pub static mut snd_channels: Channels = unsafe { zeroed() };
#[no_mangle]
pub static mut total_channels: i32 = 0;
#[no_mangle]
pub static mut ambient_sfx: [*mut Sfx; AMBIENTS] = [null_mut(); AMBIENTS];
#[no_mangle]
pub static mut listener_origin: Vector = [0.0; 3];
#[no_mangle]
pub static mut listener_forward: Vector = [0.0; 3];
#[no_mangle]
pub static mut listener_right: Vector = [0.0; 3];
#[no_mangle]
pub static mut listener_up: Vector = [0.0; 3];
#[no_mangle]
pub static mut soundtime: i32 = 0;
#[no_mangle]
pub static mut paintedtime: i32 = 0;
#[no_mangle]
pub static mut s_rawend: i32 = 0;
#[no_mangle]
pub static mut s_rawsamples: [SamplePair; MAX_RAW_SAMPLES] =
    [SamplePair { left: 0, right: 0 }; MAX_RAW_SAMPLES];

static mut BLOCKED: i32 = 0;
static mut STATIC_CACHE: StaticCache = StaticCache {
    owner: [0; MAX_CHANNELS],
    gains: [[0; SND_MAX_OUTPUT_CHANNELS]; MAX_CHANNELS],
    end: 0,
    channels: 0,
    view: 0,
};
static mut CLOCK: Clock = Clock { buffers: 0, previous: 0 };

const MAX_SFX: usize = 4096;
static mut KNOWN_SFX: *mut Effect = null_mut();
static mut NUM_SFX: usize = 0;
static mut HASH_SFX: HashIndexC = HashIndexC {
    hash_size: 0,
    hash: null_mut(),
    index_chain: null_mut(),
    hash_mask: 0,
};

#[no_mangle]
pub static mut desired_speed: i32 = 44100;
#[no_mangle]
pub static mut desired_bits: i32 = 16;
#[no_mangle]
pub static mut desired_channels: i32 = 2;
#[no_mangle]
pub static tryrates: [i32; 8] = [44100, 48000, 22050, 11025, 96000, 24000, 16000, 8000];
#[no_mangle]
pub static MAX_TRYRATES: i32 = tryrates.len() as i32;

const ARCHIVE: u32 = 1;
const LOCKED: u32 = 1 << 8;
const CALLBACK: u32 = 1 << 16;

macro_rules! cvar {
    ($id:ident, $name:literal, $value:literal, $flags:expr) => {
        #[no_mangle]
        pub static mut $id: CvarC = CvarC::new($name, $value, $flags);
    };
}

cvar!(bgmvolume, c"bgmvolume", c"1", ARCHIVE);
cvar!(midi_volume, c"midi_volume", c"-1", ARCHIVE);
cvar!(bgmtype, c"bgmtype", c"midi", ARCHIVE);
cvar!(sfxvolume, c"volume", c"0.7", ARCHIVE);
cvar!(bgm_cfgversion, c"bgm_cfgversion", c"1", ARCHIVE);
cvar!(precache, c"precache", c"1", 0);
cvar!(loadas8bit, c"loadas8bit", c"0", 0);
cvar!(snd_resample, c"snd_resample", c"0", ARCHIVE | CALLBACK);
cvar!(
    snd_filterquality,
    c"snd_filterquality",
    c"5",
    ARCHIVE | CALLBACK
);
cvar!(snd_mixspeed, c"snd_mixspeed", c"44100", ARCHIVE);
cvar!(sfx_mutedvol, c"sfx_mutedvol", c"0", ARCHIVE);
cvar!(bgm_mutedvol, c"bgm_mutedvol", c"0", ARCHIVE);
cvar!(midi_mutedvol, c"midi_mutedvol", c"0", ARCHIVE);
cvar!(ambient_level, c"ambient_level", c"0.3", 0);
cvar!(ambient_fade, c"ambient_fade", c"100", 0);
cvar!(snd_waterfx, c"snd_waterfx", c"1", ARCHIVE);
cvar!(snd_show, c"snd_show", c"0", 0);
cvar!(_snd_mixahead, c"_snd_mixahead", c"0.1", ARCHIVE);
static mut NOSOUND: CvarC = CvarC::new(c"nosound", c"0", 0);
static mut NO_EXTRA_UPDATE: CvarC = CvarC::new(c"snd_noextraupdate", c"0", 0);

#[forbid(unsafe_code)]
mod control {
    use super::{c_char, CStr, Effect, Text};

    // Case-sensitive Hash_GenerateKeyString, including the target's char sign.
    pub(super) fn lookup(
        name: &CStr,
        effects: &[Effect],
        mask: i32,
        heads: &[i32],
        chain: &[i32],
    ) -> (i32, Option<usize>) {
        let mut key = 0;
        for (i, &byte) in name.to_bytes().iter().enumerate() {
            key += byte as c_char as i32 * (119 + i as i32);
        }
        key &= mask;
        let bytes = name.to_bytes_with_nul();
        let mut index = heads[key as usize];
        while index != -1 {
            let slot = index as usize;
            let stored = &effects[slot].name[..bytes.len()];
            if stored.iter().map(|&c| c as u8).eq(bytes.iter().copied()) {
                return (key, Some(slot));
            }
            index = chain[slot];
        }
        (key, None)
    }

    // Match strlcpy/strlcat truncation, testing the entire original argument.
    pub(super) fn play_name(arg: &CStr, buf: &mut [u8; 256]) {
        let bytes = arg.to_bytes();
        let mut len = bytes.len().min(buf.len() - 1);
        buf[..len].copy_from_slice(&bytes[..len]);
        if !bytes.contains(&b'.') {
            let extra = 4.min(buf.len() - 1 - len);
            buf[len..len + extra].copy_from_slice(&b".wav"[..extra]);
            len += extra;
        }
        buf[len] = 0;
    }

    pub(super) enum Volume {
        Reset(&'static CStr),
        Clamp(f32),
        Keep,
    }

    pub(super) fn volume(value: f32, midi: bool) -> Volume {
        let max = if midi { 100.0 } else { 1.0 };
        if !(value >= 0.0) {
            Volume::Reset(if midi { c"-1" } else { c"0" })
        } else if value > max {
            Volume::Clamp(max)
        } else {
            Volume::Keep
        }
    }

    pub(super) fn step(value: f32, up: bool, midi: bool) -> Option<f32> {
        if midi {
            return match up {
                true if (0.0..=90.0).contains(&value) => Some(value + 10.0),
                false if value >= 10.0 => Some(value - 10.0),
                _ => None,
            };
        }
        // The console uses double-precision 0.1 steps for normalized levels.
        let value = value as f64;
        match up {
            true if value <= 0.9 => Some((value + 0.1) as f32),
            false if value >= 0.1 => Some((value - 0.1) as f32),
            _ => None,
        }
    }

    // Con_Count from printsys.h, with caller-owned space for one formatted u32.
    pub(super) fn count(mut n: u32, buf: &mut [u8; 16]) -> Text {
        let mut pos = buf.len() - 1;
        buf[pos] = 0;
        let mut digits = 0;
        loop {
            if digits == 3 {
                pos -= 1;
                buf[pos] = b',';
                digits = 0;
            }
            pos -= 1;
            buf[pos] = b'0' + (n % 10) as u8;
            digits += 1;
            n /= 10;
            if n == 0 {
                return buf[pos..].as_ptr().cast();
            }
        }
    }
}

// Cmd_Exec_f marks a config lacking a version as zero. Only migrate the old
// default once: a subsequent explicit CD ONLY selection must stick.
/// # Safety
/// Run on the engine thread with the music cvars registered and writable.
#[no_mangle]
pub unsafe extern "C" fn S_MusicCfgMigrate_f() {
    // SAFETY: registration guarantees a terminated value until the next setter.
    let migrate = unsafe {
        bgm_cfgversion.integer < 1
            && CStr::from_ptr(bgmtype.string).to_bytes().eq_ignore_ascii_case(b"cd")
    };
    if migrate {
        // SAFETY: names and values are static and no cvar string is borrowed.
        unsafe {
            Cvar_Set(c"bgmtype".as_ptr(), c"midi".as_ptr());
            if !Cvar_FindVar(c"bgm_extmusic".as_ptr()).is_null() {
                Cvar_Set(c"bgm_extmusic".as_ptr(), c"1".as_ptr());
            }
            print!(c"Music Type: CD ONLY from an older config.cfg is now ALL CODECS (Options > Sound to change it back)\n");
        }
    }
    // SAFETY: reread the registered version after any callbacks above.
    if unsafe { bgm_cfgversion.integer } != 1 {
        // SAFETY: the version cvar is registered under this static name.
        unsafe { Cvar_SetValue(c"bgm_cfgversion".as_ptr(), 1.0) };
    }
}

/// # Safety
/// The console dispatches on the engine thread with a stable active driver.
unsafe extern "C" fn sound_info() {
    // SAFETY: startup and shutdown publish these fields on this thread.
    if unsafe { sound_started == 0 || shm.is_null() } {
        // SAFETY: literal console message with no conversions.
        unsafe { print!(c"Audio: not running\n") };
        return;
    }
    // SAFETY: valid report category and one integer console argument.
    unsafe {
        Con_ShowReport(REPORT_SND);
        print!(c"Mixer: %d channels\n", total_channels);
    }
    // SAFETY: only the cursor can change on SDL's audio thread. Its i32 field
    // is naturally aligned and the callback publishes it with an atomic store.
    let (buffer, samples, pos, chunk) = unsafe {
        let dma = shm;
        (
            (&raw const (*dma).buffer).read_volatile(),
            (&raw const (*dma).samples).read_volatile(),
            AtomicI32::from_ptr(&raw mut (*dma).samplepos).load(Ordering::Relaxed),
            (&raw const (*dma).submission_chunk).read_volatile(),
        )
    };
    // SAFETY: %p prints the address only; all other arguments are i32.
    unsafe {
        print!(
            c"DMA buffer: %p, %d samples, position %d, chunk size %d\n",
            buffer, samples, pos, chunk
        );
    }
}

/// # Safety
/// `var` is the registered mix-speed cvar on the engine thread.
unsafe extern "C" fn mix_speed_changed(var: *mut CvarC) {
    // SAFETY: the dispatcher supplies a live cvar with a terminated string.
    if unsafe { hw_snd_rate((*var).string) } == 0 {
        // SAFETY: the default remains valid across printing and resetting.
        unsafe {
            print!(c"snd_mixspeed must be 8000..192000 Hz, using %s\n", (*var).default_string);
            Cvar_SetQuick(var, (*var).default_string);
        }
        return;
    }
    // SAFETY: only the engine thread changes the initialization flag.
    if unsafe { snd_initialized != 0 } {
        // SAFETY: the registered integer matches the console conversion.
        unsafe { print!(c"Restart the game to apply snd_mixspeed %d Hz\n", (*var).integer) };
    }
}

/// # Safety
/// `var` is a registered volume cvar, exclusively dispatched on the engine thread.
unsafe extern "C" fn volume_changed(var: *mut CvarC) {
    let midi = var == &raw mut midi_volume;
    // SAFETY: take a scalar snapshot before any setter can re-enter.
    let value = unsafe { (*var).value };
    match control::volume(value, midi) {
        // SAFETY: setters accept the dispatched cvar and a static value or scalar.
        control::Volume::Reset(text) => unsafe { Cvar_SetQuick(var, text.as_ptr()) },
        // SAFETY: no borrow of the cvar survives the callback.
        control::Volume::Clamp(max) => unsafe { Cvar_SetValueQuick(var, max) },
        control::Volume::Keep => {
            // SAFETY: initialized mixer state is exclusive to this thread.
            if var == &raw mut sfxvolume && unsafe { snd_initialized != 0 } {
                // SAFETY: only rebuild the live mixer after accepting the value.
                unsafe { SND_InitScaletable() };
            }
        }
    }
}

/// # Safety
/// Called on the engine thread with a registered resampler cvar. Once
/// initialized, the hunk table and its cache users must remain live.
unsafe extern "C" fn resample_changed(var: *mut CvarC) {
    let quality = var == &raw mut snd_filterquality;
    // SAFETY: the dispatched variable is live for the callback.
    if quality && !(1..=5).contains(&unsafe { (*var).integer }) {
        // SAFETY: printing does not consume the registered default string.
        unsafe {
            print!(c"snd_filterquality must be between 1 and 5\n");
            Cvar_SetQuick(var, (*var).default_string);
        }
        return;
    }
    // SAFETY: these flags belong to the engine thread, including during init.
    if unsafe { snd_initialized == 0 || (quality && snd_resample.integer == 0) } {
        return;
    }
    // SAFETY: stop channel use before dropping resident effects for reloading.
    unsafe { S_StopAllSounds(1) };
    // SAFETY: the initialized table owns NUM_SFX stable cache users.
    let (effects, count) = unsafe { (KNOWN_SFX, NUM_SFX) };
    for i in 0..count {
        // SAFETY: this is a live entry; Cache_Check touches the LRU and
        // confirms residency before Cache_Free invalidates the payload.
        unsafe {
            let cache = &raw mut (*effects.add(i)).cache;
            if !Cache_Check(cache).is_null() {
                Cache_Free(cache);
            }
        }
    }
}

/// # Safety
/// The host's argument vector must be live and match COM_CheckParm's indices.
unsafe fn switch(name: &CStr) -> Text {
    // SAFETY: COM_CheckParm consumes the terminated switch name synchronously.
    let arg = unsafe { COM_CheckParm(name.as_ptr()) };
    // SAFETY: a nonzero result is a positive index into the host argument list.
    if arg != 0 && arg < unsafe { (*host_parms).argc } - 1 {
        // SAFETY: the bound above leaves one more argument in the array.
        unsafe { *(*host_parms).argv.add((arg + 1) as usize) }
    } else {
        null()
    }
}

/// # Safety
/// Run on the engine thread with live host arguments and exclusive access
/// to the requested device format.
#[no_mangle]
pub unsafe extern "C" fn S_ProcessCmdline() {
    // SAFETY: the engine thread owns the pending format and mix-speed cvar.
    let (rate, bits, channels) = unsafe { (snd_mixspeed.integer, desired_bits, desired_channels) };
    let mut opts = Options { rate, bits, channels, requested: 0 };
    // SAFETY: each optional value is null or a live argv string; tryrates
    // supplies exactly MAX_TRYRATES entries. Only opts is written.
    let warnings = unsafe {
        hw_snd_options(
            &mut opts,
            tryrates.as_ptr(),
            MAX_TRYRATES,
            switch(c"-sndspeed"),
            switch(c"-mixspeed"),
            switch(c"-sndbits"),
            switch(c"-sndchannels"),
            COM_CheckParm(c"-sndmono".as_ptr()),
        )
    };
    if warnings & 1 != 0 {
        // SAFETY: %d consumes the original integer setting.
        unsafe { print!(c"Unsupported -sndspeed, using %d Hz\n", rate) };
    }
    if warnings & 2 != 0 {
        // SAFETY: %d consumes the selected integer rate.
        unsafe { print!(c"-mixspeed must be 8000..192000 Hz, using %d\n", opts.rate) };
    }
    if warnings & 4 != 0 {
        // SAFETY: both requested and fallback channel counts are i32.
        unsafe {
            print!(
                c"-sndchannels %d not supported (2, 4, 6 or 8), using %d\n",
                opts.requested, channels
            );
        }
    }
    // SAFETY: publish all three engine-owned settings before driver init.
    unsafe {
        desired_speed = opts.rate;
        desired_bits = opts.bits;
        desired_channels = opts.channels;
    }
}

/// # Safety
/// Run on the engine thread with a registered driver list. Init callbacks
/// receive exclusive device storage and on success publish a live `shm`
/// with nonzero channels, stable format and a terminated driver name.
#[no_mangle]
pub unsafe extern "C" fn S_Startup() {
    // SAFETY: only the engine thread initializes the client.
    if unsafe { snd_initialized == 0 } {
        return;
    }
    // SAFETY: the list head is writable and the registered nodes remain live.
    let mut driver = unsafe {
        S_GetDriverList(&raw mut qsnd_driver);
        qsnd_driver = hw_snd_driver(qsnd_driver, 0);
        qsnd_driver
    };
    while !driver.is_null() {
        // SAFETY: this registered node has an init callback. A failed attempt
        // releases sn before the next driver is tried.
        let started = unsafe { (*driver).init.unwrap()(&raw mut sn) };
        // SAFETY: the engine publishes each attempt's result before advancing.
        unsafe { sound_started = started };
        if started != 0 {
            break;
        }
        // SAFETY: driver is the non-null failed node in the live list.
        let next = unsafe { hw_snd_driver(driver, 1) };
        if next.is_null() {
            break;
        }
        driver = next;
    }
    // SAFETY: the engine owns the status and any non-null final node is live.
    if unsafe { sound_started == 0 } {
        // SAFETY: short-circuit the empty list before reading the driver id.
        if driver.is_null() || unsafe { (*driver).id != 0 } {
            // SAFETY: literal console message with no conversions.
            unsafe { print!(c"Audio: could not start the sound driver\n") };
        }
        // SAFETY: replace the failed selection with the registered null sink.
        unsafe { S_GetNullDriver(&raw mut qsnd_driver) };
        return;
    }
    // SAFETY: successful init published a live descriptor. Read only stable
    // fields: the SDL callback may already be writing the sample cursor.
    let (speed, bits, channels, name) = unsafe {
        qsnd_driver = driver;
        (
            (&raw const (*shm).speed).read_volatile(),
            (&raw const (*shm).samplebits).read_volatile(),
            (&raw const (*shm).channels).read_volatile(),
            (*driver).name,
        )
    };
    let mut buf = [0; 16];
    // SAFETY: count uses buf through this synchronous print; the layout and
    // registered name are terminated strings and the bit depth is an i32.
    unsafe {
        CON_Printf(
            PRINT_INFO_SND,
            c"Audio: %s Hz, %d-bit %s, %s\n".as_ptr(),
            control::count(speed as u32, &mut buf),
            bits,
            SND_ChannelLayoutName(channels),
            name,
        );
    }
    // SAFETY: the active device retains its format throughout reporting.
    let samples = unsafe { (&raw const (*shm).samples).read_volatile() };
    let kib = (samples * (bits / 8)) as f64 / 1024.0;
    let frames = control::count((samples / channels) as u32, &mut buf);
    // SAFETY: %g takes f64; frames points into buf until the print returns.
    unsafe { CON_Printf(PRINT_DIAG_SND, c"Audio buffer: %g KiB (%s frames)\n".as_ptr(), kib, frames) };
}

/// # Safety
/// Called on the engine thread after the host, hunk, command and cvar
/// systems are ready. Driver and effect storage must outlive playback.
#[no_mangle]
pub unsafe extern "C-unwind" fn S_Init() {
    // SAFETY: the engine thread serializes initialization.
    if unsafe { snd_initialized != 0 } {
        // SAFETY: literal console message with no conversions.
        unsafe { print!(c"Sound is already initialized\n") };
        return;
    }
    // SAFETY: set up the registry before retrieving its process-lifetime sink.
    unsafe {
        S_DriversInit();
        S_GetNullDriver(&raw mut qsnd_driver);
    }
    // SAFETY: all names and cvar records have static storage. The registry
    // dispatches these callbacks on the engine thread with their live cvar.
    unsafe {
        Cvar_RegisterVariable(&raw mut precache);
        Cvar_RegisterVariable(&raw mut bgmtype);
        Cvar_RegisterVariable(&raw mut bgm_cfgversion);
        Cmd_AddCommand(c"bgm_cfgmigrate".as_ptr(), Some(S_MusicCfgMigrate_f));
        Cvar_RegisterVariable(&raw mut NOSOUND);
        Cvar_RegisterVariable(&raw mut sfxvolume);
        Cvar_SetCallback(&raw mut sfxvolume, Some(volume_changed));
        Cvar_RegisterVariable(&raw mut sfx_mutedvol);
        Cvar_RegisterVariable(&raw mut loadas8bit);
        Cvar_RegisterVariable(&raw mut snd_resample);
        Cvar_RegisterVariable(&raw mut snd_filterquality);
        Cvar_RegisterVariable(&raw mut snd_mixspeed);
        Cvar_SetCallback(&raw mut snd_mixspeed, Some(mix_speed_changed));
        Cvar_SetCallback(&raw mut snd_resample, Some(resample_changed));
        Cvar_SetCallback(&raw mut snd_filterquality, Some(resample_changed));
        Cvar_RegisterVariable(&raw mut bgmvolume);
        Cvar_SetCallback(&raw mut bgmvolume, Some(volume_changed));
        Cvar_RegisterVariable(&raw mut midi_volume);
        Cvar_SetCallback(&raw mut midi_volume, Some(volume_changed));
        Cvar_RegisterVariable(&raw mut midi_mutedvol);
        Cvar_RegisterVariable(&raw mut bgm_mutedvol);
        Cvar_RegisterVariable(&raw mut ambient_level);
        Cvar_RegisterVariable(&raw mut ambient_fade);
        Cvar_RegisterVariable(&raw mut snd_waterfx);
        Cvar_RegisterVariable(&raw mut NO_EXTRA_UPDATE);
        Cvar_RegisterVariable(&raw mut snd_show);
        Cvar_RegisterVariable(&raw mut _snd_mixahead);
        Cmd_AddCommand(c"soundinfo".as_ptr(), Some(sound_info));
    }
    // SAFETY: host options are live, and both switch names are terminated.
    let disabled = unsafe {
        safemode != 0
            || COM_CheckParm(c"-nosound".as_ptr()) != 0
            || COM_CheckParm(c"-s".as_ptr()) != 0
    };
    if disabled {
        return;
    }
    // SAFETY: these static commands run synchronously on the engine thread.
    unsafe {
        Cmd_AddCommand(c"play".as_ptr(), Some(play));
        Cmd_AddCommand(c"playvol".as_ptr(), Some(play_vol));
        Cmd_AddCommand(c"stopsound".as_ptr(), Some(stop_all));
        Cmd_AddCommand(c"soundlist".as_ptr(), Some(sound_list));
        Cmd_AddCommand(c"mute".as_ptr(), Some(S_ToggleMute));
        Cmd_AddCommand(c"volumeup".as_ptr(), Some(volume_up));
        Cmd_AddCommand(c"volumedown".as_ptr(), Some(volume_down));
    }
    // SAFETY: host_parms remains live through initialization.
    if unsafe { (*host_parms).memsize } < 0x800000 {
        // SAFETY: loadas8bit is registered; the message needs no arguments.
        unsafe {
            Cvar_SetQuick(&raw mut loadas8bit, c"1".as_ptr());
            CON_Printf(
                PRINT_DIAG_SND,
                c"Audio: loading sound effects as 8-bit samples\n".as_ptr(),
            );
        }
    }

    let vars = [
        c"bgmvolume".as_ptr(),
        c"midi_volume".as_ptr(),
        c"snd_mixspeed".as_ptr(),
        c"volume".as_ptr(),
    ];
    // SAFETY: both readers synchronously consume the same array of static names.
    unsafe {
        CFG_ReadCvars(vars.as_ptr(), vars.len() as i32);
        CFG_ReadCvarOverrides(vars.as_ptr(), vars.len() as i32);
    }
    // CFG_ReadCvarOverrides skips values beginning with a switch prefix.
    // SAFETY: switch returns null or a live, terminated host argument.
    let linked = unsafe {
        let midi = switch(c"+midi_volume");
        !midi.is_null() && CStr::from_ptr(midi) == c"-1"
    };
    if linked {
        // SAFETY: the MIDI cvar has been registered and the sentinel is static.
        unsafe { Cvar_SetQuick(&raw mut midi_volume, c"-1".as_ptr()) };
    }
    // SAFETY: the rate and volume cvars are ready. Only the rate is locked.
    unsafe {
        Cvar_LockVar(c"snd_mixspeed".as_ptr());
        SND_InitScaletable();
    }
    // SAFETY: Hunk_AllocName returns zeroed, aligned storage or terminates.
    // Initialize both MAX_SFX index arrays before publishing the table.
    unsafe {
        KNOWN_SFX = Hunk_AllocName((MAX_SFX * size_of::<Effect>()) as i32, c"sfx_t".as_ptr()).cast();
        NUM_SFX = 0;
        Hash_Allocate(&raw mut HASH_SFX, MAX_SFX as i32);
        snd_initialized = 1;
    }
    // SAFETY: host arguments, requested format, and driver list are ready.
    let started = unsafe {
        S_ProcessCmdline();
        S_Startup();
        sound_started
    };
    if started == 0 {
        return;
    }
    // SAFETY: the live driver and table accept these terminated static names.
    // Publish each result separately without borrowing the array over a load.
    unsafe {
        ambient_sfx[0] = S_PrecacheSound(c"ambience/water1.wav".as_ptr());
        ambient_sfx[1] = S_PrecacheSound(c"ambience/wind2.wav".as_ptr());
    }
    // SAFETY: the driver owns a live descriptor and no channel is borrowed.
    unsafe {
        S_CodecInit();
        S_StopAllSounds(1);
    }
}

/// # Safety
/// Run on the engine thread outside any buffer lock or playback callback.
#[no_mangle]
pub unsafe extern "C" fn S_Shutdown() {
    // SAFETY: the engine thread owns the running flag.
    if unsafe { sound_started == 0 } {
        return;
    }
    // SAFETY: prevent reentrant updates before tearing down codecs.
    unsafe {
        sound_started = 0;
        BLOCKED = 0;
        S_CodecShutdown();
    }
    // SAFETY: the active driver's shutdown joins its callback and releases
    // the buffer. Withdraw the descriptor only after this completes.
    unsafe {
        (*qsnd_driver).shutdown.unwrap()();
        shm = null_mut();
    }
}

/// # Safety
/// The engine thread owns the initialized effect table. A non-null `name`
/// must be a stable terminated string disjoint from the next unused entry.
unsafe fn find_name(name: Text) -> *mut Effect {
    static mut WARNED: bool = false;
    if name.is_null() {
        // SAFETY: fatal diagnostic has no arguments.
        unsafe { Sys_Error(c"S_FindName: NULL".as_ptr()) };
    }
    // SAFETY: non-null names are terminated and live through lookup.
    let text = unsafe { CStr::from_ptr(name) };
    let len = text.to_bytes_with_nul().len();
    if len > 64 {
        // SAFETY: name is still a live C string for the fatal diagnostic.
        unsafe { Sys_Error(c"Sound name too long: %s".as_ptr(), name) };
    }
    // SAFETY: the hunk has MAX_SFX slots, of which count are published.
    // Hash_Allocate initialized both arrays. These borrows end before Hash_Add.
    let (effects, count) = unsafe { (KNOWN_SFX, NUM_SFX) };
    // SAFETY: lookup only reads the initialized prefix and both full indexes.
    let (key, found) = unsafe {
        control::lookup(
            text,
            slice::from_raw_parts(effects, count),
            HASH_SFX.hash_mask,
            slice::from_raw_parts(HASH_SFX.hash, MAX_SFX),
            slice::from_raw_parts(HASH_SFX.index_chain, MAX_SFX),
        )
    };
    if let Some(slot) = found {
        return effects.wrapping_add(slot);
    }
    if count == MAX_SFX {
        // SAFETY: this once-per-session warning is engine-thread only.
        if !unsafe { WARNED } {
            // SAFETY: set the flag before printing; name remains terminated.
            unsafe {
                WARNED = true;
                print!(c"WARNING: out of sfx_t (%d sounds), dropping \"%s\" and any further new sounds this session\n",
                    MAX_SFX as i32, name);
            }
        }
        return null_mut();
    }
    let effect = effects.wrapping_add(count);
    // SAFETY: count is a free slot in both tables. The name including its
    // terminator fits the disjoint 64-byte field. Hash_Add does not re-enter.
    unsafe {
        Hash_Add(&raw mut HASH_SFX, key, count as i32);
        ptr::copy_nonoverlapping(name, (&raw mut (*effect).name).cast(), len);
        NUM_SFX += 1;
    }
    effect
}

/// # Safety
/// Run on the engine thread with a terminated name outside unused effect storage.
#[no_mangle]
pub unsafe extern "C" fn S_TouchSound(name: Text) {
    // SAFETY: a running client has an initialized table on this thread.
    if unsafe { sound_started == 0 } {
        return;
    }
    // SAFETY: the supplied name is live through lookup.
    let effect = unsafe { find_name(name) };
    if !effect.is_null() {
        // SAFETY: a table entry embeds a live cache user, resident or not.
        unsafe { Cache_Check(&raw mut (*effect).cache) };
    }
}

/// # Safety
/// The engine thread supplies a terminated name outside unused effect storage.
/// The returned handle is borrowed from the hunk until the next precache clear.
#[no_mangle]
pub unsafe extern "C-unwind" fn S_PrecacheSound(name: Text) -> *mut Sfx {
    // SAFETY: startup and cvar updates are serialized on this thread.
    if unsafe { sound_started == 0 || NOSOUND.integer != 0 } {
        return null_mut();
    }
    // SAFETY: the supplied name is live and playback owns an initialized table.
    let sfx = unsafe { find_name(name) }.cast::<Sfx>();
    // SAFETY: the registered precache setting is read after lookup.
    if !sfx.is_null() && unsafe { precache.integer != 0 } {
        // SAFETY: sfx denotes a published effect; no table borrow spans loading.
        unsafe { S_LoadSound(sfx) };
    }
    sfx
}

/// # Safety
/// Run on the engine thread between maps, with the hunk intact. All old
/// effect handles must be retired before using the table again.
#[no_mangle]
pub unsafe extern "C" fn S_ClearPrecache() {
    // SAFETY: the engine thread owns the nullable hunk pointer.
    if unsafe { KNOWN_SFX.is_null() } {
        return;
    }
    // Channels point into the table and cached samples point back at their
    // cache users. Break both links before reusing names on the next map.
    // SAFETY: map transition is exclusive with playback.
    unsafe { S_StopAllSounds(1) };
    // SAFETY: the initialized table stays allocated across cache eviction.
    let (effects, count) = unsafe { (KNOWN_SFX, NUM_SFX) };
    for i in 0..count {
        // SAFETY: each published entry embeds a distinct cache user; only
        // resident users own allocations that Cache_Free may release.
        unsafe {
            let cache = &raw mut (*effects.add(i)).cache;
            if !(*cache).data.is_null() {
                Cache_Free(cache);
            }
        }
    }
    // SAFETY: the hunk holds MAX_SFX records, all valid when zeroed. The
    // matching initialized hash arrays remain owned by HASH_SFX.
    unsafe {
        ptr::write_bytes(effects, 0, MAX_SFX);
        NUM_SFX = 0;
        Hash_Clear(&raw mut HASH_SFX);
    }
}

// The client brackets precaching with these hooks. DMA loads synchronously
// on each S_PrecacheSound, so it has no batch to open or flush.
#[no_mangle]
pub extern "C" fn S_BeginPrecaching() {}
#[no_mangle]
pub extern "C" fn S_EndPrecaching() {}

// Retain only scalars across a leaf query. Listener references cannot escape
// the policy closure, so publishing new vectors never invalidates a borrow.
struct Frame {
    channels: i32,
    view: i32,
}

impl Frame {
    /// # Safety
    /// The engine thread must have an active descriptor and client state.
    unsafe fn current() -> Self {
        // SAFETY: channel count is fixed for the life of the active descriptor.
        let channels = unsafe { (&raw const (*shm).channels).read_volatile() };
        // SAFETY: client state is live and no listener references exist yet.
        let view = unsafe { hw_snd_viewentity() };
        Self { channels, view }
    }

    /// # Safety
    /// Call on the engine thread. `policy` must not mutate the listener or
    /// re-enter the engine while borrowing its vectors.
    unsafe fn with_listener<R>(&self, policy: impl FnOnce(&Listener<'_>) -> R) -> R {
        // SAFETY: the engine thread keeps these vectors immutable for policy.
        let listener = unsafe {
            Listener {
                channels: self.channels,
                view: self.view,
                origin: &*(&raw const listener_origin),
                forward: &*(&raw const listener_forward),
                right: &*(&raw const listener_right),
            }
        };
        policy(&listener)
    }
}

/// # Safety
/// The engine thread must exclusively own the channel array. The returned
/// pointer, if non-null, is borrowed until the next channel operation.
#[no_mangle]
pub unsafe extern "C" fn SND_PickChannel(entity: i32, slot: i32) -> *mut Channel {
    // SAFETY: query client state before borrowing the channel array.
    let view = unsafe { hw_snd_viewentity() };
    // SAFETY: selection is synchronous and touches only engine-owned state.
    let (channels, painted) = unsafe { (&mut *(&raw mut snd_channels), paintedtime) };
    hw_snd_pick(channels, painted, view, entity, slot)
}

/// # Safety
/// On the engine thread with active DMA, `channel` must be exclusively
/// writable for one initialized channel disjoint from the listener.
#[no_mangle]
pub unsafe extern "C" fn SND_Spatialize(channel: *mut Channel) {
    // SAFETY: caller guarantees the active descriptor and client state.
    let frame = unsafe { Frame::current() };
    // SAFETY: the exclusive channel and shared vectors are disjoint; the
    // spatializer neither retains them nor calls back into the engine.
    unsafe { frame.with_listener(|listener| hw_snd_spatialize(&mut *channel, listener)) };
}

/// # Safety
/// Run on the engine thread. Even for initially silent channels, `origin`
/// must be readable outside channel storage and `sfx` a live effect or null.
/// The active driver and effect must survive loading and subsequent playback.
#[no_mangle]
pub unsafe extern "C-unwind" fn S_StartSound(
    entity: i32,
    slot: i32,
    sfx: *mut Sfx,
    origin: *const Vector,
    volume: f32,
    attenuation: f32,
) {
    // SAFETY: only the engine thread changes playback and mute state.
    if unsafe { sound_started == 0 || sfx.is_null() || NOSOUND.integer != 0 || snd_mute_starts != 0 } {
        return;
    }
    // SAFETY: playback is active and client state is live.
    let frame = unsafe { Frame::current() };
    // SAFETY: policy borrows the exclusive array and disjoint input vectors
    // only while picking and spatializing the requested channel.
    let target = unsafe {
        frame.with_listener(|listener| {
            hw_snd_start(
                &mut *(&raw mut snd_channels),
                listener,
                paintedtime,
                entity,
                slot,
                &*origin,
                volume,
                attenuation,
            )
        })
    };
    if target.is_null() {
        return;
    }
    // SAFETY: a non-null selection points into this exact static array.
    // Retain only the index across loading, which may reborrow the array.
    let base = (&raw mut snd_channels).cast::<Channel>();
    let index = unsafe { target.offset_from(base) } as usize;
    // SAFETY: the caller supplies a live effect; no channel borrow remains.
    let cache = unsafe { S_LoadSound(sfx) };
    if !cache.is_null() {
        // SAFETY: a successful load supplies the cache header until the next
        // engine call. Reacquire the same slot and current clock after loading.
        unsafe {
            let channels = &raw mut snd_channels;
            hw_snd_loaded(
                channels,
                channels.cast::<Channel>().add(index),
                sfx,
                (*cache).length,
                paintedtime,
                (&raw const (*shm).speed).read_volatile(),
            );
        }
    }
}

/// # Safety
/// The engine thread must have exclusive access to the channel array.
#[no_mangle]
pub unsafe extern "C" fn S_StopSound(entity: i32, slot: i32) {
    // SAFETY: the exclusive borrow lasts only through synchronous policy.
    let channels = unsafe { &mut *(&raw mut snd_channels) };
    hw_snd_stop(channels, entity, slot);
}

/// # Safety
/// The engine thread exclusively owns the channels. `origin` must point to
/// a readable vector disjoint from that array.
#[no_mangle]
pub unsafe extern "C" fn S_UpdateSoundPos(entity: i32, slot: i32, origin: *const Vector) {
    // SAFETY: the caller provides disjoint storage for the two policy inputs.
    let (channels, origin) = unsafe { (&mut *(&raw mut snd_channels), &*origin) };
    hw_snd_position(channels, entity, slot, origin);
}

/// # Safety
/// Run on the engine thread with exclusive channels and a lockable driver
/// if playback is active and a clear is requested.
#[no_mangle]
pub unsafe extern "C" fn S_StopAllSounds(clear: i32) {
    // SAFETY: only this thread starts or stops playback.
    if unsafe { sound_started == 0 } {
        return;
    }
    // SAFETY: both arrays are distinct and exclusively borrowed for reset.
    unsafe {
        total_channels = hw_snd_reset(&mut *(&raw mut snd_channels), &mut *(&raw mut STATIC_CACHE));
    }
    if clear != 0 {
        // SAFETY: all channel references ended before the driver callbacks.
        unsafe { S_ClearBuffer() };
    }
}

/// # Safety
/// Dispatched on the engine thread outside channel borrows.
unsafe extern "C" fn stop_all() {
    // SAFETY: the command dispatcher grants exclusive playback access.
    unsafe { S_StopAllSounds(1) };
}

// A successful lock must always be submitted, even with a lost buffer or
// when a C-unwind paint callback exits early. No descriptor borrow is held.
struct DriverLock {
    submit: unsafe extern "C" fn(),
}

impl DriverLock {
    /// # Safety
    /// The active driver must implement the lock/submit pair and remain
    /// installed on this thread until the guard is dropped.
    unsafe fn acquire() -> Self {
        // SAFETY: the active driver supplies both callbacks for its lifetime.
        let (lock, submit) = unsafe {
            ((*qsnd_driver).lock.unwrap(), (*qsnd_driver).submit.unwrap())
        };
        // SAFETY: this thread owns playback, including nested clock resets.
        unsafe { lock() };
        Self { submit }
    }
}

impl Drop for DriverLock {
    fn drop(&mut self) {
        // SAFETY: acquire paired this callback with one outstanding lock.
        unsafe { (self.submit)() };
    }
}

/// # Safety
/// Run on the engine thread with a stable active driver. While locked, its
/// non-null buffer must be writable for `samples * (samplebits / 8)` bytes.
#[no_mangle]
pub unsafe extern "C" fn S_ClearBuffer() {
    // SAFETY: the engine thread serializes driver installation and removal.
    if unsafe { sound_started == 0 || shm.is_null() } {
        return;
    }
    // SAFETY: zero magnitudes and duration stop engine-thread rumble.
    unsafe { IN_GPRumble(0.0, 0.0, 0) };
    // SAFETY: the active driver remains installed through submission.
    let _lock = unsafe { DriverLock::acquire() };
    // SAFETY: the lock protects the device buffer, and the engine thread
    // exclusively owns the raw cursor. Clear tolerates a lost buffer.
    unsafe { hw_snd_clear(shm, &mut *(&raw mut s_rawend)) };
}

/// # Safety
/// On the engine thread with active DMA, a non-null `sfx` must be a live
/// effect through playback and `origin` readable outside channel storage.
#[no_mangle]
pub unsafe extern "C-unwind" fn S_StaticSound(
    sfx: *mut Sfx,
    origin: *const Vector,
    volume: f32,
    attenuation: f32,
) {
    if sfx.is_null() {
        return;
    }
    // SAFETY: reservation mutates disjoint engine-owned state and completes
    // before loading. A failed load still consumes the reserved slot.
    let index = unsafe {
        hw_snd_reserve(&mut *(&raw mut STATIC_CACHE), &mut *(&raw mut total_channels))
    };
    if index < 0 {
        // SAFETY: literal diagnostic without conversions.
        unsafe { print!(c"S_StaticSound: MAX_CHANNELS reached\n") };
        return;
    }
    // SAFETY: the effect is live and no channel or cache references remain.
    let cache = unsafe { S_LoadSound(sfx) };
    if cache.is_null() {
        return;
    }
    // SAFETY: read the resident header before another callback can evict it.
    let (length, loopstart) = unsafe { ((*cache).length, (*cache).loopstart) };
    // SAFETY: the active client retains the driver through loading.
    let frame = unsafe { Frame::current() };
    // SAFETY: reserve supplied an in-range slot; the input and listener
    // vectors are disjoint from the slot. Policy performs no engine calls.
    let looped = unsafe {
        frame.with_listener(|listener| {
            hw_snd_static(
                &mut snd_channels[index as usize],
                listener,
                sfx,
                length,
                loopstart,
                paintedtime,
                &*origin,
                volume,
                attenuation,
            )
        })
    };
    if looped == 0 {
        // SAFETY: the first field of the live effect is its terminated name.
        unsafe { print!(c"Sound %s not looped\n", sfx.cast::<c_char>()) };
    }
}

/// # Safety
/// The engine thread owns the raw ring and a live positive-rate descriptor.
/// `rate` must be positive. For supported PCM formats, `data` must cover
/// `samples` interleaved frames of `channels * width` bytes, outside the ring.
#[no_mangle]
pub unsafe extern "C" fn S_RawSamples(
    samples: i32,
    rate: i32,
    width: i32,
    channels: i32,
    data: *const u8,
    volume: f32,
) {
    static mut WARNED: bool = false;
    // SAFETY: only the engine thread writes either output; the caller
    // supplies the disjoint frame span and the live device fixes the speed.
    let supported = unsafe {
        hw_snd_raw(
            &mut *(&raw mut s_rawsamples),
            &mut *(&raw mut s_rawend),
            paintedtime,
            (&raw const (*shm).speed).read_volatile(),
            samples,
            rate,
            width,
            channels,
            data,
            volume,
        )
    };
    // SAFETY: the warning flag is accessed only on the engine thread.
    if supported == 0 && !unsafe { WARNED } {
        // SAFETY: latch before printing; both conversions consume i32 values.
        unsafe {
            WARNED = true;
            print!(
                c"S_RawSamples: %d channel %d-bit stream not supported, playing silence\n",
                channels,
                width * 8
            );
        }
    }
}

/// # Safety
/// Run on the engine thread with four readable vectors. The active driver
/// must survive the frame, and a returned leaf's levels must cover AMBIENTS
/// bytes until the next engine call. No other channel borrows may be live.
#[no_mangle]
pub unsafe extern "C-unwind" fn S_Update(
    origin: *const Vector,
    forward: *const Vector,
    right: *const Vector,
    up: *const Vector,
) {
    // SAFETY: engine-thread playback state is stable until the next callback.
    if unsafe { sound_started == 0 || BLOCKED > 0 } {
        return;
    }
    // SAFETY: the active descriptor and client are live.
    let frame = unsafe { Frame::current() };
    // SAFETY: compare only shared vectors before publishing any changes.
    // The private static gain cache is exclusively borrowed for this call.
    let reuse = unsafe {
        frame.with_listener(|listener| {
            hw_snd_listener(&mut *(&raw mut STATIC_CACHE), listener, &*origin, &*forward, &*right)
        })
    };
    // SAFETY: all previous vector borrows ended; copy the caller's vectors
    // in engine order before giving the BSP query its origin pointer.
    unsafe {
        listener_origin = *origin;
        listener_forward = *forward;
        listener_right = *right;
        listener_up = *up;
    }
    let mut levels = null();
    let mut contents = 0;
    // SAFETY: the query receives a full vector and two writable out slots.
    let found = unsafe {
        hw_snd_ambient_leaf(
            (&raw mut listener_origin).cast(),
            (ambient_level.value != 0.0) as i32,
            &mut levels,
            &mut contents,
        )
    };
    if found != 0 {
        // SAFETY: levels is null or a live leaf array. No callback can
        // invalidate it during this exclusive channel update.
        let intensity = unsafe {
            hw_snd_ambient(
                &mut *(&raw mut snd_channels),
                &*(&raw const ambient_sfx),
                levels.cast::<[u8; AMBIENTS]>().as_ref(),
                contents,
                ambient_level.value,
                host_frametime,
                ambient_fade.value,
            )
        };
        if !levels.is_null() {
            // SAFETY: the mixer is initialized and no leaf or channel is borrowed.
            unsafe { S_SetUnderwaterIntensity(intensity) };
        }
    }
    // SAFETY: reacquire the current vectors after the query and mixer call.
    // The channel array and gain cache are exclusive, disjoint engine storage.
    let (audible, show) = unsafe {
        let show = snd_show.integer;
        let audible = frame.with_listener(|listener| {
            hw_snd_update(
                &mut *(&raw mut snd_channels),
                total_channels,
                listener,
                &mut *(&raw mut STATIC_CACHE),
                reuse,
                show,
            )
        });
        (audible, show)
    };
    if show != 0 {
        // SAFETY: %i consumes the integer count.
        unsafe { print!(c"----(%i)----\n", audible) };
    }
    // SAFETY: no channel references survive into painting.
    unsafe { update_dma() };
}

/// # Safety
/// The engine thread must be free to lock and paint the active driver.
#[no_mangle]
pub unsafe extern "C-unwind" fn S_ExtraUpdate() {
    // SAFETY: only the engine thread changes the registered extra-update flag.
    if unsafe { NO_EXTRA_UPDATE.integer == 0 } {
        // SAFETY: caller grants exclusive playback for this extra paint.
        unsafe { update_dma() };
    }
}

/// # Safety
/// The engine thread may exclusively paint the active driver. Its format,
/// descriptor and lock/submit callbacks remain valid through the update.
unsafe fn update_dma() {
    // SAFETY: engine thread owns both the status and nested block count.
    if unsafe { sound_started == 0 || BLOCKED > 0 } {
        return;
    }
    // SAFETY: the driver remains installed until the guard submits.
    let _lock = unsafe { DriverLock::acquire() };
    // SAFETY: the descriptor is live under lock even if its buffer was lost.
    if unsafe { (&raw const (*shm).buffer).read_volatile().is_null() } {
        return;
    }
    // SAFETY: position is a registered callback invoked under the buffer lock.
    let position = unsafe { (*qsnd_driver).position.unwrap()() };
    let mut end = 0;
    // SAFETY: the locked descriptor supplies stable format fields. Clock,
    // soundtime and paintedtime are distinct engine-thread state.
    let reset = unsafe {
        hw_snd_schedule(
            &mut *(&raw mut CLOCK),
            (&raw const (*shm).samples).read_volatile(),
            (&raw const (*shm).channels).read_volatile(),
            (&raw const (*shm).speed).read_volatile(),
            position,
            _snd_mixahead.value,
            &mut *(&raw mut soundtime),
            &mut *(&raw mut paintedtime),
            &mut end,
        )
    };
    if reset != 0 {
        // SAFETY: clock borrows have ended. The driver supports nested clear.
        unsafe { S_StopAllSounds(1) };
    }
    // SAFETY: the lock protects the ring through the scheduled end frame.
    unsafe { S_PaintChannels(end) };
}

/// # Safety
/// Run on the engine thread with a lockable, blockable active driver.
#[no_mangle]
pub unsafe extern "C" fn S_BlockSound() {
    // SAFETY: only the engine thread changes the running state and block depth.
    if unsafe { sound_started != 0 && hw_snd_block(&mut *(&raw mut BLOCKED), 1) != 0 } {
        // SAFETY: clear before blocking, after releasing the depth borrow.
        unsafe { S_ClearBuffer() };
        // SAFETY: only call the registered blocker for a still-live device.
        if unsafe { !shm.is_null() } {
            // SAFETY: this is the outermost block and the clear lock was submitted.
            unsafe { (*qsnd_driver).block.unwrap()() };
        }
    }
}

/// # Safety
/// Run on the engine thread with a lockable active driver supporting unblock.
#[no_mangle]
pub unsafe extern "C" fn S_UnblockSound() {
    // SAFETY: only the engine thread changes the running state and block depth.
    if unsafe { sound_started != 0 && hw_snd_block(&mut *(&raw mut BLOCKED), 0) != 0 } {
        // SAFETY: final unblock resumes the registered driver before clearing.
        unsafe {
            (*qsnd_driver).unblock.unwrap()();
            S_ClearBuffer();
        }
    }
}

use super::music::midi::midi_gain;

/// # Safety
/// The engine thread supplies distinct, registered level and saved cvars
/// whose records and names survive nested setter callbacks.
unsafe fn mute_level(level: *mut CvarC, saved: *mut CvarC, restore: bool) {
    // +mute can run while early config values are locked against default.cfg.
    // SAFETY: registration guarantees a stable name and initialized flags.
    let (locked, name) = unsafe { ((*level).flags & LOCKED != 0, (*level).name) };
    if locked {
        // SAFETY: the name denotes the registered level.
        unsafe { Cvar_UnlockVar(name) };
    }
    let (dest, src) = if restore {
        (level, saved)
    } else {
        (saved, level)
    };
    // SAFETY: read the source value by copy, keeping neither cvar borrowed
    // across setters. The destination must be updated before zeroing source.
    unsafe {
        Cvar_SetValueQuick(dest, (*src).value);
        Cvar_SetQuick(src, c"0".as_ptr());
    }
    if locked {
        // SAFETY: restore the original lock on the same registered name.
        unsafe { Cvar_LockVar(name) };
    }
}

/// # Safety
/// Run on the engine thread after all volume and mute cvars are registered.
#[no_mangle]
pub unsafe extern "C" fn S_ToggleMute() {
    // SAFETY: the engine thread owns all six volume cvars. Read effective
    // MIDI gain only when the other two sources are already silent.
    let (restore, silent) = unsafe {
        let restore =
            sfx_mutedvol.value != 0.0 || bgm_mutedvol.value != 0.0 || midi_mutedvol.value != 0.0;
        (restore, !restore && sfxvolume.value == 0.0 && bgmvolume.value == 0.0 && midi_gain() == 0.0)
    };
    if silent {
        return;
    }
    // SAFETY: each pair is distinct, registered and live across callbacks.
    unsafe {
        mute_level(&raw mut sfxvolume, &raw mut sfx_mutedvol, restore);
        mute_level(&raw mut bgmvolume, &raw mut bgm_mutedvol, restore);
    }
    // SAFETY: reread after changing BGM. Linked MIDI keeps its -1 sentinel.
    let midi = unsafe { if restore { midi_mutedvol.value } else { midi_volume.value } };
    if midi > 0.0 {
        // SAFETY: the explicit MIDI level and its backup are separate cvars.
        unsafe { mute_level(&raw mut midi_volume, &raw mut midi_mutedvol, restore) };
    }
    let message = if restore { c"Unmuted" } else { c"Muted" };
    // SAFETY: %s receives a static terminated message.
    unsafe { print!(c"%s\n", message.as_ptr()) };
}

/// # Safety
/// The engine thread must own all three registered volume cvars.
unsafe fn adjust_volume(up: bool) {
    for var in [&raw mut sfxvolume, &raw mut bgmvolume, &raw mut midi_volume] {
        // SAFETY: read each live cvar after the previous setter completes.
        let value = unsafe { (*var).value };
        if let Some(next) = control::step(value, up, var == &raw mut midi_volume) {
            // SAFETY: the registered cvar is no longer borrowed.
            unsafe { Cvar_SetValueQuick(var, next) };
        }
    }
    // SAFETY: %f requires the current value promoted to double.
    unsafe { print!(c"Volume is %3.1f\n", sfxvolume.value as f64) };
}

/// # Safety
/// Dispatched on the engine thread after volume registration.
unsafe extern "C" fn volume_down() {
    // SAFETY: command dispatch grants access to the volume cvars.
    unsafe { adjust_volume(false) };
}

/// # Safety
/// Dispatched on the engine thread after volume registration.
unsafe extern "C" fn volume_up() {
    // SAFETY: command dispatch grants access to the volume cvars.
    unsafe { adjust_volume(true) };
}

/// # Safety
/// Run under engine-thread command dispatch. `hash` points to the command's
/// writable, persistent entity counter, not borrowed across playback.
unsafe fn play_args(hash: *mut i32, with_volume: bool) {
    let mut name = [0; 256];
    let mut i = 1;
    // SAFETY: command dispatch provides the current argument count.
    while i < unsafe { Cmd_Argc() } {
        // SAFETY: this in-range argument is terminated until another command
        // runs. Copy the bounded name before entering the sound loader.
        let arg = unsafe { CStr::from_ptr(Cmd_Argv(i)) };
        control::play_name(arg, &mut name);
        // SAFETY: play_name terminated the local byte array.
        let sfx = unsafe { S_PrecacheSound(name.as_ptr().cast()) };
        let volume = if with_volume {
            // SAFETY: Cmd_Argv returns a terminated empty string for a missing value.
            unsafe { atof(Cmd_Argv(i + 1)) as f32 }
        } else {
            1.0
        };
        // SAFETY: advance the command-owned counter before a nested load.
        let entity = unsafe {
            let current = *hash;
            *hash = current.wrapping_add(1);
            current
        };
        // SAFETY: precache returns null or a live effect, and the listener
        // vector is readable and independent of channel storage.
        unsafe { S_StartSound(entity, 0, sfx, &raw const listener_origin, volume, 1.0) };
        i += if with_volume { 2 } else { 1 };
    }
}

/// # Safety
/// Called under engine-thread command dispatch.
unsafe extern "C" fn play() {
    static mut HASH: i32 = 345;
    // SAFETY: this command owns its persistent counter.
    unsafe { play_args(&raw mut HASH, false) };
}

/// # Safety
/// Called under engine-thread command dispatch.
unsafe extern "C" fn play_vol() {
    static mut HASH: i32 = 543;
    // SAFETY: this command owns its separate persistent counter.
    unsafe { play_args(&raw mut HASH, true) };
}

/// # Safety
/// Called on the engine thread with the hunk effect table live throughout
/// the command. Individual cache payloads may be evicted during printing.
unsafe extern "C" fn sound_list() {
    let mut total = 0;
    // SAFETY: only the engine thread publishes effect entries.
    let (effects, count) = unsafe { (KNOWN_SFX, NUM_SFX) };
    for i in 0..count {
        let effect = effects.wrapping_add(i);
        // SAFETY: each published entry embeds a live cache user.
        let cache = unsafe { Cache_Check(&raw mut (*effect).cache) }.cast::<Cache>();
        if cache.is_null() {
            continue;
        }
        // SAFETY: Cache_Check returned a resident header. Snapshot metadata
        // now; even the first print can re-enter and evict the payload.
        let (length, width, stereo, loopstart) = unsafe {
            ((*cache).length, (*cache).width, (*cache).stereo, (*cache).loopstart)
        };
        let size = length * width * (stereo + 1);
        total += size;
        // SAFETY: both numeric conversions take i32 and the hunk entry's
        // first field is its terminated name, independent of cache residency.
        unsafe {
            if loopstart >= 0 {
                print!(c"L");
            } else {
                print!(c" ");
            }
            print!(c"(%2db) %6i : %s\n", width * 8, size, effect.cast::<c_char>());
        }
    }
    // SAFETY: the total matches the integer conversion.
    unsafe { print!(c"Total resident: %i\n", total) };
}

/// # Safety
/// The engine thread supplies a terminated name outside unused effect storage
/// that remains valid during precaching, including any error diagnostic.
#[no_mangle]
pub unsafe extern "C-unwind" fn S_LocalSound(name: Text) {
    // SAFETY: both flags are maintained on the engine thread.
    if unsafe { NOSOUND.integer != 0 || sound_started == 0 } {
        return;
    }
    // SAFETY: the caller supplies a live name to the initialized client.
    let sfx = unsafe { S_PrecacheSound(name) };
    if sfx.is_null() {
        // SAFETY: name remains valid for %s on this error path.
        unsafe { print!(c"S_LocalSound: can't cache %s\n", name) };
        return;
    }
    // SAFETY: the client is active, the precached handle is live and the
    // engine's zero vector is readable outside the channel array.
    unsafe {
        S_StartSound(hw_snd_viewentity(), -1, sfx, &raw const vec3_origin, 1.0, 1.0);
    }
}
