// SPDX-License-Identifier: GPL-2.0-or-later
// Client sound control from engine/h2shared/snd_dma.c.
// Copyright (C) 1996-2001 Id Software, Inc.
// Copyright (C) 2010-2011 O. Sezer <sezero@users.sourceforge.net>
// Copyright (C) 2026 Hexenwail contributors.
//
// Main-thread state. The driver publishes sn through shm and owns its buffer.
// Keep references to channels and the listener local to policy calls: loading
// a sound, changing a cvar or painting can re-enter the engine.

use super::*;
use crate::{
    cvar::CvarC,
    hashindex::HashIndexC,
    snd_mix::Cache,
    zone::{CacheUserC, QuakeParmsC},
};
use core::{
    ffi::{c_void, CStr},
    mem::{size_of, zeroed},
    ptr::{null, null_mut},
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
    fn q_strlcpy(dest: *mut c_char, src: Text, size: usize) -> usize;
    fn q_strlcat(dest: *mut c_char, src: Text, size: usize) -> usize;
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
pub(crate) const PRINT_DEVEL: u32 = 2;
pub(crate) const PRINT_INFO_SND: u32 = (REPORT_SND as u32) << 8 | 4 | 8;
pub(crate) const PRINT_DIAG_SND: u32 = PRINT_INFO_SND | PRINT_DEVEL;

macro_rules! print {
    ($fmt:literal $(, $arg:expr)* $(,)?) => { CON_Printf(0, $fmt.as_ptr(), $($arg),*) };
}

#[no_mangle]
pub static mut qsnd_driver: *mut Driver = null_mut();
#[no_mangle]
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
pub static mut s_rawsamples: [SamplePair; MAX_RAW_SAMPLES] = unsafe { zeroed() };

static mut BLOCKED: i32 = 0;
static mut STATIC_CACHE: StaticCache = unsafe { zeroed() };
static mut CLOCK: Clock = unsafe { zeroed() };

const MAX_SFX: usize = 4096;
static mut KNOWN_SFX: *mut Effect = null_mut();
static mut NUM_SFX: usize = 0;
static mut HASH_SFX: HashIndexC = unsafe { zeroed() };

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

// Cmd_Exec_f marks a config lacking a version as zero. Only migrate the old
// default once: a subsequent explicit CD ONLY selection must stick.
#[no_mangle]
pub unsafe extern "C" fn S_MusicCfgMigrate_f() {
    if bgm_cfgversion.integer < 1
        && CStr::from_ptr(bgmtype.string)
            .to_bytes()
            .eq_ignore_ascii_case(b"cd")
    {
        Cvar_Set(c"bgmtype".as_ptr(), c"midi".as_ptr());
        if !Cvar_FindVar(c"bgm_extmusic".as_ptr()).is_null() {
            Cvar_Set(c"bgm_extmusic".as_ptr(), c"1".as_ptr());
        }
        print!(c"Music Type: CD ONLY from an older config.cfg is now ALL CODECS (Options > Sound to change it back)\n");
    }
    if bgm_cfgversion.integer != 1 {
        Cvar_SetValue(c"bgm_cfgversion".as_ptr(), 1.0);
    }
}

unsafe extern "C" fn sound_info() {
    if sound_started == 0 || shm.is_null() {
        print!(c"Audio: not running\n");
        return;
    }
    Con_ShowReport(REPORT_SND);
    print!(c"Mixer: %d channels\n", total_channels);
    let dma = shm.read_volatile();
    print!(
        c"DMA buffer: %p, %d samples, position %d, chunk size %d\n",
        dma.buffer, dma.samples, dma.samplepos, dma.submission_chunk
    );
}

unsafe extern "C" fn mix_speed_changed(var: *mut CvarC) {
    if hw_snd_rate((*var).string) == 0 {
        print!(
            c"snd_mixspeed must be 8000..192000 Hz, using %s\n",
            (*var).default_string
        );
        Cvar_SetQuick(var, (*var).default_string);
    } else if snd_initialized != 0 {
        print!(
            c"Restart the game to apply snd_mixspeed %d Hz\n",
            (*var).integer
        );
    }
}

unsafe extern "C" fn volume_changed(var: *mut CvarC) {
    let midi = var == &raw mut midi_volume;
    let max = if midi { 100.0 } else { 1.0 };
    if !((*var).value >= 0.0) {
        Cvar_SetQuick(var, if midi { c"-1" } else { c"0" }.as_ptr());
    } else if (*var).value > max {
        Cvar_SetValueQuick(var, max);
    } else if var == &raw mut sfxvolume && snd_initialized != 0 {
        SND_InitScaletable();
    }
}

unsafe extern "C" fn resample_changed(var: *mut CvarC) {
    let quality = var == &raw mut snd_filterquality;
    if quality && !(1..=5).contains(&(*var).integer) {
        print!(c"snd_filterquality must be between 1 and 5\n");
        Cvar_SetQuick(var, (*var).default_string);
        return;
    }
    if snd_initialized == 0 || (quality && snd_resample.integer == 0) {
        return;
    }
    // Resampling happens at load time. Drop resident effects for the next play.
    S_StopAllSounds(1);
    for i in 0..NUM_SFX {
        let cache = &raw mut (*KNOWN_SFX.add(i)).cache;
        if !Cache_Check(cache).is_null() {
            Cache_Free(cache);
        }
    }
}

unsafe fn switch(name: &CStr) -> Text {
    let arg = COM_CheckParm(name.as_ptr());
    if arg != 0 && arg < (*host_parms).argc - 1 {
        *(*host_parms).argv.add((arg + 1) as usize)
    } else {
        null()
    }
}

#[no_mangle]
pub unsafe extern "C" fn S_ProcessCmdline() {
    let mut opts = Options {
        rate: snd_mixspeed.integer,
        bits: desired_bits,
        channels: desired_channels,
        requested: 0,
    };
    let warnings = hw_snd_options(
        &mut opts,
        tryrates.as_ptr(),
        MAX_TRYRATES,
        switch(c"-sndspeed"),
        switch(c"-mixspeed"),
        switch(c"-sndbits"),
        switch(c"-sndchannels"),
        COM_CheckParm(c"-sndmono".as_ptr()),
    );
    if warnings & 1 != 0 {
        print!(
            c"Unsupported -sndspeed, using %d Hz\n",
            snd_mixspeed.integer
        );
    }
    if warnings & 2 != 0 {
        print!(c"-mixspeed must be 8000..192000 Hz, using %d\n", opts.rate);
    }
    if warnings & 4 != 0 {
        print!(
            c"-sndchannels %d not supported (2, 4, 6 or 8), using %d\n",
            opts.requested, desired_channels
        );
    }
    desired_speed = opts.rate;
    desired_bits = opts.bits;
    desired_channels = opts.channels;
}

// Con_Count from printsys.h, with caller-owned space for one formatted u32.
fn count(mut n: u32, buf: &mut [u8; 16]) -> Text {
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

#[no_mangle]
pub unsafe extern "C" fn S_Startup() {
    if snd_initialized == 0 {
        return;
    }
    S_GetDriverList(&raw mut qsnd_driver);
    qsnd_driver = hw_snd_driver(qsnd_driver, 0);
    let mut driver = qsnd_driver;
    while !driver.is_null() {
        sound_started = (*driver).init.unwrap()(&raw mut sn);
        if sound_started != 0 {
            break;
        }
        let next = hw_snd_driver(driver, 1);
        if next.is_null() {
            break;
        }
        driver = next;
    }
    if sound_started == 0 {
        if driver.is_null() || (*driver).id != 0 {
            print!(c"Audio: could not start the sound driver\n");
        }
        S_GetNullDriver(&raw mut qsnd_driver);
        return;
    }
    qsnd_driver = driver;
    let mut buf = [0; 16];
    let dma = shm.read_volatile();
    CON_Printf(
        PRINT_INFO_SND,
        c"Audio: %s Hz, %d-bit %s, %s\n".as_ptr(),
        count(dma.speed as u32, &mut buf),
        dma.samplebits,
        SND_ChannelLayoutName(dma.channels),
        (*driver).name,
    );
    let dma = shm.read_volatile();
    CON_Printf(
        PRINT_DIAG_SND,
        c"Audio buffer: %g KiB (%s frames)\n".as_ptr(),
        (dma.samples * (dma.samplebits / 8)) as f64 / 1024.0,
        count((dma.samples / dma.channels) as u32, &mut buf),
    );
}

#[no_mangle]
pub unsafe extern "C-unwind" fn S_Init() {
    if snd_initialized != 0 {
        print!(c"Sound is already initialized\n");
        return;
    }
    S_DriversInit();
    S_GetNullDriver(&raw mut qsnd_driver);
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
    if safemode != 0
        || COM_CheckParm(c"-nosound".as_ptr()) != 0
        || COM_CheckParm(c"-s".as_ptr()) != 0
    {
        return;
    }
    Cmd_AddCommand(c"play".as_ptr(), Some(play));
    Cmd_AddCommand(c"playvol".as_ptr(), Some(play_vol));
    Cmd_AddCommand(c"stopsound".as_ptr(), Some(stop_all));
    Cmd_AddCommand(c"soundlist".as_ptr(), Some(sound_list));
    Cmd_AddCommand(c"mute".as_ptr(), Some(S_ToggleMute));
    Cmd_AddCommand(c"volumeup".as_ptr(), Some(volume_up));
    Cmd_AddCommand(c"volumedown".as_ptr(), Some(volume_down));
    if (*host_parms).memsize < 0x800000 {
        Cvar_SetQuick(&raw mut loadas8bit, c"1".as_ptr());
        CON_Printf(
            PRINT_DIAG_SND,
            c"Audio: loading sound effects as 8-bit samples\n".as_ptr(),
        );
    }

    let vars = [
        c"bgmvolume".as_ptr(),
        c"midi_volume".as_ptr(),
        c"snd_mixspeed".as_ptr(),
        c"volume".as_ptr(),
    ];
    CFG_ReadCvars(vars.as_ptr(), vars.len() as i32);
    CFG_ReadCvarOverrides(vars.as_ptr(), vars.len() as i32);
    // CFG_ReadCvarOverrides skips values beginning with a switch prefix.
    let midi = switch(c"+midi_volume");
    if !midi.is_null() && CStr::from_ptr(midi) == c"-1" {
        Cvar_SetQuick(&raw mut midi_volume, c"-1".as_ptr());
    }
    // Only the device rate is fixed at startup, not the volume controls.
    Cvar_LockVar(c"snd_mixspeed".as_ptr());
    SND_InitScaletable();
    KNOWN_SFX = Hunk_AllocName((MAX_SFX * size_of::<Effect>()) as i32, c"sfx_t".as_ptr()).cast();
    NUM_SFX = 0;
    Hash_Allocate(&raw mut HASH_SFX, MAX_SFX as i32);
    snd_initialized = 1;
    S_ProcessCmdline();
    S_Startup();
    if sound_started == 0 {
        return;
    }
    ambient_sfx[0] = S_PrecacheSound(c"ambience/water1.wav".as_ptr());
    ambient_sfx[1] = S_PrecacheSound(c"ambience/wind2.wav".as_ptr());
    S_CodecInit();
    S_StopAllSounds(1);
}

#[no_mangle]
pub unsafe extern "C" fn S_Shutdown() {
    if sound_started == 0 {
        return;
    }
    sound_started = 0;
    BLOCKED = 0;
    S_CodecShutdown();
    (*qsnd_driver).shutdown.unwrap()();
    shm = null_mut();
}

unsafe fn find_name(name: Text) -> *mut Effect {
    static mut WARNED: bool = false;
    if name.is_null() {
        Sys_Error(c"S_FindName: NULL".as_ptr());
    }
    let bytes = CStr::from_ptr(name).to_bytes();
    if bytes.len() >= 64 {
        Sys_Error(c"Sound name too long: %s".as_ptr(), name);
    }
    // Case-sensitive Hash_GenerateKeyString. Preserve the target's char sign.
    let mut key = 0;
    for (i, &byte) in bytes.iter().enumerate() {
        key += byte as c_char as i32 * (119 + i as i32);
    }
    key &= HASH_SFX.hash_mask;
    let mut index = *HASH_SFX.hash.add(key as usize);
    while index != -1 {
        let effect = KNOWN_SFX.add(index as usize);
        if CStr::from_ptr((&raw const (*effect).name).cast()).to_bytes() == bytes {
            return effect;
        }
        index = *HASH_SFX.index_chain.add(index as usize);
    }
    if NUM_SFX == MAX_SFX {
        if !WARNED {
            WARNED = true;
            print!(c"WARNING: out of sfx_t (%d sounds), dropping \"%s\" and any further new sounds this session\n",
                MAX_SFX as i32, name);
        }
        return null_mut();
    }
    Hash_Add(&raw mut HASH_SFX, key, NUM_SFX as i32);
    let effect = KNOWN_SFX.add(NUM_SFX);
    ptr::copy_nonoverlapping(name, (&raw mut (*effect).name).cast(), bytes.len() + 1);
    NUM_SFX += 1;
    effect
}

#[no_mangle]
pub unsafe extern "C" fn S_TouchSound(name: Text) {
    if sound_started == 0 {
        return;
    }
    let effect = find_name(name);
    if !effect.is_null() {
        Cache_Check(&raw mut (*effect).cache);
    }
}

#[no_mangle]
pub unsafe extern "C-unwind" fn S_PrecacheSound(name: Text) -> *mut Sfx {
    if sound_started == 0 || NOSOUND.integer != 0 {
        return null_mut();
    }
    let sfx = find_name(name).cast::<Sfx>();
    if !sfx.is_null() && precache.integer != 0 {
        S_LoadSound(sfx);
    }
    sfx
}

#[no_mangle]
pub unsafe extern "C" fn S_ClearPrecache() {
    if KNOWN_SFX.is_null() {
        return;
    }
    // Channels point into the table and cached samples point back at their
    // cache users. Break both links before reusing names on the next map.
    S_StopAllSounds(1);
    for i in 0..NUM_SFX {
        let cache = &raw mut (*KNOWN_SFX.add(i)).cache;
        if !(*cache).data.is_null() {
            Cache_Free(cache);
        }
    }
    ptr::write_bytes(KNOWN_SFX, 0, MAX_SFX);
    NUM_SFX = 0;
    Hash_Clear(&raw mut HASH_SFX);
}

// The client brackets precaching with these hooks. DMA loads synchronously
// on each S_PrecacheSound, so it has no batch to open or flush.
#[no_mangle]
pub extern "C" fn S_BeginPrecaching() {}
#[no_mangle]
pub extern "C" fn S_EndPrecaching() {}

unsafe fn listener<'a>(channels: i32, view: i32) -> Listener<'a> {
    Listener {
        channels,
        view,
        origin: &*(&raw const listener_origin),
        forward: &*(&raw const listener_forward),
        right: &*(&raw const listener_right),
    }
}

unsafe fn current_listener<'a>() -> Listener<'a> {
    listener(
        (&raw const (*shm).channels).read_volatile(),
        hw_snd_viewentity(),
    )
}

#[no_mangle]
pub unsafe extern "C" fn SND_PickChannel(entity: i32, slot: i32) -> *mut Channel {
    let view = hw_snd_viewentity();
    hw_snd_pick(
        &mut *(&raw mut snd_channels),
        paintedtime,
        view,
        entity,
        slot,
    )
}

#[no_mangle]
pub unsafe extern "C" fn SND_Spatialize(channel: *mut Channel) {
    let listener = current_listener();
    hw_snd_spatialize(&mut *channel, &listener);
}

#[no_mangle]
pub unsafe extern "C-unwind" fn S_StartSound(
    entity: i32,
    slot: i32,
    sfx: *mut Sfx,
    origin: *const Vector,
    volume: f32,
    attenuation: f32,
) {
    if sound_started == 0 || sfx.is_null() || NOSOUND.integer != 0 || snd_mute_starts != 0 {
        return;
    }
    let listener = current_listener();
    let target = hw_snd_start(
        &mut *(&raw mut snd_channels),
        &listener,
        paintedtime,
        entity,
        slot,
        &*origin,
        volume,
        attenuation,
    );
    if target.is_null() {
        return;
    }
    let cache = S_LoadSound(sfx);
    if !cache.is_null() {
        hw_snd_loaded(
            &raw mut snd_channels,
            target,
            sfx,
            (*cache).length,
            paintedtime,
            (&raw const (*shm).speed).read_volatile(),
        );
    }
}

#[no_mangle]
pub unsafe extern "C" fn S_StopSound(entity: i32, slot: i32) {
    hw_snd_stop(&mut *(&raw mut snd_channels), entity, slot);
}

#[no_mangle]
pub unsafe extern "C" fn S_UpdateSoundPos(entity: i32, slot: i32, origin: *const Vector) {
    hw_snd_position(&mut *(&raw mut snd_channels), entity, slot, &*origin);
}

#[no_mangle]
pub unsafe extern "C" fn S_StopAllSounds(clear: i32) {
    if sound_started == 0 {
        return;
    }
    total_channels = hw_snd_reset(&mut *(&raw mut snd_channels), &mut *(&raw mut STATIC_CACHE));
    if clear != 0 {
        S_ClearBuffer();
    }
}

unsafe extern "C" fn stop_all() {
    S_StopAllSounds(1);
}

#[no_mangle]
pub unsafe extern "C" fn S_ClearBuffer() {
    if sound_started == 0 || shm.is_null() {
        return;
    }
    IN_GPRumble(0.0, 0.0, 0);
    (*qsnd_driver).lock.unwrap()();
    hw_snd_clear(shm, &mut *(&raw mut s_rawend));
    (*qsnd_driver).submit.unwrap()();
}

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
    let index = hw_snd_reserve(
        &mut *(&raw mut STATIC_CACHE),
        &mut *(&raw mut total_channels),
    );
    if index < 0 {
        print!(c"S_StaticSound: MAX_CHANNELS reached\n");
        return;
    }
    let cache = S_LoadSound(sfx);
    if cache.is_null() {
        return;
    }
    let listener = current_listener();
    if hw_snd_static(
        &mut snd_channels[index as usize],
        &listener,
        sfx,
        (*cache).length,
        (*cache).loopstart,
        paintedtime,
        &*origin,
        volume,
        attenuation,
    ) == 0
    {
        print!(c"Sound %s not looped\n", sfx.cast::<c_char>());
    }
}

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
    let speed = (&raw const (*shm).speed).read_volatile();
    if hw_snd_raw(
        &mut *(&raw mut s_rawsamples),
        &mut *(&raw mut s_rawend),
        paintedtime,
        speed,
        samples,
        rate,
        width,
        channels,
        data,
        volume,
    ) == 0
        && !WARNED
    {
        WARNED = true;
        print!(
            c"S_RawSamples: %d channel %d-bit stream not supported, playing silence\n",
            channels,
            width * 8
        );
    }
}

