// SPDX-License-Identifier: GPL-2.0-or-later
// Physical CD playback from cd_linux.c, cd_bsd.c and cd_null.c.
// Copyright (C) 1996-1997  Id Software, Inc.
// BSD support originally adapted from the darkplaces project.
// Copyright (C) 2026 Hexenwail contributors.

use core::ffi::c_char;
extern "C" {
    fn COM_CheckParm(name: *const c_char) -> i32;
    static safemode: i32;
    fn CON_Printf(flags: u32, fmt: *const c_char, ...);
}
const DIAG: u32 = (3 << 8) | 4 | 8 | 2;
macro_rules! probe_failure {
    ($explicit:expr,$msg:literal $(,$arg:expr)*) => {{
        if $explicit {CON_Printf(0,concat!("WARNING: CD audio unavailable: ",$msg,"\n\0").as_ptr().cast() $(,$arg)*);}
        else {CON_Printf(DIAG,concat!("CD audio: ",$msg,"\n\0").as_ptr().cast() $(,$arg)*);}
    }};
}
#[no_mangle]
pub unsafe extern "C" fn CDAudio_Init() -> i32 {
    if safemode != 0 || COM_CheckParm(c"-nocdaudio".as_ptr()) != 0 {
        return -1;
    }
    let index = COM_CheckParm(c"-cddev".as_ptr());
    backend::init(index)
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
    pub(super) unsafe fn init(index: i32) -> i32 {
        probe_failure!(index != 0, "this build does not support CD drives");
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
        zone::QuakeParmsC,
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
    unsafe fn request<T>(fd: i32, op: Request, value: *mut T) -> bool {
        if ioctl(fd, op.0, value.cast::<c_void>()) != -1 {
            return true;
        }
        let err = *errno_location();
        CON_Printf(
            2,
            c"ioctl %s failed (%d: %s)\n".as_ptr(),
            op.1.as_ptr(),
            err,
            strerror(err),
        );
        false
    }
    unsafe fn action(fd: i32, op: Request) -> bool {
        request::<u8>(fd, op, core::ptr::null_mut())
    }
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
        pub unsafe fn toc(fd: i32) -> Option<[u8; 2]> {
            let mut tracks = [0; 2];
            request(fd, Request(0x5305, c"CDROMREADTOCHDR"), &mut tracks).then_some(tracks)
        }
        pub unsafe fn audio(fd: i32, track: u8) -> Option<bool> {
            // linux/cdrom.h cdrom_tocentry: track, adr:4/ctrl:4, format,
            // padding, cdrom_addr, data mode. The kernel copies 12 bytes.
            let mut entry = [0u8; 12];
            entry[0] = track;
            entry[2] = 2;
            if !request(fd, Request(0x5306, c"CDROMREADTOCENTRY"), &mut entry) {
                return None;
            }
            let ctrl = if cfg!(target_endian = "little") {
                entry[1] >> 4
            } else {
                entry[1] & 15
            };
            Some(ctrl & 4 == 0)
        }
        pub unsafe fn status(fd: i32, _track: u8) -> Option<(u8, u8)> {
            let mut sub = [0u8; 16];
            sub[0] = 2;
            request(fd, Request(0x530b, c"CDROMSUBCHNL"), &mut sub).then_some((sub[1], sub[3]))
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
        pub unsafe fn unlock(fd: i32) {
            ioctl(
                fd,
                simple(if cfg!(target_os = "freebsd") { 26 } else { 25 }),
                0,
            );
        }
        pub unsafe fn toc(fd: i32) -> Option<[u8; 2]> {
            let mut toc = [0u8; 4];
            request(
                fd,
                Request(code::<[u8; 4]>(READ, 4), c"CDIOREADTOCHEADER"),
                &mut toc,
            )
            .then_some([toc[2], toc[3]])
        }
        pub unsafe fn audio(fd: i32, track: u8) -> Option<bool> {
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
            request(
                fd,
                Request(code::<Entry>(READ | WRITE, 5), c"CDIOREADTOCENTRYS"),
                &mut e,
            )
            .then_some(data[1] & 4 == 0)
        }
        pub unsafe fn status(fd: i32, track: u8) -> Option<(u8, u8)> {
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
            request(
                fd,
                Request(code::<Sub>(READ | WRITE, 3), c"CDIOCREADSUBCHANNEL"),
                &mut sub,
            )
            .then_some((data[1], data[6]))
        }
    }

    struct Drive {
        fd: i32,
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
    fn identity() -> [u8; 100] {
        core::array::from_fn(|n| n as u8)
    }
    impl Drive {
        unsafe fn refresh(&mut self) {
            self.last = match os::toc(self.fd) {
                Some([0, _]) => {
                    CON_Printf(2, c"CDAudio: no music tracks\n".as_ptr());
                    0
                }
                Some([_, last]) => last,
                None => 0,
            };
        }
        unsafe fn stop(&mut self) {
            if self.enabled && self.playing {
                let _ok = action(self.fd, os::STOP);
                #[cfg(not(target_os = "linux"))]
                {
                    if !_ok {
                        return;
                    }
                    os::unlock(self.fd);
                }
                self.paused = false;
                self.playing = false;
            }
        }
        unsafe fn pause(&mut self) {
            if self.enabled && self.playing {
                action(self.fd, os::PAUSE);
                self.paused = true;
                self.playing = false;
            }
        }
        unsafe fn resume(&mut self) {
            if self.enabled && self.last > 0 && self.paused {
                action(self.fd, os::RESUME);
                self.playing = true;
                self.paused = false;
            }
        }
        unsafe fn play(&mut self, number: u8, repeat: bool) -> i32 {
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
                CON_Printf(2, c"CDAudio: Bad track number %u.\n".as_ptr(), track as u32);
                return -1;
            }
            match os::audio(self.fd, track) {
                None => return -1,
                Some(false) => {
                    CON_Printf(
                        0,
                        c"CDAudio: track %i is not audio\n".as_ptr(),
                        track as i32,
                    );
                    return -1;
                }
                Some(true) => (),
            }
            if self.playing && self.track == track {
                return 0;
            }
            self.stop();
            if !request(self.fd, os::PLAY, &mut [track, 1, track, 99])
                || !action(self.fd, os::RESUME)
            {
                return -1;
            }
            self.paused = false;
            self.repeat = repeat;
            self.track = track;
            self.playing = true;
            if bgmvolume.value == 0. {
                self.pause()
            }
            0
        }
        unsafe fn volume(&mut self) -> bool {
            self.volume = bgmvolume.value;
            if self.volume == 0. {
                self.pause()
            } else {
                self.resume()
            }
            self.restore.is_some()
                && request(self.fd, os::SET, &mut [(self.volume * 255.) as u8; 4])
        }
        unsafe fn update(&mut self) {
            if !self.enabled {
                return;
            }
            if self.volume != bgmvolume.value {
                self.volume();
            }
            if !self.playing {
                return;
            }
            let now = Sys_DoubleTime();
            if now <= self.check_after {
                return;
            }
            self.check_after = now + 2.;
            match os::status(self.fd, self.track) {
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
    unsafe extern "C" fn command() {
        let Some(cd) = (&mut *(&raw mut DRIVE)).as_mut() else {
            return;
        };
        let argc = Cmd_Argc();
        if argc < 2 {
            CON_Printf(0,c"commands:on, off, reset, remap, \nplay, stop, loop, pause, resume\neject, close, info\n".as_ptr());
            return;
        }
        let cmd = CStr::from_ptr(Cmd_Argv(1)).to_bytes();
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
                        CON_Printf(0, c"  %u -> %u\n".as_ptr(), i as u32, track as u32);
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
                    *v = atoi(Cmd_Argv(i as i32 + 2)) as u8;
                }
            }
        } else if is(b"close") {
            if cd.enabled {
                #[cfg(not(target_os = "linux"))]
                os::unlock(cd.fd);
                action(cd.fd, os::CLOSE);
            }
        } else {
            if cd.last == 0 {
                cd.refresh();
                if cd.last == 0 {
                    CON_Printf(0, c"No CD in player.\n".as_ptr());
                    return;
                }
            }
            if is(b"play") || is(b"loop") {
                cd.play(atoi(Cmd_Argv(2)) as u8, is(b"loop"));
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
                    os::unlock(cd.fd);
                    action(cd.fd, os::EJECT);
                }
                cd.last = 0;
            } else if is(b"info") {
                CON_Printf(0, c"%u tracks\n".as_ptr(), cd.last as u32);
                if cd.playing || cd.paused {
                    let state = if cd.playing { c"Currently" } else { c"Paused" };
                    let mode = if cd.repeat { c"looping" } else { c"playing" };
                    CON_Printf(
                        0,
                        c"%s %s track %u\n".as_ptr(),
                        state.as_ptr(),
                        mode.as_ptr(),
                        cd.track as u32,
                    );
                }
                CON_Printf(0, c"Volume is %f\n".as_ptr(), bgmvolume.value as f64);
            }
        }
    }
    pub(super) unsafe fn init(i: i32) -> i32 {
        let path = if i == 0 {
            os::DEVICE.as_ptr()
        } else {
            let args = &*host_parms;
            if i + 1 >= args.argc || **args.argv.add(i as usize + 1) == 0 {
                CON_Printf(0, c"WARNING: -cddev requires a CD drive path\n".as_ptr());
                return -1;
            }
            *args.argv.add(i as usize + 1)
        };
        let fd = Sys_open(path, os::NONBLOCK, 0);
        if fd < 0 {
            let error = strerror(*errno_location());
            probe_failure!(i != 0, "cannot open %s (%s)", path, error);
            return -1;
        }
        let mut cd = Drive {
            fd,
            enabled: true,
            playing: false,
            paused: false,
            repeat: false,
            track: 0,
            last: 0,
            map: identity(),
            volume: bgmvolume.value,
            restore: None,
            check_after: 0.,
        };
        CON_Printf(
            DIAG,
            c"CD audio: %s (%s)\n".as_ptr(),
            path,
            os::SYSTEM.as_ptr(),
        );
        cd.refresh();
        if cd.last == 0 {
            probe_failure!(i != 0, "no audio CD in %s", path);
        }
        Cmd_AddCommand(c"cd".as_ptr(), Some(command));
        let mut volume = [0u8; 4];
        if request(fd, os::GET, &mut volume) {
            cd.restore = Some(volume);
            if !cd.volume() {
                cd.restore = None;
            }
        }
        DRIVE = Some(cd);
        0
    }
    #[no_mangle]
    pub unsafe extern "C" fn CDAudio_Play(track: u8, repeat: i32) -> i32 {
        (&mut *(&raw mut DRIVE))
            .as_mut()
            .map_or(-1, |cd| cd.play(track, repeat != 0))
    }
    macro_rules! control {
        ($name:ident,$method:ident) => {
            #[no_mangle]
            pub unsafe extern "C" fn $name() {
                if let Some(cd) = (&mut *(&raw mut DRIVE)).as_mut() {
                    cd.$method()
                }
            }
        };
    }
    control!(CDAudio_Stop, stop);
    control!(CDAudio_Pause, pause);
    control!(CDAudio_Resume, resume);
    control!(CDAudio_Update, update);
    #[no_mangle]
    pub unsafe extern "C" fn CDAudio_Shutdown() {
        if let Some(mut cd) = (&mut *(&raw mut DRIVE)).take() {
            cd.stop();
            if let Some(mut vol) = cd.restore {
                request(cd.fd, os::SET, &mut vol);
            }
            close(cd.fd);
        }
    }
}
