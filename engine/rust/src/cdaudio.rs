// SPDX-License-Identifier: GPL-2.0-or-later
// Physical CD playback from cd_linux.c, cd_bsd.c and cd_null.c.
// Copyright (C) 1996-1997  Id Software, Inc.
// BSD support originally adapted from the darkplaces project.
// Copyright (C) 2026 Hexenwail contributors.

#![deny(unsafe_op_in_unsafe_fn)]

use core::ffi::c_char;
extern "C" {
    fn COM_CheckParm(name: *const c_char) -> i32;
    static safemode: i32;
    fn CON_Printf(flags: u32, fmt: *const c_char, ...);
}
const DIAG: u32 = (3 << 8) | 4 | 8 | 2;
macro_rules! probe_failure {
    ($explicit:expr,$msg:literal $(,$arg:expr)*) => {{
        let (flags, fmt) = if $explicit {
            (0, concat!("WARNING: CD audio unavailable: ", $msg, "\n\0"))
        } else {
            (DIAG, concat!("CD audio: ", $msg, "\n\0"))
        };
        CON_Printf(flags, fmt.as_ptr().cast() $(,$arg)*);
    }};
}

/// # Safety
/// Run once on the engine thread after command, console and sound cvar
/// initialization. The host argument vector and its C strings must be live.
#[no_mangle]
pub unsafe extern "C" fn CDAudio_Init() -> i32 {
    // SAFETY: Startup owns the initialized engine flags and argument vector;
    // the option names are static C strings.
    if unsafe { safemode != 0 || COM_CheckParm(c"-nocdaudio".as_ptr()) != 0 } {
        return -1;
    }
    // SAFETY: The same argument vector remains live throughout probing.
    let index = unsafe { COM_CheckParm(c"-cddev".as_ptr()) };
    // SAFETY: The index and initialized engine services meet the backend's contract.
    unsafe { backend::init(index) }
}

// SDL3 has no physical-drive API. Report failure so the music chooser
// continues with the corresponding track file on these platforms.
#[cfg(not(any(
    target_os = "linux",
    target_os = "freebsd",
    target_os = "netbsd",
    target_os = "openbsd"
)))]
mod backend {
    use super::*;
    /// # Safety
    /// The engine console must be available on this thread.
    pub(super) unsafe fn init(index: i32) -> i32 {
        // SAFETY: This static diagnostic has no format arguments.
        unsafe { probe_failure!(index != 0, "this build does not support CD drives") };
        -1
    }
    #[no_mangle]
    pub extern "C" fn CDAudio_Play(_: u8, _: i32) -> i32 {
        -1
    }
    #[no_mangle]
    pub extern "C" fn CDAudio_Pause() {}
    #[no_mangle]
    pub extern "C" fn CDAudio_Resume() {}
    #[no_mangle]
    pub extern "C" fn CDAudio_Stop() {}
    #[no_mangle]
    pub extern "C" fn CDAudio_Update() {}
    #[no_mangle]
    pub extern "C" fn CDAudio_Shutdown() {}
}