#[no_mangle]
pub unsafe extern "C-unwind" fn S_Update(
    origin: *const Vector,
    forward: *const Vector,
    right: *const Vector,
    up: *const Vector,
) {
    if sound_started == 0 || BLOCKED > 0 {
        return;
    }
    // Compare the old vectors before publishing the new ones. Reborrow only
    // after the leaf query, retaining this frame's channel count and view.
    let channels = (&raw const (*shm).channels).read_volatile();
    let view = hw_snd_viewentity();
    let reuse = hw_snd_listener(
        &mut *(&raw mut STATIC_CACHE),
        &listener(channels, view),
        &*origin,
        &*forward,
        &*right,
    );
    listener_origin = *origin;
    listener_forward = *forward;
    listener_right = *right;
    listener_up = *up;
    let mut levels = null();
    let mut contents = 0;
    if hw_snd_ambient_leaf(
        (&raw mut listener_origin).cast(),
        (ambient_level.value != 0.0) as i32,
        &mut levels,
        &mut contents,
    ) != 0
    {
        let intensity = hw_snd_ambient(
            &mut *(&raw mut snd_channels),
            &*(&raw const ambient_sfx),
            levels.cast::<[u8; AMBIENTS]>().as_ref(),
            contents,
            ambient_level.value,
            host_frametime,
            ambient_fade.value,
        );
        if !levels.is_null() {
            S_SetUnderwaterIntensity(intensity);
        }
    }
    let audible = hw_snd_update(
        &mut *(&raw mut snd_channels),
        total_channels,
        &listener(channels, view),
        &mut *(&raw mut STATIC_CACHE),
        reuse,
        snd_show.integer,
    );
    if snd_show.integer != 0 {
        print!(c"----(%i)----\n", audible);
    }
    update_dma();
}

#[no_mangle]
pub unsafe extern "C-unwind" fn S_ExtraUpdate() {
    if NO_EXTRA_UPDATE.integer == 0 {
        update_dma();
    }
}

unsafe fn update_dma() {
    if sound_started == 0 || BLOCKED > 0 {
        return;
    }
    (*qsnd_driver).lock.unwrap()();
    if !(&raw const (*shm).buffer).read_volatile().is_null() {
        let position = (*qsnd_driver).position.unwrap()();
        let mut end = 0;
        if hw_snd_schedule(
            &mut *(&raw mut CLOCK),
            (&raw const (*shm).samples).read_volatile(),
            (&raw const (*shm).channels).read_volatile(),
            (&raw const (*shm).speed).read_volatile(),
            position,
            _snd_mixahead.value,
            &mut *(&raw mut soundtime),
            &mut *(&raw mut paintedtime),
            &mut end,
        ) != 0
        {
            S_StopAllSounds(1);
        }
        S_PaintChannels(end);
    }
    // A lost device buffer still needs its matching unlock.
    (*qsnd_driver).submit.unwrap()();
}

#[no_mangle]
pub unsafe extern "C" fn S_BlockSound() {
    if sound_started != 0 && hw_snd_block(&mut *(&raw mut BLOCKED), 1) != 0 {
        S_ClearBuffer();
        if !shm.is_null() {
            (*qsnd_driver).block.unwrap()();
        }
    }
}