#[cfg(any(
    target_os = "linux",
    target_os = "freebsd",
    target_os = "netbsd",
    target_os = "openbsd"
))]
mod backend {
    use super::*;
    use crate::{
        cmd::{Cmd_AddCommand, Cmd_Argc, Cmd_Argv},
        cvar::CvarC,
        sys_files::Sys_open,
        host_args::QuakeParmsC,
    };
    use core::ffi::{c_ulong, c_void, CStr};
    extern "C" {
        static host_parms: *const QuakeParmsC;
        static bgmvolume: CvarC;
        fn close(fd: i32) -> i32;
        fn ioctl(fd: i32, request: c_ulong, ...) -> i32;
        fn atoi(value: *const c_char) -> i32;
        fn strerror(err: i32) -> *mut c_char;
        #[cfg_attr(target_os = "linux", link_name = "__errno_location")]
        #[cfg_attr(target_os = "freebsd", link_name = "__error")]
        #[cfg_attr(
            any(target_os = "netbsd", target_os = "openbsd"),
            link_name = "__errno"
        )]
        fn errno_location() -> *mut i32;
        fn Sys_DoubleTime() -> f64;
    }

    #[derive(Clone, Copy)]
    struct Request(c_ulong, &'static CStr);

    // Created only by init and owned by DRIVE until shutdown. The console,
    // clock and cvars accessed through this device belong to the main thread.
    struct Device {
        fd: i32,
        _main_thread: core::marker::PhantomData<*mut ()>,
    }

    impl Device {
        /// # Safety
        /// Supply the OS request's exact payload, including writable storage
        /// for all output and any nested pointers, or null for no payload.
        unsafe fn request<T>(&self, op: Request, value: *mut T) -> bool {
            // SAFETY: The descriptor is open and the caller supplies the
            // request-specific buffer. ioctl finishes all copies synchronously.
            if unsafe { ioctl(self.fd, op.0, value.cast::<c_void>()) } != -1 {
                return true;
            }
            // SAFETY: libc exposes this thread's errno through a live pointer.
            let err = unsafe { *errno_location() };
            // SAFETY: The static request name and libc error text are C
            // strings consumed immediately, with an int for %d.
            unsafe {
                CON_Printf(2, c"ioctl %s failed (%d: %s)\n".as_ptr(),
                    op.1.as_ptr(), err, strerror(err));
            }
            false
        }

        fn action(&self, action: Action) -> bool {
            let op = match action {
                Action::Stop => os::STOP,
                Action::Pause => os::PAUSE,
                Action::Resume => os::RESUME,
                Action::Eject => os::EJECT,
                Action::Close => os::CLOSE,
            };
            // SAFETY: None of the tray or transport commands takes a payload.
            unsafe { self.request::<u8>(op, core::ptr::null_mut()) }
        }

        fn start(&self, track: u8) -> bool {
            let mut range = [track, 1, track, 99];
            // SAFETY: Both ABIs take four bytes: first and last track/index.
            let started = unsafe { self.request(os::PLAY, &mut range) };
            started && self.action(Action::Resume)
        }

        fn read_volume(&self) -> Option<[u8; 4]> {
            let mut volume = [0u8; 4];
            // SAFETY: GET fills one byte per hardware channel on both OSes.
            unsafe { self.request(os::GET, &mut volume) }.then_some(volume)
        }

        fn set_volume(&self, mut volume: [u8; 4]) -> bool {
            // SAFETY: SET reads the same four-byte volume record as GET.
            unsafe { self.request(os::SET, &mut volume) }
        }

        fn music_volume(&self) -> f32 {
            // SAFETY: The registered cvar is read on its owning engine thread.
            unsafe { bgmvolume.value }
        }

        fn time(&self) -> f64 {
            // SAFETY: The host clock is initialized before the device is opened.
            unsafe { Sys_DoubleTime() }
        }

        fn no_tracks(&self) {
            // SAFETY: Static format without arguments on the console thread.
            unsafe { CON_Printf(2, c"CDAudio: no music tracks\n".as_ptr()) };
        }

        fn bad_track(&self, track: u8) {
            // SAFETY: The console expects one unsigned int for %u.
            unsafe { CON_Printf(2, c"CDAudio: Bad track number %u.\n".as_ptr(), track as u32) };
        }

        fn data_track(&self, track: u8) {
            // SAFETY: The console expects one int for %i.
            unsafe { CON_Printf(0, c"CDAudio: track %i is not audio\n".as_ptr(), track as i32) };
        }
    }

    enum Action { Stop, Pause, Resume, Eject, Close }

    #[cfg(target_os = "linux")]
    mod os {
        use super::*;
        pub const SYSTEM: &CStr = c"Linux";
        pub const DEVICE: &CStr = c"/dev/cdrom";
        pub const NONBLOCK: i32 = 0x800;
        pub const PAUSE: Request = Request(0x5301, c"CDROMPAUSE");
        pub const RESUME: Request = Request(0x5302, c"CDROMRESUME");
        pub const PLAY: Request = Request(0x5304, c"CDROMPLAYTRKIND");
        pub const STOP: Request = Request(0x5307, c"CDROMSTOP");
        pub const EJECT: Request = Request(0x5309, c"CDROMEJECT");
        pub const SET: Request = Request(0x530a, c"CDROMVOLCTRL");
        pub const GET: Request = Request(0x5313, c"CDROMVOLREAD");
        pub const CLOSE: Request = Request(0x5319, c"CDROMCLOSETRAY");
        pub(super) fn toc(device: &Device) -> Option<[u8; 2]> {
            let mut tracks = [0; 2];
            // SAFETY: cdrom_tochdr is two unsigned bytes, first and last track.
            unsafe { device.request(Request(0x5305, c"CDROMREADTOCHDR"), &mut tracks) }
                .then_some(tracks)
        }
        pub(super) fn audio(device: &Device, track: u8) -> Option<bool> {
            // linux/cdrom.h cdrom_tocentry: track, adr:4/ctrl:4, format,
            // padding, cdrom_addr, data mode. The kernel copies 12 bytes.
            let mut entry = [0u8; 12];
            entry[0] = track;
            entry[2] = 2;
            // SAFETY: The array covers the complete in/out record above.
            if !unsafe { device.request(Request(0x5306, c"CDROMREADTOCENTRY"), &mut entry) } {
                return None;
            }
            let ctrl = if cfg!(target_endian = "little") {
                entry[1] >> 4
            } else {
                entry[1] & 15
            };
            Some(ctrl & 4 == 0)
        }
        pub(super) fn status(device: &Device, _track: u8) -> Option<(u8, u8)> {
            let mut sub = [0u8; 16];
            sub[0] = 2;
            // SAFETY: cdrom_subchnl is 16 bytes; format 2 requests MSF addresses.
            unsafe { device.request(Request(0x530b, c"CDROMSUBCHNL"), &mut sub) }
                .then_some((sub[1], sub[3]))
        }
    }
    #[cfg(not(target_os = "linux"))]
    mod os {
        use super::*;
        use core::mem::size_of;
        pub const SYSTEM: &CStr = c"BSD";
        pub const DEVICE: &CStr = if cfg!(target_os = "freebsd") {
            c"/dev/acd0"
        } else {
            c"/dev/cd0"
        };
        pub const NONBLOCK: i32 = 4;
        // sys/cdio.h: _IO, _IOR, _IOW and _IOWR with group 'c'.
        const fn code<T>(direction: c_ulong, id: c_ulong) -> c_ulong {
            direction | ((size_of::<T>() as c_ulong) << 16) | 0x6300 | id
        }
        const fn simple(id: c_ulong) -> c_ulong {
            code::<()>(0x20000000, id)
        }
        const READ: c_ulong = 0x40000000;
        const WRITE: c_ulong = 0x80000000;
        pub const PAUSE: Request = Request(simple(19), c"CDIOCPAUSE");
        pub const RESUME: Request = Request(simple(20), c"CDIOCRESUME");
        pub const PLAY: Request = Request(code::<[u8; 4]>(WRITE, 1), c"CDIOCPLAYTRACKS");
        pub const STOP: Request = Request(simple(23), c"CDIOCSTOP");
        pub const EJECT: Request = Request(simple(24), c"CDIOCEJECT");
        pub const SET: Request = Request(code::<[u8; 4]>(WRITE, 11), c"CDIOCSETVOL");
        pub const GET: Request = Request(code::<[u8; 4]>(READ, 10), c"CDIOCGETVOL");
        pub const CLOSE: Request = Request(
            simple(if cfg!(target_os = "freebsd") { 28 } else { 27 }),
            c"CDIOCCLOSE",
        );
        pub(super) fn unlock(device: &Device) {
            let op = simple(if cfg!(target_os = "freebsd") { 26 } else { 25 });
            // SAFETY: CDIOCALLOW is an _IO command with no data buffer.
            unsafe { ioctl(device.fd, op, 0) };
        }
        pub(super) fn toc(device: &Device) -> Option<[u8; 2]> {
            let mut toc = [0u8; 4];
            let op = Request(code::<[u8; 4]>(READ, 4), c"CDIOREADTOCHEADER");
            // SAFETY: The four-byte record includes length, first and last track.
            unsafe { device.request(op, &mut toc) }.then_some([toc[2], toc[3]])
        }
        pub(super) fn audio(device: &Device, track: u8) -> Option<bool> {
            #[repr(C)]
            struct Entry {
                format: u8,
                track: u8,
                len: u16,
                data: *mut u8,
            }
            let mut data = [0u8; 8];
            let mut e = Entry {
                format: 2,
                track,
                len: 8,
                data: data.as_mut_ptr(),
            };
            let op = Request(code::<Entry>(READ | WRITE, 5), c"CDIOREADTOCENTRYS");
            // SAFETY: The C-layout request points at a live eight-byte TOC
            // entry and advertises exactly that output size.
            unsafe { device.request(op, &mut e) }.then_some(data[1] & 4 == 0)
        }
        pub(super) fn status(device: &Device, track: u8) -> Option<(u8, u8)> {
            #[repr(C)]
            struct Sub {
                format: u8,
                kind: u8,
                track: u8,
                len: i32,
                data: *mut u8,
            }
            // CD_CURRENT_POSITION: four-byte header and 12-byte position.
            let mut data = [0u8; 16];
            let mut sub = Sub {
                format: 2,
                kind: 1,
                track,
                len: data.len() as i32,
                data: data.as_mut_ptr(),
            };
            let op = Request(code::<Sub>(READ | WRITE, 3), c"CDIOCREADSUBCHANNEL");
            // SAFETY: The C-layout request names the live position buffer
            // above and bounds the kernel copy by its actual length.
            unsafe { device.request(op, &mut sub) }.then_some((data[1], data[6]))
        }
    }

    struct Drive {
        device: Device,
        enabled: bool,
        playing: bool,
        paused: bool,
        repeat: bool,
        track: u8,
        last: u8,
        map: [u8; 100],
        volume: f32,
        restore: Option<[u8; 4]>,
        check_after: f64,
    }
    // All commands, music events and device checks run on the main thread.
    static mut DRIVE: Option<Drive> = None;

    #[forbid(unsafe_code)]
    fn identity() -> [u8; 100] {
        core::array::from_fn(|n| n as u8)
    }

    // Device methods encapsulate the platform-specific I/O. Disc state,
    // remapping, polling and loop decisions only operate on owned values.
    #[forbid(unsafe_code)]
    impl Drive {
        fn refresh(&mut self) {
            self.last = match os::toc(&self.device) {
                Some([0, _]) => {
                    self.device.no_tracks();
                    0
                }
                Some([_, last]) => last,
                None => 0,
            };
        }
        fn stop(&mut self) {
            if self.enabled && self.playing {
                let _ok = self.device.action(Action::Stop);
                #[cfg(not(target_os = "linux"))]
                {
                    if !_ok {
                        return;
                    }
                    os::unlock(&self.device);
                }
                self.paused = false;
                self.playing = false;
            }
        }
        fn pause(&mut self) {
            if self.enabled && self.playing {
                self.device.action(Action::Pause);
                self.paused = true;
                self.playing = false;
            }
        }
        fn resume(&mut self) {
            if self.enabled && self.last > 0 && self.paused {
                self.device.action(Action::Resume);
                self.playing = true;
                self.paused = false;
            }
        }
        fn play(&mut self, number: u8, repeat: bool) -> i32 {
            if !self.enabled {
                return -1;
            }
            if self.last == 0 {
                self.refresh();
                if self.last == 0 {
                    return -1;
                }
            }
            let track = self.map.get(number as usize).copied().unwrap_or(0);
            if track == 0 || track > self.last {
                self.device.bad_track(track);
                return -1;
            }
            match os::audio(&self.device, track) {
                None => return -1,
                Some(false) => {
                    self.device.data_track(track);
                    return -1;
                }
                Some(true) => (),
            }
            if self.playing && self.track == track {
                return 0;
            }
            self.stop();
            if !self.device.start(track) {
                return -1;
            }
            self.paused = false;
            self.repeat = repeat;
            self.track = track;
            self.playing = true;
            if self.device.music_volume() == 0. {
                self.pause()
            }
            0
        }
        fn volume(&mut self, volume: f32) -> bool {
            self.volume = volume;
            if self.volume == 0. {
                self.pause()
            } else {
                self.resume()
            }
            self.restore.is_some()
                && self.device.set_volume([(self.volume * 255.) as u8; 4])
        }
        fn update(&mut self) {
            if !self.enabled {
                return;
            }
            let volume = self.device.music_volume();
            if self.volume != volume {
                self.volume(volume);
            }
            if !self.playing {
                return;
            }
            let now = self.device.time();
            if now <= self.check_after {
                return;
            }
            self.check_after = now + 2.;
            match os::status(&self.device, self.track) {
                Some((0x11 | 0x12, track)) => self.track = track,
                Some(_) => {
                    self.playing = false;
                    if self.repeat {
                        self.play(self.track, true);
                    }
                }
                None => self.playing = false,
            }
        }
    }

    /// # Safety
    /// Invoked by the main-thread command dispatcher, with exclusive access
    /// to the drive until the command returns. CD control must not re-enter.
    unsafe extern "C" fn command() {
        // SAFETY: The command owns the drive for this dispatch only.
        let Some(cd) = (unsafe { &mut *(&raw mut DRIVE) }).as_mut() else {
            return;
        };
        // SAFETY: The dispatcher has installed the current argument vector.
        let argc = unsafe { Cmd_Argc() };
        if argc < 2 {
            // SAFETY: Static command help with no format arguments.
            unsafe {
                CON_Printf(0,c"commands:on, off, reset, remap, \nplay, stop, loop, pause, resume\neject, close, info\n".as_ptr());
            }
            return;
        }
        // SAFETY: Argument 1 exists and the dispatcher retains its C string.
        let cmd = unsafe { CStr::from_ptr(Cmd_Argv(1)) }.to_bytes();
        // SAFETY: Cmd_Argv returns a C string (empty for a missing track)
        // and atoi consumes it immediately, before dispatch can end.
        let track_arg = |i| unsafe { atoi(Cmd_Argv(i)) as u8 };
        let is = |s: &[u8]| cmd.eq_ignore_ascii_case(s);
        if is(b"on") {
            cd.enabled = true;
        } else if is(b"off") {
            cd.stop();
            cd.enabled = false;
        } else if is(b"reset") {
            cd.enabled = true;
            cd.stop();
            cd.map = identity();
            cd.refresh();
        } else if is(b"remap") {
            if argc == 2 {
                for (i, &track) in cd.map.iter().enumerate().skip(1) {
                    if i != track as usize {
                        // SAFETY: Both %u arguments are unsigned ints.
                        unsafe { CON_Printf(0, c"  %u -> %u\n".as_ptr(), i as u32, track as u32) };
                    }
                }
            } else {
                for (i, v) in cd
                    .map
                    .iter_mut()
                    .skip(1)
                    .take((argc - 2) as usize)
                    .enumerate()
                {
                    *v = track_arg(i as i32 + 2);
                }
            }
        } else if is(b"close") {
            if cd.enabled {
                #[cfg(not(target_os = "linux"))]
                os::unlock(&cd.device);
                cd.device.action(Action::Close);
            }
        } else {
            if cd.last == 0 {
                cd.refresh();
                if cd.last == 0 {
                    // SAFETY: Static diagnostic with no substitutions.
                    unsafe { CON_Printf(0, c"No CD in player.\n".as_ptr()) };
                    return;
                }
            }
            if is(b"play") || is(b"loop") {
                cd.play(track_arg(2), is(b"loop"));
            } else if is(b"stop") {
                cd.stop()
            } else if is(b"pause") {
                cd.pause()
            } else if is(b"resume") {
                cd.resume()
            } else if is(b"eject") {
                cd.stop();
                if cd.enabled {
                    #[cfg(not(target_os = "linux"))]
                    os::unlock(&cd.device);
                    cd.device.action(Action::Eject);
                }
                cd.last = 0;
            } else if is(b"info") {
                // SAFETY: %u takes an unsigned int.
                unsafe { CON_Printf(0, c"%u tracks\n".as_ptr(), cd.last as u32) };
                if cd.playing || cd.paused {
                    let state = if cd.playing { c"Currently" } else { c"Paused" };
                    let mode = if cd.repeat { c"looping" } else { c"playing" };
                    // SAFETY: Both %s arguments are static C strings and
                    // the track number is promoted to unsigned int for %u.
                    unsafe {
                        CON_Printf(0, c"%s %s track %u\n".as_ptr(),
                            state.as_ptr(), mode.as_ptr(), cd.track as u32);
                    }
                }
                let volume = cd.device.music_volume();
                // SAFETY: The variadic %f argument is promoted to double.
                unsafe { CON_Printf(0, c"Volume is %f\n".as_ptr(), volume as f64) };
            }
        }
    }

    /// # Safety
    /// Called once by main-thread startup with live host parameters and
    /// engine services. `i` is zero or the argument index of `-cddev`.
    pub(super) unsafe fn init(i: i32) -> i32 {
        let path = if i == 0 {
            os::DEVICE.as_ptr()
        } else {
            // SAFETY: Host startup retains the parameters and all argc
            // entries. Only dereference the next entry if it exists.
            let args = unsafe { &*host_parms };
            let path = if i + 1 < args.argc {
                // SAFETY: The checked argv slot holds a live C string.
                unsafe { *args.argv.add(i as usize + 1) }
            } else {
                core::ptr::null_mut()
            };
            // SAFETY: Non-null host strings include at least their terminator.
            if path.is_null() || unsafe { *path } == 0 {
                // SAFETY: Static diagnostic without format arguments.
                unsafe { CON_Printf(0, c"WARNING: -cddev requires a CD drive path\n".as_ptr()) };
                return -1;
            }
            path.cast_const()
        };
        // SAFETY: The selected path is a live C string; no create flag is set.
        let fd = unsafe { Sys_open(path, os::NONBLOCK, 0) };
        if fd < 0 {
            // SAFETY: Use this thread's errno before any other libc call.
            let error = unsafe { strerror(*errno_location()) };
            // SAFETY: Both %s arguments remain live for the diagnostic.
            unsafe { probe_failure!(i != 0, "cannot open %s (%s)", path, error) };
            return -1;
        }
        let device = Device { fd, _main_thread: core::marker::PhantomData };
        let mut cd = Drive {
            volume: device.music_volume(),
            device,
            enabled: true,
            playing: false,
            paused: false,
            repeat: false,
            track: 0,
            last: 0,
            map: identity(),
            restore: None,
            check_after: 0.,
        };
        // SAFETY: The selected path and system label are live C strings.
        unsafe {
            CON_Printf(DIAG, c"CD audio: %s (%s)\n".as_ptr(), path, os::SYSTEM.as_ptr());
        }
        cd.refresh();
        if cd.last == 0 {
            // SAFETY: The selected device path supplies the sole %s.
            unsafe { probe_failure!(i != 0, "no audio CD in %s", path) };
        }
        // SAFETY: The static command and callback outlive the registry.
        // Dispatch runs on the engine thread, never during registration.
        unsafe { Cmd_AddCommand(c"cd".as_ptr(), Some(command)) };
        if let Some(volume) = cd.device.read_volume() {
            cd.restore = Some(volume);
            if !cd.volume(cd.device.music_volume()) {
                cd.restore = None;
            }
        }
        // SAFETY: Only main-thread startup publishes a drive, once fully set up.
        unsafe { DRIVE = Some(cd) };
        0
    }

    /// # Safety
    /// Run on the engine thread without concurrent or nested CD operations.
    #[no_mangle]
    pub unsafe extern "C" fn CDAudio_Play(track: u8, repeat: i32) -> i32 {
        // SAFETY: This call exclusively owns the published drive until return.
        (unsafe { &mut *(&raw mut DRIVE) })
            .as_mut()
            .map_or(-1, |cd| cd.play(track, repeat != 0))
    }
    macro_rules! control {
        ($name:ident,$method:ident) => {
            /// # Safety
            /// Run on the engine thread without concurrent or nested CD operations.
            #[no_mangle]
            pub unsafe extern "C" fn $name() {
                // SAFETY: The engine serializes all uses of the live drive.
                if let Some(cd) = (unsafe { &mut *(&raw mut DRIVE) }).as_mut() {
                    cd.$method()
                }
            }
        };
    }
    control!(CDAudio_Stop, stop);
    control!(CDAudio_Pause, pause);
    control!(CDAudio_Resume, resume);
    control!(CDAudio_Update, update);

    /// # Safety
    /// Run on the engine thread after CD commands and updates have quiesced,
    /// while console services and sound cvars are still live.
    #[no_mangle]
    pub unsafe extern "C" fn CDAudio_Shutdown() {
        // SAFETY: Shutdown owns the sole drive and unpublishes it before I/O.
        if let Some(mut cd) = (unsafe { &mut *(&raw mut DRIVE) }).take() {
            cd.stop();
            if let Some(vol) = cd.restore {
                cd.device.set_volume(vol);
            }
            // SAFETY: This is the descriptor returned by Sys_open; the
            // detached device is its sole owner and makes no further requests.
            unsafe { close(cd.device.fd) };
        }
    }
}