#[no_mangle]
pub unsafe extern "C" fn S_UnblockSound() {
    if sound_started != 0 && hw_snd_block(&mut *(&raw mut BLOCKED), 0) != 0 {
        (*qsnd_driver).unblock.unwrap()();
        S_ClearBuffer();
    }
}

pub(super) unsafe fn midi_gain() -> f32 {
    let level = if midi_volume.value < 0.0 {
        bgmvolume.value
    } else {
        midi_volume.value / 100.0
    };
    level.clamp(0.0, 1.0)
}

unsafe fn mute_level(level: *mut CvarC, saved: *mut CvarC, restore: bool) {
    // +mute can run while early config values are locked against default.cfg.
    let locked = (*level).flags & LOCKED != 0;
    if locked {
        Cvar_UnlockVar((*level).name);
    }
    let (dest, src) = if restore {
        (level, saved)
    } else {
        (saved, level)
    };
    Cvar_SetValueQuick(dest, (*src).value);
    Cvar_SetQuick(src, c"0".as_ptr());
    if locked {
        Cvar_LockVar((*level).name);
    }
}

#[no_mangle]
pub unsafe extern "C" fn S_ToggleMute() {
    let restore =
        sfx_mutedvol.value != 0.0 || bgm_mutedvol.value != 0.0 || midi_mutedvol.value != 0.0;
    if !restore && sfxvolume.value == 0.0 && bgmvolume.value == 0.0 && midi_gain() == 0.0 {
        return;
    }
    mute_level(&raw mut sfxvolume, &raw mut sfx_mutedvol, restore);
    mute_level(&raw mut bgmvolume, &raw mut bgm_mutedvol, restore);
    // Linked MIDI follows bgmvolume; don't overwrite its -1 sentinel.
    let midi = if restore {
        midi_mutedvol.value
    } else {
        midi_volume.value
    };
    if midi > 0.0 {
        mute_level(&raw mut midi_volume, &raw mut midi_mutedvol, restore);
    }
    print!(
        c"%s\n",
        if restore { c"Unmuted" } else { c"Muted" }.as_ptr()
    );
}

unsafe fn adjust_volume(up: bool) {
    // The console uses double-precision 0.1 steps for the two normalized levels.
    for var in [&raw mut sfxvolume, &raw mut bgmvolume] {
        let value = (*var).value as f64;
        if up && value <= 0.9 {
            Cvar_SetValueQuick(var, (value + 0.1) as f32);
        } else if !up && value >= 0.1 {
            Cvar_SetValueQuick(var, (value - 0.1) as f32);
        }
    }
    let midi = midi_volume.value;
    if up && (0.0..=90.0).contains(&midi) {
        Cvar_SetValueQuick(&raw mut midi_volume, midi + 10.0);
    } else if !up && midi >= 10.0 {
        Cvar_SetValueQuick(&raw mut midi_volume, midi - 10.0);
    }
    print!(c"Volume is %3.1f\n", sfxvolume.value as f64);
}

unsafe extern "C" fn volume_down() {
    adjust_volume(false);
}
unsafe extern "C" fn volume_up() {
    adjust_volume(true);
}

unsafe fn play_args(hash: *mut i32, with_volume: bool) {
    let mut name = [0; 256];
    let mut i = 1;
    while i < Cmd_Argc() {
        let arg = Cmd_Argv(i);
        q_strlcpy(name.as_mut_ptr(), arg, name.len());
        if !CStr::from_ptr(arg).to_bytes().contains(&b'.') {
            q_strlcat(name.as_mut_ptr(), c".wav".as_ptr(), name.len());
        }
        let sfx = S_PrecacheSound(name.as_ptr());
        let volume = if with_volume {
            atof(Cmd_Argv(i + 1)) as f32
        } else {
            1.0
        };
        let entity = *hash;
        *hash = entity.wrapping_add(1);
        S_StartSound(entity, 0, sfx, &raw const listener_origin, volume, 1.0);
        i += if with_volume { 2 } else { 1 };
    }
}

unsafe extern "C" fn play() {
    static mut HASH: i32 = 345;
    play_args(&raw mut HASH, false);
}

unsafe extern "C" fn play_vol() {
    static mut HASH: i32 = 543;
    play_args(&raw mut HASH, true);
}

unsafe extern "C" fn sound_list() {
    let mut total = 0;
    for i in 0..NUM_SFX {
        let effect = KNOWN_SFX.add(i);
        let cache = Cache_Check(&raw mut (*effect).cache).cast::<Cache>();
        if cache.is_null() {
            continue;
        }
        let size = (*cache).length * (*cache).width * ((*cache).stereo + 1);
        total += size;
        if (*cache).loopstart >= 0 {
            print!(c"L");
        } else {
            print!(c" ");
        }
        print!(
            c"(%2db) %6i : %s\n",
            (*cache).width * 8,
            size,
            effect.cast::<c_char>()
        );
    }
    print!(c"Total resident: %i\n", total);
}

#[no_mangle]
pub unsafe extern "C-unwind" fn S_LocalSound(name: Text) {
    if NOSOUND.integer != 0 || sound_started == 0 {
        return;
    }
    let sfx = S_PrecacheSound(name);
    if sfx.is_null() {
        print!(c"S_LocalSound: can't cache %s\n", name);
        return;
    }
    S_StartSound(
        hw_snd_viewentity(),
        -1,
        sfx,
        &raw const vec3_origin,
        1.0,
        1.0,
    );
}
